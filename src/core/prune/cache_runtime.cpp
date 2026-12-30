// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/cache_runtime.h"
#include "core/prune/cache.h"
#include "core/path.h"
#include "core/profile/sha256.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <utility>
#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#elif defined(__ELF__)
#include <link.h>
#include <sys/utsname.h>
#endif

namespace distill::prune_cache {
namespace {
bool version(std::string_view s) {
  return !s.empty() && s.front() != '.' && s.back() != '.' &&
    s.find_first_not_of("0123456789.") == s.npos && s.find("..") == s.npos;
}
bool elfSystemPath(std::string_view path) {
  if (path.find("/../") != path.npos || path.find("/./") != path.npos) return false;
  for (const std::string_view root : {"/lib/", "/lib32/", "/lib64/", "/libx32/",
                                     "/usr/lib/", "/usr/lib32/", "/usr/lib64/", "/usr/libx32/"})
    if (path.starts_with(root)) return true;
  return false;
}
std::string windowsPath(std::string_view path) {
  std::string result(path);
  for (auto& c : result) {
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  }
  if (result.starts_with("//?/")) result.erase(0, 4);
  return result;
}
struct Image { std::string path; bool kernel = false, sharedCache = false; };
struct Images {
  CodePlatform platform;
  std::vector<Image> objects;
  std::string systemDirectory, osIdentity, kernelIdentity;
};
Result<Images> loadedImages() {
#if defined(_WIN32)
  Images result{CodePlatform::windows, {}, {}, {}, {}};
  std::vector<wchar_t> system(32768);
  const auto systemSize = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
  if (!systemSize || systemSize >= system.size()) return Error{"system directory unavailable"};
  // Resolve junctions/symlinks before the system-directory containment check.
  result.systemDirectory = pathToUtf8(std::filesystem::canonical(std::filesystem::path(system.data())));
  std::vector<HMODULE> modules(128);
  DWORD needed = 0;
  bool complete = false;
  for (int attempt = 0; attempt < 4; ++attempt) {
    if (!EnumProcessModules(GetCurrentProcess(), modules.data(),
                            static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &needed))
      return Error{"EnumProcessModules failed"};
    if (needed <= modules.size() * sizeof(HMODULE)) { complete = true; break; }
    modules.resize(needed / sizeof(HMODULE) + 32);
  }
  if (!complete || !needed || needed % sizeof(HMODULE)) return Error{"loaded module list unstable"};
  modules.resize(needed / sizeof(HMODULE));
  const auto main = GetModuleHandleW(nullptr);
  bool foundMain = false;
  for (const auto module : modules) {
    if (module == main) { foundMain = true; continue; }
    std::wstring name(32768, L'\0');
    const auto size = GetModuleFileNameW(module, name.data(), static_cast<DWORD>(name.size()));
    if (!size || size >= name.size()) return Error{"loaded module path unavailable"};
    name.resize(size);
    result.objects.push_back({pathToUtf8(std::filesystem::canonical(std::filesystem::path(name)))});
  }
  if (!foundMain) return Error{"main executable missing from loaded module list"};
  return result;
#elif defined(__APPLE__)
  Images result{CodePlatform::macos, {}, {}, {}, {}};
  std::array<char, 256> build{};
  std::size_t buildSize = build.size();
  if (sysctlbyname("kern.osversion", build.data(), &buildSize, nullptr, 0) != 0 ||
      buildSize < 2 || buildSize > build.size() || build[buildSize - 1] != '\0')
    return Error{"macOS build version unavailable"};
  // Resolve optional dyld APIs at runtime so older SDKs/OS versions still build.
  using GetUuid = bool (*)(unsigned char*);
  using GetCacheRange = const void* (*)(std::size_t*);
  const auto getUuid = reinterpret_cast<GetUuid>(dlsym(RTLD_DEFAULT, "_dyld_get_shared_cache_uuid"));
  const auto getCacheRange = reinterpret_cast<GetCacheRange>(dlsym(RTLD_DEFAULT, "_dyld_get_shared_cache_range"));
  std::size_t cacheSize = 0;
  const auto cacheStart = getCacheRange ? reinterpret_cast<std::uintptr_t>(getCacheRange(&cacheSize)) : 0;
  std::array<unsigned char, 16> uuid{};
  std::string cacheUuid = "unavailable";
  if (getUuid && getUuid(uuid.data())) {
    constexpr char hex[] = "0123456789abcdef";
    cacheUuid.clear();
    for (const auto c : uuid) { cacheUuid += hex[c >> 4]; cacheUuid += hex[c & 15]; }
  }
  result.osIdentity = pack({"macOS", build.data(), cacheUuid});
  const auto count = _dyld_image_count();
  if (!count) return Error{"empty dyld image list"};
  for (uint32_t i = 1; i < count; ++i) { // Image zero is the main executable.
    const auto name = _dyld_get_image_name(i);
    const auto header = reinterpret_cast<std::uintptr_t>(_dyld_get_image_header(i));
    if (!name || !*name || !header) return Error{"dyld image identity unavailable"};
    // Test the actual mapped header, not whether its pathname also exists in
    // the cache: dyld can select an on-disk override for a cached install name.
    const bool inCache = cacheStart && header >= cacheStart && header - cacheStart < cacheSize;
    result.objects.push_back({name, false, inCache});
  }
  if (_dyld_image_count() != count) return Error{"dyld image list unstable"};
  return result;
#elif defined(__ELF__)
  Images result{CodePlatform::elf, {}, {}, {}, {}};
  struct State { Images* images; bool first = true; bool failed = false; } state{&result};
  // Do not let allocation exceptions unwind through the loader's C frames.
  const auto callback = [](dl_phdr_info* info, std::size_t, void* opaque) -> int {
    auto& s = *static_cast<State*>(opaque);
    try {
      // dl_iterate_phdr visits the main program first, then its loaded objects.
      if (std::exchange(s.first, false)) return 0;
      if (!info->dlpi_name || !*info->dlpi_name) { s.failed = true; return 1; }
      std::string path(info->dlpi_name);
      const bool kernel = path == "linux-vdso.so.1" || path == "linux-gate.so.1";
      s.images->objects.push_back({std::move(path), kernel, false});
      return 0;
    } catch (...) { s.failed = true; return 1; }
  };
  if (dl_iterate_phdr(callback, &state) != 0 || state.failed || state.first)
    return Error{"dl_iterate_phdr failed"};
  if (std::any_of(result.objects.begin(), result.objects.end(), [](const auto& o) { return o.kernel; })) {
    utsname kernel{};
    if (uname(&kernel) != 0) return Error{"kernel release unavailable for vDSO"};
    result.kernelIdentity = pack({"kernel", kernel.sysname, kernel.release, kernel.version, kernel.machine});
  }
  return result;
#else
  return Error{"loaded code enumeration unsupported on this platform"};
#endif
}
} // namespace

bool allowedSystemCodeObject(CodePlatform platform, std::string_view path, std::string_view systemDirectory) {
  if (path.empty() || path.find('\0') != path.npos) return false;
  if (platform == CodePlatform::windows) {
    const auto p = windowsPath(path), directory = windowsPath(systemDirectory);
    // Both paths come from canonical(). Require a directory boundary, an
    // absolute drive path, and reject traversal even for synthetic test inputs.
    if (directory.size() < 3 || directory[1] != ':' || directory[2] != '/' || directory.back() == '/') return false;
    if (!p.starts_with(directory + '/') || p.ends_with('/') || p.find("/../") != p.npos || p.find("/./") != p.npos) return false;
    return p.ends_with(".dll");
  }
  if (platform == CodePlatform::macos) {
    constexpr std::string_view prefix = "/usr/lib/system/";
    if (path.starts_with(prefix)) {
      const auto name = path.substr(prefix.size());
      return name.starts_with("lib") && name.ends_with(".dylib") && name.find('/') == name.npos;
    }
    return path == "/usr/lib/libSystem.B.dylib" || path == "/usr/lib/libSystem.dylib" ||
      path == "/usr/lib/libc++.1.dylib" || path == "/usr/lib/libc++abi.dylib" ||
      path == "/usr/lib/libc++abi.1.dylib" || path == "/usr/lib/libobjc.A.dylib" || path == "/usr/lib/dyld";
  }
  if (path == "linux-vdso.so.1" || path == "linux-gate.so.1") return true;
  // Use exact SONAMEs, never a broad lib*.so rule. In particular libstdc++,
  // LLVM/Clang, plugins and arbitrary LD_PRELOAD objects are excluded.
  const auto slash = path.find_last_of('/');
  if (!elfSystemPath(path) || slash == path.npos) return false;
  const auto name = path.substr(slash + 1);
  for (const auto allowed : {"libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2",
                            "librt.so.1", "libgcc_s.so.1", "ld-linux.so.2", "ld64.so.1", "ld64.so.2"})
    if (name == allowed) return true;
  // glibc loaders on x86, ARM, AArch64 and other ELF targets.
  constexpr std::string_view prefix = "ld-linux-";
  if (name.starts_with(prefix)) {
    const auto so = name.find(".so.");
    if (so != name.npos && so >= prefix.size() && version(name.substr(so + 4))) return true;
  }
  return false;
}
std::string codeObjectKey(const std::vector<CodeObjectIdentity>& objects, std::string_view osIdentity) {
  std::vector<std::string> fields{"loaded-code-1", std::string(osIdentity)};
  for (const auto& object : objects) fields.push_back(pack({object.path, object.identity}));
  return detail::sha256(pack(fields));
}
Result<std::string> RuntimeCodeObjects::fileIdentity(const std::string& path) {
  // Canonicalize only the memoization key. The loader's actual path is also
  // included in codeObjectKey, including symlink/selection differences.
  const auto file = std::filesystem::canonical(pathFromUtf8(path));
  const auto name = pathToUtf8(file);
#if defined(__ELF__)
  if (!elfSystemPath(name)) return Error{"non-system loaded code object: " + path + " (target: " + name + ")"};
#endif
  const auto metadata = [&] {
    // libc++'s file_time_type counts in __int128: convert to nanoseconds explicitly.
    const auto written = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::filesystem::last_write_time(file).time_since_epoch());
    return pack({std::to_string(static_cast<unsigned long long>(std::filesystem::file_size(file))),
                 std::to_string(static_cast<long long>(written.count()))});
  };
  const auto before = metadata();
  if (const auto found = files_.find(name); found != files_.end()) {
    if (found->second.metadata != before) return Error{"loaded code file changed: " + path};
    return found->second.digest;
  }
  const auto bytes = readFile(file);
  if (!bytes) return Error{"cannot read loaded code file: " + path};
  const auto digest = detail::sha256(*bytes);
  if (before != metadata()) return Error{"loaded code file changed: " + path};
  files_.emplace(name, FileIdentity{before, digest});
  return digest;
}
Result<std::string> RuntimeCodeObjects::identify() {
  try {
    auto snapshot = loadedImages();
    if (!snapshot.ok()) return snapshot.error();
    const auto& images = snapshot.value();
    // Refuse the entire set before spending time hashing allowed objects.
    for (const auto& image : images.objects)
      if (!allowedSystemCodeObject(images.platform, image.path, images.systemDirectory))
        return Error{"non-system loaded code object: " + image.path};
    std::vector<CodeObjectIdentity> identities;
    for (const auto& image : images.objects) {
      if (image.kernel) identities.push_back({image.path, images.kernelIdentity});
      else if (image.sharedCache) identities.push_back({image.path, pack({"dyld-shared-cache", images.osIdentity})});
      else {
        auto digest = fileIdentity(image.path);
        if (!digest.ok()) return digest.error();
        identities.push_back({image.path, std::move(digest.value())});
      }
    }
    return codeObjectKey(identities, images.osIdentity);
  } catch (const std::exception& e) { return Error{std::string("loaded code identity unavailable: ") + e.what()}; }
  catch (...) { return Error{"loaded code identity unavailable"}; }
}
} // namespace distill::prune_cache
