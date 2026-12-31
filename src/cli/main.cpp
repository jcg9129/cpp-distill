// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/command/options.h"
#include "cli/judge.h"
#include "core/pipeline/pipeline.h"
#include "core/path.h"
#include "core/temporary.h"
#include "clang/evaluate.h"
#include "clang/cache_worker.h"
#include <atomic>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw r.error(); return std::move(r.value()); }
// Each Clang evaluation lives in a bounded child of this executable. The
// protocol is private and file-based so the D2a runner can contain it on POSIX
// and Windows alike, with no fork of a process that has initialized LLVM.
class WorkerEvaluator final : public ConditionEvaluator {
  std::filesystem::path executable_;
  Timings* timings_;
  TemporaryDirectory work_{".distill-worker-"};
public:
  explicit WorkerEvaluator(std::filesystem::path executable, Timings* timings) : executable_(std::move(executable)), timings_(timings) {}
  Result<bool> evaluate(const ConditionInput& in) override {
    static std::atomic<unsigned> sequence{0};
    struct Input {
      std::filesystem::path file;
      ~Input() { std::error_code ec; std::filesystem::remove(file, ec); }
    } input{work_.path / (".distill-condition-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(sequence++))};
    {
      std::ofstream f(input.file, std::ios::binary);
      const auto m = in.requirements.integers.value_or(IntegerModel{});
      f << std::quoted(in.requirements.dialect.value_or("gnu++20")) << ' ' << in.requirements.integers.has_value() << ' '
        << m.charBits << ' ' << m.intBits << ' ' << m.longBits << ' ' << m.longLongBits << ' ' << m.wcharBits << ' ' << m.intmaxBits << ' ' << m.charSigned << ' ' << m.wcharSigned << '\n'
        << std::quoted(in.trueToken) << ' ' << std::quoted(in.falseToken) << '\n' << in.source;
      f.close(); if (!f) return Error{"cannot write condition worker input"};
    }
    ProcessSpec spec; spec.cwd = work_.path;
    spec.argv = {pathToUtf8(executable_), "--internal-condition", pathToUtf8(input.file)};
    spec.maxOutputBytes = 4096;
    if (in.deadline) {
      spec.timeout = std::min(spec.timeout, std::chrono::duration_cast<std::chrono::milliseconds>(*in.deadline - std::chrono::steady_clock::now()));
      if (spec.timeout.count() <= 0) return Error{"condition deadline exceeded"};
    }
    TimingProcess event(timings_,spec,timings_ ? timings_->currentStep() : std::string{},conditionTimingSpeculative);
    if (timings_) {
      if (conditionTimingRecords) {
        try { conditionTimingRecords->push_back(event.id()); } catch (...) {}
      } else timings_->retain(event.id());
    }
    auto r = runProcess(spec);
    event.finish(r);
    if (!r.ok()) return r.error();
    if (r.value().timedOut || r.value().exitCode || r.value().signal || r.value().stdoutTruncated || r.value().stderrTruncated)
      return Error{"Clang worker failed or reached a limit"};
    if (r.value().stdoutText == "true\n") return true;
    if (r.value().stdoutText == "false\n") return false;
    return Error{"invalid Clang worker result"};
  }
};
int worker(const std::string& file) {
  std::ifstream f(pathFromUtf8(file), std::ios::binary);
  ConditionInput in; IntegerModel m; bool integers = false; std::string dialect;
  if (!(f >> std::quoted(dialect) >> integers >> m.charBits >> m.intBits >> m.longBits >> m.longLongBits >> m.wcharBits >> m.intmaxBits >> m.charSigned >> m.wcharSigned
          >> std::quoted(in.trueToken) >> std::quoted(in.falseToken))) return 1;
  f.get(); in.source.assign(std::istreambuf_iterator<char>(f), {});
  in.requirements.dialect = dialect; if (integers) in.requirements.integers = m;
  ClangEvaluator evaluator;
  auto r = evaluator.evaluate(in);
  if (!r.ok()) return 1;
  std::cout << (r.value() ? "true\n" : "false\n"); return 0;
}
void publish(const std::filesystem::path& file, std::string_view bytes) {
  // A private sibling directory guarantees a same-filesystem rename, without
  // truncating a previous output if writing the checked bytes fails.
  const auto absolute = std::filesystem::absolute(file);
  TemporaryDirectory staging(".distill-publish-",absolute.parent_path());
  const auto temp = staging.path / "output";
  std::ofstream out(temp, std::ios::binary); out << bytes; out.close();
  if (!out) throw Error{"cannot write " + pathToUtf8(file)};
#ifdef _WIN32
  // std::filesystem::rename cannot replace an existing destination on Windows.
  if (!MoveFileExW(temp.c_str(),absolute.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    throw Error{"cannot rename checked output to " + pathToUtf8(file) + ": Windows error " + std::to_string(GetLastError())};
#else
  std::filesystem::rename(temp,absolute);
#endif
}
struct TraceFile {
  Timings::Clock::time_point origin = Timings::Clock::now();
  std::optional<std::filesystem::path> file;
  std::unique_ptr<Timings> trace;
  ~TraceFile() {
    if (file && (!trace || !trace->write(*file))) std::cerr << "distill: warning: cannot write timings file\n";
  }
};
int run(const std::vector<std::string>& args, TraceFile& traceFile) {
  if (args.size() >= 3 && args[1] == "--internal-prune") {
    std::optional<std::filesystem::path> directory, timings;
    std::size_t next = 3;
    if (next + 1 < args.size() && args[next] == "--cache-dir") { directory = pathFromUtf8(args[next+1]); next += 2; }
    if (next + 1 < args.size() && args[next] == "--timings") { timings = pathFromUtf8(args[next+1]); next += 2; }
    if (next != args.size()) throw Error{"invalid worker arguments"};
    return take(runPruningWorker(pathFromUtf8(args[2]),directory,false,timings)) ? 0 : 1;
  }
  if (args.size() == 3 && args[1] == "--internal-condition") return worker(args[2]);
  auto parsed = take(parseDistillOptions({args.begin() + 1, args.end()}));
  if (parsed.help) { std::cout << distillHelp(); return 0; }
  if (parsed.version) { std::cout << distillVersion(); return 0; }
  if (parsed.judgeProbe || parsed.judgeCheck) return runJudgeDiagnostic(parsed);
  const auto cwd = std::filesystem::current_path();
  // Prevent output/report aliases from overwriting input or one another.
  auto same = [&](const std::string& a, const std::filesystem::path& b) {
    std::error_code ec;
    if (std::filesystem::equivalent(cwd / pathFromUtf8(a), cwd / b, ec) && !ec) return true;
    return std::filesystem::weakly_canonical(cwd / pathFromUtf8(a)) == std::filesystem::weakly_canonical(cwd / b);
  };
  if (parsed.timings) {
    auto alias = [&](const std::filesystem::path& path) {
      try { return same(*parsed.timings,path); }
      catch (const std::filesystem::filesystem_error&) {
        // An inaccessible/non-directory trace parent is a best-effort write
        // failure, not a reason to change the distillation's exit status.
        return (cwd / pathFromUtf8(*parsed.timings)).lexically_normal() == (cwd / path).lexically_normal();
      }
    };
    bool inputAlias = false;
    auto commandForAlias = parseCompileCommand(parsed.compile,cwd);
    if (commandForAlias.ok()) inputAlias = alias(commandForAlias.value().source);
    else for (const auto& word : parsed.compile) {
      const auto path = pathFromUtf8(word);
      const auto ext = pathToUtf8(path.extension());
      if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c++" || ext == ".C")
        inputAlias = inputAlias || alias(path);
    }
    if (inputAlias || (parsed.output && alias(pathFromUtf8(*parsed.output))) ||
        (parsed.report && alias(pathFromUtf8(*parsed.report))))
      throw Error{"timings must differ from the input, output and report"};
    traceFile.file = pathFromUtf8(*parsed.timings);
    try { traceFile.trace = std::make_unique<Timings>(traceFile.origin); } catch (...) {}
  }
  std::optional<Profile> profile;
  if (parsed.judge) {
    ProfileLookup lookup;
    for (const char* name : {"HOME", "XDG_CONFIG_HOME", "APPDATA"}) if (const auto* value = std::getenv(name)) lookup.environment[name] = value;
    if (*parsed.judge == "list") {
      auto catalog = take(listProfiles(lookup));
      for (const auto& warning : catalog.warnings) std::cerr << warning << '\n';
      std::cout << renderProfileList(catalog);
      return std::cout ? 0 : 1;
    }
    profile = take(lookupProfile(*parsed.judge, lookup));
    for (const auto& warning : profile->warnings) std::cerr << warning << '\n';
    std::cerr << profileSelectionLine(*profile);
    std::cerr << profileStalenessNote(*profile);
  }
  const auto command = take(parseCompileCommand(parsed.compile, cwd));
  if ((parsed.output && same(*parsed.output, command.source)) || (parsed.report && same(*parsed.report, command.source)) ||
      (parsed.output && parsed.report && same(*parsed.output, pathFromUtf8(*parsed.report)))) throw Error{"output/report must differ from the input and one another"};
  DistillOptions options; options.profile = profile ? &*profile : nullptr;
  options.timings = traceFile.trace.get();
  options.compilerExplicit = parsed.compilerExplicit; options.strict = parsed.strict;
  options.noPrune = parsed.noPrune; options.stripComments = parsed.stripComments; options.keep = parsed.keep;
  options.mergeOnly = parsed.mergeOnly;
  options.shortenNames = parsed.shortenNames;
  options.jobs = parsed.jobs;
  if (parsed.cacheDirectory) options.cacheDirectory = std::filesystem::absolute(pathFromUtf8(*parsed.cacheDirectory));
  options.verifyFinal = parsed.verifyFinal;
  options.assumeLibrarySpelledNames = parsed.assumeLibrarySpelledNames;
  options.assumeInstantiationEffects = parsed.assumeInstantiationEffects;
  options.assumeLibrarySpelledMembers = parsed.assumeLibrarySpelledMembers;
  options.assumeLibraryMacroValues = parsed.assumeLibraryMacroValues;
  options.assumeUninstantiatedBodies = parsed.assumeUninstantiatedBodies;
  options.assumeArityDeadGuides = parsed.assumeArityDeadGuides;
  options.assumeConstrainedOutMembers = parsed.assumeConstrainedOutMembers;
  options.assumeDiscardedArms = parsed.assumeDiscardedArms;
  options.assumeUnspelledFunctions = parsed.assumeUnspelledFunctions;
  options.assumeIdempotentStandardHeaders = parsed.assumeIdempotentStandardHeaders;
  options.assumeUnobservedGuardMacros = parsed.assumeUnobservedGuardMacros;
  options.noLineMarkers = parsed.noLineMarkers;
  options.compactWhitespace = parsed.compactWhitespace;
  options.squeezeBlankLines = parsed.squeezeBlankLines;
  options.samples = take(collectRunSamples(parsed.verifyRun,cwd));
  if (parsed.verbose) options.progress = [](std::string_view step) { std::cerr << "distill: " << step << '\n'; };
  auto executable = runningExecutable();
  if (!executable.ok()) executable = resolveExecutable(pathFromUtf8(args[0]), cwd);
  options.pruningWorker = take(std::move(executable));
  WorkerEvaluator evaluator(options.pruningWorker,options.timings);
  auto result = take(distillProgram(command, options, evaluator));
  if (parsed.report) publish(pathFromUtf8(*parsed.report), result.report);
  std::cerr << result.diagnostic;
  if (result.exitCode != 1) {
    if (parsed.output) publish(pathFromUtf8(*parsed.output), result.bytes);
    else { std::cout << result.bytes; std::cout.flush(); if (!std::cout) throw Error{"cannot write stdout"}; }
  }
  std::cerr << result.resultLine << '\n'; return result.exitCode;
}
int entry(const std::vector<std::string>& args) {
  TraceFile traceFile;
  try { return run(args,traceFile); }
  catch (const Error& e) { std::cerr << "distill: " << e.message << '\n'; return 1; }
  catch (const std::exception& e) { std::cerr << "distill: " << e.what() << '\n'; return 1; }
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  _setmode(_fileno(stdout), _O_BINARY); _setmode(_fileno(stderr), _O_BINARY);
  std::vector<std::string> args;
  for (int i = 0; i < argc; ++i) args.push_back(distill::pathToUtf8(std::filesystem::path(argv[i])));
  return entry(args);
}
#else
int main(int argc, char** argv) { return entry({argv, argv + argc}); }
#endif
