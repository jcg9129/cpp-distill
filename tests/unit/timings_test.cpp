// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "rendezvous.h"
#include "evaluate.h"
#include "core/command/options.h"
#include "core/pipeline/pipeline.h"
#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iomanip>
#include <sstream>

using namespace distill;
namespace {
template<class T> T take(Result<T> r) { if (!r.ok()) throw std::runtime_error(r.error().message); return std::move(r.value()); }
struct Environment {
  const char* name;
  std::optional<std::string> before;
  explicit Environment(const char* n) : name(n) { if (const char* v = std::getenv(n)) before = v; }
  void set(const char* value) {
#ifdef _WIN32
    CHECK_EQ(_putenv_s(name,value ? value : ""),0);
#else
    CHECK_EQ(value ? setenv(name,value,1) : unsetenv(name),0);
#endif
  }
  ~Environment() { set(before ? before->c_str() : nullptr); }
};
std::vector<std::string> lines(const std::string& bytes) {
  std::istringstream input(bytes); std::vector<std::string> result;
  for (std::string line; std::getline(input,line);) result.push_back(std::move(line));
  return result;
}
double number(const std::string& row, const std::string& key) {
  const auto pos = row.find('"' + key + "\":");
  if (pos == row.npos) throw std::runtime_error("missing trace field: " + key);
  return std::stod(row.substr(pos+key.size()+3));
}
struct FakePipeline {
  test::TempDirectory temp;
  struct Evaluator : ConditionEvaluator {
    Result<bool> evaluate(const ConditionInput&) override { throw std::runtime_error("unexpected condition"); }
  } evaluator;
  CompileCommand command;
  DistillOptions options;
  std::mutex mutex;
  std::vector<ProcessSpec> executed;
  test::Rendezvous overlap{2,std::chrono::milliseconds(2000)};
  std::string fault;
  Timings::Clock::time_point workerEntered{}, workerLeft{};
  FakePipeline() {
    temp.write("main.cpp","int main(){}\n");
    command = take(parseCompileCommand({pathToUtf8(test::helper),"-std=gnu++20","main.cpp"},temp.path));
    options.jobs = 1; options.temporaryRoot = temp.path;
    options.pruningWorker = temp.path / "fake-worker";
  }
  PipelineResult run() {
    return take(distillProgram(command,options,evaluator,[&](const ProcessSpec& spec) -> Result<ProcessResult> {
      { std::lock_guard lock(mutex); executed.push_back(spec); }
      ProcessResult r; r.exitCode = 0;
      auto has = [&](std::string_view word) { return std::find(spec.argv.begin(),spec.argv.end(),word) != spec.argv.end(); };
      if (has("--internal-prune")) {
        workerEntered = Timings::Clock::now();
        if (fault == "baseline") overlap.arriveAndWait();
        if (fault == "worker timeout") { r.exitCode = 9; r.timedOut = true; return r; }
        auto model = take(parsePruningModel(test::read(pathFromUtf8(spec.argv[2]))));
        r.stdoutText = take(serializePruningModel(model));
        if (has("--timings")) {
          std::ofstream out(pathFromUtf8(spec.argv.back()));
          out << "\"fake analysis\" 0 0 \"worker-thread\"\nmalformed\n";
        }
        workerLeft = Timings::Clock::now();
      } else if (has("-v")) r.stderrText = test::fixture("gcc15-search.txt");
      else if (has("-dumpmachine")) r.stdoutText = "x86_64-linux-gnu\n";
      else if (has("-dM")) r.stdoutText = test::fixture("gcc15-macros.txt");
      else if (has("-P") || has("-dD")) { /* Empty special/startup probe. */ }
      else if (has("-E")) r.stdoutText = "int main(){}\n";
      else {
        const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
        if (output == spec.argv.end() || output+1 == spec.argv.end()) throw std::runtime_error("unexpected fake process");
        const auto path = pathFromUtf8(*(output+1));
        { std::ofstream out(path); out << "fake executable"; }
        if (path.filename() == "baseline.exe" && fault == "baseline") {
          overlap.arriveAndWait(); r.exitCode = 7;
        }
        if (path.filename() == "pruned.exe" && fault == "pruned") r.exitCode = 8;
        if (path.filename() == "baseline.exe" && fault == "throw") throw std::runtime_error("fake runner threw");
      }
      return r;
    }));
  }
};
std::string normalize(std::string text) {
  // Each run creates fresh work/probe/worker directories, even without timing.
  for (const auto* prefix : {".distill-work-",".distill-probe-",".distill-prune-"}) {
    for (std::size_t p = 0; (p = text.find(prefix,p)) != text.npos;) {
      const auto begin = p + std::char_traits<char>::length(prefix);
      auto end = text.find_first_not_of("0123456789-",begin);
      if (end == text.npos) end = text.size();
      text.replace(begin,end-begin,"ID"); p = begin+2;
    }
  }
  return text;
}
}
TEST(timings_cli_selection) {
  Environment env("DISTILL_TIMINGS"); env.set(nullptr);
  CHECK(!take(parseDistillOptions({"main.cpp"})).timings);
  env.set("environment.jsonl");
  CHECK_EQ(*take(parseDistillOptions({"main.cpp"})).timings,"environment.jsonl");
  CHECK_EQ(*take(parseDistillOptions({"--timings","flag.jsonl","main.cpp"})).timings,"flag.jsonl");
  CHECK(!parseDistillOptions({"--timings"}).ok());
  CHECK(!parseDistillOptions({"--timings","","main.cpp"}).ok());
  CHECK(distillHelp().find("--timings") != std::string::npos);
}
TEST(timings_fake_runner_events_and_disabled_equivalence) {
  for (const bool cached : {false,true}) {
    FakePipeline f;
    if (cached) f.options.cacheDirectory = f.temp.path / "cache";
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view step) { progress.emplace_back(step); };
    const auto disabled = f.run();
    const auto disabledProgress = progress; progress.clear();
    CHECK_EQ(disabled.exitCode,0); CHECK_EQ(disabled.artifact,"pruned");
    const auto firstExecuted = f.executed;
    for (const auto& p : disabled.processes) CHECK_EQ(p.timing,0u);
    Timings trace; f.options.timings = &trace; f.executed.clear();
    const auto enabled = f.run();
    CHECK_EQ(progress,disabledProgress);
    CHECK_EQ(enabled.exitCode,disabled.exitCode); CHECK_EQ(enabled.bytes,disabled.bytes);
    CHECK_EQ(enabled.diagnostic,disabled.diagnostic); CHECK_EQ(enabled.resultLine,disabled.resultLine);
    CHECK_EQ(enabled.processes.size(),disabled.processes.size());
    CHECK_EQ(f.executed.size(),firstExecuted.size());
    auto report = enabled.report;
    const std::string timingArg = " \"--timings\" ";
    for (std::size_t pos = 0; (pos = report.find(timingArg,pos)) != report.npos;) {
      std::istringstream arg(report.substr(pos+timingArg.size())); std::string sidecar;
      arg >> std::quoted(sidecar);
      if (!arg) throw std::runtime_error("malformed worker argv in report");
      const auto count = arg.tellg() == std::streampos(-1) ? report.size()-pos-timingArg.size() : std::size_t(arg.tellg());
      report.erase(pos,timingArg.size()+count);
    }
    CHECK_EQ(normalize(report),normalize(disabled.report));
    for (std::size_t i = 0; i < enabled.processes.size(); ++i) {
      const auto& a = disabled.processes[i]; const auto& b = enabled.processes[i];
      CHECK_EQ(a.step,b.step); CHECK_EQ(a.reusedProbe,b.reusedProbe);
      auto argv = b.spec.argv;
      if (argv.size() >= 3 && argv[1] == "--internal-prune") {
        CHECK_EQ(argv[argv.size()-2],"--timings"); CHECK_EQ(argv.back(),argv[2]+".timings");
        argv.resize(argv.size()-2);
      }
      CHECK_EQ(normalize(test::show(a.spec.argv)),normalize(test::show(argv)));
    }
    CHECK(trace.write(f.temp.path / "trace"));
    const auto rows = lines(test::read(f.temp.path / "trace"));
    std::size_t processes = 0; double last = 0;
    std::set<std::string> kinds;
    for (const auto& row : rows) {
      const auto start = number(row,"start"), end = number(row,"end");
      CHECK(start >= last); CHECK(end >= start); last = start;
      if (row.find("\"kind\":\"process\"") != row.npos) {
        ++processes; CHECK(row.find("\"discarded\":false") != row.npos);
        CHECK(row.find("\"speculative\":false") != row.npos);
      }
      for (const auto* kind : {"step","process","phase","worker-phase"})
        if (row.find(std::string("\"kind\":\"")+kind+'"') != row.npos) kinds.insert(kind);
    }
    CHECK_EQ(processes,f.executed.size()); CHECK_EQ(kinds.size(),4u);
    CHECK(test::read(f.temp.path / "trace").find("fake analysis") != std::string::npos);
    // Reused probes are report records, never additional executions.
    CHECK(enabled.processes.size() > processes);
  }
}

