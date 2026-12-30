// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/prune/cache.h"
#include "core/prune/cache_runtime.h"
#include "core/prune/extract.h"
#include "core/command/options.h"
#include "core/profile/sha256.h"
#include <algorithm>
#include <cstdlib>
#include <thread>
using namespace distill;
using namespace distill::prune_cache;
namespace {
struct Environment {
  const char* name;
  std::optional<std::string> previous;
  explicit Environment(const char* n) : name(n) { if (const char* v = std::getenv(n)) previous = v; }
  void set(const char* v) {
#ifdef _WIN32
    CHECK_EQ(_putenv_s(name,v ? v : ""),0);
#else
    CHECK_EQ(v ? setenv(name,v,1) : unsetenv(name),0);
#endif
  }
  ~Environment() { set(previous ? previous->c_str() : nullptr); }
};
std::string identity() { return key("executable","input",{},"runtime"); }
Evaluator values(const std::map<std::string,std::string>& fs) {
  return [&fs](const Observation& o) -> std::optional<std::string> {
    if (o.operation != "read" && o.operation != "status") return {};
    auto i = fs.find(o.path); return i == fs.end() ? "missing" : i->second;
  };
}
}
TEST(prune_cache_key_frames_all_bytes_and_environment_presence) {
  CHECK_EQ(identity(),identity());
  CHECK(identity() != key("executable!","input",{},"runtime"));
  CHECK(identity() != key("executable","input!",{},"runtime"));
  CHECK(identity() != key("executable","input",{},"other runtime"));
  CHECK(key("a","bc",{},"runtime") != key("ab","c",{},"runtime"));
  CHECK(key("a","b",{{"X",std::nullopt}},"runtime") != key("a","b",{{"X",""}},"runtime"));
  CHECK(key("a","b",{{"X","1"}},"runtime") != key("a","b",{{"X","2"}},"runtime"));
  CHECK(key("a","b",{{"X","1"},{"Y","2"}},"runtime") == key("a","b",{{"Y","2"},{"X","1"}},"runtime"));
  CHECK(key("a",std::string("b\0c",3),{},"runtime") != key("a","b",{},"runtime"));
}
TEST(prune_cache_loaded_code_elf_allowlist) {
  for (const auto name : {"libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1", "libgcc_s.so.1",
                          "ld-linux-x86-64.so.2", "ld-linux-aarch64.so.1", "ld-linux-armhf.so.3", "ld-linux.so.2", "ld64.so.2"})
    CHECK(allowedSystemCodeObject(CodePlatform::elf, std::string("/lib/") + name));
  CHECK(allowedSystemCodeObject(CodePlatform::elf, "linux-vdso.so.1"));
  CHECK(allowedSystemCodeObject(CodePlatform::elf, "linux-gate.so.1"));
  CHECK(allowedSystemCodeObject(CodePlatform::elf, "/usr/lib/aarch64-linux-gnu/libc.so.6"));
  CHECK(allowedSystemCodeObject(CodePlatform::elf, "/lib32/ld-linux.so.2"));
  for (const auto path : {"", "libc.so.6", "./libc.so.6", "/lib/libstdc++.so.6", "/lib/libLLVM.so.23",
                          "/lib/libclang-cpp.so.23", "/tmp/preload.so", "/lib/libc.so.6.evil", "/lib/libc.so.7",
                          "/tmp/libc.so.6", "/usr/local/lib/libm.so.6", "/lib/../tmp/libc.so.6", "/lib-evil/libc.so.6",
                          "/lib/linux-vdso.so.1", "/lib/ld-linux-x86-64.so.", "/lib/ld-linux-x86-64.so.2.evil"})
    CHECK(!allowedSystemCodeObject(CodePlatform::elf, path));
  CHECK(!allowedSystemCodeObject(CodePlatform::elf, std::string("/lib/libc.so.6\0evil",20)));
}
TEST(prune_cache_loaded_code_macos_allowlist) {
  for (const auto path : {"/usr/lib/system/libsystem_c.dylib", "/usr/lib/system/libsystem_kernel.dylib",
                          "/usr/lib/libSystem.B.dylib", "/usr/lib/libSystem.dylib", "/usr/lib/libc++.1.dylib",
                          "/usr/lib/libc++abi.dylib", "/usr/lib/libc++abi.1.dylib", "/usr/lib/libobjc.A.dylib", "/usr/lib/dyld"})
    CHECK(allowedSystemCodeObject(CodePlatform::macos, path));
  for (const auto path : {"/usr/local/lib/libc++.1.dylib", "/opt/homebrew/lib/libLLVM.dylib", "/tmp/inserted.dylib",
                          "/usr/lib/libclang.dylib", "/usr/lib/libSystem.evil.dylib", "/usr/lib/system/../libLLVM.dylib",
                          "/usr/lib/system/subdir/libextra.dylib", "/usr/lib/system_evil/libextra.dylib"})
    CHECK(!allowedSystemCodeObject(CodePlatform::macos, path));
}
TEST(prune_cache_loaded_code_windows_system_directory_boundary) {
  const std::string system = "C:\\Windows\\System32";
  for (const auto path : {"C:\\Windows\\System32\\kernel32.dll", "c:/WINDOWS/system32/NTDLL.DLL",
                          "C:/Windows/System32/downlevel/kernelbase.dll"})
    CHECK(allowedSystemCodeObject(CodePlatform::windows, path, system));
  for (const auto path : {"C:/app/libclang.dll", "C:/Windows/System32-evil/kernel32.dll", "C:/Windows/Other/ntdll.dll",
                          "C:/Windows/System32/../libstdc++.dll", "C:/Windows/System32/./kernel32.dll", "kernel32.dll",
                          "C:/Windows/System32/not-a-dll.exe"})
    CHECK(!allowedSystemCodeObject(CodePlatform::windows, path, system));
  CHECK(!allowedSystemCodeObject(CodePlatform::windows, "C:/Windows/System32/kernel32.dll", ""));
  CHECK(!allowedSystemCodeObject(CodePlatform::windows, "kernel32.dll", "relative"));
  CHECK(allowedSystemCodeObject(CodePlatform::windows, "//?/C:/Windows/System32/kernel32.dll", system));
  CHECK(allowedSystemCodeObject(CodePlatform::windows, "C:/Windows/System32/kernel32.dll", "//?/C:/Windows/System32"));
}
TEST(prune_cache_loaded_code_key_frames_paths_hashes_order_and_os_identity) {
  const std::vector<CodeObjectIdentity> objects{{"/lib/libc.so.6", "sha256:C"}, {"linux-vdso.so.1", "kernel:K"}};
  const auto original = codeObjectKey(objects);
  CHECK_EQ(original, codeObjectKey(objects));
  CHECK(original != codeObjectKey({}));
  CHECK(original != codeObjectKey({objects.front()}));
  auto changed = objects; changed[0].identity = "sha256:D";
  CHECK(original != codeObjectKey(changed));
  changed = objects; changed[0].path = "/another/libc.so.6";
  CHECK(original != codeObjectKey(changed));
  changed = objects; changed[1].identity = "kernel:L";
  CHECK(original != codeObjectKey(changed));
  CHECK(original != codeObjectKey({objects[1], objects[0]}));
  CHECK(codeObjectKey({{"ab", "c"}}) != codeObjectKey({{"a", "bc"}}));
  CHECK(codeObjectKey({{"a", std::string("b\0c",3)}}) != codeObjectKey({{"a", "b"}}));
  CHECK(codeObjectKey(objects, pack({"macOS", "24A1", "uuid:A"})) !=
        codeObjectKey(objects, pack({"macOS", "24A2", "uuid:A"})));
  CHECK(codeObjectKey(objects, pack({"macOS", "24A1", "uuid:A"})) !=
        codeObjectKey(objects, pack({"macOS", "24A1", "uuid:B"})));
  CHECK(key("exe", "input", {}, original) != key("exe", "input", {}, codeObjectKey(changed)));
}
TEST(prune_cache_loader_environment_is_keyed_with_presence) {
  CHECK_EQ(loaderEnvironmentVariables.size(), 5u);
  for (const auto required : {"LD_PRELOAD", "LD_LIBRARY_PATH", "DYLD_INSERT_LIBRARIES", "DYLD_LIBRARY_PATH", "DYLD_FRAMEWORK_PATH"}) {
    CHECK(std::find(loaderEnvironmentVariables.begin(), loaderEnvironmentVariables.end(), required) != loaderEnvironmentVariables.end());
    const std::string name(required);
    CHECK(key("exe", "input", {{name, std::nullopt}}, "runtime") != key("exe", "input", {{name, ""}}, "runtime"));
    CHECK(key("exe", "input", {{name, "A"}}, "runtime") != key("exe", "input", {{name, "B"}}, "runtime"));
  }
}
TEST(prune_cache_entry_roundtrip_integrity_and_foreign_schema) {
  const std::string binary("stdout\0\n",8);
  Entry e{identity(),binary,{{"read","z","", "digest"},{"status","a","","missing"},{"read","z","","digest"}}};
  const auto bytes = encode(e);
  auto decoded = decode(bytes); CHECK(decoded.has_value());
  CHECK_EQ(decoded->output,binary); CHECK_EQ(decoded->key,e.key); CHECK_EQ(decoded->observations.size(),2u);
  CHECK_EQ(encode(*decoded),bytes);
  for (std::size_t n = 0; n < bytes.size(); ++n) CHECK(!decode(std::string_view(bytes).substr(0,n)));
  auto corrupt = bytes; corrupt.back() ^= 1; CHECK(!decode(corrupt));
  auto foreign = pack({"another-schema",e.key,binary});
  CHECK(!decode(detail::sha256(foreign) + '\n' + foreign));
  const auto legacy = pack({"cpp-distill-prune-cache-1", e.key, binary});
  CHECK(!decode(detail::sha256(legacy) + '\n' + legacy));
  CHECK(!unpack("9999999999999999999999:x")); CHECK(!unpack("01:a")); CHECK(!unpack("2:a"));
}
TEST(prune_cache_observations_revalidate_missing_shadow_and_read_changes) {
  std::map<std::string,std::string> fs{{"later/header","sha256:A"}};
  const std::vector<Observation> observations{{"read","later/header","","sha256:A"},{"status","early/header","","missing"}};
  CHECK(revalidate(observations,values(fs)));
  fs["later/header"] = "sha256:B"; CHECK(!revalidate(observations,values(fs)));
  fs["later/header"] = "sha256:A"; fs["early/header"] = "regular";
  CHECK(!revalidate(observations,values(fs)));
  CHECK(!revalidate({{"unknown","","",""}},values(fs)));
  CHECK(!revalidate(observations,[](const Observation&) -> std::optional<std::string> { throw 1; }));
  // Repeated inconsistent observations cannot pass an order-independent check.
  CHECK(!revalidate({{"read","later/header","","A"},{"read","later/header","","B"}},values(fs)));
}
TEST(prune_cache_rehashes_files_even_with_restored_mtime_and_size) {
  test::TempDirectory temp; temp.write("header","aaa");
  const auto path = temp.path / "header";
  const auto mtime = std::filesystem::last_write_time(path);
  Evaluator evaluator = [&](const Observation& o) -> std::optional<std::string> {
    if (o.operation != "read") return {};
    auto bytes = readFile(path); return bytes ? std::optional{detail::sha256(*bytes)} : std::nullopt;
  };
  const std::vector<Observation> observations{{"read","header","",detail::sha256("aaa")}};
  CHECK(revalidate(observations,evaluator));
  temp.write("header","bbb"); std::filesystem::last_write_time(path,mtime);
  CHECK(!revalidate(observations,evaluator));
}
TEST(prune_cache_store_multiple_states_corruption_and_concurrent_writers) {
  test::TempDirectory temp;
  std::map<std::string,std::string> fs{{"header","A"}};
  Entry a{identity(),"first",{{"read","header","","A"}}};
  Entry b{identity(),"second",{{"read","header","","B"}}};
  CHECK(store(temp.path,a)); CHECK(store(temp.path,b));
  CHECK_EQ(lookup(temp.path,identity(),values(fs))->output,"first");
  fs["header"] = "B"; CHECK_EQ(lookup(temp.path,identity(),values(fs))->output,"second");
  fs["header"] = "C"; CHECK(!lookup(temp.path,identity(),values(fs)));
  std::atomic<bool> good{true};
  std::vector<std::thread> writers;
  for (int i = 0; i < 8; ++i) writers.emplace_back([&] {
    for (int j = 0; j < 5; ++j) if (!store(temp.path,a)) good = false;
  });
  for (auto& t : writers) t.join();
  CHECK(good);
  fs["header"] = "A"; CHECK(lookup(temp.path,identity(),values(fs)).has_value());
  for (const auto& entry : std::filesystem::recursive_directory_iterator(temp.path)) if (entry.is_regular_file()) {
    std::ofstream f(entry.path(),std::ios::binary); f << "corrupt";
  }
  CHECK(!lookup(temp.path,identity(),values(fs)));
  CHECK(!lookup(temp.path,"../foreign",values(fs)));
  temp.write("not-directory","file"); CHECK(!store(temp.path / "not-directory",a));
  CHECK(!lookup(temp.path / "not-directory",identity(),values(fs)));
}
TEST(prune_cache_cli_environment_flag_and_disable_precedence) {
  Environment env("DISTILL_CACHE_DIR"); env.set(nullptr);
  auto options = [](std::vector<std::string> args) {
    args.push_back("main.cpp"); auto r = parseDistillOptions(args);
    if (!r.ok()) throw std::runtime_error(r.error().message);
    return r.value();
  };
  CHECK(!options({}).cacheDirectory);
  env.set("environment-cache"); CHECK_EQ(options({}).cacheDirectory.value(),"environment-cache");
  CHECK_EQ(options({"--cache-dir","explicit-cache"}).cacheDirectory.value(),"explicit-cache");
  CHECK(!options({"--cache-dir","explicit-cache","--no-cache"}).cacheDirectory);
  CHECK(!options({"--no-cache","--cache-dir","explicit-cache"}).cacheDirectory);
  CHECK(!parseDistillOptions({"--cache-dir"}).ok());
  CHECK(!parseDistillOptions({"--cache-dir","","main.cpp"}).ok());
}

