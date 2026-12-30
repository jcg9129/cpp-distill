// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/result.h"
#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace distill::prune_cache {
enum class CodePlatform { elf, macos, windows };
// Pure policy/codec helpers, also exercised without LLVM or the host platform.
bool allowedSystemCodeObject(CodePlatform, std::string_view path,
                             std::string_view windowsSystemDirectory = {});
struct CodeObjectIdentity {
  std::string path, identity;
};
// Preserve loader order: interposition can depend on it. Identity is a file
// SHA-256, or a tagged kernel/shared-cache identity for objects without files.
std::string codeObjectKey(const std::vector<CodeObjectIdentity>&,
                          std::string_view operatingSystemIdentity = {});
inline constexpr std::array<std::string_view, 5> loaderEnvironmentVariables{
  "LD_PRELOAD", "LD_LIBRARY_PATH", "DYLD_INSERT_LIBRARIES",
  "DYLD_LIBRARY_PATH", "DYLD_FRAMEWORK_PATH"};

// One instance per worker, retained across the pre-lookup and pre-store checks.
// File hashes are memoized; metadata changes fail closed rather than rehashing.
// Like parsing, this requires quiescent inputs (including runtime libraries).
class RuntimeCodeObjects {
public:
  Result<std::string> identify();
private:
  struct FileIdentity { std::string metadata, digest; };
  std::map<std::string, FileIdentity> files_;
  Result<std::string> fileIdentity(const std::string& path);
};
} // namespace distill::prune_cache
