// SPDX-License-Identifier: GPL-3.0-or-later
#include "clang/cache_worker.h"
#include "clang/cache_vfs.h"
#include "clang/prune_extract.h"
#include "core/prune/cache_runtime.h"
#include "core/path.h"
#include "core/timings.h"
#include <memory>
#include "core/process/process.h"
#include "core/profile/sha256.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>

namespace distill {
namespace {
// Positive cc1 allowlist: no modules/PCH, plugins, profile inputs, remapping,
// code generation, host-native CPU selection or compiler output side effects.
bool auditedArguments(const std::vector<std::string>& args) {
  const std::set<std::string> flags{
    "-fsyntax-only","-fgnuc-version=4.2.1","-fmath-errno","-fdeprecated-macro",
    "-nostdinc++","-nostdsysteminc","-nobuiltininc","-fno-rtti","-pthread",
    "-O0","-O1","-O2","-O3","-Os","-Og","-fno-signed-char","-fwchar-type=short",
    "-fno-signed-wchar","-fcxx-exceptions","-fexceptions","flat.cpp"};
  bool triple = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto& a = args[i];
    if (a == "-x" || a == "-triple" || a == "-resource-dir" || a == "-isystem" || a == "-I" || a == "-iquote" || a == "-iframework") {
      if (++i == args.size() || args[i].empty()) return false;
      if (a == "-x" && args[i] != "c++") return false;
      if (a == "-resource-dir" && args[i] != pruningResourceDirectory) return false;
      if ((a == "-resource-dir" || a == "-isystem" || a == "-I" || a == "-iquote" || a == "-iframework") &&
          !pathFromUtf8(args[i]).is_absolute()) return false;
      if (a == "-triple") triple = true;
    } else if (!flags.contains(a) && !(a.starts_with("-std=") || a.starts_with("-D") || a.starts_with("-U"))) return false;
  }
  if (!triple || args.empty() || args.back() != "flat.cpp") return false;
  for (const char* required : {"-x","-fsyntax-only","-nostdinc++","-nostdsysteminc","-nobuiltininc","-resource-dir"})
    if (std::find(args.begin(),args.end(),required) == args.end()) return false;
  return true;
}
std::map<std::string,std::optional<std::string>> environment() {
  std::map<std::string,std::optional<std::string>> result;
  // cc1 (not the driver) does not import CPATH or SOURCE_DATE_EPOCH; include
  // them conservatively. Never snapshot/report unrelated environment values.
  for (const char* name : {"DISTILL_D3G_TRACE","SOURCE_DATE_EPOCH","TMPDIR","TMP","TEMP","TEMPDIR","PWD",
       "NO_COLOR","CLANG_FORCE_COLOR_DIAGNOSTICS","TERM","COLORTERM","COLUMNS","LANG","LANGUAGE",
       "LC_ALL","LC_CTYPE","LC_MESSAGES","LC_TIME","TZ","TZDIR",
       "CPATH","C_INCLUDE_PATH","CPLUS_INCLUDE_PATH","OBJC_INCLUDE_PATH","OBJCPLUS_INCLUDE_PATH",
       "SDKROOT","MACOSX_DEPLOYMENT_TARGET","CLANG_MODULE_CACHE_PATH"}) {
    if (const char* value = std::getenv(name)) result[name] = value;
    else result[name] = std::nullopt;
  }
  for (const auto name : prune_cache::loaderEnvironmentVariables) {
    if (const char* value = std::getenv(name.data())) result[std::string(name)] = value;
    else result[std::string(name)] = std::nullopt;
  }
  return result;
}
void reportStatus(const std::filesystem::path& input, const std::string& status) noexcept {
  try { auto path = input; path += ".cache-status"; std::ofstream f(path,std::ios::binary); f << status; } catch (...) {}
}
}
Result<bool> runPruningWorker(const std::filesystem::path& inputFile,
                              const std::optional<std::filesystem::path>& directory, bool standalone,
                              const std::optional<std::filesystem::path>& timings) {
  // Declared first so this writes the sidecar after all measured scopes unwind,
  // including early errors. Nothing is constructed when timing is disabled.
  struct TraceFile {
    const std::optional<std::filesystem::path>& file;
    std::unique_ptr<Timings> trace;
    ~TraceFile() { if (trace) trace->writeWorker(*file); }
  } traceFile{timings,nullptr};
  if (timings) try { traceFile.trace = std::make_unique<Timings>(); } catch (...) {}
  WorkerTimingScope traceScope(traceFile.trace.get());
  TimingPhase setup(workerTimings,"setup");
  const auto file = pathToUtf8(inputFile);
  std::ifstream f(inputFile,std::ios::binary);
  if (!f) return Error{standalone ? "cannot open input: " + file : "cannot open pruning input: " + file};
  std::string bytes; char buffer[16384];
  while (f.read(buffer,sizeof(buffer)) || f.gcount()) {
    if (bytes.size() + static_cast<std::size_t>(f.gcount()) > 256 * 1024 * 1024)
      return Error{standalone ? "input exceeds 256 MiB protocol byte limit" : "pruning input exceeds protocol limit: " + file};
    bytes.append(buffer,static_cast<std::size_t>(f.gcount()));
  }
  if (!f.eof()) return Error{standalone ? "cannot read input: " + file : "cannot read pruning input: " + file};
  auto input = parsePruningModel(bytes);
  if (!input.ok()) return Error{(standalone ? "decode input: " : "") + input.error().message};
  prune_cache::Recording log;
  prune_cache::RuntimeCodeObjects loadedCode;
  std::string loadedCodeIdentity;
  std::string cacheKey;
  std::optional<prune_cache::Entry> hit;
  setup.stop();
  TimingPhase lookup(workerTimings,"cache lookup");
  // Optional cache failures must not change extraction or its exit status.
  if (directory) try {
    if (!auditedArguments(input.value().parseArgv)) log.refuse("unaudited cc1 arguments");
    if (const char* trace = std::getenv("DISTILL_D3G_TRACE"); trace && std::string_view(trace) == "1") log.refuse("DISTILL_D3G_TRACE=1");
#if defined(__linux__)
    // Hash the executing inode, even if its pathname was replaced/unlinked.
    auto executableBytes = prune_cache::readFile("/proc/self/exe");
#else
    auto executable = runningExecutable();
    auto executableBytes = executable.ok() ? prune_cache::readFile(executable.value()) : std::nullopt;
#endif
    auto runtime = loadedCode.identify();
    if (!runtime.ok()) log.refuse(runtime.error().message);
    else loadedCodeIdentity = std::move(runtime.value());
    if (!executableBytes) log.refuse("executable identity unavailable");
    else cacheKey = prune_cache::key(detail::sha256(*executableBytes),bytes,environment(),loadedCodeIdentity);
    if (log.refusal.empty()) hit = prune_cache::lookup(*directory,cacheKey,pruningObservationEvaluator());
    // Revalidation can itself initialize lazy runtime facilities. A changed
    // image list must not allow an earlier candidate to escape as a hit.
    if (hit) {
      auto afterLookup = loadedCode.identify();
      if (!afterLookup.ok()) log.refuse(afterLookup.error().message);
      else if (afterLookup.value() != loadedCodeIdentity) log.refuse("loaded code objects changed during lookup");
      if (!log.refusal.empty()) hit.reset();
    }
  } catch (...) { hit.reset(); log.refuse("cache unavailable"); }
  lookup.stop();
  std::string output;
  const char* verify = std::getenv("DISTILL_CACHE_VERIFY");
  if (!hit || (verify && std::string_view(verify) == "1")) {
    CacheRecordingScope scope(directory && log.refusal.empty() ? &log : nullptr);
    auto extracted = extractPruningInWorker(std::move(input.value()));
    if (!extracted.ok()) return Error{(standalone ? "extract: " : "") + extracted.error().message};
    TimingPhase serialization(workerTimings,"serialization");
    auto encoded = serializePruningModel(extracted.value());
    if (!encoded.ok()) return Error{(standalone ? "encode result: " : "") + encoded.error().message};
    output = std::move(encoded.value());
    serialization.stop();
    if (hit) try {
      auto runtime = loadedCode.identify();
      if (!runtime.ok()) log.refuse(runtime.error().message);
      else if (runtime.value() != loadedCodeIdentity) log.refuse("loaded code objects changed during verification");
    } catch (...) { log.refuse("loaded code identity unavailable during verification"); }
    if (hit && output != hit->output) return Error{"pruning analysis cache VERIFY MISMATCH: recomputed stdout differs from cached stdout"};
    if (hit && !log.refusal.empty()) return Error{"pruning analysis cache VERIFY FAILED: recomputation uncacheable: " + log.refusal};
  } else output = hit->output;
  std::cout << output; std::cout.flush();
  if (!std::cout) { if (standalone) return Error{"cannot write result"}; return false; }
  TimingPhase store(workerTimings,"cache store");
  if (directory) try {
    std::string status;
    if (hit) status = "hit";
    else {
      if (log.refusal.empty() && !prune_cache::revalidate(log.observations,pruningObservationEvaluator())) log.refuse("filesystem changed during analysis");
      if (log.refusal.empty()) {
        auto runtime = loadedCode.identify();
        if (!runtime.ok()) log.refuse(runtime.error().message);
        else if (runtime.value() != loadedCodeIdentity) log.refuse("loaded code objects changed during analysis");
      }
      if (!log.refusal.empty()) status = "not stored: " + log.refusal;
      else status = prune_cache::store(*directory,{cacheKey,output,std::move(log.observations)}) ? "stored" : "not stored: cache write failed";
    }
    reportStatus(inputFile,status);
  } catch (...) { reportStatus(inputFile,"not stored: cache unavailable"); }
  return true;
}
} // namespace distill