TEST(prune_cache_parent_argv_status_sidecar_and_protocol_are_separate) {
  test::TempDirectory temp;
  PruningModel input; input.text = "int main(){}\n";
  input.lineMap.push_back(SourceLocation{"original.cpp",1});
  const auto encoded = serializePruningModel(input); CHECK(encoded.ok());
  PruneWorkerOptions options; options.executable = test::helper; options.temporaryRoot = temp.path;
  options.cacheDirectory = temp.path / "cache with spaces";
  std::string status; options.cacheStatus = [&](std::string s) { status = std::move(s); };
  options.runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
    CHECK_EQ(spec.argv.size(),5u); CHECK_EQ(spec.argv[3],"--cache-dir");
    CHECK_EQ(spec.argv[4],pathToUtf8(*options.cacheDirectory));
    CHECK_EQ(test::read(pathFromUtf8(spec.argv[2])),encoded.value());
    std::ofstream sidecar(pathFromUtf8(spec.argv[2] + ".cache-status")); sidecar << "hit"; sidecar.close();
    ProcessResult r; r.exitCode = 0; r.stdoutText = encoded.value(); return r;
  };
  auto result = extractPruning(input,options);
  CHECK(result.ok()); CHECK_EQ(status,"hit"); CHECK(result.value().disabledReasons.empty());
  options.cacheDirectory.reset();
  options.runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
    CHECK_EQ(spec.argv.size(),3u);
    ProcessResult r; r.exitCode = 0; r.stdoutText = encoded.value(); return r;
  };
  CHECK(extractPruning(input,options).ok()); CHECK_EQ(status,"disabled");
}

TEST(options_jobs_environment_default_and_flag_precedence) {
  Environment env("DISTILL_JOBS"); env.set(nullptr);
  auto jobs = [](std::vector<std::string> args) {
    args.push_back("main.cpp"); auto r = parseDistillOptions(args);
    if (!r.ok()) throw std::runtime_error(r.error().message);
    return r.value().jobs;
  };
  const auto fallback = jobs({});
  CHECK(fallback >= 2u && fallback <= 4u);
  env.set("8"); CHECK_EQ(jobs({}),8u);
  CHECK_EQ(jobs({"--jobs=3"}),3u); CHECK_EQ(jobs({"-j","1"}),1u);
  env.set(""); CHECK_EQ(jobs({}),fallback);
  for (const char* bad : {"0","-1","4x","x"}) {
    env.set(bad); CHECK(!parseDistillOptions({"main.cpp"}).ok());
    CHECK(parseDistillOptions({"--jobs=2","main.cpp"}).ok());
  }
  env.set(nullptr);
}
