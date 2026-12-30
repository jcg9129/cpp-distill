// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/prune/prune.h"
namespace distill {
#ifdef _WIN32
inline constexpr std::string_view pruningResourceDirectory = "C:/__cpp_distill_resource__";
#else
inline constexpr std::string_view pruningResourceDirectory = "/__cpp_distill_resource__";
#endif
// The selected, satisfying flat configuration is required; no local reprobe.
Result<PruningModel> preparePruning(const Configuration&, const InlineResult&, const ResolveResult&,
                                  const Profile* judge = nullptr,
                                  const std::vector<std::string>& keep = {});
// Compare the audited target facts; type macros use specifier multisets.
bool discardedArmsTargetEqual(const PruningModel&, std::string_view predefines);
// Standard-library provenance (§4.7): every command argument and profile flag
// is on the positive allowlist: no option that changes the compiler's own
// search list, target or types, no response file, -D/-U of non-reserved
// names, and -I/-iquote/-isystem only with literal paths.
bool standardProvenanceCommand(const CompileCommand&, const std::vector<std::string>& profileFlags);
// True when an environment variable could change GCC's include search.
bool standardProvenanceEnvironment();
struct PruneWorkerOptions {
  bool timings = false;
  std::filesystem::path executable, temporaryRoot;
  std::optional<std::filesystem::path> cacheDirectory;
  std::function<void(std::string)> cacheStatus;
  std::chrono::milliseconds timeout{30000};
  std::optional<std::chrono::steady_clock::time_point> deadline;
  std::size_t maxOutputBytes = 64 * 1024 * 1024;
  ProcessRunner runner = runProcess;
};
// Uses the same D2 process-group/Job Object containment as the condition worker.
// Worker errors/limits disable pruning and retain every input byte.
Result<PruningModel> extractPruning(const PruningModel&, const PruneWorkerOptions&);
} // namespace distill