TEST(pipeline_jobs_timings_discarded_processes_keep_execution_times) {
  FakePipeline f; f.options.jobs = 4; f.fault = "baseline";
  const auto origin = Timings::Clock::now();
  Timings trace(origin); f.options.timings = &trace;
  const auto result = f.run(); CHECK_EQ(result.exitCode,1); CHECK(f.overlap.completed());
  CHECK(trace.write(f.temp.path / "failure.jsonl"));
  const auto rows = lines(test::read(f.temp.path / "failure.jsonl"));
  std::size_t count = 0; bool discardedWorker = false, baselineFailure = false;
  double workerStart = -1;
  for (const auto& row : rows) {
    if (row.find("\"kind\":\"process\"") != row.npos) {
      ++count;
      if (row.find("\"role\":\"worker\"") != row.npos) {
        CHECK(row.find("\"speculative\":true") != row.npos);
        CHECK(row.find("\"discarded\":true") != row.npos);
        discardedWorker = true; workerStart = number(row,"start");
        CHECK((workerStart <= std::chrono::duration<double,std::milli>(f.workerEntered-origin).count()));
        CHECK((number(row,"end") >= std::chrono::duration<double,std::milli>(f.workerLeft-origin).count()));
      }
      if (row.find("\"role\":\"baseline build\"") != row.npos) {
        CHECK_EQ(number(row,"exit"),7); CHECK(row.find("\"discarded\":false") != row.npos); baselineFailure = true;
      }
    }
  }
  CHECK_EQ(count,f.executed.size()); CHECK(discardedWorker); CHECK(baselineFailure);
  CHECK(workerStart >= 0);
  CHECK(result.processes.size() < count);
}
TEST(pipeline_jobs_timings_accepted_and_discarded_rendering_attempts) {
  for (const bool rejected : {false,true}) {
    FakePipeline f; f.options.jobs = 4; f.options.shortenNames = true;
    if (rejected) f.fault = "pruned";
    Timings trace; f.options.timings = &trace;
    const auto result = f.run(); CHECK_EQ(result.exitCode,0);
    CHECK_EQ(result.artifact,rejected ? "flat" : "pruned");
    CHECK(trace.write(f.temp.path / "trace"));
    bool acceptedAnalysis = false, descendantWorker = false;
    std::size_t count = 0;
    for (const auto& row : lines(test::read(f.temp.path / "trace"))) {
      if (row.find("\"kind\":\"process\"") == row.npos) continue;
      ++count;
      if (row.find("\"role\":\"worker\"") == row.npos) continue;
      if (row.find("\"step\":\"pruning analysis\"") != row.npos) {
        CHECK(row.find("\"speculative\":true") != row.npos);
        CHECK(row.find("\"discarded\":false") != row.npos); acceptedAnalysis = true;
      }
      if (row.find("\"step\":\"shorten-names checks\"") != row.npos) {
        CHECK(row.find("\"speculative\":true") != row.npos);
        CHECK(row.find(rejected ? "\"discarded\":true" : "\"discarded\":false") != row.npos);
        descendantWorker = true;
      }
    }
    CHECK(acceptedAnalysis); CHECK(descendantWorker); CHECK_EQ(count,f.executed.size());
  }
}
TEST(timings_timeout_exception_and_unwritable_file) {
  for (const auto* fault : {"worker timeout","throw"}) {
    FakePipeline f; f.fault = fault; Timings trace; f.options.timings = &trace;
    const auto result = f.run();
    const auto status = result.exitCode;
    CHECK(trace.write(f.temp.path / "trace"));
    const auto bytes = test::read(f.temp.path / "trace");
    if (f.fault == "worker timeout") CHECK(bytes.find("\"timedOut\":true") != bytes.npos);
    else { CHECK_EQ(status,1); CHECK(bytes.find("\"exit\":-1") != bytes.npos); }
    CHECK(!trace.write(f.temp.path)); // A directory is unwritable as a file, also as root.
    CHECK_EQ(result.exitCode,status);
  }
}
TEST(timings_thread_safety_and_json_escaping) {
  test::TempDirectory temp; Timings trace;
  std::vector<std::future<void>> workers;
  for (int i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async,[&] {
    for (int j = 0; j < 100; ++j) { TimingPhase phase(&trace,"quote\" slash\\ newline\n tab\t"); }
  }));
  for (auto& worker : workers) worker.get();
  CHECK(trace.write(temp.path / "trace"));
  const auto bytes = test::read(temp.path / "trace"); CHECK_EQ(lines(bytes).size(),400u);
  CHECK(bytes.find("quote\\\" slash\\\\ newline\\u000a tab\\u0009") != bytes.npos);
}
TEST(pipeline_jobs_timings_cli_failure_publication_and_aliases) {
  Environment env("DISTILL_TIMINGS"); env.set(nullptr);
  Environment cache("DISTILL_CACHE_DIR"); cache.set(nullptr);
  test::TempDirectory temp; temp.write("main.cpp","int main(){}\n");
  auto cli = test::helper.parent_path() /
#ifdef _WIN32
      "distill_timings_test_cli.exe";
#else
      "distill_timings_test_cli";
#endif
  auto compiler = test::helper;
  auto invoke = [&](std::vector<std::string> options, const std::string& source = "main.cpp") {
    ProcessSpec spec; spec.cwd = temp.path; spec.argv = {pathToUtf8(cli),"--merge-only","-j","1","-o","out.cpp","--report","report"};
    spec.argv.insert(spec.argv.end(),options.begin(),options.end());
    spec.argv.insert(spec.argv.end(),{pathToUtf8(compiler),source});
    // This helper refuses the compiler probe; exercise failure finalization
    // without depending on an installed compiler or LLVM.
    return take(runProcess(spec));
  };
  auto failed = invoke({"--timings","trace"}); CHECK_EQ(failed.exitCode,1);
  CHECK(test::read(temp.path / "trace").find("\"kind\":\"process\"") != std::string::npos);
  CHECK(std::filesystem::exists(temp.path / "report"));
  CHECK(!std::filesystem::exists(temp.path / "out.cpp"));
  const auto without = invoke({}); CHECK_EQ(without.exitCode,failed.exitCode);
  const auto unwritable = invoke({"--timings","."}); CHECK_EQ(unwritable.exitCode,failed.exitCode);
  CHECK(unwritable.stderrText.find("warning: cannot write timings") != std::string::npos);
  temp.write("not-directory","file");
  CHECK_EQ(invoke({"--timings","not-directory/trace"}).exitCode,failed.exitCode);
  const auto source = test::read(temp.path / "main.cpp");
  for (const auto* alias : {"main.cpp","./main.cpp","out.cpp","report"}) {
    const auto r = invoke({"--timings",alias}); CHECK_EQ(r.exitCode,1);
    CHECK(r.stderrText.find("timings must differ") != std::string::npos);
    CHECK_EQ(test::read(temp.path / "main.cpp"),source);
  }
  std::error_code ec;
  std::filesystem::create_hard_link(temp.path / "main.cpp",temp.path / "hard-link",ec);
  if (!ec) CHECK(invoke({"--timings","hard-link"}).stderrText.find("timings must differ") != std::string::npos);
  std::filesystem::create_symlink("main.cpp",temp.path / "symlink",ec);
  if (!ec) CHECK(invoke({"--timings","symlink"}).stderrText.find("timings must differ") != std::string::npos);
  env.set("environment-trace");
  CHECK_EQ(invoke({}).exitCode,1); CHECK(std::filesystem::exists(temp.path / "environment-trace"));
  std::filesystem::remove(temp.path / "environment-trace");
  CHECK_EQ(invoke({"--timings","flag-trace"}).exitCode,1);
  CHECK(std::filesystem::exists(temp.path / "flag-trace")); CHECK(!std::filesystem::exists(temp.path / "environment-trace"));
  env.set(nullptr);
  CHECK_EQ(invoke({"--timings","invalid-command","--no-prune"},"-c").exitCode,1);
  CHECK(std::filesystem::exists(temp.path / "invalid-command"));
  if (auto gcc = testing::testGcc()) {
    compiler = *gcc;
    const auto normal = invoke({}); CHECK_EQ(normal.exitCode,0);
    const auto bytes = test::read(temp.path / "out.cpp");
    const auto timed = invoke({"--timings","successful-trace"}); CHECK_EQ(timed.exitCode,normal.exitCode);
    CHECK_EQ(test::read(temp.path / "out.cpp"),bytes);
    CHECK_EQ(invoke({"--timings","."}).exitCode,normal.exitCode);
    CHECK_EQ(test::read(temp.path / "out.cpp"),bytes);
  }
}
