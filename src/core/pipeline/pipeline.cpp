// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/pipeline/pipeline.h"
#include "core/report/report.h"
#include "core/prune/native_gate.h"
#include "core/render/render.h"
#include "core/render/shorten_names.h"
#include "core/validate/preprocess.h"
#include "core/path.h"
#include "core/temporary.h"
#include <algorithm>
#include <atomic>
#include <fstream>
#include <future>
#include <memory>
#include <set>

namespace distill {
namespace {
template<class T> T take(Result<T> r) { if (!r.ok()) throw r.error(); return std::move(r.value()); }
template<class F> Result<ProcessResult> processTask(F&& task) {
  try { return task(); }
  catch (const Error& e) { return e; }
  catch (const std::exception& e) { return Error{e.what()}; }
  catch (...) { return Error{"process runner threw an unknown exception"}; }
}
using Clock = std::chrono::steady_clock;
bool runnable(const Configuration& c) {
  const auto& t = c.probe.triple;
#if defined(_WIN32)
  const bool os = t.find("mingw") != t.npos || t.find("windows") != t.npos;
#elif defined(__APPLE__)
  const bool os = t.find("darwin") != t.npos || t.find("apple") != t.npos;
#elif defined(__linux__)
  const bool os = t.find("linux") != t.npos;
#else
  const bool os = false;
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
  return os && (t.starts_with("aarch64-") || t.starts_with("arm64-"));
#elif defined(__x86_64__) || defined(_M_X64)
  return os && t.starts_with("x86_64-");
#else
  return false;
#endif
}
bool independentCompilerCommand(const CompileCommand& command) {
  // Unknown flags can name shared side-effect files or load compiler plugins.
  return std::none_of(command.args.begin(),command.args.end(),[](const auto& a) { return a.classification == Class::unmodelled; });
}
void checkedBytes(const std::filesystem::path& p, std::string_view expected) {
  std::ifstream f(p, std::ios::binary);
  const std::string actual{std::istreambuf_iterator<char>(f), {}};
  if (!f || actual != expected) throw Error{"checked work bytes changed: " + pathToUtf8(p)};
}
void write(const std::filesystem::path& p, std::string_view bytes) {
  std::ofstream f(p, std::ios::binary); f << bytes; f.close();
  if (!f) throw Error{"cannot write work file: " + pathToUtf8(p)};
}
struct Pipeline {
  struct ProcessAttempt {
    Result<ProcessResult> outcome = Error{"process not started"};
    std::optional<ProcessRecord> record;
    Clock::duration work{};
  };
  CompileCommand command;
  const DistillOptions& options;
  struct Evaluator : ConditionEvaluator {
    Pipeline& pipeline;
    ConditionEvaluator& target;
    Evaluator(Pipeline& p, ConditionEvaluator& e) : pipeline(p), target(e) {}
    Result<bool> evaluate(const ConditionInput& input) override {
      if (!pipeline.options.timings) return target.evaluate(input);
      TimingEvaluationScope scope(pipeline.result.unreportedTimings,pipeline.speculative());
      return target.evaluate(input);
    }
  } evaluator;
  ProcessRunner runner;
  PipelineResult result;
  TemporaryDirectory work;
  Clock::time_point deadline;
  std::string currentStep;
  bool preparingRenderings = false;
  void changeStep(std::string_view name) {
    if (options.timings) options.timings->changeStep(name);
    currentStep = name;
  }
  bool speculative() const {
    return preparingRenderings || baselineGate.before || rawGate.before || flatGate.before;
  }
  Result<ProcessResult> invoke(const ProcessSpec& spec, const std::string& phase, bool speculative, ProcessRecord* record, const ProcessRunner* execution = nullptr) {
    const auto& run = execution ? *execution : runner;
    if (!options.timings) return run(spec);
    TimingProcess event(options.timings,spec,phase,speculative);
    if (record) record->timing = event.id();
    auto outcome = run(spec);
    event.finish(outcome);
    return outcome;
  }
  std::optional<Configuration> flatConfiguration;
  std::map<std::string,std::vector<ProcessResult>> runs;
  std::map<std::filesystem::path,ProcessAttempt> preprocessed;
  ProbeCache probeCache;
  struct BuildGate {
    std::future<Result<ProcessResult>> build;
    std::optional<PipelineResult> before;
    Configuration configuration;
    std::vector<ResolutionDecision> satisfied;
    ProcessRecord record;
    // The raw comparison precedes its build in the same reserved slot. Until
    // it passes there is no build record, even though successors may run.
    bool deferredRecord = false, recordStarted = false;
    std::vector<std::string> progress;
    std::set<std::filesystem::path> files; // work entries at launch
  } baselineGate, rawGate, flatGate;
  struct RenderingBuild {
    std::string name, step;
    std::filesystem::path source;
    std::future<ProcessAttempt> build;
    std::optional<ProcessAttempt> finished;
  };
  std::vector<RenderingBuild> renderingBuilds;
  struct PreparedRendering {
    std::string bytes;
    Clock::duration work;
  };
  std::map<std::string,PreparedRendering> preparedRenderings;
  struct PreparedShortening {
    std::optional<ShortenedSource> candidate;
    std::exception_ptr error;
    std::vector<ProcessRecord> processes;
    std::string diagnostic, pruningCache;
    Clock::duration work{};
  };
  std::optional<PreparedShortening> preparedShortening;
  struct PreparedAnalysis {
    std::optional<PruningModel> model;
    std::exception_ptr error;
    std::vector<ProcessRecord> processes;
    std::string diagnostic;
    std::optional<std::string> pruningCache; // Worker cache status, published with the attempt.
    Clock::duration work{};
    bool deadlineSensitive = false;
  };
  std::future<PreparedAnalysis> analysisTask;
  std::optional<PreparedAnalysis> preparedAnalysis;
  unsigned renderingJobs() const {
    return unsigned(std::count_if(renderingBuilds.begin(),renderingBuilds.end(),
        [](const auto& b) { return b.build.valid(); }));
  }
  std::optional<Error> baselineFailure, rawFailure;
  unsigned availableJobs() const {
    return options.jobs - unsigned(baselineGate.build.valid()) - unsigned(rawGate.build.valid()) - unsigned(flatGate.build.valid()) - renderingJobs() - unsigned(analysisTask.valid());
  }
  bool speculate(const Configuration& c) const {
    return options.jobs > 1 && options.samples.empty() && independentCompilerCommand(command) && independentCompilerCommand(c.command);
  }
  Pipeline(const CompileCommand& c, const DistillOptions& o, ConditionEvaluator& e, ProcessRunner r)
      : command(c), options(o), evaluator(*this,e), runner(std::move(r)), work(".distill-work-", o.temporaryRoot) {}
  void progress(std::string_view message) {
    if (!options.progress) return;
    for (auto* gate : {&flatGate,&rawGate,&baselineGate}) if (gate->before) {
      gate->progress.emplace_back(message); return;
    }
    options.progress(message);
  }
  void step(std::string_view name) {
    deadline = Clock::now() + options.stepTimeout;
    changeStep(name);
    progress(name);
  }
  Result<ProcessSpec> prepareProcess(const ProcessSpec& input, Clock::time_point processDeadline,
                                    bool preprocessing = false) {
    auto spec = input;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(processDeadline - Clock::now());
    if (left.count() <= 0) return Error{currentStep + ": step deadline exceeded in " + pathToUtf8(spec.cwd)};
    spec.timeout = std::min(spec.timeout, left);
    spec.maxOutputBytes = std::min(spec.maxOutputBytes, preprocessing ? options.maxPreprocessOutput : options.maxProcessOutput);
    return spec;
  }
  Result<ProcessResult> limited(const ProcessSpec& input, bool compilation = true, bool preprocessing = false,
                                bool record = true, std::optional<ProcessRecord>* launched = nullptr) {
    renderingSlot();
    // Both the per-run cap and the enclosing phase deadline apply (§3/§4.6).
    const auto processDeadline = compilation ? deadline : std::min(deadline,Clock::now() + options.stepTimeout);
    auto prepared = prepareProcess(input,processDeadline,preprocessing);
    if (!prepared.ok()) return prepared.error();
    const auto& spec = prepared.value();
    if (record) result.processes.push_back({currentStep, spec});
    if (launched) *launched = ProcessRecord{currentStep,spec};
    auto* processRecord = launched ? &launched->value() : record ? &result.processes.back() : nullptr;
    auto run = processTask([&] { return invoke(spec,currentStep,speculative() || !record,processRecord); });
    return checkedProcess(std::move(run), spec, processDeadline, currentStep, compilation);
  }
  static Result<ProcessResult> checkedProcess(Result<ProcessResult> run, const ProcessSpec& spec,
                                       Clock::time_point processDeadline, const std::string& processStep, bool compilation = true) {
    if (!run.ok()) return run.error();
    const auto& r = run.value();
    if (Clock::now() >= processDeadline || r.timedOut) return Error{processStep + ": " + (compilation ? "step" : "run") + " deadline exceeded in " + pathToUtf8(spec.cwd)};
    if (r.stdoutTruncated || r.stderrTruncated) return Error{processStep + ": process output cap exceeded in " + pathToUtf8(spec.cwd)};
    if (r.signal || (compilation && r.exitCode)) return Error{processStep + ": process " + (spec.argv.empty() ? "<empty argv>" : spec.argv.front()) + " failed (exit " + std::to_string(r.exitCode) + ") in " + pathToUtf8(spec.cwd) + ": " + r.stderrText};
    return run;
  }
  std::vector<ProcessAttempt> limitedBatch(const std::vector<ProcessSpec>& inputs, bool preprocessing = false) {
    std::vector<ProcessAttempt> attempts(inputs.size());
    std::atomic<std::size_t> next{0};
    renderingSlot();
    const auto jobs = availableJobs();
    // Each worker owns one result slot. limited() captures the effective spec
    // at launch; only the caller publishes records, in consumption order.
    auto work = [&] {
      for (;;) {
        const auto i = next.fetch_add(1);
        if (i >= inputs.size()) return;
        auto& attempt = attempts[i];
        attempt.outcome = limited(inputs[i],true,preprocessing,false,&attempt.record);
        if (jobs == 1 && !attempt.outcome.ok()) return;
      }
    };
    std::vector<std::future<void>> workers;
    for (std::size_t i = 1; i < std::min<std::size_t>(jobs,inputs.size()); ++i)
      workers.push_back(std::async(std::launch::async,work));
    work();
    for (auto& worker : workers) worker.get();
    return attempts;
  }
  ProbeOptions probeOptions() {
    ProbeOptions po; po.temporaryRoot = work.path;
    po.timeout = options.stepTimeout; po.maxOutputBytes = options.maxProcessOutput;
    po.cache = &probeCache;
    po.reused = [this](const ProcessSpec& input) -> Result<bool> {
      renderingSlot();
      auto spec = prepareProcess(input,deadline);
      if (!spec.ok()) return spec.error();
      result.processes.push_back({currentStep,std::move(spec.value()),true});
      return true;
    };
    po.runner = [this](const ProcessSpec& s) { return limited(s); };
    if (options.jobs > 1) {
      auto pending = std::make_shared<std::vector<ProcessAttempt>>();
      po.batchRunner = [this,pending](const std::vector<ProcessSpec>& specs) {
        *pending = limitedBatch(specs);
        std::vector<Result<ProcessResult>> outcomes;
        for (auto& attempt : *pending) outcomes.push_back(std::move(attempt.outcome));
        return outcomes;
      };
      po.batchConsumed = [this,pending,next = std::size_t{}](const ProcessSpec& spec) mutable {
        // Startup used to launch after special's output was parsed. It still
        // requires remaining step budget there, even though its batch joined.
        if (next == 3) take(prepareProcess(spec,deadline));
        auto& attempt = pending->at(next++);
        if (attempt.record) result.processes.push_back(std::move(*attempt.record));
      };
    }
    return po;
  }
  Configuration configuration(CompileCommand c, const std::string& kind) {
    // Generated builds execute away from the input tree. Keep system/library
    // search directories meaningful when changing cwd; user paths are stripped.
    for (auto& a : c.args) if (a.option == "-isystem" || a.option == "-L") {
      a.value = pathToUtf8(c.cwd / pathFromUtf8(a.value)); a.spelling = {a.option, a.value};
    }
    auto po = probeOptions();
    if (!independentCompilerCommand(c)) { po.batchRunner = {}; po.batchConsumed = {}; }
    return take(probeConfiguration(std::move(c), kind, po));
  }
  std::vector<std::string> argv(const Configuration& c, const std::filesystem::path& file,
                                const std::filesystem::path& output, bool generated) {
    auto args = c.command.buildArgv(file, output, true, {}, generated);
    if (!generated && c.command.userIncludePaths().empty())
      for (const auto& a : command.args) if (a.option == "-I" || a.option == "-iquote")
        args.insert(args.end(),a.spelling.begin(),a.spelling.end());
    return args;
  }
  std::filesystem::path build(const Configuration& c, const std::filesystem::path& file, bool generated, std::string_view name) {
    for (auto& pending : renderingBuilds) if (pending.name == name) {
      const auto cwd = pathToUtf8(work.path);
      // Serial would refuse to launch at all if preceding checks used up the
      // budget. In particular, do not publish the speculative launch record.
      if (std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count() <= 0)
        throw Error{currentStep + ": step deadline exceeded in " + cwd};
      const auto wait = Clock::now();
      if (pending.build.valid()) pending.finished = pending.build.get();
      deadline += Clock::now() - wait;
      if (!pending.finished) throw Error{"rendering build was not scheduled"};
      auto& attempt = *pending.finished;
      if (attempt.record) {
        result.processes.push_back(*attempt.record);
        // Compilation follows preprocessing in the serial step, even when it
        // has already finished. Charge only launch-to-completion work, never
        // the time its result sat waiting for predecessor acceptance.
        deadline -= attempt.work;
        take(checkedProcess(std::move(attempt.outcome),attempt.record->spec,deadline,currentStep));
        const auto program = work.path / (std::string(name) + ".exe");
        if (!std::filesystem::is_regular_file(program))
          throw Error{"compiler did not produce an executable for " + pathToUtf8(file)};
      } else take(std::move(attempt.outcome));
      return work.path / (std::string(name) + ".exe");
    }
    ProcessSpec spec;
    const auto program = work.path / (std::string(name) + ".exe");
    std::filesystem::remove(program);
    spec.argv = argv(c, file, program, generated);
    spec.cwd = generated ? work.path : command.cwd;
    spec.timeout = options.stepTimeout;
    take(limited(spec));
    if (!std::filesystem::is_regular_file(program)) throw Error{"compiler did not produce an executable for " + pathToUtf8(file)};
    return program;
  }
  // Joining speculative work frees a slot without publishing its outcome.
  // Only its serial consumption point publishes the buffered records.
  Clock::duration renderingSlot() {
    if (availableJobs()) return {};
    if (analysisTask.valid()) {
      const auto wait = Clock::now();
      preparedAnalysis = analysisTask.get();
      const auto elapsed = Clock::now() - wait;
      deadline += elapsed;
      return elapsed;
    }
    for (auto& pending : renderingBuilds) if (pending.build.valid()) {
      const auto wait = Clock::now();
      pending.finished = pending.build.get();
      const auto elapsed = Clock::now() - wait;
      deadline += elapsed;
      return elapsed;
    }
    return {};
  }
  void launchRendering(std::string name, std::string phase, const std::filesystem::path& source,
                       Clock::time_point phaseDeadline) {
    phaseDeadline += renderingSlot();
    RenderingBuild pending; pending.name = std::move(name); pending.step = std::move(phase);
    pending.source = source;
    const auto program = work.path / (pending.name + ".exe");
    std::filesystem::remove(program);
    ProcessSpec spec; spec.argv = argv(*flatConfiguration,source,program,true); spec.cwd = work.path;
    spec.timeout = (std::min)(options.stepTimeout,std::chrono::duration_cast<std::chrono::milliseconds>(phaseDeadline - Clock::now()));
    spec.maxOutputBytes = (std::min)(spec.maxOutputBytes,options.maxProcessOutput);
    if (spec.timeout.count() <= 0) {
      ProcessAttempt attempt;
      attempt.outcome = Error{pending.step + ": step deadline exceeded in " + pathToUtf8(spec.cwd)};
      pending.finished = std::move(attempt);
    } else {
      const auto launched = Clock::now();
      pending.build = std::async(std::launch::async,[spec,launched,phase = pending.step,this,run = runner] {
        ProcessAttempt attempt; attempt.record = ProcessRecord{phase,spec};
        // Check the raw process outcome only at serial consumption, using that
        // step's remaining budget. A timeout still wins over compiler failure.
        attempt.outcome = processTask([&] { return invoke(spec,phase,true,&*attempt.record,&run); });
        attempt.work = Clock::now() - launched;
        return attempt;
      });
    }
    renderingBuilds.push_back(std::move(pending));
  }
  void discardRenderings() {
    // Reap even rejected descendants before retrying or removing their files.
    renderingBuilds.clear(); preparedRenderings.clear(); preparedShortening.reset();
  }
  void writeRendering(const std::filesystem::path& path, std::string_view bytes) {
    if (std::any_of(renderingBuilds.begin(),renderingBuilds.end(),[&](const auto& b) { return b.source == path; }))
      checkedBytes(path,bytes);
    else write(path,bytes);
  }
  bool squeezing() const {
    return options.squeezeBlankLines && !options.compactWhitespace && !options.shortenNames;
  }
  void prepareRenderings(const RenderedSource& rendered) {
    if (!(options.noLineMarkers || options.squeezeBlankLines || options.compactWhitespace || options.shortenNames) ||
        !lineMarkerObservations(*result.pruningModel,flatConfiguration->argv).empty()) return;
    const auto savedStep = currentStep;
    const auto savedDeadline = deadline;
    const auto started = Clock::now();
    // Preparation has no visible state until the corresponding serial stage is
    // reached. Shortening's worker records and diagnostic are buffered too.
    auto savedResult = result;
    preparingRenderings = true;
    try {
      changeStep("unmarked checks"); deadline = Clock::now() + options.stepTimeout;
      TimingPhase unmarkedTiming(options.timings,"render unmarked");
      auto bytes = take(withoutLineMarkers(rendered));
      take(unmarkedInvariant(rendered.provenance.text,bytes));
      auto path = work.path / "unmarked.cpp"; write(path,bytes);
      preparedRenderings.emplace("unmarked",PreparedRendering{bytes,Clock::now() + options.stepTimeout - deadline});
      unmarkedTiming.stop();
      if (!options.verifyFinal || !(options.squeezeBlankLines || options.compactWhitespace || options.shortenNames))
        launchRendering("unmarked",currentStep,path,deadline);
      if (squeezing()) {
        changeStep("squeezed checks"); deadline = Clock::now() + options.stepTimeout;
        TimingPhase squeezedTiming(options.timings,"render squeezed");
        auto squeezed = take(squeezeBlankLines(bytes));
        take(unmarkedInvariant(bytes,squeezed)); bytes = std::move(squeezed);
        path = work.path / "squeezed.cpp"; write(path,bytes);
        preparedRenderings.emplace("squeezed",PreparedRendering{bytes,Clock::now() + options.stepTimeout - deadline});
        squeezedTiming.stop();
        launchRendering("squeezed",currentStep,path,deadline);
      }
      if (options.compactWhitespace || options.shortenNames) {
        changeStep("compact checks"); deadline = Clock::now() + options.stepTimeout;
        TimingPhase compactTiming(options.timings,"render compact");
        auto compacted = take(compactWhitespace(bytes));
        take(unmarkedInvariant(bytes,compacted)); bytes = std::move(compacted);
        path = work.path / "compact.cpp"; write(path,bytes);
        preparedRenderings.emplace("compact",PreparedRendering{bytes,Clock::now() + options.stepTimeout - deadline});
        compactTiming.stop();
        if (!options.verifyFinal || !options.shortenNames) launchRendering("compact",currentStep,path,deadline);
        if (options.shortenNames) {
          changeStep("shorten-names checks"); deadline = Clock::now() + options.stepTimeout;
          PreparedShortening prepared;
          const auto records = result.processes.size(), diagnostics = result.diagnostic.size();
          try { prepared.candidate = prepareShortening(bytes); }
          catch (...) { prepared.error = std::current_exception(); }
          prepared.processes.assign(result.processes.begin() + records,result.processes.end());
          prepared.diagnostic = result.diagnostic.substr(diagnostics);
          prepared.pruningCache = result.pruningCache;
          if (prepared.candidate && prepared.candidate->namesKept.empty()) {
            path = work.path / "shortened.cpp"; write(path,prepared.candidate->text);
            prepared.work = Clock::now() + options.stepTimeout - deadline;
            launchRendering("shortened",currentStep,path,deadline);
          }
          if (!prepared.candidate || !prepared.candidate->namesKept.empty())
            prepared.work = Clock::now() + options.stepTimeout - deadline;
          preparedShortening = std::move(prepared);
        }
      }
    } catch (...) {
      // Repeat a refused preparation at its serial point, where its existing
      // handler supplies the exact fallback and diagnostic.
    }
    preparingRenderings = false;
    result = std::move(savedResult); changeStep(savedStep);
    // Descendant preparation is not work in the pruned checks step.
    deadline = savedDeadline + (Clock::now() - started);
  }
  template<class Prepare> std::string renderingBytes(const std::string& name, Prepare prepare) {
    auto pending = preparedRenderings.extract(name);
    if (pending.empty()) {
      TimingPhase timing(options.timings,"render");
      return prepare();
    }
    deadline -= pending.mapped().work;
    return std::move(pending.mapped().bytes);
  }
  // Capture the launching phase, including its effective process spec. The
  // worker never reads mutable pipeline state while successor phases run.
  void startBuild(BuildGate& gate, const Configuration& c, const std::filesystem::path& source,
                  bool generated, std::string_view name, std::function<void()> verify = {},
                  std::vector<ResolutionDecision> satisfied = {}, std::function<void()> precheck = {}) {
    const auto program = work.path / (std::string(name) + ".exe");
    if (!precheck) std::filesystem::remove(program);
    ProcessSpec spec; spec.argv = argv(c,source,program,generated); spec.cwd = generated ? work.path : command.cwd;
    spec.timeout = options.stepTimeout;
    if (!precheck) {
      spec.timeout = (std::min)(spec.timeout,std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()));
      if (spec.timeout.count() <= 0) throw Error{currentStep + ": step deadline exceeded in " + pathToUtf8(spec.cwd)};
    }
    spec.maxOutputBytes = (std::min)(spec.maxOutputBytes,options.maxProcessOutput);
    gate.before = result; gate.configuration = c; gate.satisfied = std::move(satisfied);
    gate.files.clear();
    for (const auto& entry : std::filesystem::directory_iterator(work.path)) gate.files.insert(entry.path().filename());
    gate.deferredRecord = bool(precheck); gate.recordStarted = !precheck;
    gate.record = {currentStep,spec};
    if (!gate.deferredRecord) result.processes.push_back(gate.record);
    const auto phaseDeadline = deadline;
    gate.build = std::async(std::launch::async,[spec,program,source,phaseDeadline,processStep = currentStep,
                                              verify = std::move(verify),precheck = std::move(precheck),this,&gate,run = runner]() mutable -> Result<ProcessResult> {
      return processTask([&]() -> Result<ProcessResult> {
        if (precheck) {
          precheck();
          precheck = {};
          std::filesystem::remove(program);
          // Comparison and compilation share the original raw-check budget.
          const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(phaseDeadline - Clock::now());
          if (left.count() <= 0) return Error{processStep + ": step deadline exceeded in " + pathToUtf8(spec.cwd)};
          spec.timeout = std::min(spec.timeout,left);
          gate.record.spec = spec; gate.recordStarted = true;
        }
        auto result = checkedProcess(invoke(spec,processStep,true,&gate.record,&run),spec,phaseDeadline,processStep);
        if (result.ok()) {
          if (!std::filesystem::is_regular_file(program))
            return Error{"compiler did not produce an executable for " + pathToUtf8(source)};
          if (verify) verify();
        }
        return result;
      });
    });
  }
  Result<bool> finishBuild(BuildGate& gate) {
    if (!gate.build.valid()) return true;
    auto built = gate.build.get();
    if (options.timings) {
      // Its launch record may live in several rollback snapshots. Keep the
      // id on all copies before a predecessor can restore one.
      auto update = [&](PipelineResult& r) {
        for (auto& p : r.processes) if (p.step == gate.record.step && p.spec.argv == gate.record.spec.argv)
          p.timing = gate.record.timing;
      };
      update(result);
      for (auto* other : {&baselineGate,&rawGate,&flatGate}) if (other->before) update(*other->before);
    }
    if (!built.ok()) {
      // Publish only the gate's launch record, dropping all successor state.
      result = std::move(*gate.before);
      if (gate.recordStarted) result.processes.push_back(gate.record);
    } else if (gate.deferredRecord && gate.recordStarted) {
      // Publish at the serial position, ahead of selection's probe records.
      // A descendant rejection must retain this accepted predecessor too.
      const auto position = gate.before->processes.size();
      result.processes.insert(result.processes.begin() + position,gate.record);
      if (&gate == &rawGate && flatGate.before)
        flatGate.before->processes.insert(flatGate.before->processes.begin() + position,gate.record);
    }
    gate.before.reset();
    auto messages = std::exchange(gate.progress,{});
    if (!built.ok()) return built.error();
    // Flush only into an earlier gate. A still-open descendant must neither
    // reorder this gate's progress nor erase it on its own failure.
    BuildGate* parent = nullptr;
    if (&gate == &flatGate && rawGate.before) parent = &rawGate;
    else if (&gate != &baselineGate && baselineGate.before) parent = &baselineGate;
    if (parent) parent->progress.insert(parent->progress.end(),messages.begin(),messages.end());
    else if (options.progress) for (const auto& message : messages) options.progress(message);
    return true;
  }
  void finishBaseline() {
    if (baselineFailure) {
      // A successor's fallback handler may have caught the first rejection and
      // appended state. Reapply the rejected snapshot on every subsequent join.
      result = *baselineGate.before;
      throw *baselineFailure;
    }
    auto built = finishBuild(baselineGate);
    if (built.ok()) return;
    discardAnalysis();
    // Reap every descendant before cleanup, without restoring a newer snapshot
    // over the baseline failure. Analysis has been awaited above.
    if (rawGate.build.valid()) rawGate.build.get();
    if (flatGate.build.valid()) flatGate.build.get();
    discardRenderings();
    rawGate.before.reset(); rawGate.progress.clear();
    flatGate.before.reset(); flatGate.progress.clear();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(work.path,ec)) {
      const auto name = entry.path().filename();
      if (!baselineGate.files.contains(name) && name != "baseline.exe")
        std::filesystem::remove_all(entry.path(),ec);
    }
    result.checks.push_back({"baseline",built.error().message,baselineGate.configuration,{}});
    baselineGate.before = result;
    baselineFailure = Error{"baseline failed: " + built.error().message};
    throw *baselineFailure;
  }
  bool finishRaw() {
    // Never consume a descendant snapshot or publish its buffered progress
    // before its parent. Callers exclude this predecessor wait from their step.
    finishBaseline();
    auto built = finishBuild(rawGate);
    if (!built.ok()) {
      discardAnalysis();
      // Reap successors before cleanup: a compiler may still be writing files.
      if (flatGate.build.valid()) flatGate.build.get();
      flatGate.before.reset(); flatGate.progress.clear();
      // The kept work directory must match serial execution: drop files that
      // speculative successors wrote after raw launched (e.g. flat.cpp).
      std::error_code ec;
      for (const auto& entry : std::filesystem::directory_iterator(work.path,ec)) {
        const auto name = entry.path().filename();
        if (!rawGate.files.contains(name) && name != "raw.exe" && name != "baseline.exe")
          std::filesystem::remove_all(entry.path(),ec);
      }
      work.keep = true; result.keptWork = work.path;
      result.checks.push_back({"raw",built.error().message,rawGate.configuration,{}});
      rawFailure = Error{"raw failed: " + built.error().message + "; work files kept at " + pathToUtf8(work.path)};
    }
    return !rawFailure;
  }
  bool finishFlat() {
    const auto wait = Clock::now();
    if (!finishRaw()) throw *rawFailure;
    deadline += Clock::now() - wait;
    auto built = finishBuild(flatGate);
    if (built.ok()) return true;
    discardAnalysis();
    result.checks.push_back({"flat",built.error().message,flatGate.configuration,flatGate.satisfied});
    result.diagnostic += "flat rejected: " + built.error().message + "; using raw\n";
    flatConfiguration.reset();
    return false;
  }
  std::vector<ProcessResult> execute(const Configuration& c, const std::filesystem::path& program) {
    if (options.samples.empty()) return {};
    if (!runnable(c)) {
      result.runtime = "skipped: can't run target binaries here"; return {};
    }
    std::vector<ProcessResult> output;
    for (const auto& sample : options.samples) {
      ProcessSpec spec; spec.argv = {pathToUtf8(program)}; spec.cwd = work.path;
      spec.stdinFile = command.cwd / sample.input; spec.timeout = options.stepTimeout;
      auto r = limited(spec,false);
      if (!r.ok()) throw Error{"sample " + sample.name + ": " + r.error().message};
      output.push_back(std::move(r.value()));
    }
    return output;
  }
  void compareRuns(const std::vector<ProcessResult>& reference, const std::vector<ProcessResult>& candidate) {
    if (reference.size() != candidate.size()) throw Error{"sample execution availability differs"};
    for (std::size_t i = 0; i < reference.size(); ++i) {
      result.runtime = "compared " + std::to_string(i + 1) + " samples";
      const bool same = reference[i].exitCode == candidate[i].exitCode && reference[i].stdoutText == candidate[i].stdoutText;
      progress(currentStep + ": sample " + options.samples[i].name + (same ? " matches" : " differs"));
      if (!same)
        throw Error{"differs on sample " + options.samples[i].name + " (distill bug or nondeterministic program)"};
    }
  }
  PruningModel sourceModel(const std::string& text, const std::vector<std::optional<SourceLocation>>& lines,
                           const std::vector<std::size_t>& keep) {
    PruningModel m; m.text = text; m.lineMap = lines; m.keepOffsets = keep; return m;
  }
  PruningModel strip(const PruningModel& m) {
    if (!options.stripComments && !options.shortenNames) return m;
    TimingPhase timing(options.timings,"render");
    auto rendered = take(renderSource(m,nullptr,true));
    take(renderingInvariant(m,nullptr,rendered.provenance.text));
    return std::move(rendered.provenance);
  }
  // Shared by the speculative first attempt and both serial rungs. No model
  // inputs, native-gate policy or worker protocol depend on the scheduling mode.
  PruningModel analyzePruning(const Configuration& c, const InlineResult& raw, const ResolveResult& resolution,
                              bool withoutA16A18A19, Clock::time_point& phaseDeadline,
                              const std::function<void()>& slot, const ProcessRunner& runWorker,
                              const ProcessRunner& runNative, std::string& diagnostic,
                              const std::function<void(std::string)>& cacheStatus) {
    auto m = take(preparePruning(c,raw,resolution,options.profile,options.keep));
    m.shortenNames = options.shortenNames;
    m.assumeLibrarySpelledNames = options.assumeLibrarySpelledNames;
    m.assumeInstantiationEffects = options.assumeInstantiationEffects;
    m.assumeLibrarySpelledMembers = options.assumeLibrarySpelledMembers;
    m.assumeUninstantiatedBodies = options.assumeUninstantiatedBodies && !withoutA16A18A19;
    // The second rung also disables D3j, which has no tripwire.
    m.assumeArityDeadGuides = options.assumeArityDeadGuides && !withoutA16A18A19;
    m.assumeConstrainedOutMembers = options.assumeConstrainedOutMembers && !withoutA16A18A19;
    m.assumeDiscardedArms = options.assumeDiscardedArms && !withoutA16A18A19;
    m.assumeUnspelledFunctions = options.assumeUnspelledFunctions;
    m.assumeIdempotentStandardHeaders = options.assumeIdempotentStandardHeaders;
    m.assumeUnobservedGuardMacros = options.assumeUnobservedGuardMacros;
    slot();
    PruneWorkerOptions worker; worker.executable = options.pruningWorker; worker.temporaryRoot = work.path;
    worker.timings = options.timings != nullptr;
    worker.cacheDirectory = options.cacheDirectory; worker.cacheStatus = cacheStatus;
    worker.timeout = options.stepTimeout; worker.deadline = phaseDeadline;
    worker.runner = runWorker;
    auto nativeOptions = worker; nativeOptions.maxOutputBytes = options.maxPreprocessOutput;
    nativeOptions.runner = runNative;
    const auto nativeStatus = applyNativeGate(m,c,options.profile,nativeOptions);
    if (!nativeStatus.empty()) diagnostic += nativeStatus + '\n';
    if (worker.executable.empty()) m.disabledReasons.push_back("pruning worker executable unavailable");
    else m = take(extractPruning(m,worker));
    return m;
  }
  bool startAnalysis(const Configuration& c, const InlineResult& raw) {
    // At least three jobs: raw may still own one (baseline owns another at
    // jobs >= 4). Reserve one for analysis only when availableJobs() leaves a
    // second slot for flat comparison/build. Preprocessing batches then use
    // only the remaining slots, just like rendering builds.
    if (!speculate(c) || options.jobs < 3 || availableJobs() < 2 ||
        (options.noPrune && options.keep.empty())) return false;
    // These are exactly prune()'s attempt-0 inputs: a passing checkFlat assigns
    // flatConfiguration = c; raw is immutable; the first satisfying candidate
    // is authoritative and no later publish() can change resolution. On the
    // demotion path publish() replaces resolution BEFORE checkFlat is called.
    // Profile, keep and all option-derived m.* flags are constant for this run.
    // Capture the data, never mutable result/currentStep/deadline. Native and
    // worker files live in their own RAII temporary directories under work.
    analysisTask = std::async(std::launch::async,[this,c,raw,resolution = result.resolution] {
      PreparedAnalysis prepared;
      const auto started = Clock::now();
      auto phaseDeadline = started + options.stepTimeout;
      auto runWorker = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
        prepared.processes.push_back({"pruning analysis",spec});
        // Preserve reported failures/timeouts, including one-shot injected
        // faults. Only an exhausted budget requires a serial repetition below.
        return invoke(spec,"pruning analysis",true,&prepared.processes.back());
      };
      auto runNative = [&](const ProcessSpec& input) -> Result<ProcessResult> {
        auto spec = input;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(phaseDeadline - Clock::now());
        if (left.count() <= 0) return Error{"pruning analysis: step deadline exceeded in " + pathToUtf8(spec.cwd)};
        spec.timeout = std::min(spec.timeout,left);
        spec.maxOutputBytes = std::min(spec.maxOutputBytes,options.maxPreprocessOutput);
        return checkedProcess(processTask([&] { return runWorker(spec); }),spec,phaseDeadline,"pruning analysis");
      };
      try {
        prepared.model = analyzePruning(c,raw,resolution,false,phaseDeadline,[] {},runWorker,runNative,prepared.diagnostic,
            [&prepared](std::string status) { prepared.pruningCache = std::move(status); });
      } catch (...) { prepared.error = std::current_exception(); }
      prepared.work = Clock::now() - started;
      prepared.deadlineSensitive = std::chrono::duration_cast<std::chrono::milliseconds>(phaseDeadline - Clock::now()).count() <= 0;
      return prepared;
    });
    return true;
  }
  void discardAnalysis() {
    // Await before gate rollback, work-directory cleanup, or unwinding run().
    // The attempt has no published effects and RAII removes all its files.
    if (analysisTask.valid()) analysisTask.get();
    preparedAnalysis.reset();
  }
  PruningModel pruningAnalysis(const InlineResult& raw, bool withoutA16A18A19) {
    if (analysisTask.valid()) {
      const auto wait = Clock::now();
      preparedAnalysis = analysisTask.get();
      deadline += Clock::now() - wait;
    }
    if (auto prepared = std::exchange(preparedAnalysis,{})) {
      // Like speculative renderings, charge launch-to-completion work to the
      // fresh serial step, excluding predecessor/slot waits and idle result
      // time. A deadline-sensitive attempt cannot reproduce which native or
      // worker launch a fresh serial budget permits: discard it and run this
      // rung serially instead, with the budget step() just established.
      if (!prepared->deadlineSensitive && prepared->work + std::chrono::milliseconds(1) < deadline - Clock::now()) {
        deadline -= prepared->work;
        result.processes.insert(result.processes.end(),prepared->processes.begin(),prepared->processes.end());
        result.diagnostic += prepared->diagnostic;
        if (prepared->pruningCache) result.pruningCache = std::move(*prepared->pruningCache);
        if (prepared->error) std::rethrow_exception(prepared->error);
        return std::move(*prepared->model);
      }
    }
    return analyzePruning(*flatConfiguration,raw,result.resolution,withoutA16A18A19,deadline,
        [this] { renderingSlot(); },
        [this](const ProcessSpec& spec) -> Result<ProcessResult> {
          result.processes.push_back({currentStep,spec}); return invoke(spec,currentStep,speculative(),&result.processes.back());
        },[this](const ProcessSpec& spec) { return limited(spec,true,true); },result.diagnostic,
        [this](std::string status) { result.pruningCache = std::move(status); });
  }
  void prune(const InlineResult& raw) {
    if (options.noPrune && options.keep.empty()) {
      result.diagnostic += "pruning disabled: --no-prune\n"; return;
    }
    const auto flatRuntime = result.runtime;
    bool withoutA16A18A19 = false;
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
      std::string check = "analysis";
      step("pruning analysis");
      try {
        auto m = pruningAnalysis(raw,withoutA16A18A19);
        result.pruningModel = std::move(m);
        {
          TimingPhase timing(options.timings,"retention");
          result.retention = take(computeRetention(*result.pruningModel));
        }
        for (const auto& name : options.keep) {
          const auto& families = result.pruningModel->families;
          if (std::none_of(families.begin(),families.end(),[&](const auto& f) {
                return f.names.contains(name) || (f.memberOf != noFamily && f.memberName == name);
              }))
            throw Error{"--keep " + name + ": no indexed declaration in checked flat source"};
        }
        if (Clock::now() >= deadline) throw Error{"pruning analysis deadline exceeded for flat.cpp"};
        for (const auto& why : result.retention->disabledReasons) result.diagnostic += "pruning disabled: " + why + '\n';
        if (!result.retention->disabledReasons.empty()) return;
        if (options.noPrune) { result.diagnostic += "pruning disabled: --no-prune\n"; return; }
        check = "rendering";
        step("render pruned");
        TimingPhase rendering(options.timings,"render");
        auto rendered = take(renderSource(*result.pruningModel,&*result.retention,options.stripComments || options.shortenNames));
        result.retention->trimming = rendered.trimming;
        const auto& bytes = rendered.provenance.text;
        check = "rendering invariant";
        take(renderingInvariant(*result.pruningModel,&*result.retention,bytes));
        check = "static name invariant";
        take(staticNameInvariant(*result.pruningModel,*result.retention,bytes));
        if (Clock::now() >= deadline) throw Error{"pruned rendering deadline exceeded"};
        rendering.stop();
        const auto path = work.path / "pruned.cpp"; write(path,bytes);
        if (!finishFlat()) return;
        step("pruned checks");
        check = "build";
        if (speculate(*flatConfiguration)) {
          launchRendering("pruned",currentStep,path,deadline);
          prepareRenderings(rendered);
        }
        auto program = build(*flatConfiguration,path,true,"pruned");
        check = "samples";
        compareRuns(runs["flat"],execute(*flatConfiguration,program));
        check = "artifact integrity";
        checkedBytes(path,bytes);
        result.checks.push_back({"pruned","passed",flatConfiguration,{}});
        result.artifact = "pruned"; result.bytes = bytes;
        result.assumptions.insert(result.retention->assumptions.begin(),result.retention->assumptions.end());
        if (options.noLineMarkers || options.squeezeBlankLines || options.compactWhitespace || options.shortenNames) unmark(rendered,path);
        discardRenderings();
        return;
      } catch (const Error& e) {
        discardRenderings();
        if (!finishFlat()) return;
        if (e.message.starts_with("--keep ")) throw;
        result.runtime = flatRuntime;
        result.checks.push_back({"pruned",e.message,flatConfiguration,{}});
        if (!withoutA16A18A19 && result.retention && (!result.retention->replacedArms.empty() || !result.retention->removedConstructors.empty() ||
            !result.retention->stubbedBodies.empty() || !result.retention->removedGuides.empty())) {
          const auto& r = *result.retention;
          result.diagnostic += std::string(!r.stubbedBodies.empty() ? "stubbed-bodies" : !r.removedConstructors.empty() ? "constrained-out" :
                                           !r.replacedArms.empty() ? "discarded-arms" : "arity-dead-guides") +
              ": candidate failed (" + check + "), retried without A16, A18, A19 and D3j\n";
          withoutA16A18A19 = true;
          continue;
        }
        result.diagnostic += "pruned rejected: " + e.message + "; using flat\n";
        return;
      } catch (...) {
        discardRenderings();
        // Even a non-standard runner exception cannot hide a failed flat
        // build: serial execution would never have reached analysis.
        if (!finishFlat()) return;
        throw;
      }
    }
  }
  std::string markedRuntime;
  void keepMarkers(const std::string& why) {
    if (result.lineMarkers.empty()) result.lineMarkers = "kept: " + why;
    result.diagnostic += "line markers kept: " + why + '\n';
  }
  void skipRenderingBuild(std::string_view stage) {
    result.diagnostic += "verify: " + std::string(stage) + " build skipped (--verify=final)\n";
  }
  // Runs after pruned passed every check; any failure keeps the checked
  // marked bytes (docs/reviews/2026-11-18-no-line-markers.md).
  void unmark(const RenderedSource& rendered, const std::filesystem::path& marked) {
    const auto why = lineMarkerObservations(*result.pruningModel,flatConfiguration->argv);
    if (!why.empty()) {
      const std::size_t shown = std::min<std::size_t>(why.size(),10);
      for (std::size_t i = 0; i < shown; ++i) keepMarkers(why[i]);
      if (why.size() > shown) result.diagnostic += "line markers kept: " + std::to_string(why.size() - shown) + " more observations\n";
      return;
    }
    markedRuntime = result.runtime;
    try {
      step("unmarked checks");
      const auto bytes = renderingBytes("unmarked",[&] {
        auto bytes = take(withoutLineMarkers(rendered));
        take(unmarkedInvariant(rendered.provenance.text,bytes));
        return bytes;
      });
      const auto path = work.path / "unmarked.cpp"; writeRendering(path,bytes);
      const auto accept = [&] {
        result.lineMarkers = "omitted";
        result.diagnostic += "line markers omitted: no user code observes presumed source positions\n";
      };
      const bool deferred = options.verifyFinal && (options.squeezeBlankLines || options.compactWhitespace || options.shortenNames);
      if (deferred) {
        if (Clock::now() >= deadline) throw Error{"unmarked checks deadline exceeded"};
        skipRenderingBuild("unmarked");
        if (squeezing() ? squeeze(path,bytes) : compact(path,bytes)) { accept(); return; }
        // No later rendering passed. Fully check these exact bytes before
        // making them the fallback; otherwise retain the checked pruned bytes.
        step("unmarked checks");
      }
      prefetchPreprocessing(*flatConfiguration,marked,true,*flatConfiguration,path);
      take(compareUnmarkedPreprocessed(preprocess(*flatConfiguration,marked,true),preprocess(*flatConfiguration,path,true)));
      auto program = build(*flatConfiguration,path,true,"unmarked");
      compareRuns(runs["flat"],execute(*flatConfiguration,program));
      checkedBytes(path,bytes); checkedBytes(marked,rendered.provenance.text);
      if (Clock::now() >= deadline) throw Error{"unmarked checks deadline exceeded"};
      result.checks.push_back({"pruned without line markers","passed",flatConfiguration,{}});
      result.bytes = bytes; accept();
      if (!deferred && squeezing()) squeeze(path,bytes);
      if (!deferred && (options.compactWhitespace || options.shortenNames)) compact(path,bytes);
    } catch (const Error& e) { failedUnmarked(e.message); }
    catch (const std::exception& e) { failedUnmarked(e.what()); }
  }
  void failedUnmarked(const std::string& message) {
    result.runtime = markedRuntime;
    result.checks.push_back({"pruned without line markers",message,flatConfiguration,{}});
    keepMarkers("marker-free check failed: " + message);
  }
  void keepBlankLines(const std::string& why) {
    result.squeezeBlankLines = "kept: " + why;
    result.diagnostic += "blank lines kept: " + why + '\n';
  }
  bool squeeze(const std::filesystem::path& unmarked, const std::string& original) {
    const auto previousRuntime = result.runtime;
    const auto failed = [&](const std::string& message) {
      result.runtime = previousRuntime;
      result.checks.push_back({"pruned with squeezed blank lines",message,flatConfiguration,{}});
      keepBlankLines("squeezed check failed: " + message);
    };
    try {
      step("squeezed checks");
      const auto bytes = renderingBytes("squeezed",[&] {
        auto bytes = take(squeezeBlankLines(original));
        take(unmarkedInvariant(original,bytes));
        return bytes;
      });
      const auto path = work.path / "squeezed.cpp"; writeRendering(path,bytes);
      prefetchPreprocessing(*flatConfiguration,unmarked,true,*flatConfiguration,path);
      take(compareUnmarkedPreprocessed(preprocess(*flatConfiguration,unmarked,true),preprocess(*flatConfiguration,path,true)));
      auto program = build(*flatConfiguration,path,true,"squeezed");
      compareRuns(runs["flat"],execute(*flatConfiguration,program));
      checkedBytes(path,bytes); checkedBytes(unmarked,original);
      if (Clock::now() >= deadline) throw Error{"squeezed checks deadline exceeded"};
      result.checks.push_back({"pruned with squeezed blank lines","passed",flatConfiguration,{}});
      result.bytes = bytes;
      result.squeezeBlankLines = "squeezed";
      result.diagnostic += "blank lines squeezed: no user code observes presumed source positions\n";
      return true;
    } catch (const Error& e) { failed(e.message); }
    catch (const std::exception& e) { failed(e.what()); }
    return false;
  }
  void keepWhitespace(const std::string& why) {
    result.compactWhitespace = "kept: " + why;
    result.diagnostic += "whitespace kept: " + why + '\n';
  }
  // Return whether this rendering or a successor passed all of its checks.
  // Deferred ancestors never replace result.bytes until they pass themselves.
  bool compact(const std::filesystem::path& unmarked, const std::string& original) {
    const auto previousRuntime = result.runtime;
    try {
      step("compact checks");
      const auto bytes = renderingBytes("compact",[&] {
        auto bytes = take(compactWhitespace(original));
        take(unmarkedInvariant(original,bytes));
        return bytes;
      });
      const auto path = work.path / "compact.cpp"; writeRendering(path,bytes);
      const auto accept = [&] {
        result.compactWhitespace = "compacted";
        result.diagnostic += "whitespace compacted: no user code observes source positions (including columns)\n";
      };
      const bool deferred = options.verifyFinal && options.shortenNames;
      if (deferred) {
        if (Clock::now() >= deadline) throw Error{"compact checks deadline exceeded"};
        skipRenderingBuild("compact");
        if (shortenNames(bytes)) { accept(); return true; }
        step("compact checks");
      }
      prefetchPreprocessing(*flatConfiguration,unmarked,true,*flatConfiguration,path);
      take(compareUnmarkedPreprocessed(preprocess(*flatConfiguration,unmarked,true),preprocess(*flatConfiguration,path,true)));
      auto program = build(*flatConfiguration,path,true,"compact");
      compareRuns(runs["flat"],execute(*flatConfiguration,program));
      checkedBytes(path,bytes); checkedBytes(unmarked,original);
      if (Clock::now() >= deadline) throw Error{"compact checks deadline exceeded"};
      result.checks.push_back({"pruned with compact whitespace","passed",flatConfiguration,{}});
      result.bytes = bytes; accept();
      if (!deferred && options.shortenNames) shortenNames(bytes);
      return true;
    } catch (const Error& e) { failedCompact(e.message,previousRuntime); }
    catch (const std::exception& e) { failedCompact(e.what(),previousRuntime); }
    return false;
  }
  void keepShortenNames(const std::string& why) {
    result.shortenNames = "kept: " + why;
    result.diagnostic += "shorten-names: " + result.shortenNames + '\n';
  }
  ShortenedSource prepareShortening(const std::string& original) {
    ResolveResult compactSource; compactSource.text = original;
    auto input = take(preparePruning(*flatConfiguration,{},compactSource,options.profile,{}));
    input.shortenNames = true;
    input.assumeLibrarySpelledNames = options.assumeLibrarySpelledNames;
    input.assumeLibrarySpelledMembers = options.assumeLibrarySpelledMembers;
    input.assumeInstantiationEffects = options.assumeInstantiationEffects;
    input.assumeUninstantiatedBodies = options.assumeUninstantiatedBodies;
    input.assumeArityDeadGuides = options.assumeArityDeadGuides;
    input.assumeConstrainedOutMembers = options.assumeConstrainedOutMembers;
    input.assumeDiscardedArms = options.assumeDiscardedArms;
    input.assumeUnspelledFunctions = options.assumeUnspelledFunctions;
    input.assumeIdempotentStandardHeaders = options.assumeIdempotentStandardHeaders;
    input.assumeUnobservedGuardMacros = options.assumeUnobservedGuardMacros;
    renderingSlot();
    PruneWorkerOptions worker; worker.executable = options.pruningWorker; worker.temporaryRoot = work.path;
    worker.timings = options.timings != nullptr;
    worker.cacheDirectory = options.cacheDirectory;
    worker.cacheStatus = [this](std::string status) { result.pruningCache = std::move(status); };
    worker.timeout = options.stepTimeout; worker.deadline = deadline;
    worker.runner = [this](const ProcessSpec& spec) -> Result<ProcessResult> {
      result.processes.push_back({currentStep,spec}); return invoke(spec,currentStep,speculative(),&result.processes.back());
    };
    auto nativeOptions = worker; nativeOptions.maxOutputBytes = options.maxPreprocessOutput;
    nativeOptions.runner = [this](const ProcessSpec& s) { return limited(s,true,true); };
    const auto nativeStatus = applyNativeGate(input,*flatConfiguration,options.profile,nativeOptions);
    if (!nativeStatus.empty()) result.diagnostic += nativeStatus + '\n';
    const auto model = take(extractPruning(input,worker));
    if (!model.disabledReasons.empty()) throw Error{"shorten-names analysis: " + model.disabledReasons.front()};
    TimingPhase timing(options.timings,"render shortened");
    auto candidate = take(shortenNamesSource(original,model));
    take(shortenNamesInvariant(original,candidate.text,candidate.renames));
    return candidate;
  }
  bool shortenNames(const std::string& original) {
    const auto previousRuntime = result.runtime;
    try {
      step("shorten-names checks");
      ShortenedSource candidate;
      if (preparedShortening) {
        auto prepared = std::move(*preparedShortening); preparedShortening.reset();
        result.processes.insert(result.processes.end(),prepared.processes.begin(),prepared.processes.end());
        result.diagnostic += prepared.diagnostic;
        result.pruningCache = std::move(prepared.pruningCache);
        deadline -= prepared.work;
        if (prepared.error) std::rethrow_exception(prepared.error);
        candidate = std::move(*prepared.candidate);
      } else candidate = prepareShortening(original);
      if (!candidate.namesKept.empty()) { keepShortenNames(candidate.namesKept); return false; }
      const auto path = work.path / "shortened.cpp"; writeRendering(path,candidate.text);
      auto program = build(*flatConfiguration,path,true,"shortened");
      compareRuns(runs["flat"],execute(*flatConfiguration,program));
      checkedBytes(path,candidate.text);
      if (Clock::now() >= deadline) throw Error{"shorten-names checks deadline exceeded"};
      if (candidate.text.size() > original.size()) throw Error{"candidate grew"};
      result.checks.push_back({"pruned with shortened names","passed",flatConfiguration,{}});
      result.bytes = candidate.text;
      result.shortenNames = "renamed=" + std::to_string(candidate.renames.size()) + " spellings saved=" + std::to_string(original.size()-candidate.text.size()) + " bytes";
      result.diagnostic += "shorten-names: " + result.shortenNames + '\n';
      if (!candidate.renames.empty()) result.assumptions.insert("A15");
      return true;
    } catch (const Error& e) {
      result.runtime = previousRuntime;
      result.checks.push_back({"pruned with shortened names",e.message,flatConfiguration,{}});
      keepShortenNames(e.message);
    } catch (const std::exception& e) { result.runtime = previousRuntime; keepShortenNames(e.what()); }
    return false;
  }
  void failedCompact(const std::string& message, const std::string& previousRuntime) {
    result.runtime = previousRuntime;
    result.checks.push_back({"pruned with compact whitespace",message,flatConfiguration,{}});
    keepWhitespace("compact check failed: " + message);
  }
  ProcessSpec preprocessSpec(const Configuration& c, const std::filesystem::path& file, bool generated) {
    ProcessSpec spec; spec.argv = argv(c, file, "-", generated); spec.argv.push_back("-E");
    spec.cwd = generated ? work.path : command.cwd;
    spec.timeout = options.stepTimeout; spec.maxOutputBytes = options.maxPreprocessOutput;
    return spec;
  }
  void prefetchPreprocessing(const Configuration& a, const std::filesystem::path& left, bool generated,
                             const Configuration& b, const std::filesystem::path& right) {
    if (availableJobs() < 2 || !independentCompilerCommand(a.command) || !independentCompilerCommand(b.command)) return;
    // Prefetch without publishing records. The original call expressions below
    // consume results and errors in exactly their existing evaluation order.
    auto results = limitedBatch({preprocessSpec(a,left,generated),preprocessSpec(b,right,true)},true);
    preprocessed.insert_or_assign(left,std::move(results[0]));
    preprocessed.insert_or_assign(right,std::move(results[1]));
  }
  std::string preprocess(const Configuration& c, const std::filesystem::path& file, bool generated) {
    auto pending = preprocessed.extract(file);
    if (!pending.empty()) {
      auto& attempt = pending.mapped();
      if (attempt.record) result.processes.push_back(std::move(*attempt.record));
      return std::move(take(std::move(attempt.outcome)).stdoutText);
    }
    return std::move(take(limited(preprocessSpec(c,file,generated),true,true)).stdoutText);
  }
  void compare(const Configuration& c, const std::filesystem::path& a, bool original,
               const std::filesystem::path& b, const InlineResult& raw, const Configuration* baseline = nullptr) {
    prefetchPreprocessing(baseline ? *baseline : c,a,!original,c,b);
    auto left = preprocess(baseline ? *baseline : c, a, !original), right = preprocess(c, b, true);
    TimingPhase timing(options.timings,original ? "raw preprocessed comparison" : "flat preprocessed comparison");
    take(comparePreprocessed(left, right, originalFileMapper(raw)));
  }
  void changes(Configuration& c) {
    if (!options.profile) return;
    for (const auto& a : command.args) if (a.option == "-D" || a.option == "-U" || a.option == "-std=")
      c.changes.push_back({a.spelling, "replaced by profile dialect/ordered macro operations"});
    if (c.kind == "local") for (const auto& f : options.profile->link)
      c.changes.push_back({{f}, "profile link option omitted for local fallback; local link options retained"});
  }
  void fail(const Error& e) {
    auto failure = e;
    try {
      finishBaseline();
      if (!finishRaw()) failure = *rawFailure;
    } catch (const Error& baselineError) { failure = baselineError; }
    result.exitCode = 1; result.bytes.clear(); result.artifact.clear();
    result.diagnostic += failure.message + '\n';
    result.resultLine = "distill: nothing written, runtime " + result.runtime;
  }
  PipelineResult run() {
    if (options.verifyFinal) result.optionLines.push_back("verify=final");
    try {
      if (!options.jobs) throw Error{"--jobs requires a positive integer"};
      for (const auto& arg : command.args) if (arg.option == "-shared" || arg.option == "-r")
        throw Error{"compile command does not build an executable: " + arg.option};
      step("probe local compiler");
      command.compiler = take(resolveExecutable(command.compiler, command.cwd));
      auto local = configuration(command, "local");
      if (!options.compilerExplicit && local.probe.identity.family != CompilerFamily::gcc)
        throw Error{"default g++ is not GCC; name a real GCC (e.g. g++-16) or a profile cross compiler explicitly"};
      if (local.probe.identity.family == CompilerFamily::clang || local.probe.identity.family == CompilerFamily::appleClang)
        result.diagnostic += "explicitly named Clang accepted\n";
      if (options.profile && command.dialect() && *command.dialect() != options.profile->dialect.name)
        result.diagnostic += "warning: profile dialect " + options.profile->dialect.name + " overrides " + *command.dialect() + " for flat\n";
      step("baseline build");
      try {
        if (speculate(local)) startBuild(baselineGate,local,command.source,false,"baseline");
        else runs["baseline"] = execute(local,build(local, command.source, false,"baseline"));
      }
      catch (const Error& e) {
        result.checks.push_back({"baseline", e.message, local, {}});
        throw Error{"baseline failed: " + e.message};
      }
      result.checks.push_back({"baseline", "passed", local, {}});
      step("inline");
      InlineOptions io; if (options.profile) io.libraries = options.profile->libraries;
      io.deadline = deadline;
      TimingPhase inlining(options.timings,"inline");
      auto raw = take(inlineSources(command, take(buildIncludeSearch(command, local.probe.searchLists)), io));
      if (Clock::now() >= deadline) throw Error{"inline deadline exceeded"};
      inlining.stop();
      raw.keepOffsets = take(captureKeepOffsets(raw.text));
      auto rawChecked = strip(sourceModel(raw.text,raw.lineMap,raw.keepOffsets));
      if (Clock::now() >= deadline) throw Error{"raw rendering deadline exceeded"};
      const auto rawPath = work.path / "raw.cpp", flatPath = work.path / "flat.cpp";
      write(rawPath, rawChecked.text);
      step("raw checks");
      auto rawLocal = local;
      try {
        rawLocal = configuration(take(flatCommand(command, nullptr, command.compiler, false)), "local");
        if (speculate(rawLocal)) {
          // Preprocessing retains its existing scheduling, checks and record
          // order. Only the pure comparison moves into the raw build's slot;
          // resolution/selection consume raw, never these preprocessed bytes.
          prefetchPreprocessing(local,command.source,false,rawLocal,rawPath);
          auto left = preprocess(local,command.source,false), right = preprocess(rawLocal,rawPath,true);
          startBuild(rawGate,rawLocal,rawPath,true,"raw",[rawPath,bytes = rawChecked.text,phaseDeadline = deadline] {
            checkedBytes(rawPath,bytes);
            if (Clock::now() >= phaseDeadline) throw Error{"raw checks deadline exceeded"};
          },{},[this,left = std::move(left),right = std::move(right),mapper = originalFileMapper(raw)] {
            TimingPhase timing(options.timings,"raw preprocessed comparison");
            take(comparePreprocessed(left,right,mapper));
          });
        } else {
          compare(rawLocal, command.source, true, rawPath, raw, &local);
          auto rawProgram = build(rawLocal, rawPath, true,"raw");
          compareRuns(runs["baseline"],execute(rawLocal,rawProgram));
          checkedBytes(rawPath, rawChecked.text);
          if (Clock::now() >= deadline) throw Error{"raw checks deadline exceeded"};
        }
      } catch (const Error& e) {
        finishBaseline();
        work.keep = true; result.keptWork = work.path;
        result.checks.push_back({"raw", e.message, rawLocal, {}});
        throw Error{"raw failed: " + e.message + "; work files kept at " + pathToUtf8(work.path)};
      }
      // Baseline, raw, flat and the analysis worker each need a process slot.
      // With fewer than four jobs retain the original baseline join point.
      if (!speculate(rawLocal) || options.jobs < 4) finishBaseline();
      result.checks.push_back({"raw", "passed", rawLocal, {}});
      result.artifact = "raw"; result.bytes = rawChecked.text; result.assumptions = raw.assumptions;
      result.verification = targetEquivalent(rawLocal, options.profile, hostDependent(command)) ? "target" : "local";
      const auto rawRuntime = result.runtime;
      if (options.mergeOnly) result.diagnostic += "resolution disabled: --merge-only\n";
      else try {
        step("resolve conditions");
        ResolveOptions ro; ro.profile = options.profile; ro.deadline = deadline;
        ro.assumeLibraryMacroValues = options.assumeLibraryMacroValues;
        if (!options.profile) ro.requirements.dialect = local.probe.dialect.name;
        // No profile means no local predefined facts: preserve the D2d rule.
        TimingPhase resolving(options.timings,"resolution");
        result.resolution = take(resolveConditions(raw, command, evaluator, ro));
        resolving.stop();
        if (Clock::now() >= deadline) throw Error{"resolution deadline exceeded"};
        if (!result.resolution.disabledReasons.empty()) {
          std::string why = "resolution disabled";
          for (const auto& r : result.resolution.disabledReasons) why += ": " + r;
          throw Error{why};
        }
        auto publish = [&](ResolveResult resolution) {
          auto flatChecked = strip(sourceModel(resolution.text,resolution.lineMap,resolution.keepOffsets));
          resolution.text = std::move(flatChecked.text);
          resolution.lineMap = std::move(flatChecked.lineMap);
          resolution.keepOffsets = std::move(flatChecked.keepOffsets);
          if (Clock::now() >= deadline) throw Error{"flat rendering deadline exceeded"};
          write(flatPath, resolution.text);
          result.resolution = std::move(resolution);
        };
        publish(std::move(result.resolution));
        step("select configuration");
        TimingPhase selecting(options.timings,"configuration selection");
        std::vector<std::pair<std::filesystem::path, bool>> candidates;
        if (options.profile) for (const auto& compiler : options.profile->check) {
          auto found = resolveExecutable(pathFromUtf8(compiler), command.cwd);
          if (found.ok()) candidates.emplace_back(found.value(), true);
          else result.diagnostic += "check compiler unavailable: " + compiler + '\n';
        }
        candidates.emplace_back(command.compiler, false);
        auto checkFlat = [&](const Configuration& c, const ResolveResult& observed) {
          selecting.stop();
          step("flat checks");
          try {
            const auto preparation = Clock::now();
            // Speculative launch/capture overhead is not flat-check work.
            if (startAnalysis(c,raw)) deadline += Clock::now() - preparation;
            compare(c, rawPath, false, flatPath, raw);
            if (!options.samples.empty()) runs["original flat configuration"] = execute(c,build(c,command.source,false,"original-flat"));
            // Keep raw authoritative even if flat preprocessing failed first.
            // Serially the raw build ran in its own step: its wait does not
            // consume this step's budget.
            if (!speculate(c) || options.jobs < 3) {
              const auto rawWait = Clock::now();
              if (!finishRaw()) return;
              deadline += Clock::now() - rawWait;
            }
            if (speculate(c)) {
              startBuild(flatGate,c,flatPath,true,"flat",
                  [rawPath,flatPath,rawBytes = rawChecked.text,flatBytes = result.resolution.text,phaseDeadline = deadline] {
                    checkedBytes(rawPath,rawBytes); checkedBytes(flatPath,flatBytes);
                    if (Clock::now() >= phaseDeadline) throw Error{"flat checks deadline exceeded"};
                  },observed.decisions);
            } else {
              const auto flatProgram = build(c,flatPath,true,"flat");
              runs["flat"] = execute(c,flatProgram);
              compareRuns(runs["original flat configuration"],runs["flat"]);
              checkedBytes(rawPath, rawChecked.text); checkedBytes(flatPath, result.resolution.text);
              if (Clock::now() >= deadline) throw Error{"flat checks deadline exceeded"};
            }
            result.checks.push_back({"flat", "passed", c, observed.decisions});
            result.artifact = "flat"; result.bytes = result.resolution.text; flatConfiguration = c;
            for (const auto& d : result.resolution.decisions) if (d.decision == Decision::trueValue || d.decision == Decision::falseValue) {
              if (options.profile && (d.requirements.integers || d.requirements.dialect)) result.assumptions.insert("A4");
              for (const auto& u : d.external) {
                for (const auto origin : u.fact.provenance) {
                  if (origin == FactOrigin::a3) result.assumptions.insert("A3");
                  if (origin == FactOrigin::a5) result.assumptions.insert("A5");
                  if (origin == FactOrigin::library) result.assumptions.insert("A9");
                }
                if (options.profile && !u.fact.provenance.empty()) result.assumptions.insert("A4");
              }
              if (std::any_of(raw.systemIncludes.begin(), raw.systemIncludes.end(), [](const auto& i) { return i.standard; })) {
                result.assumptions.insert("A1"); result.assumptions.insert("A2");
              }
            }
            result.verification = targetEquivalent(c, options.profile, hostDependent(command)) ? "target" : "local";
          } catch (const Error& e) {
            discardAnalysis();
            result.checks.push_back({"flat", e.message, c, observed.decisions});
            result.diagnostic += "flat rejected: " + e.message + "; using raw\n";
          } catch (...) {
            discardAnalysis();
            throw;
          }
        };
        bool selected = false;
        std::vector<std::pair<Configuration, ResolveResult>> disagreeing;
        for (const auto& [compiler, check] : candidates) {
          if (Clock::now() >= deadline) { result.diagnostic += "configuration selection deadline exceeded\n"; break; }
          try {
            auto c = configuration(take(flatCommand(command, options.profile, compiler, check)), check ? "check" : "local");
            if (check && !compatibleProfileTriple(options.profile->triple, c.probe.triple)) {
              const auto why = "check compiler skipped: " + pathToUtf8(compiler) + ": target triple " +
                  c.probe.triple + " is incompatible with judge target " + options.profile->triple;
              result.diagnostic += why + '\n';
              result.checks.push_back({"flat", why, c, {}});
              continue;
            }
            changes(c);
            ResolveResult observed;
            auto satisfied = take(satisfies(c, raw, command, result.resolution, evaluator, deadline, &observed,
                                            options.assumeLibraryMacroValues));
            if (Clock::now() >= deadline) throw Error{"configuration satisfaction deadline exceeded"};
            if (!satisfied) {
              result.checks.push_back({"flat", "configuration does not satisfy resolution", c, observed.decisions});
              disagreeing.emplace_back(std::move(c), std::move(observed)); continue;
            }
            selected = true;
            checkFlat(c, observed);
            break; // The first satisfying configuration is authoritative, even on failure.
          } catch (const Error& e) { result.diagnostic += "configuration " + pathToUtf8(compiler) + ": " + e.message + '\n'; }
        }
        // Only when nothing satisfies as is: keep exactly the conditionals a
        // candidate disagrees with unknown, so its own compiler evaluates them
        // (docs/reviews/2026-11-18-cross-host-demotion.md).
        for (const auto& [c, observed] : disagreeing) {
          if (selected) break;
          if (Clock::now() >= deadline) { result.diagnostic += "demotion deadline exceeded\n"; break; }
          auto demotion = ro; demotion.deadline = deadline;
          std::vector<ResolutionDecision> demoted;
          auto demotedResolution = demoteDisagreements(raw, command, evaluator, demotion, result.resolution, observed, &demoted);
          if (!demotedResolution.ok()) {
            result.diagnostic += "configuration " + pathToUtf8(c.command.compiler) + ": no demotion: " + demotedResolution.error().message + '\n';
            continue;
          }
          publish(std::move(demotedResolution.value()));
          for (const auto& d : demoted) {
            result.diagnostic += "flat: demoted ";
            if (d.original) result.diagnostic += d.original->file + ':' + std::to_string(d.original->line);
            else result.diagnostic += "<generated>:" + std::to_string(d.rawLine);
            result.diagnostic += " (#" + d.directive + "): " + c.kind + " configuration disagrees\n";
          }
          selected = true;
          checkFlat(c, observed);
          break;
        }
        if (!selected) throw Error{"no configuration satisfies resolution; using raw"};
      } catch (const Error& e) { result.diagnostic += e.message + '\n'; }
      if (result.artifact != "flat" && !finishRaw()) throw *rawFailure;
      if (result.artifact == "raw") result.runtime = rawRuntime;
      if (result.artifact == "flat") prune(raw);
      finishFlat();
      if (result.artifact == "raw" && !options.keep.empty()) throw Error{"--keep " + options.keep.front() + ": requires a checked flat configuration"};
      if ((options.noLineMarkers || options.squeezeBlankLines || options.compactWhitespace || options.shortenNames) && result.lineMarkers.empty())
        keepMarkers(result.pruningModel ? "no checked pruned artifact" : "no parse");
      if (squeezing() && result.squeezeBlankLines.empty())
        keepBlankLines(result.lineMarkers.starts_with("kept: ") ? result.lineMarkers.substr(6) : "no checked pruned artifact");
      if ((options.compactWhitespace || options.shortenNames) && result.compactWhitespace.empty())
        keepWhitespace(result.lineMarkers.starts_with("kept: ") ? result.lineMarkers.substr(6) : "no checked pruned artifact");
      if (options.shortenNames && result.shortenNames.empty()) {
        if (result.pruningModel && result.pruningModel->shorteningRefused.starts_with("observable names:"))
          keepShortenNames(result.pruningModel->shorteningRefused);
        else keepShortenNames(result.compactWhitespace.starts_with("kept: ") ? result.compactWhitespace.substr(6) : "no checked compact artifact");
      }
      if (result.verification == "target") result.assumptions.insert("A4");
      result.exitCode = options.strict && (result.artifact != "pruned" || result.verification != "target") ? 3 : 0;
      result.resultLine = "distill: wrote " + result.artifact + " (" + result.verification + "), runtime " + result.runtime;
    } catch (const Error& e) {
      fail(e);
    } catch (...) {
      // A successor's non-Error exception (of any type, e.g. from a supplied
      // evaluator) must not hide an earlier gate's failure (baseline > raw),
      // which serially would have stopped first.
      std::optional<Error> gate;
      try {
        finishBaseline();
        if (!finishRaw()) gate = *rawFailure;
      } catch (const Error& baselineError) { gate = baselineError; }
      if (!gate) { discardAnalysis(); if (flatGate.build.valid()) flatGate.build.wait(); throw; }
      fail(*gate);
    }
    discardAnalysis();
    if (!options.assumeInstantiationEffects && (!result.pruningModel || !result.retention))
      result.diagnostic += "pruning assumption disabled: A11 instantiation-effects (--no-assume=instantiation-effects)\n";
    if (!options.assumeLibrarySpelledMembers && (!result.pruningModel || !result.retention))
      result.diagnostic += "pruning assumption disabled: A12 library-spelled-members (--no-assume=library-spelled-members)\n";
    if (!options.assumeUnspelledFunctions && (!result.pruningModel || !result.retention))
      result.diagnostic += "pruning assumption disabled: D3f unspelled-functions (--no-assume=unspelled-functions)\n";
    if (!options.assumeIdempotentStandardHeaders && (!result.pruningModel || !result.retention))
      result.diagnostic += "pruning policy disabled: idempotent-standard-headers (--no-assume=idempotent-standard-headers)\n";
    if (!options.assumeUnobservedGuardMacros && (!result.pruningModel || !result.retention))
      result.diagnostic += "pruning assumption disabled: A14 unobserved-guard-macros (--no-assume=unobserved-guard-macros)\n";
    if (!options.assumeLibrarySpelledNames)
      result.diagnostic += "shorten-names assumption disabled: A15 library-spelled-names (--no-assume=library-spelled-names)\n";
    if (!options.assumeLibraryMacroValues)
      result.diagnostic += "resolution assumption disabled: A9 library-macro-values (--no-assume=library-macro-values); __cpp_lib_* facts retained\n";
    if (options.cacheDirectory && result.pruningCache == "disabled") result.pruningCache = "not stored: analysis not run";
    result.report = renderReport(result, command, options.profile);
    return std::move(result);
  }
};
} // namespace
Result<std::vector<RunSample>> collectRunSamples(const std::vector<std::string>& paths,
                                                const std::filesystem::path& cwd) {
  try {
    std::vector<RunSample> samples;
    for (const auto& name : paths) {
      const auto path = cwd / pathFromUtf8(name);
      if (std::filesystem::is_regular_file(path)) samples.push_back({name,path});
      else if (std::filesystem::is_directory(path)) {
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(path))
          if (entry.is_regular_file() && entry.path().extension() == ".in") files.push_back(entry.path());
        std::sort(files.begin(),files.end());
        if (files.empty()) return Error{"--verify-run " + name + ": directory has no *.in samples"};
        for (const auto& file : files) samples.push_back({pathToUtf8(pathFromUtf8(name) / file.filename()),file});
      } else return Error{"--verify-run " + name + ": not a sample file or directory"};
    }
    return samples;
  } catch (const std::exception& e) { return Error{std::string("--verify-run: ") + e.what()}; }
}
Result<PipelineResult> distillProgram(const CompileCommand& command, const DistillOptions& options,
                                    ConditionEvaluator& evaluator, ProcessRunner runner) {
  try {
    auto result = Pipeline(command, options, evaluator, std::move(runner)).run();
    if (options.timings) {
      options.timings->closeStep();
      for (const auto& record : result.processes) options.timings->retain(record.timing);
      for (const auto id : result.unreportedTimings) options.timings->retain(id);
    }
    return result;
  }
  catch (const Error& e) { return e; }
  catch (const std::exception& e) { return Error{std::string("pipeline: ") + e.what()}; }
}
Result<PipelineResult> distillNoPrune(const CompileCommand& command, const DistillOptions& options,
                                    ConditionEvaluator& evaluator, ProcessRunner runner) {
  auto o = options; o.noPrune = true;
  return distillProgram(command,o,evaluator,std::move(runner));
}
} // namespace distill
