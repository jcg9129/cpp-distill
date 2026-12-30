// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the real CLI and publication lifetime without linking LLVM. Tests
// select --merge-only; reaching either Clang entry point is an error.
#include "clang/evaluate.h"
#include "clang/cache_worker.h"
namespace distill {
Result<bool> ClangEvaluator::evaluate(const ConditionInput&) { return Error{"unexpected test condition worker"}; }
Result<bool> runPruningWorker(const std::filesystem::path&, const std::optional<std::filesystem::path>&,
                              bool, const std::optional<std::filesystem::path>&) {
  return Error{"unexpected test pruning worker"};
}
}
