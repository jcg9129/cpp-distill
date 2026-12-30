// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/prune/cache.h"
#include "llvm/Support/VirtualFileSystem.h"
namespace distill {
// Worker-local, single-threaded parse scope. A null scope preserves the original
// filesystem and diagnostics behavior, including the direct OS real_path call.
struct CacheRecordingScope {
  prune_cache::Recording* previous;
  explicit CacheRecordingScope(prune_cache::Recording*);
  ~CacheRecordingScope();
};
bool cacheRecording();
void cacheRefuse(std::string);
void cacheMacro(llvm::StringRef);
llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem> pruningFileSystem(bool record = true);
prune_cache::Evaluator pruningObservationEvaluator();
std::error_code pruningRealPath(const llvm::Twine&, llvm::SmallVectorImpl<char>&);
} // namespace distill
