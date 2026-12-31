// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "rendezvous.h"
#include "core/pipeline/pipeline.h"
#include "core/render/render.h"
#include "core/validate/preprocess.h"
#include "evaluate.h"
#include "profile.h"
#include <algorithm>
#include <atomic>
#include <fstream>
#include <future>
#include <initializer_list>
#include <iomanip>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>

using namespace distill;
namespace {
// Compile/run combinations are costly with Homebrew/MinGW GCC. Keep each
// behaviour below on every platform; unit (linux) and unit (linux, fork) CI
// entries additionally exercise every source, fault and option combination.
template<class T> std::vector<T> equivalenceCases(std::initializer_list<T> representative,
                                               std::initializer_list<T> additional) {
  std::vector<T> cases(representative);
#ifdef DISTILL_TEST_EXHAUSTIVE_EQUIVALENCE
  cases.insert(cases.end(),additional.begin(),additional.end());
#else
  (void)additional;
#endif
  return cases;
}
template<class T> T take(Result<T> r) { if (!r.ok()) throw std::runtime_error(r.error().message); return std::move(r.value()); }
struct Fixture {
  test::TempDirectory temp;
  std::filesystem::path gcc;
  std::unique_ptr<ConditionEvaluator> evaluator;
  CompileCommand command;
  DistillOptions options;
  bool strippedKeepObserved = false;
  bool constantExpansionObserved = false;
  bool syntheticNative = false;
  std::map<std::string,std::string> built;
  std::function<void(const ProcessSpec&,bool)> observeProcess;
  std::string preprocessedSuffix;
  explicit Fixture(std::string text) {
    const auto compiler = testing::testGcc(); if (!compiler) throw test::Skip{"GCC unavailable"}; gcc = *compiler;
    temp.write("main.cpp",text); temp.write("sample.in","");
    evaluator = testing::testEvaluator(temp.path);
    command = take(parseCompileCommand({pathToUtf8(gcc),"-std=gnu++20","main.cpp"},temp.path));
    options.temporaryRoot = temp.path; options.samples = {{"empty sample",temp.path/"sample.in"}};
    // The runner intercepts this private protocol; no worker or LLVM is linked.
    options.pruningWorker = temp.path/"synthetic-worker";
  }
  PipelineResult run(std::string fault = {}) {
    built.clear();
    // A baseline fault can be paired with a speculative successor fault. The
    // serial run never reaches that successor; its outcome must still win.
    const auto separator = fault.find('+');
    const auto baselineFault = fault.starts_with("baseline-") ? fault.substr(0,separator) : std::string{};
    if (separator != fault.npos) fault.erase(0,separator + 1);
    std::mutex builtMutex;
    std::atomic<bool> retryRung = false;
    std::atomic<unsigned> workerCalls = 0, nativeCalls = 0;
    return take(distillProgram(command,options,*evaluator,[&](const ProcessSpec& spec) -> Result<ProcessResult> {
      struct Observation {
        const Fixture& fixture; const ProcessSpec& spec;
        ~Observation() { if (fixture.observeProcess) fixture.observeProcess(spec,false); }
      } observation{*this,spec};
      if (observeProcess) observeProcess(spec,true);
      if (std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) {
            return pathFromUtf8(arg).filename() == "baseline.exe";
          })) {
        if (baselineFault == "baseline-throw-error") throw Error{"failure"};
        if (baselineFault == "baseline-throw-standard") throw std::runtime_error("failure");
        if (baselineFault == "baseline-throw-unknown") throw 42;
      }
      for (const auto* stage : {"baseline", "raw", "flat", "pruned", "unmarked", "squeezed", "compact", "shortened"}) {
        const auto& stageFault = std::string_view(stage) == "baseline" ? baselineFault : fault;
        if (stageFault == std::string(stage) + "-build-throw" &&
            std::any_of(spec.argv.begin(),spec.argv.end(),[&](const auto& arg) {
              return pathFromUtf8(arg).filename() == std::string(stage) + ".exe";
            })) throw std::runtime_error("test-only build runner exception");
      }
      const bool preprocessing = std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end();
      const bool flatSource = std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) {
        return pathFromUtf8(arg).filename() == "flat.cpp";
      });
      if (fault == "flat-preprocess-throw" && preprocessing && flatSource)
        throw std::runtime_error("test-only flat preprocessing exception");
      const bool native = pathToUtf8(spec.cwd.filename()).starts_with(".distill-native-");
      if (native && fault == "native-throw") throw std::runtime_error("test-only native runner exception");
      if (native && (fault == "native-failure" || fault == "native-timeout" ||
          (fault == "native-timeout-once" && ++nativeCalls == 1))) {
        ProcessResult r; r.exitCode = 1; r.timedOut = fault != "native-failure";
        r.stderrText = "test-only native failure"; return r;
      }
      const bool cached = std::find(spec.argv.begin(),spec.argv.end(),"--cache-dir") != spec.argv.end();
      if (spec.argv.size() >= 3 && spec.argv[1] == "--internal-prune") {
        auto m = take(parsePruningModel(test::read(pathFromUtf8(spec.argv[2]))));
        // A cached worker reports its status in the sidecar next to its input.
        if (cached) { std::ofstream sidecar(pathFromUtf8(spec.argv[2] + ".cache-status")); sidecar << "hit"; }
        ++workerCalls;
        retryRung = !m.assumeDiscardedArms;
        if (fault == "worker-throw-unknown" || fault == "raw-compare-worker-unknown" || fault == "flat-build-worker-unknown" ||
            fault == "raw-build-worker-unknown") throw 42;
        if (fault == "worker-throw" || fault == "raw-build-worker-throw" ||
            (fault == "retry-worker-throw" && retryRung)) throw std::runtime_error("test-only worker exception");
        if (fault == "worker-error") return Error{"test-only worker error"};
        if (fault == "worker-failure" || fault == "worker-timeout" || fault == "worker-cap" ||
            (fault == "worker-timeout-once" && workerCalls == 1)) {
          ProcessResult r; r.exitCode = 1; r.timedOut = fault == "worker-timeout" || fault == "worker-timeout-once";
          r.stderrTruncated = fault == "worker-cap"; r.stderrText = "test-only worker failure"; return r;
        }
        if (fault.starts_with("retry-") && m.assumeDiscardedArms) {
          CHECK_EQ(m.discardedArmsGate,"applied");
          ConstexprArm arm; arm.ifOffset = m.text.find("if constexpr");
          arm.condition.begin = m.text.find("false",arm.ifOffset); arm.condition.end = arm.condition.begin + 5;
          arm.arm.begin = m.text.find('{',arm.ifOffset); arm.arm.end = m.text.find('}',arm.arm.begin) + 1;
          arm.wouldRemove = true; arm.instances = {0}; arm.instanceCount = 1; arm.reason = "test-only discarded arm";
          m.constexprArms.push_back(arm);
        }
        if (fault.starts_with("retry-") && retryRung) {
          CHECK(!m.assumeUninstantiatedBodies); CHECK(!m.assumeArityDeadGuides);
          CHECK(!m.assumeConstrainedOutMembers); CHECK(!m.assumeDiscardedArms);
        }
        if (m.shortenNames) m.libraryMemberNamesComputed = fault != "shortenNames-library";
        CHECK_EQ(m.assumeIdempotentStandardHeaders,options.assumeIdempotentStandardHeaders);
        CHECK_EQ(m.assumeUnobservedGuardMacros,options.assumeUnobservedGuardMacros);
        {
          std::lock_guard lock(builtMutex);
          if (built.contains("compact")) CHECK_EQ(m.text,built.at("compact"));
        }
        if (fault == "uint64") {
          // Model the real compiler-builtin expansion behind UINT64_C. This
          // must reach retention's predefined-macro judge-fact comparison.
          const auto probe = take(probeCompiler(gcc, command, {true, {}, temp.path}));
          PruneMacroExpansion expansion;
          expansion.offset = m.text.find("UINT64_C(");
          CHECK(expansion.offset != m.text.npos);
          expansion.name = "__UINT64_C"; expansion.predefined = true; expansion.paste = true;
          expansion.parse = {MacroState::known, probe.macros.at(expansion.name), {FactOrigin::compilerBuiltin}};
          expansion.judge = m.judgeInitial.at(expansion.name);
          m.expansions.push_back(expansion); constantExpansionObserved = true;
        }
        auto add = [&](std::string name,std::string_view prefix,std::string_view end) {
          auto begin = m.text.find(prefix); if (begin == m.text.npos) return;
          auto stop = m.text.find(end,begin); if (stop == m.text.npos) throw std::runtime_error("synthetic range missing end");
          stop += end.size();
          PruneFamily f; f.label = name; f.names = {name}; f.callableNames = {name}; f.ranges = {{begin,stop}};
          m.families.push_back(f);
        };
        add("unused","int unused", "}"); add("preserve","int preserve", "}");
        add("chosen","int chosen", "}"); add("call","template<class T>","return 0;}");
        add("main","int main", "}");
        for (auto offset : m.keepOffsets) {
          CHECK(m.text.substr(offset).starts_with("int preserve"));
          CHECK(m.text.find("distill: keep") == m.text.npos); strippedKeepObserved = true;
          for (FamilyId id = 0; id < m.families.size(); ++id) for (auto r : m.families[id].ranges)
            if (r.begin <= offset && offset < r.end) m.annotations.push_back({offset,id});
        }
        if (fault == "disabled") m.disabledReasons.push_back("test-only extraction refusal at main.cpp:1");
        // Model the worker's --no-line-markers observations (rules 1 and 3).
        if (fault == "position") m.positionUses.push_back({m.text.find("__LINE__"),"__LINE__ expanded"});
        if (fault == "default") m.positionUses.push_back({m.text.find("where()"),"call-site default argument with a source position"});
        if (fault == "expansion") {
          PruneMacroExpansion expansion; expansion.offset = m.text.find("__LINE__"); expansion.name = "__LINE__";
          m.expansions.push_back(expansion);
        }
        if (fault == "render") {
          auto& range = m.families.front().ranges.front(); ++range.begin; // Split 'int'.
        }
        ProcessResult r; r.exitCode = 0; r.stdoutText = take(serializePruningModel(m)); return r;
      }
      {
        std::lock_guard lock(builtMutex);
        for (const auto& arg : spec.argv) {
          const auto p = pathFromUtf8(arg);
          if (p.filename() == "raw.cpp" || p.filename() == "flat.cpp" || p.filename() == "pruned.cpp" || p.filename() == "unmarked.cpp" || p.filename() == "squeezed.cpp" || p.filename() == "compact.cpp" || p.filename() == "shortened.cpp")
            built[pathToUtf8(p.stem())] = test::read(p);
        }
      }
      auto result = runProcess(spec);
      if (result.ok() && syntheticNative) {
        // Exercise the audited gate on every host, using real compilation but
        // a synthetic x86-64 GCC 15.2 probe identity. This TU has no headers or
        // target queries; no claim about the host's native inventory is made.
        if (std::find(spec.argv.begin(),spec.argv.end(),"-dumpmachine") != spec.argv.end())
          result.value().stdoutText = "x86_64-linux-gnu\n";
        if (std::find(spec.argv.begin(),spec.argv.end(),"-dM") != spec.argv.end()) {
          auto& macros = result.value().stdoutText;
          for (const auto& [name,value] : std::map<std::string,std::string>{{"__GNUC__","15"},{"__GNUC_MINOR__","2"},{"__GNUC_PATCHLEVEL__","0"}})
            macros = std::regex_replace(macros,std::regex("#define " + name + " [^\n]*"),"#define " + name + " " + value);
          if (macros.find("#define __x86_64__ ") == macros.npos) macros += "#define __x86_64__ 1\n";
        }
      }
      if (result.ok() && fault == "flat-compare" && preprocessing && flatSource)
        result.value().stdoutText += "int test_only_flat_mismatch;\n";
      if (result.ok() && preprocessing) {
        const auto source = [&](std::string_view name) {
          return std::any_of(spec.argv.begin(),spec.argv.end(),[&](const auto& arg) {
            return pathFromUtf8(arg).filename() == name;
          });
        };
        if (source("main.cpp") || source("raw.cpp") || source("flat.cpp") || source("pruned.cpp"))
          result.value().stdoutText += preprocessedSuffix;
        if (fault.starts_with("raw-compare") && source("raw.cpp"))
          result.value().stdoutText += "int test_only_raw_mismatch;\n";
      }
      if (result.ok() && fault.starts_with("retry-") && !retryRung &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "pruned.exe"; })) {
        result.value().exitCode = 1; result.value().stderrText = "test-only first-rung build failure";
      }
      for (const auto* stage : {"baseline", "raw", "flat", "pruned", "unmarked", "squeezed", "compact", "shortened"}) {
        const auto& stageFault = std::string_view(stage) == "baseline" ? baselineFault : fault;
        const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
        if (!result.ok() || output == spec.argv.end() || output + 1 == spec.argv.end()) continue;
        const auto program = pathFromUtf8(*(output + 1));
        if (program.filename() != std::string(stage) + ".exe") continue;
        if (fault == std::string(stage) + "-build" && (std::string_view(stage) == "pruned" || std::string_view(stage) == "squeezed" || std::string_view(stage) == "shortened")) {
          result.value().exitCode = 1; result.value().stderrText = "test-only build failure";
        }
        const bool rendering = std::string_view(stage) == "unmarked" || std::string_view(stage) == "squeezed" || std::string_view(stage) == "compact" || std::string_view(stage) == "shortened";
        if (rendering && fault == "rendering-timeouts") result.value().timedOut = true;
        if (rendering && fault == "rendering-caps") result.value().stdoutTruncated = true;
        if (stageFault == std::string(stage) + "-build-timeout") result.value().timedOut = true;
        if (stageFault == std::string(stage) + "-build-cap") result.value().stderrTruncated = true;
        if (stageFault == std::string(stage) + "-build-no-output") std::filesystem::remove(program);
      }
      const auto program = pathFromUtf8(spec.argv.front()).filename();
      if (result.ok() && std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end()) {
        const std::map<std::string,std::string> failures{{"raw-preprocess","raw.cpp"}, {"flat-preprocess","flat.cpp"},
            {"unmarked-preprocess","unmarked.cpp"}, {"squeezed-preprocess","squeezed.cpp"}, {"compact-preprocess","compact.cpp"},
            {"raw-build-and-flat-preprocess","flat.cpp"}};
        const auto failed = failures.find(fault);
        if (failed != failures.end() && std::any_of(spec.argv.begin(),spec.argv.end(),[&](const auto& arg) {
              return pathFromUtf8(arg).filename() == failed->second;
            })) { result.value().exitCode = 1; result.value().stderrText = "test-only preprocessing failure"; }
        if (fault == "probe-search" && std::find(spec.argv.begin(),spec.argv.end(),"-v") != spec.argv.end())
          result.value().stderrText = "malformed search list";
        if (fault == "probe-macros" && std::find(spec.argv.begin(),spec.argv.end(),"-dM") != spec.argv.end())
          result.value().stdoutText = "#define INVALID(\n";
      }
      if (result.ok() && fault == "probe-timeout" && std::find(spec.argv.begin(),spec.argv.end(),"-dumpmachine") != spec.argv.end())
        result.value().timedOut = true;
      if (result.ok() && (baselineFault == "baseline-build" || fault == "both-build") &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[&](const auto& arg) {
            const auto name = pathFromUtf8(arg).filename();
            return name == "baseline.exe" || (fault == "both-build" && name == "raw.exe");
          })) {
        result.value().exitCode = 1; result.value().stderrText = "test-only build failure";
      }
      if (result.ok() && fault == "cross" && std::find(spec.argv.begin(),spec.argv.end(),"-dumpmachine") != spec.argv.end())
        result.value().stdoutText = "unrunnable-distill-test-target\n";
      if (result.ok() && spec.argv.size() == 1) {
        if (fault == "stderr") result.value().stderrText = pathToUtf8(program);
        if ((fault == "raw-stdout" && program == "raw.exe") || (fault == "flat-stdout" && program == "flat.exe") ||
            (fault == "unmarked-stdout" && program == "unmarked.exe") || (fault == "squeezed-stdout" && program == "squeezed.exe") || (fault == "compact-stdout" && program == "compact.exe") || (fault == "shortenNames-stdout" && program == "shortened.exe"))
          result.value().stdoutText = "different sample output";
        if (fault == "raw-exit" && program == "raw.exe") ++result.value().exitCode;
        if (fault == "raw-timeout" && program == "raw.exe") result.value().timedOut = true;
        if (fault == "raw-cap" && program == "raw.exe") result.value().stdoutTruncated = true;
      }
      if (result.ok() && std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "compact.cpp"; }) && fault == "compact-tokens")
        result.value().stdoutText += "int corrupt;\n";
      if (result.ok() && preprocessing && fault == "squeezed-tokens" &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "squeezed.cpp"; }))
        result.value().stdoutText += "int corrupt;\n";
      const bool renderingBuilds = fault == "rendering-builds";
      const bool laterBuilds = renderingBuilds || fault == "compact-and-shortened-build";
      if (result.ok() && (fault == "compact-build" || laterBuilds) && std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "compact.cpp"; }) &&
          std::find(spec.argv.begin(),spec.argv.end(),"-E") == spec.argv.end() && spec.argv.size() > 1)
        result.value().exitCode = 1;
      if (result.ok() && (fault == "unmarked-build" || renderingBuilds) && std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "unmarked.cpp"; }) &&
          std::find(spec.argv.begin(),spec.argv.end(),"-E") == spec.argv.end() && spec.argv.size() > 1)
        result.value().exitCode = 1;
      if (result.ok() && (fault == "raw-build" || fault == "raw-build-and-flat-preprocess" || fault == "raw-build-worker-throw" || fault == "raw-build-worker-unknown") && std::find(spec.argv.begin(),spec.argv.end(),"-E") == spec.argv.end() &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "raw.cpp"; })) {
        result.value().exitCode = 1; result.value().stderrText = "test-only raw build failure";
      }
      if (result.ok() && (fault == "flat-build" || fault == "flat-build-worker-unknown") && std::find(spec.argv.begin(),spec.argv.end(),"-E") == spec.argv.end() &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "flat.cpp"; })) {
        result.value().exitCode = 1; result.value().stderrText = "test-only flat build failure";
      }
      if (result.ok() && (fault == "shortenNames-build" || laterBuilds) && std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "shortened.cpp"; })) result.value().exitCode = 1;
      if (fault == "stdout" && pathFromUtf8(spec.argv.front()).filename() == "pruned.exe" && result.ok())
        result.value().stdoutText = "different output";
      return result;
    }));
  }
};
struct ObservedEvaluator final : ConditionEvaluator {
  std::unique_ptr<ConditionEvaluator> delegate;
  std::function<void()> observe;
  explicit ObservedEvaluator(std::unique_ptr<ConditionEvaluator> evaluator) : delegate(std::move(evaluator)) {}
  Result<bool> evaluate(const ConditionInput& input) override {
    if (observe) observe();
    return delegate->evaluate(input);
  }
};
}
TEST(pipeline_merge_only_matches_raw_and_skips_resolution) {
  struct NoEvaluation final : ConditionEvaluator {
    Result<bool> evaluate(const ConditionInput&) override {
      CHECK(false); return Error{"merge-only must not evaluate conditions"};
    }
  };
  for (const bool strip : {false,true}) {
    Fixture f("#include \"library.h\"\n#if 1\nint main(){return 0;}\n#else\nint inactive(){return 2;}\n#endif\n");
    f.temp.write("library.h","#pragma once\n// library comment\nint unused(){return 7;}\n");
    f.options.noPrune = true; f.options.stripComments = strip;
    const auto flat = f.run(); CHECK_EQ(flat.artifact,"flat");
    CHECK(flat.bytes.find("int inactive") == flat.bytes.npos);
    CHECK(flat.bytes.find("int unused") != flat.bytes.npos);
    const auto raw = f.built.at("raw");
    f.evaluator = std::make_unique<NoEvaluation>();
    f.options.mergeOnly = true;
    for (const bool redundant : {false,true}) {
      f.options.noPrune = redundant; f.built.clear();
      const auto r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"raw");
      CHECK_EQ(r.bytes,raw); CHECK_EQ(r.bytes,f.built.at("raw")); CHECK_EQ(f.built.size(),1u);
      CHECK(r.bytes.find("#if 1\n") != r.bytes.npos);
      CHECK(r.bytes.find("#else\n") != r.bytes.npos);
      CHECK(r.bytes.find("int inactive") != r.bytes.npos);
      CHECK(r.bytes.find("int unused") != r.bytes.npos);
      CHECK((r.bytes.find("// library comment") == r.bytes.npos) == strip);
      CHECK(r.bytes.find("#include \"library.h\"") == r.bytes.npos);
      CHECK_EQ(r.checks.size(),2u); CHECK_EQ(r.checks[0].artifact,"baseline"); CHECK_EQ(r.checks[1].artifact,"raw");
      CHECK_EQ(r.diagnostic,"resolution disabled: --merge-only\n");
      CHECK_EQ(r.resultLine,"distill: wrote raw (local), runtime compared 1 samples");
      CHECK(r.report.starts_with(r.resultLine + '\n'));
      CHECK(r.report.find("resolution disabled: --merge-only\n") != r.report.npos);
      CHECK(!r.pruningModel); CHECK(!r.retention); CHECK(r.resolution.decisions.empty());
      for (const auto& process : r.processes)
        CHECK(process.step == "probe local compiler" || process.step == "baseline build" || process.step == "raw checks");
    }
  }
}
TEST(pipeline_merge_only_judge_and_verify_run_use_raw_checks) {
  Fixture f("#include <cstdio>\n#if DISTILL_FIXTURE_JUDGE\nint unused(){return 7;}\n#endif\n"
            "int main(){int n=0;std::scanf(\"%d\",&n);std::printf(\"%d\\n\",n+1);}\n");
  f.temp.write("sample.in","41\n");
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path)); f.options.profile = &profile;
  f.options.noPrune = true;
  const auto flat = f.run(); CHECK_EQ(flat.artifact,"flat");
  const auto raw = f.built.at("raw");
  const auto rawConfiguration = flat.checks[1].configuration->argv;
  f.options.mergeOnly = true;
  const auto merged = f.run(); CHECK_EQ(merged.exitCode,0); CHECK_EQ(merged.artifact,"raw");
  CHECK_EQ(merged.bytes,raw); CHECK_EQ(merged.runtime,"compared 1 samples");
  CHECK_EQ(merged.checks[1].configuration->argv,rawConfiguration);
  CHECK(merged.checks[1].configuration->command.localMacros().empty());
  for (const auto& fault : {"raw-stdout","raw-exit","raw-timeout","raw-cap"}) {
    const auto rejected = f.run(fault); CHECK_EQ(rejected.exitCode,1); CHECK(rejected.bytes.empty());
    CHECK(rejected.report.find("raw failed:") != rejected.report.npos);
  }
}
TEST(pipeline_sample_selection_file_directory_order_repetition_and_errors) {
  test::TempDirectory temp;
  std::filesystem::create_directories(temp.path / "samples" / "nested");
  temp.write("one.txt",""); temp.write("samples/z.in",""); temp.write("samples/a.in","");
  temp.write("samples/ignored.txt",""); temp.write("samples/nested/ignored.in","");
  auto samples = take(collectRunSamples({"one.txt","samples","one.txt"},temp.path));
  CHECK_EQ(samples.size(),4u);
  CHECK_EQ(samples[0].name,"one.txt");
  CHECK_EQ(samples[1].name,pathToUtf8(std::filesystem::path("samples") / "a.in"));
  CHECK_EQ(samples[2].input,temp.path / "samples" / "z.in");
  CHECK_EQ(samples[3].input,samples[0].input);
  CHECK(collectRunSamples({},temp.path).value().empty());
  CHECK(!collectRunSamples({"missing"},temp.path).ok());
  std::filesystem::create_directory(temp.path / "empty");
  CHECK(!collectRunSamples({"empty"},temp.path).ok());
  CHECK(!collectRunSamples({"samples/nested/ignored.in","empty"},temp.path).ok());
}
TEST(pipeline_runtime_raw_failures_keep_work_and_flat_difference_falls_back) {
  for (const auto& fault : {"raw-stdout","raw-exit","raw-timeout","raw-cap","flat-stdout"}) {
    Fixture f("int main(){return 7;}\n"); f.options.noPrune = true;
    auto r = f.run(fault);
    if (std::string_view(fault) == "flat-stdout") {
      CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"raw"); CHECK_EQ(r.runtime,"compared 1 samples");
      CHECK_EQ(r.bytes,f.built.at("raw"));
    } else {
      CHECK_EQ(r.exitCode,1); CHECK(r.bytes.empty()); CHECK(r.keptWork.has_value());
      CHECK(std::filesystem::exists(*r.keptWork / "raw.cpp"));
      CHECK(r.report.find("raw failed:") != r.report.npos);
      std::filesystem::remove_all(*r.keptWork);
    }
    if (std::string_view(fault).ends_with("stdout") || std::string_view(fault) == "raw-exit")
      CHECK(r.diagnostic.find("differs on sample empty sample (distill bug or nondeterministic program)") != r.diagnostic.npos);
  }
}
TEST(pipeline_runtime_stderr_ignored_progress_and_shared_run_limits) {
  Fixture f("int main(){return 7;}\n"); f.options.noPrune = true;
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view s) { progress.emplace_back(s); };
  f.options.samples.push_back(f.options.samples.front());
  auto r = f.run("stderr"); CHECK_EQ(r.artifact,"flat"); CHECK_EQ(r.runtime,"compared 2 samples");
  CHECK_EQ(std::count_if(progress.begin(),progress.end(),[](const auto& s) { return s.ends_with("sample empty sample matches"); }),4);
  std::size_t runs = 0;
  std::map<std::string,std::chrono::milliseconds> remaining;
  for (const auto& record : r.processes) if (record.spec.argv.size() == 1) {
    ++runs; CHECK(record.spec.timeout.count() > 0); CHECK(record.spec.timeout <= f.options.stepTimeout);
    if (remaining.contains(record.step)) CHECK(record.spec.timeout <= remaining.at(record.step));
    remaining[record.step] = record.spec.timeout;
    CHECK(record.spec.maxOutputBytes <= f.options.maxProcessOutput);
  }
  CHECK_EQ(runs,8u);
  r = f.run("cross"); CHECK_EQ(r.artifact,"flat");
  CHECK_EQ(r.runtime,"skipped: can't run target binaries here");
  CHECK(std::none_of(r.processes.begin(),r.processes.end(),[](const auto& p) { return p.spec.argv.size() == 1; }));
}
TEST(pipeline_pruned_core_exact_checked_bytes_and_samples) {
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  const auto r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
  CHECK_EQ(r.runtime,"compared 1 samples"); CHECK_EQ(r.bytes,f.built.at("pruned"));
  CHECK(r.bytes.find("unused") == r.bytes.npos); CHECK(r.assumptions.contains("A6")); CHECK(r.assumptions.contains("A7")); CHECK(r.assumptions.contains("A11"));
  CHECK(r.report.find("assumptions: A11 instantiation-effects A14 unobserved-guard-macros A16 discarded-arms A18 constrained-out-members A19 uninstantiated-bodies A6 A7 D3f unspelled-functions D3j arity-dead-guides\n") != r.report.npos);
  CHECK(r.report.find("parse configuration:") != r.report.npos);
  CHECK(r.report.find("primary structural bytes") != r.report.npos);
  // Default (R4-G): markers always, and no line-marker report lines.
  CHECK(r.bytes.find("#line ") != r.bytes.npos); CHECK(r.lineMarkers.empty()); CHECK(r.compactWhitespace.empty()); CHECK(r.squeezeBlankLines.empty());
  CHECK(r.diagnostic.find("line markers") == r.diagnostic.npos); CHECK(!f.built.contains("unmarked"));
}
TEST(pipeline_prunes_without_instantiation_effects_assumption) {
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  f.options.assumeInstantiationEffects = false;
  const auto r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
  CHECK(!r.pruningModel->assumeInstantiationEffects); CHECK(!r.assumptions.contains("A11"));
  CHECK(r.bytes.find("unused") == r.bytes.npos); CHECK(r.assumptions.contains("A7"));
  CHECK(r.report.find("policy: D3e-1, without instantiation-effects") != r.report.npos);
  CHECK(r.report.find("--no-assume=instantiation-effects") != r.report.npos);
  CHECK(r.report.find("pruning assumption: A11") == r.report.npos);
  f.options.noPrune = true;
  const auto flat = f.run(); CHECK_EQ(flat.artifact,"flat"); CHECK(!flat.pruningModel);
  CHECK(flat.report.find("pruning assumption disabled: A11 instantiation-effects (--no-assume=instantiation-effects)") != flat.report.npos);
}
TEST(pipeline_no_line_markers_omitted_after_checks) {
  for (bool strip : {false,true}) {
    Fixture f("int unused(){return 7;}\n/* c */ int main(){return 0;}\n");
    f.options.noLineMarkers = true; f.options.stripComments = strip;
    const auto r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned"); CHECK_EQ(r.lineMarkers,"omitted");
    CHECK(f.built.at("pruned").find("#line ") != std::string::npos);
    CHECK_EQ(r.bytes,f.built.at("unmarked")); CHECK(r.bytes.find("#line") == r.bytes.npos);
    CHECK(r.bytes.find("int unused") == r.bytes.npos); CHECK(r.bytes.find("int main(){return 0;}") != r.bytes.npos);
    CHECK_EQ(r.runtime,"compared 1 samples");
    CHECK(r.diagnostic.find("line markers omitted: no user code observes presumed source positions\n") != r.diagnostic.npos);
    CHECK(r.report.find("pruned without line markers: passed\n") != r.report.npos);
    CHECK(r.resultLine.starts_with("distill: wrote pruned ("));
  }
}
TEST(pipeline_no_line_markers_kept_for_position_uses) {
  struct Case { const char* fault; const char* source; const char* why; };
  for (const auto& c : {Case{"position","int unused(){return 7;}\nint main(){return __LINE__ - 2;}\n","__LINE__ expanded at main.cpp:2"},
                        Case{"expansion","int unused(){return 7;}\nint main(){return __LINE__ - 2;}\n","__LINE__ expanded at main.cpp:2"},
                        Case{"default","int unused(){return 7;}\nint where(int l=0){return l;}\nint main(){return where();}\n",
                             "call-site default argument with a source position at main.cpp:3"}}) {
    Fixture f(c.source); f.options.noLineMarkers = true;
    const auto r = f.run(c.fault); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
    CHECK_EQ(r.bytes,f.built.at("pruned")); CHECK(r.bytes.find("#line ") != r.bytes.npos);
    CHECK(!f.built.contains("unmarked")); CHECK_EQ(r.lineMarkers,std::string("kept: ") + c.why);
    CHECK(r.diagnostic.find(std::string("line markers kept: ") + c.why + "\n") != r.diagnostic.npos);
    CHECK(r.report.find(std::string("line markers kept: ") + c.why + "\n") != r.report.npos);
  }
}
TEST(pipeline_no_line_markers_kept_without_parse_or_pruned) {
  {
    Fixture f("int main(){return 0;}\n"); f.options.noLineMarkers = true; f.options.noPrune = true;
    const auto r = f.run(); CHECK_EQ(r.artifact,"flat"); CHECK_EQ(r.bytes,f.built.at("flat"));
    CHECK_EQ(r.lineMarkers,"kept: no parse"); CHECK(r.diagnostic.find("line markers kept: no parse\n") != r.diagnostic.npos);
  }
  {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.noLineMarkers = true;
    const auto r = f.run("disabled"); CHECK_EQ(r.artifact,"flat"); CHECK_EQ(r.bytes,f.built.at("flat"));
    CHECK_EQ(r.lineMarkers,"kept: no checked pruned artifact");
  }
  {
    // A failed marker-free check keeps the checked marked pruned bytes.
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.noLineMarkers = true;
    const auto r = f.run("unmarked-stdout"); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
    CHECK_EQ(r.bytes,f.built.at("pruned")); CHECK(f.built.contains("unmarked"));
    CHECK(r.lineMarkers.starts_with("kept: marker-free check failed: differs on sample empty sample"));
    CHECK(r.report.find("pruned without line markers: differs on sample") != r.report.npos);
  }
}
TEST(pipeline_pruned_without_deletions_still_reports_a7) {
  Fixture f("int main(){return 0;}\n");
  const auto r = f.run(); CHECK_EQ(r.artifact,"pruned");
  CHECK(r.assumptions.contains("A7")); CHECK(r.assumptions.contains("A11"));
  CHECK(r.report.find("assumptions: A11 instantiation-effects A14 unobserved-guard-macros A16 discarded-arms A18 constrained-out-members A19 uninstantiated-bodies A7 D3f unspelled-functions D3j arity-dead-guides\n") != r.report.npos);
}
TEST(pipeline_pruned_reproduced_diagnostic_separate_from_result_line) {
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path));
  f.options.profile = &profile;
  const auto r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
  CHECK(r.diagnostic.find("check compiler unavailable: distill-missing-check-719239\n") != r.diagnostic.npos);
  CHECK_EQ(r.verification,profile.reproduced ? "target" : "local");
  CHECK_EQ(r.resultLine,"distill: wrote pruned (" + r.verification + "), runtime compared 1 samples");
}
TEST(pipeline_identity_satisfaction_and_header_violation) {
  Fixture f("#include <cstdint>\n#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))\n"
            "#include <intrin.h>\n#endif\nint unused(){return 7;}\nint main(){return 0;}\n");
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path));
  if (profile.triple.find("linux") == profile.triple.npos || !profile.reproduced)
    throw test::Skip{"requires reproduced Linux fixture"};
  f.options.profile = &profile;
  auto r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
  CHECK(!r.resolution.unknownInUserCode);
  CHECK(r.bytes.find("intrin.h") == r.bytes.npos); CHECK(r.bytes.find("int unused") == r.bytes.npos);
  CHECK(r.assumptions.contains("A2"));
  // Simulate a replacement standard header violating A2. Both model reruns
  // agree on initial absence; the actual preprocessing comparison must reject.
  f.options.noPrune = true;
  std::filesystem::create_directory(f.temp.path / "system");
  f.temp.write("system/cstdint", "#define _MSC_VER 1\n");
  f.temp.write("main.cpp", "#include <cstdint>\n#ifdef _MSC_VER\nint chosen=1;\n#else\nint chosen=0;\n#endif\nint main(){return chosen;}\n");
  f.command = take(parseCompileCommand({pathToUtf8(f.gcc),"-std=gnu++20","-isystem","system","main.cpp"},f.temp.path));
  r = f.run(); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"raw");
  CHECK(r.diagnostic.find("preprocess difference") != r.diagnostic.npos);
}
TEST(pipeline_approximate_shipped_profile_identity_and_uint64_constant) {
  Fixture f("#include <cstdint>\n#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))\n"
            "#include <intrin.h>\n#endif\nint unused(){return 7;}\nint main(){return UINT64_C(0);}\n");
  const auto local = take(probeCompiler(f.gcc, f.command, {true, {}, f.temp.path}));
  if (local.triple.find("linux") == local.triple.npos || local.macros.at("__SIZEOF_LONG__").replacement != "8")
    throw test::Skip{"requires LP64 Linux GCC for the shipped QOJ constant definitions"};
  auto profile = take(lookupProfile("qoj")); CHECK(!profile.reproduced);
  f.options.profile = &profile;
  auto diagnose = [](const PipelineResult& r, int before) {
    if (test::failures == before) return;
    std::cerr << r.diagnostic;
    if (r.pruningModel) std::cerr << "pruning model disabled reasons: " << test::show(r.pruningModel->disabledReasons) << '\n';
    if (r.retention) std::cerr << "pruning retention disabled reasons: " << test::show(r.retention->disabledReasons) << '\n';
  };
  PipelineResult r;
  for (const bool nativeCheck : {false, true}) {
    if (nativeCheck) {
      // Also exercise the compatible check path on LP64 aarch64 hosts, where
      // the shipped x86_64 triple otherwise selects the local fallback.
      profile.triple = local.triple;
      profile.check = {pathToUtf8(f.gcc)};
    }
    const auto before = test::failures;
    r = f.run("uint64");
    CHECK_EQ(r.exitCode, 0); CHECK_EQ(r.artifact, "pruned");
    CHECK(!r.resolution.unknownInUserCode); CHECK(f.constantExpansionObserved);
    CHECK(r.bytes.find("intrin.h") == r.bytes.npos); CHECK(r.bytes.find("int unused") == r.bytes.npos);
    CHECK(r.bytes.find("UINT64_C(0)") != r.bytes.npos);
    CHECK_EQ(r.runtime, "compared 1 samples");
    if (nativeCheck) CHECK(std::any_of(r.checks.begin(), r.checks.end(), [](const auto& check) {
      return check.artifact == "flat" && check.status == "passed" && check.configuration &&
          check.configuration->kind == "check" && std::any_of(check.configuration->command.args.begin(),
              check.configuration->command.args.end(), [](const auto& a) { return a.spelling == std::vector<std::string>{"-lm"}; });
    }));
    diagnose(r, before);
  }
  profile.snapshotFacts.at("__UINT64_C").definition->replacement = "c ## ULL";
  const auto before = test::failures;
  r = f.run("uint64");
  CHECK_EQ(r.exitCode, 0); CHECK_EQ(r.artifact, "flat");
  CHECK(r.diagnostic.find("predefined macro __UINT64_C: unknown judge fact") != r.diagnostic.npos);
  diagnose(r, before);
}
TEST(pipeline_approximate_shipped_profile_x86_identity) {
  Fixture f("#include <cstdint>\n"
            "#if defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)\n"
            "int unused(){return 7;}\nint main(){return 0;}\n"
            "#else\n#error expected x86 target\n#endif\n");
  const auto local = take(probeCompiler(f.gcc, f.command, {true, {}, f.temp.path}));
  if (local.triple.find("linux") == local.triple.npos || !local.macros.contains("__x86_64__"))
    throw test::Skip{"requires x86_64 Linux GCC for the shipped QOJ architecture"};
  auto profile = take(lookupProfile("qoj")); CHECK(!profile.reproduced);
  f.options.profile = &profile;
  const auto before = test::failures;
  const auto r = f.run();
  CHECK_EQ(r.exitCode, 0); CHECK_EQ(r.artifact, "pruned");
  CHECK(!r.resolution.unknownInUserCode);
  CHECK_EQ(r.resolution.decisions.at(0).decision, Decision::trueValue);
  CHECK(r.bytes.find("#if") == r.bytes.npos); CHECK(r.bytes.find("#error") == r.bytes.npos);
  CHECK(r.bytes.find("int unused") == r.bytes.npos);
  CHECK_EQ(r.runtime, "compared 1 samples"); CHECK(r.assumptions.contains("A2"));
  if (test::failures != before) std::cerr << r.diagnostic;
}
TEST(pipeline_pruned_core_disabled_and_render_fallback) {
  for (const auto& fault : {"disabled","render","stdout"}) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
    f.options.stripComments = true;
    auto r = f.run(fault); CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"flat");
    CHECK_EQ(r.bytes,f.built.at("flat")); CHECK_EQ(r.runtime,"compared 1 samples");
    CHECK(!r.assumptions.contains("A6")); CHECK(!r.assumptions.contains("A7")); CHECK(!r.assumptions.contains("A11"));
    if (std::string_view(fault) == "stdout") CHECK(r.diagnostic.find("differs on sample empty sample") != r.diagnostic.npos);
  }
}
TEST(pipeline_pruned_core_strip_keep_through_resolution) {
  Fixture f("#if 1\n// distill: keep\nint preserve(){return 7;}\n#endif\nint unused(){return 9;}\nint main(){return 0;}\n");
  f.options.stripComments = true;
  auto r = f.run(); CHECK_EQ(r.artifact,"pruned"); CHECK(f.strippedKeepObserved);
  CHECK(r.bytes.find("int preserve") != r.bytes.npos); CHECK(r.bytes.find("distill: keep") == r.bytes.npos);
  CHECK(r.bytes.find("int unused") == r.bytes.npos);
}
TEST(pipeline_written_artifacts_only_name_original_sources) {
  for (bool strip : {false,true}) {
    // Root/header once guards, repeated and recursive includes, rewritten system
    // includes, conditional resyncs and stripped multiline comments all produce
    // generated lines. Exercise the actual files passed to the compiler.
    Fixture f("#pragma once\n#include <cstdio>\n#if 1\n#include \"lib/ds.h\"\n#endif\n"
              "#include \"lib/ds.h\"\nint main(){Fenwick f(10); return f.n != 10;}\n");
    std::filesystem::create_directory(f.temp.path / "lib");
    f.temp.write("lib/ds.h", "#pragma once\n#include \"ds.h\"\n#include \"vector\"\n"
                 "/* header\ncomment */ struct Fenwick {int n; explicit Fenwick(int v):n(v){}};\n"
                 "struct DSU {};\nint unused(){return 9;}\n");
    f.options.stripComments = strip;
    auto result = f.run();
    CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"pruned");
    CHECK_EQ(result.bytes,f.built.at("pruned"));
    CHECK(result.bytes.find("int unused") == result.bytes.npos);
    for (const auto* artifact : {"raw","flat","pruned"}) {
      const auto& bytes = f.built.at(artifact);
      auto scan = take(scanDirectives(bytes));
      std::size_t markers = 0, shortMarkers = 0;
      PresumedFile presumed; // Short markers inherit the file of their segment.
      for (const auto& l : scan.lines) if (l.directive && l.directive->name == "line") {
        auto text = std::string_view(bytes).substr(l.begin,l.end-l.begin);
        if (text.ends_with('\n')) text.remove_suffix(1);
        SourceLocation at;
        CHECK(take(presumed.parse(text,at))); ++markers;
        shortMarkers += text.find('"') == text.npos;
        CHECK(at.file == "main.cpp" || at.file == "lib/ds.h");
      } else if (l.directive) presumed.directive(l.directive->name);
      CHECK(markers > 0);
      if (std::string_view(artifact) == "pruned") CHECK(shortMarkers > 0);
      CHECK((bytes.find("#define DISTILL_ONCE_") != bytes.npos) == (std::string_view(artifact) != "pruned"));
      if (std::string_view(artifact) == "raw") CHECK(bytes.find("#ifndef DISTILL_ONCE_") != bytes.npos);
      else CHECK(bytes.find("#ifndef DISTILL_ONCE_") == bytes.npos);
    }
  }
}
TEST(pipeline_pruned_core_keep_and_unknown_name) {
  for (const auto& name : {"unused","missing"}) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.keep = {name};
    auto r = f.run();
    if (std::string_view(name) == "unused") { CHECK_EQ(r.artifact,"pruned"); CHECK(r.bytes.find("int unused") != r.bytes.npos); }
    else { CHECK_EQ(r.exitCode,1); CHECK(r.bytes.empty()); CHECK(r.diagnostic.find("--keep missing") != r.diagnostic.npos); }
  }
}
TEST(pipeline_pruned_core_strict_and_bad_build) {
  Fixture f("#define CAT_I(a,b) a##b\n#define CAT(a,b) CAT_I(a,b)\nint chosen(){return 7;}\nint main(){return CAT(cho,sen)();}\n");
  f.options.strict = true;
  const auto r = f.run(); CHECK_EQ(r.exitCode,3); CHECK_EQ(r.artifact,"flat");
  CHECK_EQ(r.bytes,f.built.at("flat")); CHECK(r.diagnostic.find("chosen") != r.diagnostic.npos);
}
TEST(pipeline_pruned_core_forced_bad_removal_caught_by_run) {
  Fixture f("#define CAT_I(a,b) a##b\n#define CAT(a,b) CAT_I(a,b)\nint chosen(int){return 7;}\n"
            "template<class T> int call(T x){if constexpr(requires{CAT(cho,sen)(x);}) return CAT(cho,sen)(x); else return 0;}\n"
            "int main(){return call(1);}\n");
  auto r = f.run(); CHECK_EQ(r.artifact,"flat"); CHECK_EQ(r.bytes,f.built.at("flat"));
  CHECK(r.diagnostic.find("differs on sample empty sample") != r.diagnostic.npos);
  CHECK(f.built.contains("pruned")); CHECK(f.built.at("pruned").find("int chosen") == std::string::npos);
}

TEST(pipeline_preprocess_cap_is_separate_and_overflow_fails_closed) {
  Fixture f("int main(){return 0;}\n"); f.options.noPrune = true;
  auto result = f.run(); CHECK_EQ(result.artifact,"flat");
  std::size_t preprocesses = 0;
  for (const auto& process : result.processes) {
    const auto& spec = process.spec;
    const bool check = (process.step == "raw checks" || process.step == "flat checks") &&
        std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
        std::find(spec.argv.begin(),spec.argv.end(),"-dM") == spec.argv.end() &&
        std::find(spec.argv.begin(),spec.argv.end(),"-v") == spec.argv.end();
    // Startup/special-macro probes also use -E, but write their own source.
    bool source = false;
    for (const auto& arg : spec.argv) {
      auto name = pathFromUtf8(arg).filename();
      source |= name == "main.cpp" || name == "raw.cpp" || name == "flat.cpp";
    }
    if (check && source) { ++preprocesses; CHECK_EQ(spec.maxOutputBytes,64u * 1024 * 1024); }
    else CHECK(spec.maxOutputBytes <= 4u * 1024 * 1024);
  }
  CHECK_EQ(preprocesses,4u);
  f.options.maxPreprocessOutput = 16;
  result = f.run(); CHECK_EQ(result.exitCode,1);
  CHECK(result.diagnostic.find("raw failed: raw checks: process output cap exceeded") != result.diagnostic.npos);
  if (result.keptWork) std::filesystem::remove_all(*result.keptWork);
}
TEST(pipeline_library_fact_reports_a9_and_survives_local_satisfaction) {
  Fixture f("#include <charconv>\n#if defined(__cpp_lib_to_chars)\nint main(){return 0;}\n#else\n#error missing charconv\n#endif\n");
  auto p = lookupProfile("codeforces").value(); f.options.profile = &p; f.options.noPrune = true;
  auto r = f.run();
  CHECK_EQ(r.exitCode, 0); CHECK_EQ(r.artifact, "flat");
  CHECK(!r.resolution.unknownInUserCode);
  CHECK(r.assumptions.contains("A9"));
  CHECK(r.report.find("library facts: " + std::string(embeddedLibraryData().provenance)) != r.report.npos);
  CHECK(r.report.find("selector=gcc-14") != r.report.npos);
  CHECK(r.report.find("__cpp_lib_to_chars: A9 library") != r.report.npos);
  CHECK_EQ(r.resolution.decisions[0].decision, Decision::trueValue);
  CHECK(r.report.find("resolution assumption: A9 (feature-test macro facts only)\n") != r.report.npos);
  f.options.assumeLibraryMacroValues = false;
  r = f.run();
  CHECK_EQ(r.exitCode, 0); CHECK_EQ(r.artifact, "flat");
  CHECK_EQ(r.resolution.decisions[0].decision, Decision::trueValue);
  CHECK(r.assumptions.contains("A9")); CHECK(!r.resolution.libraryMacroValuesUsed);
  CHECK(r.report.find("resolution assumption: A9 (feature-test macro facts only)\n") != r.report.npos);
  CHECK(r.report.find("resolution assumption disabled: A9 library-macro-values (--no-assume=library-macro-values); __cpp_lib_* facts retained\n") != r.report.npos);
}
TEST(pipeline_squeezed_checks_preserve_layout_and_protected_bytes) {
  Fixture f("int unused(){return 7;}\n\n \t\n\n"
            "  constexpr auto raw = R\"x(\n\n \t\n\n)x\";  \n"
            "  /* comment\n\n \t\n\nend */  \n"
            "#define TEXT(x) #x\nconstexpr auto s = TEXT(alpha\n\n\n beta);\n"
            "static_assert(s[5] == ' ' && s[6] == 'b');\n"
            "  int main(){return raw[0] != '\\n';}  \n\n\n");
  f.options.squeezeBlankLines = true;
  const auto r = f.run();
  CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
  CHECK_EQ(r.lineMarkers,"omitted"); CHECK_EQ(r.squeezeBlankLines,"squeezed");
  CHECK(r.compactWhitespace.empty()); CHECK(!f.built.contains("compact"));
  CHECK_EQ(r.bytes,f.built.at("squeezed"));
  CHECK_EQ(r.bytes,take(squeezeBlankLines(f.built.at("unmarked"))));
  CHECK(r.bytes.size() < f.built.at("unmarked").size());
  CHECK(r.bytes.find("  int main(){return raw[0] != '\\n';}  \n") != r.bytes.npos);
  CHECK(r.bytes.find("R\"x(\n\n \t\n\n)x\"") != r.bytes.npos);
  CHECK(r.bytes.find("/* comment\n\n \t\n\nend */") != r.bytes.npos);
  CHECK(r.report.find("pruned with squeezed blank lines: passed\n") != r.report.npos);
  CHECK(r.report.find("blank lines squeezed: no user code observes presumed source positions\n") != r.report.npos);
  CHECK(std::any_of(r.processes.begin(),r.processes.end(),[](const auto& p) {
    return p.step == "squeezed checks" && std::find(p.spec.argv.begin(),p.spec.argv.end(),"-E") != p.spec.argv.end();
  }));
}
TEST(pipeline_squeezed_refused_or_failed_keeps_checked_bytes) {
  for (const auto* fault : {"position","disabled","no-parse","unmarked-stdout","squeezed-tokens",
                          "squeezed-preprocess","squeezed-build","squeezed-stdout","squeezed-build-throw"}) {
    Fixture f(std::string_view(fault) == "position" ? "int main(){return __LINE__ > 0 ? 0 : 1;}\n\n\n" :
              "int unused(){return 7;}\n\n\n  int main(){return 0;}  \n\n\n");
    f.options.squeezeBlankLines = true;
    f.options.noPrune = std::string_view(fault) == "no-parse";
    const auto r = f.run(fault); CHECK_EQ(r.exitCode,0);
    const std::string_view why = fault;
    const auto fallback = why == "disabled" || why == "no-parse" ? "flat" :
                          why == "position" || why == "unmarked-stdout" ? "pruned" : "unmarked";
    CHECK_EQ(r.bytes,f.built.at(fallback)); CHECK(r.squeezeBlankLines.starts_with("kept: "));
    CHECK(r.report.find("blank lines kept: ") != r.report.npos);
    if (why.starts_with("squeezed-")) {
      CHECK(r.squeezeBlankLines.starts_with("kept: squeezed check failed: "));
      CHECK_EQ(r.lineMarkers,"omitted");
    } else CHECK(!f.built.contains("squeezed"));
  }
}

TEST(pipeline_compact_checked_with_stringizing_and_keep) {
  Fixture f("#define TEXT(x) #x\n"
            "  constexpr auto s = TEXT(alpha\n\n    beta);  \n"
            "  static_assert(s[5] == ' ' && s[6] == 'b');  \n"
            "  constexpr auto raw = u8R\"x(\n  raw \t\n\n)x\";  \n"
            "int unused(){return 7;}\n"
            "// distill: keep\nint preserve(){return 3;}\n"
            "  int main(){return 0;}  \n\n");
  f.options.compactWhitespace = true; f.options.stripComments = true;
  const auto r = f.run();
  CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
  CHECK_EQ(r.lineMarkers,"omitted"); CHECK_EQ(r.compactWhitespace,"compacted");
  CHECK_EQ(r.bytes,f.built.at("compact")); CHECK(f.strippedKeepObserved);
  CHECK(r.bytes.find("int preserve") != r.bytes.npos); CHECK(r.bytes.find("int unused") == r.bytes.npos);
  CHECK(r.bytes.find("u8R\"x(\n  raw \t\n\n)x\"") != r.bytes.npos);
  CHECK(r.bytes.size() < f.built.at("unmarked").size());
  CHECK(r.report.find("pruned with compact whitespace: passed\n") != r.report.npos);
  CHECK(std::any_of(r.processes.begin(),r.processes.end(),[](const auto& p) {
    return p.step == "compact checks" && std::find(p.spec.argv.begin(),p.spec.argv.end(),"-E") != p.spec.argv.end();
  }));
}
TEST(pipeline_compact_refused_or_failed_keeps_checked_bytes) {
  for (const auto* fault : {"position","disabled","no-parse","unmarked-stdout","compact-tokens","compact-build","compact-stdout"}) {
    Fixture f(std::string_view(fault) == "position" ? "int unused(){return 7;}\n  int main(){return __LINE__ > 0 ? 0 : 1;}  \n\n" :
              "int unused(){return 7;}\n  int main(){return 0;}  \n\n");
    f.options.compactWhitespace = true;
    f.options.noPrune = std::string_view(fault) == "no-parse";
    const auto r = f.run(fault); CHECK_EQ(r.exitCode,0);
    const std::string_view why = fault;
    const auto fallback = why == "disabled" || why == "no-parse" ? "flat" :
                          why == "position" || why == "unmarked-stdout" ? "pruned" : "unmarked";
    CHECK_EQ(r.bytes,f.built.at(fallback)); CHECK(r.compactWhitespace.starts_with("kept: "));
    CHECK(r.report.find("whitespace kept: ") != r.report.npos);
    if (why.starts_with("compact-")) {
      CHECK(r.compactWhitespace.starts_with("kept: compact check failed: "));
      CHECK_EQ(r.lineMarkers,"omitted");
    } else CHECK(!f.built.contains("compact"));
  }
}

TEST(pipeline_pp_trimming_preserves_raw_flat_and_position_gate) {
  Fixture f("#include <vector>\n#include \"once.h\"\n#include <vector>\nint main(){return __LINE__ != 4;}\n");
  f.temp.write("once.h","#pragma once\n");
  f.options.noLineMarkers = true;
  const auto trimmed = f.run("position");
  CHECK_EQ(trimmed.artifact,"pruned"); CHECK(trimmed.lineMarkers.starts_with("kept:"));
  CHECK_EQ(trimmed.retention->trimming.includeLines,1u);
  CHECK_EQ(trimmed.retention->trimming.guardLines,1u);
  CHECK(trimmed.bytes.find("#define DISTILL_ONCE_") == trimmed.bytes.npos);
  const auto raw = f.built.at("raw"), flat = f.built.at("flat");
  f.options.assumeIdempotentStandardHeaders = false;
  f.options.assumeUnobservedGuardMacros = false;
  const auto opted = f.run("position");
  CHECK_EQ(opted.artifact,"pruned"); CHECK_EQ(opted.runtime,"compared 1 samples");
  CHECK_EQ(opted.retention->trimming.includeLines,0u);
  CHECK_EQ(opted.retention->trimming.guardLines,0u);
  CHECK(opted.bytes.find("#define DISTILL_ONCE_") != opted.bytes.npos);
  CHECK_EQ(raw,f.built.at("raw")); CHECK_EQ(flat,f.built.at("flat"));
  CHECK(!opted.assumptions.contains("A14"));
}

TEST(pipeline_shortenNames_implied_flags_report_and_checked_fallbacks) {
  const std::string source = "// strip this comment\nint main(){int longLocal=5;return longLocal-5;}\n";
  for (const auto& fault : {"", "shortenNames-library", "shortenNames-build", "shortenNames-stdout"}) {
    Fixture f(source); f.options.shortenNames = true;
    const auto r = f.run(fault);
    CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned");
    CHECK_EQ(r.lineMarkers,"omitted"); CHECK_EQ(r.compactWhitespace,"compacted");
    CHECK(r.bytes.find("strip this comment") == r.bytes.npos);
    if (std::string_view(fault).empty()) {
      CHECK(r.shortenNames.starts_with("renamed=")); CHECK(r.assumptions.contains("A15"));
      CHECK(r.bytes.find("longLocal") == r.bytes.npos); CHECK_EQ(r.bytes,f.built.at("shortened"));
      CHECK(r.report.find("A15 library-spelled-names") != r.report.npos);
    } else {
      CHECK(r.shortenNames.starts_with("kept: ")); CHECK(!r.assumptions.contains("A15"));
      CHECK_EQ(r.bytes,f.built.at("compact"));
    }
  }
  Fixture f(source); f.options.shortenNames = true; f.options.assumeLibrarySpelledNames = false;
  const auto r = f.run(); CHECK_EQ(r.bytes,f.built.at("compact"));
  CHECK(r.bytes.find("longLocal") != r.bytes.npos); CHECK(!r.assumptions.contains("A15"));
  CHECK(r.shortenNames.find("A15 library-spelled-names disabled") != r.shortenNames.npos);
}

TEST(pipeline_shortening_runs_after_trimming_and_compaction) {
  // Default and each independent opt-out everywhere; combined opt-outs on Linux.
  for (const unsigned disabled : equivalenceCases({0u,1u,2u,4u},{3u,5u,6u,7u})) {
    Fixture f("#include <vector>\n#include \"once.h\"\n#include <vector>\nint main(){int longLocal=5;return longLocal-5;}\n");
    f.temp.write("once.h","#pragma once\n");
    f.options.shortenNames = true;
    f.options.assumeIdempotentStandardHeaders = !(disabled & 1);
    f.options.assumeUnobservedGuardMacros = !(disabled & 2);
    f.options.assumeLibrarySpelledNames = !(disabled & 4);
    const auto r = f.run();
    CHECK_EQ(r.artifact,"pruned"); CHECK_EQ(r.compactWhitespace,"compacted");
    CHECK_EQ(r.runtime,"compared 1 samples");
    CHECK_EQ(r.retention->trimming.includeLines,(disabled & 1) ? 0u : 1u);
    CHECK_EQ(r.retention->trimming.guardLines,(disabled & 2) ? 0u : 1u);
    CHECK_EQ(r.bytes.find("#define DISTILL_ONCE_") != r.bytes.npos,bool(disabled & 2));
    CHECK_EQ(r.bytes.find("longLocal") != r.bytes.npos,bool(disabled & 4));
    CHECK_EQ(r.assumptions.contains("A14"),!(disabled & 2));
    CHECK_EQ(r.assumptions.contains("A15"),!(disabled & 4));
    CHECK_EQ(r.bytes,f.built.at((disabled & 4) ? "compact" : "shortened"));
  }
}

namespace {
std::string stableReport(const std::string& report) {
  std::istringstream input(report); std::string line, output;
  const std::regex temporary(R"(\.distill-(work|probe|prune|native)-[0-9]+-[0-9]+)");
  // Worker failure context echoes the actual deadline-clipped launch timeout,
  // just as ProcessSpec does. It varies with sub-millisecond preparation time.
  const std::regex timeout("timeout_ms=[0-9]+");
  while (std::getline(input,line)) {
    line = std::regex_replace(line,temporary,".distill-$1-TEMP");
    output += std::regex_replace(line,timeout,"timeout_ms=TIMEOUT") + '\n';
  }
  return output;
}
}
TEST(pipeline_jobs_output_reports_and_fallbacks_match_serial) {
  for (const auto* fault : equivalenceCases(
      {"", "compact-build", "raw-stdout"},
      {"disabled", "compact-tokens", "shortenNames-build", "shortenNames-stdout", "flat-stdout",
       "raw-preprocess", "flat-preprocess", "unmarked-preprocess", "compact-preprocess",
       "probe-search", "probe-macros", "probe-timeout"})) {
    Fixture f("// comment\nint unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
    f.options.shortenNames = true;
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1;
    auto serial = f.run(fault);
    const auto serialProgress = std::exchange(progress,{});
    f.options.jobs = 4;
    auto parallel = f.run(fault);
    CHECK_EQ(parallel.bytes,serial.bytes); CHECK_EQ(parallel.artifact,serial.artifact);
    CHECK_EQ(parallel.exitCode,serial.exitCode); CHECK_EQ(parallel.runtime,serial.runtime);
    CHECK(stableReport(parallel.report) == stableReport(serial.report));
    CHECK_EQ(progress,serialProgress);
  }
}
TEST(pipeline_jobs_baseline_exceptions_roll_back_results_and_progress) {
  for (const auto* fault : {"baseline-throw-error", "baseline-throw-standard", "baseline-throw-unknown"}) {
    Fixture f("int main(){return 0;}\n"); f.options.samples.clear(); f.options.noPrune = true;
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1;
    const auto serial = f.run(fault); CHECK_EQ(serial.exitCode,1);
    CHECK(serial.diagnostic.starts_with("baseline failed: "));
    const auto serialProgress = std::exchange(progress,{});
    for (const unsigned jobs : {2u,3u,4u,8u}) {
      f.options.jobs = jobs;
      std::atomic<bool> rawLaunched = false;
      f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
        if (!entering) return;
        const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
        if (output == spec.argv.end() || output + 1 == spec.argv.end()) return;
        const auto name = pathFromUtf8(*(output + 1)).filename();
        // Raw work is speculative until finishBaseline(), even if the baseline
        // runner has already thrown. No scheduling rendezvous is needed.
        if (name == "raw.exe") rawLaunched = true;
      };
      const auto parallel = f.run(fault); CHECK(rawLaunched);
      CHECK_EQ(parallel.exitCode,1); CHECK(parallel.bytes.empty()); CHECK(!parallel.keptWork);
      CHECK_EQ(parallel.checks.size(),1u); CHECK_EQ(parallel.checks.front().artifact,"baseline");
      CHECK(parallel.checks.front().status != "passed");
      CHECK_EQ(stableReport(parallel.report),stableReport(serial.report));
      CHECK_EQ(progress,serialProgress); progress.clear();
      CHECK(std::none_of(parallel.processes.begin(),parallel.processes.end(),[](const auto& p) {
        return p.step == "raw checks";
      }));
    }
  }
}

TEST(pipeline_jobs_link_failure_drops_speculative_verbose_progress) {
  Fixture f("extern int missing();\nint main(){return missing();}\n");
  f.options.samples.clear(); f.options.noPrune = true; f.options.verifyFinal = true;
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  f.options.jobs = 1;
  const auto serial = f.run(); CHECK_EQ(serial.exitCode,1);
  const auto serialProgress = std::exchange(progress,{});
  CHECK_EQ(serialProgress,(std::vector<std::string>{"probe local compiler","baseline build"}));
  for (const unsigned jobs : {2u,3u,4u,8u}) {
    f.options.jobs = jobs;
    const auto parallel = f.run(); CHECK_EQ(parallel.exitCode,1); CHECK(!parallel.keptWork);
    CHECK_EQ(progress,serialProgress); progress.clear();
    CHECK_EQ(parallel.checks.size(),1u); CHECK(parallel.checks.front().status != "passed");
  }
}

TEST(pipeline_jobs_records_retain_effective_launch_specs) {
  Fixture f("int main(){return 0;}\n"); f.options.samples.clear(); f.options.noPrune = true;
  f.options.jobs = 4; f.options.verifyFinal = true;
  f.options.maxProcessOutput = 2 * 1024 * 1024;
  std::vector<ProcessSpec> launched; std::mutex mutex;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    if (!entering) return;
    std::lock_guard lock(mutex); launched.push_back(spec);
  };
  const auto result = f.run(); CHECK_EQ(result.exitCode,0);
  CHECK_EQ(std::count_if(result.processes.begin(),result.processes.end(),[](const auto& p) {
    return !p.reusedProbe;
  }),std::ptrdiff_t(launched.size()));
  unsigned preprocesses = 0, probes = 0, baselines = 0, rawBuilds = 0, flatBuilds = 0;
  for (const auto& record : result.processes) {
    if (record.reusedProbe) continue;
    const auto actual = std::find_if(launched.begin(),launched.end(),[&](const auto& spec) {
      return record.spec.argv == spec.argv && record.spec.cwd == spec.cwd;
    });
    CHECK(actual != launched.end()); if (actual == launched.end()) continue;
    CHECK_EQ(record.spec.timeout,actual->timeout);
    CHECK_EQ(record.spec.maxOutputBytes,actual->maxOutputBytes);
    CHECK_EQ(record.spec.stdinFile,actual->stdinFile);
    CHECK_EQ(record.spec.memoryLimitBytes,actual->memoryLimitBytes);
    CHECK(record.spec.timeout < f.options.stepTimeout);
    if (record.step == "probe local compiler") ++probes;
    if (record.step == "baseline build") ++baselines;
    for (const auto& arg : record.spec.argv) {
      if (pathFromUtf8(arg).filename() == "raw.exe") ++rawBuilds;
      if (pathFromUtf8(arg).filename() == "flat.exe") ++flatBuilds;
      const auto name = pathFromUtf8(arg).filename();
      if (name == "baseline.exe" || name == "raw.exe" || name == "flat.exe")
        CHECK_EQ(record.spec.maxOutputBytes,f.options.maxProcessOutput);
    }
    if (record.spec.maxOutputBytes == f.options.maxPreprocessOutput) ++preprocesses;
    // The same raw preprocessing argv recurs in later phases. Match each
    // invocation once so those independent deadlines are compared correctly.
    launched.erase(actual);
  }
  CHECK(launched.empty()); CHECK(probes >= 3); CHECK_EQ(preprocesses,4u); CHECK_EQ(baselines,1u);
  CHECK_EQ(rawBuilds,1u); CHECK_EQ(flatBuilds,1u);
}

TEST(pipeline_probe_memo_records_reuse_and_is_scoped_to_one_run) {
  for (const unsigned jobs : {1u,4u}) {
    Fixture f("int main(){return 0;}\n");
    f.options.jobs = jobs; f.options.noPrune = true; f.options.samples.clear();
    unsigned probes = 0;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      if (entering && std::find(spec.argv.begin(),spec.argv.end(),"-v") != spec.argv.end()) ++probes;
    };
    for (unsigned run = 1; run <= 2; ++run) {
      const auto result = f.run(); CHECK_EQ(result.exitCode,0);
      CHECK_EQ(probes,run); // A new Pipeline must probe again.
      unsigned original = 0, reused = 0;
      for (const auto& record : result.processes) {
        if (record.step == "probe local compiler") { ++original; CHECK(!record.reusedProbe); }
        if (!record.reusedProbe) continue;
        ++reused;
        CHECK(record.step == "raw checks" || record.step == "select configuration");
        CHECK(record.spec.timeout > std::chrono::milliseconds(0));
        CHECK(record.spec.timeout < f.options.stepTimeout);
        CHECK_EQ(record.spec.maxOutputBytes,f.options.maxProcessOutput);
      }
      CHECK_EQ(original,5u); CHECK_EQ(reused,10u);
      CHECK(result.report.find("process raw checks reused probe cwd=") != result.report.npos);
      CHECK(result.report.find("process select configuration reused probe cwd=") != result.report.npos);
    }
  }
}

TEST(pipeline_probe_memo_respects_expired_requesting_step) {
  Fixture f("int main(){return 0;}\n");
  f.options.jobs = 1; f.options.noPrune = true;
  f.options.samples.clear(); f.options.stepTimeout = std::chrono::milliseconds(1000);
  f.options.progress = [&](std::string_view step) {
    if (step == "raw checks") std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  };
  const auto result = f.run(); CHECK_EQ(result.exitCode,1);
  CHECK(result.diagnostic.find("raw checks: step deadline exceeded") != result.diagnostic.npos);
  CHECK(std::none_of(result.processes.begin(),result.processes.end(),[](const auto& p) {
    return p.step == "raw checks";
  }));
}

TEST(pipeline_jobs_rendering_records_retain_launch_specs) {
  for (const unsigned jobs : {2u,3u,4u,8u}) for (const bool verifyFinal : {false,true}) {
    Fixture f("int main(){int longLocalName=0;return longLocalName;}\n");
    f.options.samples.clear(); f.options.jobs = jobs; f.options.shortenNames = true;
    f.options.verifyFinal = verifyFinal; f.options.maxProcessOutput = 2 * 1024 * 1024;
    std::mutex mutex; std::vector<ProcessSpec> launched;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      if (entering) { std::lock_guard lock(mutex); launched.push_back(spec); }
    };
    const auto result = f.run(); CHECK_EQ(result.exitCode,0);
    CHECK_EQ(std::count_if(result.processes.begin(),result.processes.end(),[](const auto& p) {
      return !p.reusedProbe;
    }),std::ptrdiff_t(launched.size()));
    for (const auto& record : result.processes) {
      if (record.reusedProbe) continue;
      const auto actual = std::find_if(launched.begin(),launched.end(),[&](const auto& spec) {
        return record.spec.argv == spec.argv && record.spec.cwd == spec.cwd;
      });
      CHECK(actual != launched.end()); if (actual == launched.end()) continue;
      CHECK_EQ(record.spec.timeout,actual->timeout);
      CHECK_EQ(record.spec.maxOutputBytes,actual->maxOutputBytes);
      CHECK_EQ(record.spec.stdinFile,actual->stdinFile);
      CHECK_EQ(record.spec.memoryLimitBytes,actual->memoryLimitBytes);
      const auto output = std::find(record.spec.argv.begin(),record.spec.argv.end(),"-o");
      if (output != record.spec.argv.end() && output + 1 != record.spec.argv.end()) {
        const auto name = pathFromUtf8(*(output + 1)).filename();
        if (name == "pruned.exe" || name == "unmarked.exe" || name == "compact.exe" || name == "shortened.exe") {
          CHECK_EQ(record.spec.maxOutputBytes,f.options.maxProcessOutput);
          CHECK(record.spec.timeout > std::chrono::milliseconds(0));
          CHECK(record.spec.timeout < f.options.stepTimeout);
        }
      }
      launched.erase(actual);
    }
    CHECK(launched.empty());
  }
}

namespace {
// Each delay alone fits in a 3000 ms step with >1 s left for real compiler
// work on slow runners; any two delays together exceed it.
// Delay the runner's completion, so the pipeline measures a controlled amount
// of work even when the real compiler finishes immediately. Only one member
// of each preprocessing pair is delayed; batching cannot hide that work.
void renderingDelay(const ProcessSpec& spec, bool entering, std::string_view stage,
                    std::chrono::milliseconds preprocessing, std::chrono::milliseconds build) {
  if (entering) return;
  const bool preprocess = std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end();
  const auto source = std::string(stage) + ".cpp";
  if (std::none_of(spec.argv.begin(),spec.argv.end(),[&](const auto& arg) {
        return pathFromUtf8(arg).filename() == source;
      })) return;
  std::this_thread::sleep_for(preprocess ? preprocessing : build);
}
void sameRenderingOutcome(const PipelineResult& parallel, const PipelineResult& serial) {
  CHECK_EQ(parallel.exitCode,serial.exitCode); CHECK_EQ(parallel.artifact,serial.artifact);
  CHECK_EQ(parallel.bytes,serial.bytes); CHECK_EQ(parallel.runtime,serial.runtime);
  CHECK_EQ(stableReport(parallel.diagnostic),stableReport(serial.diagnostic));
  CHECK_EQ(stableReport(parallel.report),stableReport(serial.report));
  CHECK_EQ(parallel.checks.size(),serial.checks.size());
  for (std::size_t i = 0; i < std::min(parallel.checks.size(),serial.checks.size()); ++i) {
    CHECK_EQ(parallel.checks[i].artifact,serial.checks[i].artifact);
    CHECK_EQ(stableReport(parallel.checks[i].status),stableReport(serial.checks[i].status));
  }
  CHECK_EQ(parallel.processes.size(),serial.processes.size());
  // Timeouts retain their actual launch values, which reports intentionally
  // omit. Compare the rest of each published launch spec exactly.
  for (std::size_t i = 0; i < std::min(parallel.processes.size(),serial.processes.size()); ++i) {
    const auto& a = parallel.processes[i]; const auto& b = serial.processes[i];
    CHECK_EQ(a.reusedProbe,b.reusedProbe);
    CHECK_EQ(a.step,b.step); CHECK_EQ(a.spec.argv.size(),b.spec.argv.size());
    for (std::size_t j = 0; j < std::min(a.spec.argv.size(),b.spec.argv.size()); ++j)
      CHECK_EQ(stableReport(a.spec.argv[j]),stableReport(b.spec.argv[j]));
    CHECK_EQ(stableReport(pathToUtf8(a.spec.cwd)),stableReport(pathToUtf8(b.spec.cwd)));
    CHECK_EQ(a.spec.stdinFile,b.spec.stdinFile); CHECK_EQ(a.spec.maxOutputBytes,b.spec.maxOutputBytes);
    CHECK_EQ(a.spec.memoryLimitBytes,b.spec.memoryLimitBytes);
  }
}
}
TEST(pipeline_jobs_deadline_rendering_preprocessing_and_build_share_deadline) {
  using namespace std::chrono_literals;
  for (const auto* stage : {"unmarked", "squeezed", "compact"}) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
    f.options.samples.clear(); f.options.noLineMarkers = true;
    f.options.compactWhitespace = std::string_view(stage) == "compact";
    f.options.squeezeBlankLines = std::string_view(stage) == "squeezed";
    f.options.stepTimeout = 3000ms;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      renderingDelay(spec,entering,stage,1700ms,1700ms);
    };
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1; const auto serial = f.run();
    CHECK_EQ(serial.artifact,"pruned");
    CHECK(serial.diagnostic.find(std::string(stage) + " checks: step deadline exceeded in ") != serial.diagnostic.npos);
    const auto serialProgress = std::exchange(progress,{});
    for (const unsigned jobs : {2u,4u}) {
      f.options.jobs = jobs; const auto parallel = f.run();
      sameRenderingOutcome(parallel,serial); CHECK_EQ(progress,serialProgress); progress.clear();
    }
  }
}
TEST(pipeline_jobs_deadline_prepared_shortening_has_fresh_deadline_after_predecessors) {
  using namespace std::chrono_literals;
  Fixture f("int unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
  f.options.samples.clear(); f.options.shortenNames = true; f.options.stepTimeout = 3000ms;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    renderingDelay(spec,entering,"pruned",1700ms,0ms);
    renderingDelay(spec,entering,"compact",1700ms,0ms);
  };
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  f.options.jobs = 1; const auto serial = f.run();
  CHECK_EQ(serial.artifact,"pruned"); CHECK(serial.shortenNames.starts_with("renamed="));
  const auto serialProgress = std::exchange(progress,{});
  for (const unsigned jobs : {2u,4u}) {
    f.options.jobs = jobs; const auto parallel = f.run();
    sameRenderingOutcome(parallel,serial); CHECK_EQ(progress,serialProgress); progress.clear();
  }
}

TEST(pipeline_jobs_deadline_rendering_slot_waits_do_not_spend_step_budget) {
  using namespace std::chrono_literals;
  for (const bool verifyFinal : {false,true}) {
    Fixture f("int unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
    f.options.samples.clear(); f.options.shortenNames = true;
    f.options.verifyFinal = verifyFinal; f.options.stepTimeout = 3000ms;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      for (const auto* stage : {"pruned", "unmarked", "squeezed", "compact", "shortened"})
        renderingDelay(spec,entering,stage,0ms,1700ms);
    };
    f.options.jobs = 1; const auto serial = f.run(); CHECK(serial.shortenNames.starts_with("renamed="));
    for (const unsigned jobs : {2u,4u}) {
      f.options.jobs = jobs; sameRenderingOutcome(f.run(),serial);
    }
  }
}
TEST(pipeline_jobs_deadline_shortening_worker_and_build_share_deadline) {
  using namespace std::chrono_literals;
  for (const bool verifyFinal : {false,true}) {
    Fixture f("int unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
    f.options.samples.clear(); f.options.shortenNames = true;
    f.options.verifyFinal = verifyFinal; f.options.stepTimeout = 3000ms;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      renderingDelay(spec,entering,"shortened",0ms,1700ms);
      if (!entering && spec.argv.size() == 3 && spec.argv[1] == "--internal-prune" &&
          take(parsePruningModel(test::read(pathFromUtf8(spec.argv[2])))).shortenNames)
        std::this_thread::sleep_for(1700ms);
    };
    f.options.jobs = 1; const auto serial = f.run();
    CHECK(serial.shortenNames.find("shorten-names checks: step deadline exceeded in ") != serial.shortenNames.npos);
    for (const unsigned jobs : {2u,4u}) {
      f.options.jobs = jobs; sameRenderingOutcome(f.run(),serial);
    }
  }
}

TEST(pipeline_jobs_expired_batch_has_no_launch_records) {
  for (const unsigned jobs : {1u,4u}) {
    Fixture f("int main(){return 0;}\n"); f.options.samples.clear(); f.options.jobs = jobs;
    // An already-expired phase exercises the no-launch path deterministically.
    f.options.stepTimeout = std::chrono::milliseconds(0);
    unsigned launched = 0;
    f.observeProcess = [&](const ProcessSpec&, bool entering) { if (entering) ++launched; };
    const auto result = f.run(); CHECK_EQ(result.exitCode,1);
    CHECK(result.diagnostic.find("step deadline exceeded") != result.diagnostic.npos);
    CHECK_EQ(launched,0u); CHECK(result.processes.empty());
  }
}

TEST(pipeline_default_reports_omit_scheduling_and_default_check_metadata) {
  Fixture f("int main(){return 0;}\n"); f.options.samples.clear(); f.options.noPrune = true;
  CHECK_EQ(f.options.jobs,std::min(4u,std::max(2u,std::thread::hardware_concurrency())));
  const auto defaults = f.run(); CHECK_EQ(defaults.exitCode,0); CHECK(defaults.optionLines.empty());
  CHECK(defaults.report.find("option jobs=") == defaults.report.npos);
  CHECK(defaults.report.find("option verify=") == defaults.report.npos);
  f.options.jobs = 1;
  const auto serial = f.run(); CHECK(serial.optionLines.empty());
  CHECK_EQ(stableReport(serial.report),stableReport(defaults.report));
  f.options.verifyFinal = true;
  const auto final = f.run(); CHECK_EQ(final.optionLines,(std::vector<std::string>{"verify=final"}));
}

TEST(pipeline_jobs_baseline_raw_builds_and_failure_precedence) {
  for (const auto* fault : equivalenceCases(
      {"", "both-build"}, {"baseline-build", "disabled", "compact-build", "shortenNames-build"})) {
    Fixture f("// comment\nint unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
    f.options.samples.clear(); f.options.shortenNames = true;
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1;
    const auto serial = f.run(fault);
    const auto serialProgress = std::exchange(progress,{});
    for (const unsigned jobs : {2u,3u,4u,8u}) {
      f.options.jobs = jobs;
      const auto parallel = f.run(fault);
      CHECK_EQ(parallel.bytes,serial.bytes); CHECK_EQ(parallel.artifact,serial.artifact);
      CHECK_EQ(parallel.exitCode,serial.exitCode);
      CHECK(stableReport(parallel.report) == stableReport(serial.report));
      CHECK_EQ(progress,serialProgress); progress.clear();
      if (std::string_view(fault).ends_with("build") && std::string_view(fault) != "compact-build" && std::string_view(fault) != "shortenNames-build") {
        CHECK_EQ(parallel.exitCode,1); CHECK(!parallel.keptWork);
        CHECK(parallel.report.find("baseline failed:") != parallel.report.npos);
        CHECK(std::none_of(parallel.processes.begin(),parallel.processes.end(),[](const auto& p) { return p.step == "raw checks"; }));
      }
    }
  }
}
TEST(pipeline_flat_link_failure_can_have_a_successfully_built_pruned_successor) {
  // Final success does not establish that earlier verification gates passed.
  // In the judge configuration the dead function creates a link failure. The
  // local original and raw build; the existing pipeline must emit raw.
  Fixture f("#ifdef DISTILL_FIXTURE_JUDGE\nextern int unavailable();\n"
            "int unused(){return unavailable();}\n#endif\nint main(){return 0;}\n");
  f.options.samples.clear();
  f.options.shortenNames = true;
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path)); f.options.profile = &profile;
  const auto result = f.run();
  CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"raw"); CHECK(!result.pruningModel);
  const auto flat = std::find_if(result.checks.begin(),result.checks.end(),[](const auto& c) {
    return c.artifact == "flat" && c.configuration && c.status != "passed";
  });
  CHECK(flat != result.checks.end());
  if (flat == result.checks.end()) return;
  auto successor = result.resolution.text;
  const auto begin = successor.find("int unused()");
  CHECK(begin != successor.npos); if (begin == successor.npos) return;
  successor.erase(begin,successor.find('}',begin) + 1 - begin);
  f.temp.write("successor.cpp",successor);
  ProcessSpec spec; spec.cwd = f.temp.path;
  spec.argv = flat->configuration->command.buildArgv(f.temp.path/"successor.cpp",f.temp.path/"successor.exe",true,{},true);
  const auto built = take(runProcess(spec)); CHECK_EQ(built.exitCode,0);
  f.options.verifyFinal = true;
  const auto final = f.run();
  CHECK_EQ(final.exitCode,0); CHECK_EQ(final.artifact,"raw"); CHECK(!final.pruningModel);
  CHECK_EQ(final.bytes,result.bytes);
}

TEST(pipeline_jobs_global_bound_and_baseline_raw_overlap) {
  for (const unsigned jobs : {2u,3u,4u,8u}) {
    Fixture f("int main(){return 0;}\n");
    f.options.samples.clear(); f.options.noPrune = true; f.options.jobs = jobs;
    std::mutex mutex;
    test::Rendezvous builds(2);
    unsigned active = 0, peak = 0;
    bool baselineActive = false, rawActive = false, baselineEntered = false, rawEntered = false, overlap = false;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
      const auto name = output == spec.argv.end() || output + 1 == spec.argv.end() ? std::string{} :
          pathToUtf8(pathFromUtf8(*(output + 1)).filename());
      {
        std::lock_guard lock(mutex);
        if (!entering) {
          --active;
          if (name == "baseline.exe") baselineActive = false;
          if (name == "raw.exe") rawActive = false;
          return;
        }
        ++active; peak = (std::max)(peak,active);
        if (name == "baseline.exe") baselineEntered = baselineActive = true;
        if (name == "raw.exe") rawEntered = rawActive = true;
        overlap |= baselineActive && rawActive;
      }
      if (name == "baseline.exe" || name == "raw.exe") builds.arriveAndWait();
    };
    const auto result = f.run();
    CHECK_EQ(result.exitCode,0); CHECK(baselineEntered); CHECK(rawEntered);
    CHECK_EQ(active,0u); CHECK(peak >= 1u && peak <= jobs);
    if (builds.completed()) CHECK(overlap);
  }
}

TEST(pipeline_jobs_matrix_baseline_overlaps_later_stages_and_faults_match_serial) {
  for (const auto* fault : equivalenceCases(
      {"", "baseline-build", "baseline-build-timeout", "baseline-build-cap", "baseline-build-throw", "baseline-build-no-output"},
      {"baseline-throw-error", "baseline-throw-standard", "baseline-throw-unknown"}))
    for (const auto* stage : {"resolution", "selection", "flat preprocessing", "flat build", "analysis"}) {
    Fixture f("#if 1\nint unused(){return 7;}\nint main(){return 0;}\n#endif\n");
    f.options.samples.clear();
    auto evaluator = std::make_unique<ObservedEvaluator>(std::move(f.evaluator));
    auto& observed = *evaluator; f.evaluator = std::move(evaluator);
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1; const auto serial = f.run(fault);
    const auto serialProgress = std::exchange(progress,{});
    for (const unsigned jobs : equivalenceCases({4u},{8u})) {
      f.options.jobs = jobs;
      test::Rendezvous overlap(2,std::chrono::seconds(2));
      std::atomic<bool> baselineActive = false, met = false;
      std::atomic<unsigned> evaluations = 0;
      const auto meet = [&] {
        if (met.exchange(true)) return;
        CHECK(baselineActive); overlap.arriveAndWait();
      };
      // Evaluation 1 is resolution; 2 is the selected configuration's
      // satisfaction check. Selection probes may be reused, so no process marks it.
      observed.observe = [&] {
        const auto n = ++evaluations;
        if ((std::string_view(stage) == "resolution" && n == 1) || (std::string_view(stage) == "selection" && n == 2)) meet();
      };
      f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
        const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
        const auto name = output == spec.argv.end() || output + 1 == spec.argv.end() ? std::string{} :
            pathToUtf8(pathFromUtf8(*(output + 1)).filename());
        if (name == "baseline.exe") {
          baselineActive = entering;
          if (entering) overlap.arriveAndWait();
        }
        if (!entering) return;
        const std::string_view target = stage;
        if ((target == "flat build" && name == "flat.exe") ||
            (target == "analysis" && spec.argv.size() == 3 && spec.argv[1] == "--internal-prune") ||
            (target == "flat preprocessing" && std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
             std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "flat.cpp"; }))) meet();
      };
      const auto parallel = f.run(fault);
      CHECK(met); CHECK(overlap.completed()); CHECK(!baselineActive);
      sameRenderingOutcome(parallel,serial); CHECK_EQ(progress,serialProgress); progress.clear();
      observed.observe = {}; f.observeProcess = {};
    }
  }
}

TEST(pipeline_jobs_global_bound_and_baseline_raw_flat_analysis_overlap) {
  for (const unsigned jobs : {4u,8u}) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
    f.options.samples.clear(); f.options.jobs = jobs;
    test::Rendezvous buildsAndWorker(4,std::chrono::seconds(2));
    std::mutex mutex;
    unsigned active = 0, peak = 0;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      {
        std::lock_guard lock(mutex);
        if (!entering) { --active; return; }
        peak = std::max(peak,++active);
      }
      const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
      const auto name = output == spec.argv.end() || output + 1 == spec.argv.end() ? std::string{} :
          pathToUtf8(pathFromUtf8(*(output + 1)).filename());
      if (name == "baseline.exe" || name == "raw.exe" || name == "flat.exe" ||
          (spec.argv.size() == 3 && spec.argv[1] == "--internal-prune")) buildsAndWorker.arriveAndWait();
    };
    const auto result = f.run();
    CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"pruned");
    CHECK(buildsAndWorker.completed()); CHECK_EQ(active,0u); CHECK(peak >= 4u && peak <= jobs);
  }
}

TEST(pipeline_jobs_deadline_baseline_later_steps_keep_fresh_deadlines) {
  using namespace std::chrono_literals;
  Fixture f("#if 1\nint unused(){return 7;}\nint main(){return 0;}\n#endif\n");
  f.options.samples.clear(); f.options.stepTimeout = 3000ms;
  auto evaluator = std::make_unique<ObservedEvaluator>(std::move(f.evaluator));
  auto& observed = *evaluator; f.evaluator = std::move(evaluator);
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  std::optional<PipelineResult> serial;
  std::vector<std::string> serialProgress;
  for (const unsigned jobs : {1u,4u,8u}) {
    f.options.jobs = jobs;
    std::atomic<bool> evaluated = false, selectionDelayed = false;
    // Delay resolution (evaluation 1) and selection's satisfaction check (2).
    std::atomic<unsigned> evaluations = 0;
    observed.observe = [&] {
      const auto n = ++evaluations; evaluated = true;
      if (n == 1) std::this_thread::sleep_for(1700ms);
      if (n == 2 && !selectionDelayed.exchange(true)) std::this_thread::sleep_for(1700ms);
    };
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      if (entering) return;
      if (std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "baseline.exe"; }))
        std::this_thread::sleep_for(1700ms);
      renderingDelay(spec,entering,"flat",1700ms,0ms);
      if (spec.argv.size() == 3 && spec.argv[1] == "--internal-prune") std::this_thread::sleep_for(1700ms);
    };
    const auto result = f.run(); CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"pruned");
    CHECK(evaluated); CHECK(selectionDelayed);
    if (!serial) { serial = result; serialProgress = std::exchange(progress,{}); }
    else { sameRenderingOutcome(result,*serial); CHECK_EQ(progress,serialProgress); progress.clear(); }
    observed.observe = {}; f.observeProcess = {};
  }
}

TEST(pipeline_jobs_deadline_baseline_flat_preprocessing_and_build_share_deadline) {
  using namespace std::chrono_literals;
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  f.options.samples.clear(); f.options.stepTimeout = 3000ms;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    if (!entering && std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "baseline.exe"; }))
      std::this_thread::sleep_for(1700ms);
    renderingDelay(spec,entering,"flat",1700ms,1700ms);
  };
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  f.options.jobs = 1; const auto serial = f.run();
  CHECK_EQ(serial.artifact,"raw"); CHECK(serial.diagnostic.find("flat checks: step deadline exceeded in ") != serial.diagnostic.npos);
  const auto serialProgress = std::exchange(progress,{});
  for (const unsigned jobs : {4u,8u}) {
    f.options.jobs = jobs;
    sameRenderingOutcome(f.run(),serial); CHECK_EQ(progress,serialProgress); progress.clear();
  }
}

TEST(pipeline_jobs_baseline_failure_precedes_resolution_and_satisfaction_throws) {
  // 0: distill Error, 1: std::exception, 2: a non-standard exception type.
  for (const unsigned kind : {0u,1u,2u}) for (const unsigned evaluation : {1u,2u}) {
    Fixture f("#if 1\nint main(){return 0;}\n#endif\n"); f.options.samples.clear();
    f.options.jobs = 1; const auto serial = f.run("baseline-build");
    auto evaluator = std::make_unique<ObservedEvaluator>(std::move(f.evaluator));
    auto& observed = *evaluator; f.evaluator = std::move(evaluator);
    for (const unsigned jobs : {4u,8u}) {
      unsigned calls = 0;
      observed.observe = [&] {
        if (++calls != evaluation) return;
        if (kind == 2) throw 7;
        if (kind == 1) throw std::runtime_error("test-only evaluator exception");
        throw Error{"test-only evaluator error"};
      };
      f.options.jobs = jobs;
      sameRenderingOutcome(f.run("baseline-build"),serial); CHECK_EQ(calls,evaluation);
      observed.observe = {};
    }
  }
}

TEST(pipeline_jobs_baseline_failure_survives_non_speculative_flat_fallback) {
  Fixture f("#if 1\nint main(){return 0;}\n#endif\n"); f.options.samples.clear();
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path));
  // The profile explicitly permits preprocessing with this opaque option, but
  // its selected command still disables speculative compilation.
  profile.flags.push_back("-fno-plt"); profile.inert.push_back("-fno-plt");
  f.options.profile = &profile;
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  f.options.jobs = 1; const auto serial = f.run("baseline-build");
  const auto serialProgress = std::exchange(progress,{});
  for (const unsigned jobs : {4u,8u}) {
    f.options.jobs = jobs;
    bool flatPreprocessed = false;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      if (entering && std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "flat.cpp"; }))
        flatPreprocessed = true;
    };
    sameRenderingOutcome(f.run("baseline-build"),serial); CHECK(flatPreprocessed);
    CHECK_EQ(progress,serialProgress); progress.clear();
  }
}

TEST(pipeline_jobs_deadline_baseline_wait_does_not_spend_flat_step_budget) {
  using namespace std::chrono_literals;
  Fixture f("int main(){return 0;}\n"); f.options.samples.clear(); f.options.noPrune = true;
  f.options.stepTimeout = 3000ms;
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path));
  profile.flags.push_back("-fno-plt"); profile.inert.push_back("-fno-plt");
  f.options.profile = &profile;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    if (!entering && std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "baseline.exe"; }))
      std::this_thread::sleep_for(1700ms);
    renderingDelay(spec,entering,"flat",0ms,1700ms);
  };
  f.options.jobs = 1; const auto serial = f.run(); CHECK_EQ(serial.artifact,"flat");
  for (const unsigned jobs : {4u,8u}) {
    f.options.jobs = jobs; sameRenderingOutcome(f.run(),serial);
  }
}

// These runs have no samples, so raw/flat builds can overlap successor work.
// The serial-equivalence fault matrix: every fault x rendering option x
// verification mode, compared against --jobs 1 at 2, 3, 4 and 8 jobs. Split in
// three tests (baseline, raw/flat and rendering faults). Other
// platforms than Linux keep representative faults at 2, 3 and 8 jobs.
static void checkGatesMatchSerial(std::initializer_list<const char*> representative,
                                  std::initializer_list<const char*> additional) {
  for (const auto* fault : equivalenceCases(representative,additional))
    for (const bool shorten : {false,true}) for (const bool verifyFinal : {false,true}) {
    Fixture f("// comment\nint unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
    f.options.samples.clear(); f.options.shortenNames = shorten; f.options.compactWhitespace = !shorten;
    f.options.verifyFinal = verifyFinal;
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1;
    const auto serial = f.run(fault);
    const auto serialProgress = std::exchange(progress,{});
    for (const unsigned jobs : equivalenceCases({2u,3u,8u},{4u})) {
      f.options.jobs = jobs;
      std::atomic<bool> flatPreprocessed = false, pruningStarted = false;
      f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
        if (!entering) return;
        if (spec.argv.size() == 3 && spec.argv[1] == "--internal-prune") pruningStarted = true;
        if (std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
            std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) {
              return pathFromUtf8(arg).filename() == "flat.cpp";
            })) flatPreprocessed = true;
      };
      const auto parallel = f.run(fault);
      CHECK_EQ(parallel.exitCode,serial.exitCode); CHECK_EQ(parallel.bytes,serial.bytes);
      CHECK_EQ(parallel.artifact,serial.artifact); CHECK_EQ(parallel.verification,serial.verification);
      CHECK_EQ(parallel.runtime,serial.runtime); CHECK_EQ(parallel.resultLine,serial.resultLine);
      CHECK_EQ(parallel.assumptions,serial.assumptions); CHECK_EQ(parallel.optionLines,serial.optionLines);
      CHECK_EQ(stableReport(parallel.lineMarkers),stableReport(serial.lineMarkers));
      CHECK_EQ(stableReport(parallel.compactWhitespace),stableReport(serial.compactWhitespace));
      CHECK_EQ(stableReport(parallel.shortenNames),stableReport(serial.shortenNames));
      CHECK_EQ(parallel.resolution.text,serial.resolution.text);
      CHECK_EQ(parallel.pruningModel.has_value(),serial.pruningModel.has_value());
      CHECK_EQ(parallel.retention.has_value(),serial.retention.has_value());
      CHECK_EQ(parallel.keptWork.has_value(),serial.keptWork.has_value());
      // A kept work directory holds no files of rolled-back speculative phases.
      const auto listing = [](const std::optional<std::filesystem::path>& dir) {
        std::set<std::string> names;
        if (dir) for (const auto& entry : std::filesystem::directory_iterator(*dir)) names.insert(pathToUtf8(entry.path().filename()));
        return names;
      };
      CHECK(listing(parallel.keptWork) == listing(serial.keptWork));
      CHECK_EQ(stableReport(parallel.diagnostic),stableReport(serial.diagnostic));
      CHECK_EQ(stableReport(parallel.report),stableReport(serial.report));
      CHECK_EQ(parallel.processes.size(),serial.processes.size());
      CHECK_EQ(parallel.checks.size(),serial.checks.size());
      CHECK_EQ(progress,serialProgress); progress.clear();
      if (std::string_view(fault).starts_with("baseline-")) {
        CHECK_EQ(parallel.exitCode,1); CHECK(!parallel.keptWork);
        CHECK(parallel.diagnostic.starts_with("baseline failed: "));
        const bool reachedFlat = jobs >= 4 && std::string_view(fault).find("+raw-preprocess") == std::string_view::npos;
        CHECK_EQ(flatPreprocessed,reachedFlat);
        CHECK_EQ(pruningStarted,reachedFlat);
        CHECK_EQ(parallel.checks.size(),1u); CHECK(!parallel.pruningModel); CHECK(!parallel.retention);
        CHECK(std::none_of(parallel.processes.begin(),parallel.processes.end(),[](const auto& p) {
          return p.step != "probe local compiler" && p.step != "baseline build";
        }));
      } else if (std::string_view(fault).starts_with("raw-build") || std::string_view(fault) == "raw-compare") {
        CHECK(flatPreprocessed);
        CHECK_EQ(parallel.exitCode,1); CHECK(parallel.keptWork);
        CHECK(parallel.diagnostic.starts_with("raw failed: "));
        CHECK_EQ(pruningStarted,jobs >= 3);
        CHECK(!parallel.pruningModel); CHECK(!parallel.retention);
        CHECK(std::none_of(parallel.processes.begin(),parallel.processes.end(),[](const auto& p) {
          return p.step == "select configuration" || p.step == "flat checks";
        }));
      } else {
        CHECK(flatPreprocessed);
        CHECK(pruningStarted);
        if (std::string_view(fault).starts_with("flat-build")) {
          CHECK_EQ(parallel.artifact,"raw"); CHECK(!parallel.pruningModel); CHECK(!parallel.retention);
          CHECK(parallel.diagnostic.find("flat rejected: ") != parallel.diagnostic.npos);
          CHECK(std::none_of(parallel.processes.begin(),parallel.processes.end(),[](const auto& p) {
            return p.step == "pruning analysis" || p.step == "render pruned" || p.step == "pruned checks";
          }));
        }
      }
    }
  }
}

TEST(pipeline_jobs_matrix_baseline_gates_match_serial) {
  checkGatesMatchSerial({"baseline-build", "baseline-build-timeout", "baseline-build-cap",
       "baseline-build-throw", "baseline-build-no-output"},
      {"baseline-throw-error", "baseline-throw-standard", "baseline-throw-unknown",
       "baseline-build+raw-preprocess", "baseline-build+raw-build",
       "baseline-build+raw-compare", "baseline-build+raw-compare-worker-unknown",
       "baseline-build+flat-preprocess", "baseline-build+flat-build",
       "baseline-build-timeout+flat-build-cap", "baseline-build-cap+raw-build-timeout",
       "baseline-build-no-output+flat-build-throw", "baseline-build+disabled", "baseline-build+render"});
}


TEST(pipeline_jobs_matrix_raw_flat_gates_match_serial) {
  checkGatesMatchSerial({"", "raw-compare", "raw-build", "flat-build", "raw-build-timeout", "flat-build-throw"},
      {"disabled", "render", "raw-build-and-flat-preprocess", "flat-build-timeout",
       "raw-build-cap", "flat-build-cap", "raw-build-throw",
       "raw-build-no-output", "flat-build-no-output"});
}

TEST(pipeline_jobs_matrix_rendering_gates_match_serial) {
  checkGatesMatchSerial({"pruned-build", "unmarked-build", "compact-preprocess",
       "shortened-build-timeout", "rendering-builds"},
      {"pruned-build-timeout", "pruned-build-cap", "compact-build", "shortened-build",
       "unmarked-build-timeout", "compact-build-timeout",
       "unmarked-build-cap", "compact-build-cap", "shortened-build-cap",
       "unmarked-preprocess", "compact-and-shortened-build",
       "rendering-timeouts", "rendering-caps"});
}

namespace {
bool pruningWorker(const ProcessSpec& spec) {
  return spec.argv.size() >= 3 && spec.argv[1] == "--internal-prune";
}
bool flatPreprocessing(const ProcessSpec& spec) {
  return std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
      std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) { return pathFromUtf8(arg).filename() == "flat.cpp"; });
}
void sameAnalysisOutcome(const PipelineResult& parallel, const PipelineResult& serial) {
  sameRenderingOutcome(parallel,serial);
  CHECK_EQ(parallel.verification,serial.verification); CHECK_EQ(parallel.resultLine,serial.resultLine);
  CHECK_EQ(parallel.assumptions,serial.assumptions); CHECK_EQ(parallel.optionLines,serial.optionLines);
  CHECK_EQ(parallel.lineMarkers,serial.lineMarkers); CHECK_EQ(parallel.compactWhitespace,serial.compactWhitespace);
  CHECK_EQ(parallel.squeezeBlankLines,serial.squeezeBlankLines);
  CHECK_EQ(parallel.shortenNames,serial.shortenNames); CHECK_EQ(parallel.resolution.text,serial.resolution.text);
  CHECK_EQ(parallel.pruningModel.has_value(),serial.pruningModel.has_value());
  CHECK_EQ(parallel.retention.has_value(),serial.retention.has_value());
  CHECK_EQ(parallel.keptWork.has_value(),serial.keptWork.has_value());
  CHECK_EQ(parallel.pruningCache,serial.pruningCache);
  const auto files = [](const std::optional<std::filesystem::path>& directory) {
    std::map<std::string,std::string> listing;
    if (directory) for (const auto& entry : std::filesystem::recursive_directory_iterator(*directory)) {
      const auto name = pathToUtf8(entry.path().lexically_relative(*directory));
      listing[name] = entry.path().extension() == ".cpp" ? test::read(entry.path()) : "";
    }
    return listing;
  };
  CHECK_EQ(files(parallel.keptWork),files(serial.keptWork));
}
Profile syntheticNativeProfile(Fixture& f) {
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path));
  f.syntheticNative = true;
  profile.compiler = {CompilerFamily::gcc,15,2,0}; profile.triple = "x86_64-linux-gnu";
  profile.dialect = {"c++23",false,202302}; profile.flags.push_back("-march=native");
  profile.check = {pathToUtf8(f.gcc)};
  f.command = take(parseCompileCommand({pathToUtf8(f.gcc),"-std=c++23","-march=native","main.cpp"},f.temp.path));
  return profile;
}
void analysisMatrix(Fixture& f, const std::string& fault) {
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  f.options.jobs = 1; const auto serial = f.run(fault);
  const auto serialProgress = std::exchange(progress,{});
  for (const unsigned jobs : equivalenceCases({2u,3u,8u},{4u})) {
    f.options.jobs = jobs;
    sameAnalysisOutcome(f.run(fault),serial);
    CHECK_EQ(progress,serialProgress); progress.clear();
  }
  f.options.progress = {};
}
}

TEST(pipeline_jobs_matrix_analysis_overlaps_flat_compare_and_respects_bound) {
  for (const unsigned jobs : equivalenceCases({1u,2u,3u,8u},{4u})) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
    f.options.samples.clear(); f.options.jobs = jobs;
    test::Rendezvous overlap(2,std::chrono::seconds(2));
    std::mutex mutex;
    unsigned active = 0, peak = 0;
    bool workerActive = false, flatActive = false, met = false;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      const bool worker = pruningWorker(spec), flat = flatPreprocessing(spec);
      {
        std::lock_guard lock(mutex);
        if (entering) { ++active; peak = std::max(peak,active); } else --active;
        if (worker) workerActive = entering;
        if (flat) flatActive = entering;
        met |= workerActive && flatActive;
      }
      if (entering && jobs >= 3 && (worker || flat)) overlap.arriveAndWait();
    };
    const auto result = f.run(); CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"pruned");
    CHECK_EQ(active,0u); CHECK(peak <= jobs);
    CHECK_EQ(met,jobs >= 3); CHECK_EQ(overlap.completed(),jobs >= 3);
    // Buffered worker records appear only after every flat-check record.
    bool analysis = false;
    for (const auto& p : result.processes) {
      if (p.step == "pruning analysis") analysis = true;
      if (p.step == "flat checks") CHECK(!analysis);
      if (pruningWorker(p.spec)) CHECK_EQ(p.step,"pruning analysis");
    }
  }
}

TEST(pipeline_jobs_matrix_raw_flat_comparison_overlaps_resolution_selection_and_analysis) {
  using TraceClock = std::chrono::steady_clock;
  for (const auto* fault : {"","raw-compare"}) for (const unsigned jobs : {1u,2u,3u,4u,8u}) {
    Fixture f("#if 1\nint unused(){return 7;}\nint main(){return 0;}\n#endif\n");
    f.options.samples.clear(); f.options.jobs = jobs;
    // Make comparison CPU work observable without adding a production hook or
    // relying on a speedup threshold. Compiler/worker inputs remain tiny.
    f.preprocessedSuffix = "# 1 \"comparison-padding\"\n";
    for (unsigned i = 0; i < 262144; ++i) f.preprocessedSuffix += "int comparison_padding;\n";
    const auto origin = TraceClock::now();
    Timings timings(origin); f.options.timings = &timings;
    std::atomic<double> workerStarted = 0;
    std::atomic<unsigned> active = 0, peak = 0;
    std::promise<void> baselineFinished;
    const auto baselineDone = baselineFinished.get_future().share();
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      const auto hasFile = [&](std::string_view name) {
        return std::any_of(spec.argv.begin(),spec.argv.end(),[&](const auto& arg) {
          return pathFromUtf8(arg).filename() == name;
        });
      };
      if (!entering) {
        if (hasFile("baseline.exe")) baselineFinished.set_value();
        --active; return;
      }
      const auto count = ++active;
      auto previous = peak.load();
      while (previous < count && !peak.compare_exchange_weak(previous,count)) {}
      // Remove unrelated baseline-compiler latency from the overlap assertion,
      // including the baseline join at jobs 2 and 3.
      if (hasFile("raw.cpp") && std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end()) baselineDone.wait();
      if (pruningWorker(spec)) workerStarted = std::chrono::duration<double,std::milli>(TraceClock::now() - origin).count();
    };
    const bool rejected = std::string_view(fault) == "raw-compare";
    const auto result = f.run(fault); CHECK_EQ(result.exitCode,rejected ? 1 : 0);
    CHECK_EQ(result.artifact,rejected ? "" : "pruned");
    CHECK_EQ(active,0u); CHECK(peak <= jobs);
    const auto trace = f.temp.path / "phases.txt";
    CHECK(timings.writeWorker(trace));
    std::ifstream input(trace);
    std::map<std::string,std::pair<double,double>> phases;
    std::string name, thread; double start = 0, end = 0;
    while (input >> std::quoted(name) >> start >> end >> std::quoted(thread)) phases[name] = {start,end};
    const auto comparison = phases.at("raw preprocessed comparison");
    for (const auto* phase : {"resolution","configuration selection"}) {
      if (rejected && jobs == 1) { CHECK(!phases.contains(phase)); continue; }
      const auto interval = phases.at(phase);
      const bool overlap = interval.first < comparison.second && comparison.first < interval.second;
      CHECK_EQ(overlap,jobs > 1);
    }
    CHECK_EQ(workerStarted > 0,!rejected || jobs >= 3);
    CHECK_EQ(workerStarted > 0 && workerStarted < comparison.second,jobs >= 3);
  }
}

TEST(pipeline_jobs_matrix_raw_flat_comparison_failure_discards_successor_results) {
  for (const auto* fault : {"raw-compare","raw-compare-worker-unknown"}) {
    Fixture f("#if 1\nint unused(){return 7;}\nint main(){return 0;}\n#endif\n");
    f.options.samples.clear(); f.options.cacheDirectory = f.temp.path / "cache";
    f.options.jobs = 1; const auto serial = f.run(fault);
    CHECK_EQ(serial.exitCode,1); CHECK(serial.keptWork);
    CHECK(serial.diagnostic.starts_with("raw failed: "));
    CHECK(serial.resolution.text.empty()); CHECK(serial.resolution.decisions.empty());
    CHECK(!serial.pruningModel); CHECK(!serial.retention);
    analysisMatrix(f,fault);
    // A successful merge and a rejected merge use the same raw gate, with no
    // condition evaluation or later files/diagnostics in the kept directory.
    f.options.mergeOnly = true;
    analysisMatrix(f,""); analysisMatrix(f,fault);
  }
}

TEST(pipeline_jobs_matrix_raw_flat_resolution_and_selection_failures_match_serial) {
  for (const unsigned evaluation : {1u,2u}) for (const bool rawFails : {false,true})
    for (const unsigned kind : {0u,1u,2u}) {
    if (!rawFails && kind) continue;
    Fixture f("#if 1\nint main(){return 0;}\n#endif\n"); f.options.samples.clear();
    auto evaluator = std::make_unique<ObservedEvaluator>(std::move(f.evaluator));
    auto& observed = *evaluator; f.evaluator = std::move(evaluator);
    unsigned calls = 0;
    observed.observe = [&] {
      if (++calls != evaluation) return;
      if (kind == 2) throw 42;
      if (kind == 1) throw std::runtime_error("test-only evaluator exception");
      throw Error{"test-only evaluator error"};
    };
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    const auto fault = rawFails ? "raw-compare" : "";
    f.options.jobs = 1; const auto serial = f.run(fault);
    CHECK_EQ(serial.exitCode,rawFails ? 1 : 0);
    if (!rawFails) CHECK(serial.diagnostic.find("test-only evaluator error") != serial.diagnostic.npos);
    const auto serialProgress = std::exchange(progress,{});
    for (const unsigned jobs : {2u,3u,4u,8u}) {
      calls = 0; f.options.jobs = jobs;
      sameAnalysisOutcome(f.run(fault),serial);
      CHECK_EQ(progress,serialProgress); progress.clear();
    }
  }
  Fixture disabled("int main(){return __COUNTER__;}\n"); disabled.options.samples.clear();
  analysisMatrix(disabled,""); analysisMatrix(disabled,"raw-compare");
}

TEST(pipeline_jobs_deadline_raw_preprocessing_comparison_and_build_share_budget) {
  using namespace std::chrono_literals;
  Fixture f("#if 1\nint main(){return 0;}\n#endif\n");
  f.options.samples.clear(); f.options.stepTimeout = 3000ms;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    if (entering && std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) {
          return pathFromUtf8(arg).filename() == "raw.exe";
        })) CHECK(spec.timeout < 1500ms);
    renderingDelay(spec,entering,"raw",1700ms,1700ms);
  };
  f.options.jobs = 1; const auto serial = f.run();
  CHECK_EQ(serial.exitCode,1); CHECK(serial.keptWork);
  CHECK(serial.diagnostic.starts_with("raw failed: raw checks: step deadline exceeded"));
  for (const unsigned jobs : {2u,3u,4u,8u}) {
    f.options.jobs = jobs; sameAnalysisOutcome(f.run(),serial);
  }
}

TEST(pipeline_jobs_matrix_analysis_faults_match_serial) {
  for (const auto* fault : equivalenceCases(
      {"", "flat-preprocess", "flat-compare", "flat-build", "worker-failure", "worker-throw", "worker-timeout"},
      {"flat-preprocess-throw", "flat-build-throw", "flat-build-timeout", "raw-build", "raw-build-worker-throw",
       "baseline-build", "baseline-build+worker-throw", "baseline-build+flat-compare",
       "baseline-build+flat-preprocess-throw", "baseline-build+worker-throw-unknown",
       "raw-build-worker-unknown", "flat-build-worker-unknown", "worker-error", "worker-cap", "worker-timeout-once", "disabled", "render"})) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.samples.clear();
    analysisMatrix(f,fault);
  }
}

TEST(pipeline_jobs_matrix_analysis_cache_status_matches_serial) {
  // The speculative attempt buffers the worker's cache status with its other
  // effects: published when consumed, dropped when the attempt is discarded.
  for (const auto* fault : equivalenceCases({"", "flat-compare", "worker-failure"},
                                            {"flat-build", "worker-timeout-once", "baseline-build"})) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.samples.clear();
    f.options.cacheDirectory = f.temp.path / "cache";
    f.options.jobs = 1; const auto serial = f.run(fault);
    if (std::string_view(fault).empty()) CHECK_EQ(serial.pruningCache,"hit");
    if (std::string_view(fault) == "flat-compare") CHECK_EQ(serial.pruningCache,"not stored: analysis not run");
    analysisMatrix(f,fault);
  }
}

TEST(pipeline_jobs_matrix_analysis_unknown_worker_exception_is_awaited) {
  Fixture f("int main(){return 0;}\n"); f.options.samples.clear();
  std::vector<std::string> progress, serialProgress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  for (const unsigned jobs : equivalenceCases({1u,2u,3u,8u},{4u})) {
    f.options.jobs = jobs;
    bool caught = false;
    try { f.run("worker-throw-unknown"); } catch (int value) { caught = true; CHECK_EQ(value,42); }
    CHECK(caught);
    if (jobs == 1) serialProgress = progress;
    else CHECK_EQ(progress,serialProgress);
    progress.clear();
    // Unwinding has awaited the worker and removed its entire work tree.
    for (const auto& entry : std::filesystem::directory_iterator(f.temp.path))
      CHECK(!pathToUtf8(entry.path().filename()).starts_with(".distill-"));
  }
}

TEST(pipeline_jobs_matrix_analysis_keep_options_and_demotion_match_serial) {
  for (const auto* keep : {"unused","missing"}) for (const bool noPrune : {false,true}) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.samples.clear();
    f.options.keep = {keep}; f.options.noPrune = noPrune;
    f.options.assumeInstantiationEffects = false; f.options.assumeLibrarySpelledMembers = false;
    f.options.assumeUnspelledFunctions = false; f.options.assumeIdempotentStandardHeaders = false;
    f.options.assumeUnobservedGuardMacros = false; f.options.assumeLibrarySpelledNames = false;
    f.options.assumeUninstantiatedBodies = false; f.options.assumeDiscardedArms = false;
    f.options.assumeConstrainedOutMembers = false; f.options.assumeArityDeadGuides = false;
    f.options.shortenNames = true;
    analysisMatrix(f,""); analysisMatrix(f,"flat-build");
  }
  // The host disagrees with a judge-only macro fact. Selection demotes the
  // conditional and publishes that resolution before starting analysis.
  Fixture f("#if DISTILL_FIXTURE_JUDGE\nint chosen(){return 1;}\n#else\nint chosen(){return 2;}\n#endif\nint main(){return chosen()-2;}\n");
  f.options.samples.clear();
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path));
  profile.flags.erase(std::find(profile.flags.begin(),profile.flags.end(),"-DDISTILL_FIXTURE_JUDGE=1"));
  f.options.profile = &profile;
  analysisMatrix(f,"");
  const auto result = f.run(); CHECK(result.diagnostic.find("flat: demoted") != result.diagnostic.npos);
}

TEST(pipeline_jobs_matrix_analysis_native_gate_faults_match_serial) {
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.samples.clear();
  auto profile = syntheticNativeProfile(f); f.options.profile = &profile;
  for (const auto* fault : equivalenceCases({"", "native-failure", "native-throw"},{"native-timeout", "native-timeout-once"})) {
    std::atomic<unsigned> nativeCalls = 0;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      if (entering && pathToUtf8(spec.cwd.filename()).starts_with(".distill-native-")) ++nativeCalls;
    };
    analysisMatrix(f,fault); CHECK(nativeCalls > 0);
  }
}

TEST(pipeline_jobs_matrix_analysis_retry_rung_stays_serial) {
  Fixture f("int main(){if constexpr(false){int value=123;value+=456;value+=789;value+=123;value+=456;value+=789;return value;}return 0;}\n");
  f.options.samples.clear();
  auto profile = take(testing::captureProfile(f.gcc,f.temp.path)); f.options.profile = &profile;
  for (const auto* fault : {"retry-build","retry-worker-throw"}) {
    std::atomic<unsigned> workers = 0;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) { if (entering && pruningWorker(spec)) ++workers; };
    analysisMatrix(f,fault);
    CHECK_EQ(workers,2u * (1u + equivalenceCases({2u,3u,8u},{4u}).size()));
    const auto result = f.run(fault);
    CHECK(result.diagnostic.find("retried without A16, A18, A19 and D3j") != result.diagnostic.npos);
  }
}

TEST(pipeline_jobs_deadline_analysis_keeps_fresh_budget_after_flat_checks) {
  using namespace std::chrono_literals;
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  f.options.samples.clear(); f.options.stepTimeout = 3000ms;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    renderingDelay(spec,entering,"flat",1700ms,0ms);
    if (entering && pruningWorker(spec)) CHECK(spec.timeout > 2500ms);
    if (!entering && pruningWorker(spec)) std::this_thread::sleep_for(1700ms);
  };
  analysisMatrix(f,"");
}

TEST(pipeline_jobs_deadline_analysis_native_and_worker_share_budget) {
  using namespace std::chrono_literals;
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  f.options.samples.clear(); f.options.stepTimeout = 3000ms;
  auto profile = syntheticNativeProfile(f); f.options.profile = &profile;
  std::atomic<unsigned> workers = 0;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    if (!entering && pathToUtf8(spec.cwd.filename()).starts_with(".distill-native-") &&
        std::find(spec.argv.begin(),spec.argv.end(),"-dU") != spec.argv.end()) std::this_thread::sleep_for(1700ms);
    if (entering && pruningWorker(spec)) { ++workers; CHECK(spec.timeout < 1500ms); }
    if (!entering && pruningWorker(spec)) std::this_thread::sleep_for(1700ms);
  };
  analysisMatrix(f,""); CHECK(workers > 0);
}

TEST(pipeline_jobs_deadline_analysis_expired_speculation_repeats_serially) {
  using namespace std::chrono_literals;
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  f.options.samples.clear(); f.options.stepTimeout = 1500ms;
  // Only the early worker is slow. Serial (including the repeated attempt)
  // has a fresh budget and succeeds. Predecessor progress is still buffered.
  f.options.jobs = 1; const auto serial = f.run(); CHECK_EQ(serial.artifact,"pruned");
  for (const unsigned jobs : {3u,4u,8u}) {
    std::atomic<unsigned> workers = 0;
    // Hold flat preprocessing until the speculative worker has entered.
    test::Rendezvous early(2,2s);
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      if (entering && flatPreprocessing(spec)) early.arriveAndWait();
      if (entering && pruningWorker(spec) && ++workers == 1) { early.arriveAndWait(); std::this_thread::sleep_for(1700ms); }
    };
    f.options.jobs = jobs; sameAnalysisOutcome(f.run(),serial); CHECK_EQ(workers,2u); CHECK(early.completed());
  }
}

TEST(pipeline_jobs_deadline_analysis_timeout_matches_serial) {
  using namespace std::chrono_literals;
  Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
  f.options.samples.clear(); f.options.stepTimeout = 1500ms;
  f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
    if (!entering && pruningWorker(spec)) std::this_thread::sleep_for(1700ms);
  };
  analysisMatrix(f,"");
}

TEST(pipeline_jobs_flat_failure_precedes_pruning_keep_error) {
  Fixture f("int main(){return 0;}\n"); f.options.samples.clear(); f.options.keep = {"missing"};
  std::vector<std::string> progress;
  f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
  f.options.jobs = 1;
  const auto serial = f.run("flat-build");
  const auto serialProgress = std::exchange(progress,{});
  f.options.jobs = 2;
  const auto parallel = f.run("flat-build");
  CHECK_EQ(parallel.exitCode,1); CHECK_EQ(parallel.exitCode,serial.exitCode);
  CHECK_EQ(stableReport(parallel.report),stableReport(serial.report));
  CHECK_EQ(progress,serialProgress); CHECK(!parallel.pruningModel); CHECK(!parallel.retention);
  CHECK(parallel.diagnostic.find("requires a checked flat configuration") != parallel.diagnostic.npos);
}

TEST(pipeline_jobs_global_bound_and_raw_flat_analysis_overlap) {
  for (const unsigned jobs : {1u,2u,3u,4u,8u}) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n");
    f.options.samples.clear(); f.options.jobs = jobs;
    std::mutex mutex;
    test::Rendezvous rawAndFlat(2,std::chrono::seconds(2)), flatAndWorker(2,std::chrono::seconds(2));
    test::Rendezvous rawFlatWorker(3,std::chrono::seconds(2));
    unsigned active = 0, peak = 0;
    bool tripleOverlap = false;
    bool rawActive = false, flatActive = false, preprocessingActive = false, workerActive = false;
    bool rawOverlap = false, flatOverlap = false;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
      const auto name = output == spec.argv.end() || output + 1 == spec.argv.end() ? std::string{} :
          pathToUtf8(pathFromUtf8(*(output + 1)).filename());
      const bool flatPreprocess = std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end() &&
          std::any_of(spec.argv.begin(),spec.argv.end(),[](const auto& arg) {
            return pathFromUtf8(arg).filename() == "flat.cpp";
          });
      const bool worker = spec.argv.size() == 3 && spec.argv[1] == "--internal-prune";
      {
        std::lock_guard lock(mutex);
        if (!entering) {
          --active;
          if (name == "raw.exe") rawActive = false;
          if (name == "flat.exe") flatActive = false;
          if (flatPreprocess) preprocessingActive = false;
          if (worker) workerActive = false;
          return;
        }
        ++active; peak = (std::max)(peak,active);
        if (name == "raw.exe") rawActive = true;
        if (name == "flat.exe") flatActive = true;
        if (flatPreprocess) preprocessingActive = true;
        if (worker) workerActive = true;
        rawOverlap |= rawActive && preprocessingActive;
        flatOverlap |= flatActive && workerActive;
        tripleOverlap |= rawActive && flatActive && workerActive;
      }
      if (jobs > 1) {
        if (name == "raw.exe" || flatPreprocess) rawAndFlat.arriveAndWait();
        if (jobs >= 3 && (name == "raw.exe" || name == "flat.exe" || worker)) rawFlatWorker.arriveAndWait();
        if (name == "flat.exe" || worker) flatAndWorker.arriveAndWait();
      }
    };
    const auto result = f.run();
    CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"pruned");
    CHECK_EQ(active,0u); CHECK(peak >= 1u && peak <= jobs);
    if (jobs == 1) { CHECK_EQ(peak,1u); CHECK(!rawOverlap); CHECK(!flatOverlap); }
    else {
      CHECK(rawAndFlat.completed()); CHECK(rawOverlap);
      CHECK(flatAndWorker.completed()); CHECK(flatOverlap);
      if (jobs >= 3) { CHECK(rawFlatWorker.completed()); CHECK(tripleOverlap); }
    }
  }
}

TEST(pipeline_jobs_rendering_builds_overlap_pruned_and_respect_bound) {
  for (const unsigned jobs : {1u,2u,3u,4u,8u}) for (const bool verifyFinal : {false,true}) {
    Fixture f("int unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
    f.options.samples.clear(); f.options.jobs = jobs; f.options.shortenNames = true;
    f.options.verifyFinal = verifyFinal;
    const auto expected = jobs == 1 ? 1u : verifyFinal ? 2u : std::min(jobs,4u);
    test::Rendezvous builds(expected,std::chrono::seconds(2));
    std::mutex mutex;
    unsigned active = 0, peak = 0, renderingActive = 0, renderingPeak = 0;
    bool prunedActive = false, overlap = false;
    f.observeProcess = [&](const ProcessSpec& spec, bool entering) {
      const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
      const auto name = output == spec.argv.end() || output + 1 == spec.argv.end() ? std::string{} :
          pathToUtf8(pathFromUtf8(*(output + 1)).filename());
      const bool rendering = name == "pruned.exe" || name == "unmarked.exe" || name == "compact.exe" || name == "shortened.exe";
      {
        std::lock_guard lock(mutex);
        if (!entering) {
          --active;
          if (rendering) --renderingActive;
          if (name == "pruned.exe") prunedActive = false;
          return;
        }
        ++active; peak = std::max(peak,active);
        if (rendering) { ++renderingActive; renderingPeak = std::max(renderingPeak,renderingActive); }
        if (name == "pruned.exe") prunedActive = true;
        overlap |= prunedActive && renderingActive > 1;
      }
      if (rendering) builds.arriveAndWait();
    };
    const auto result = f.run();
    CHECK_EQ(result.exitCode,0); CHECK_EQ(result.artifact,"pruned");
    CHECK_EQ(active,0u); CHECK(peak <= jobs); CHECK_EQ(renderingActive,0u);
    CHECK(builds.completed()); CHECK_EQ(renderingPeak,expected);
    CHECK_EQ(overlap,jobs > 1);
  }
}

TEST(pipeline_jobs_existing_cases_and_final_flat_build_fallback) {
  struct Case { const char* name; const char* fault; const char* artifact; };
  for (const auto& c : equivalenceCases(
      {Case{"strip_define_no_prune","","flat"}, Case{"resolver_fault","flat-build","raw"}},
      {Case{"no_profile","","flat"}, Case{"local_macro_unknown","","flat"},
       Case{"counter","","raw"}, Case{"strict","","flat"}})) {
    const auto directory = std::filesystem::path(DISTILL_PIPELINE_CASES) / c.name;
    Fixture f(test::read(directory/"main.cpp"));
    std::istringstream commands(test::read(directory/"cmd.txt"));
    std::string line, response;
    while (std::getline(commands,line)) if (!line.empty() && !line.starts_with('#')) {
      std::istringstream input(line); std::string compiler, flags;
      input >> compiler; std::getline(input,flags); response += flags + '\n';
    }
    f.temp.write("case.rsp",response);
    f.command = take(parseCompileCommand({pathToUtf8(f.gcc),"@case.rsp"},f.temp.path)); f.options.noPrune = true;
    f.options.strict = std::string_view(c.name) == "strict";
    f.options.stripComments = std::string_view(c.name) == "strip_define_no_prune";
    if (!f.options.stripComments) f.options.samples.clear();
    f.options.jobs = 1;
    const auto serial = f.run(c.fault); CHECK_EQ(serial.artifact,c.artifact);
    f.options.jobs = 4;
    const auto parallel = f.run(c.fault);
    CHECK_EQ(parallel.bytes,serial.bytes); CHECK_EQ(parallel.exitCode,serial.exitCode);
    CHECK_EQ(parallel.artifact,serial.artifact); CHECK(stableReport(parallel.report) == stableReport(serial.report));
  }
}

TEST(pipeline_jobs_unmodelled_flags_keep_processes_serial) {
  Fixture f("int main(){return 0;}\n"); f.options.samples.clear();
  f.command = take(parseCompileCommand({pathToUtf8(f.gcc),"-std=gnu++20","-fwrapv","main.cpp"},f.temp.path));
  f.options.jobs = 1;
  const auto serial = f.run(); f.options.jobs = 4;
  unsigned active = 0, peak = 0;
  std::mutex mutex;
  f.observeProcess = [&](const ProcessSpec&, bool entering) {
    std::lock_guard lock(mutex);
    if (entering) { ++active; peak = (std::max)(peak,active); } else --active;
  };
  const auto parallel = f.run(); CHECK_EQ(peak,1u); CHECK_EQ(active,0u);
  CHECK_EQ(parallel.bytes,serial.bytes); CHECK_EQ(parallel.exitCode,serial.exitCode);
  CHECK(stableReport(parallel.report) == stableReport(serial.report));
}

TEST(pipeline_jobs_inline_failure_preserves_baseline_failure_precedence) {
  for (const auto* header : {"<cstddef>", "\"missing.h\""}) {
    Fixture f("#define HEADER " + std::string(header) + "\n#include HEADER\nint main(){return 0;}\n");
    f.options.samples.clear();
    f.options.jobs = 1;
    const auto serial = f.run(); CHECK_EQ(serial.exitCode,1);
    f.options.jobs = 4;
    const auto parallel = f.run();
    CHECK_EQ(parallel.exitCode,serial.exitCode); CHECK_EQ(parallel.bytes,serial.bytes);
    CHECK(stableReport(parallel.report) == stableReport(serial.report));
    CHECK(!parallel.keptWork);
  }
}

namespace {
std::vector<std::string> buildStages(const PipelineResult& result) {
  std::vector<std::string> stages;
  for (const auto& process : result.processes) {
    const auto& args = process.spec.argv;
    if (std::find(args.begin(),args.end(),"-E") != args.end()) continue;
    const auto output = std::find(args.begin(),args.end(),"-o");
    if (output != args.end() && output + 1 != args.end()) {
      const auto path = pathFromUtf8(*(output + 1));
      if (path.extension() == ".exe") stages.push_back(pathToUtf8(path.stem()));
    }
  }
  return stages;
}
}

TEST(pipeline_verify_final_matches_all_when_renderings_pass) {
  const auto sources = equivalenceCases<std::string>(
      {"// comment\nint unused(){return 7;}\n  int main(){int longLocalName=0;return longLocalName;}  \n\n"},
      {
      "#define TEXT(x) #x\n  constexpr auto text = TEXT(alpha\n\n    beta);  \n"
      "static_assert(text[5]==' ' && text[6]=='b');\n"
      "constexpr auto raw = R\"x(\n  raw \t\n\n)x\";\nint main(){return 0;}\n",
      "#include \"helper.h\"\r\n#if 1\r\n  int main(){return longHelper(0);}  \r\n#endif\r\n"});
  for (const auto& source : sources) for (bool shorten : {false,true}) {
    Fixture f(source); f.temp.write("helper.h","#pragma once\nint longHelper(int longArgument){return longArgument;}\n");
    f.options.shortenNames = shorten; f.options.compactWhitespace = !shorten;
    const auto all = f.run();
    f.options.verifyFinal = true;
    const auto final = f.run();
    CHECK_EQ(final.exitCode,0); CHECK_EQ(final.bytes,all.bytes); CHECK_EQ(final.artifact,"pruned");
    CHECK_EQ(final.runtime,all.runtime); CHECK_EQ(final.assumptions,all.assumptions);
    CHECK_EQ(final.lineMarkers,"omitted"); CHECK_EQ(final.compactWhitespace,"compacted");
    CHECK_EQ(final.shortenNames,all.shortenNames);
    CHECK_EQ(final.bytes,f.built.at(shorten ? "shortened" : "compact"));
    CHECK_EQ(buildStages(final),(std::vector<std::string>{"baseline","raw","original-flat","flat","pruned",shorten ? "shortened" : "compact"}));
    CHECK(all.report.find("option verify=") == all.report.npos);
    CHECK(all.report.find("verify: ") == all.report.npos);
    CHECK(final.report.find("option verify=final\n") != final.report.npos);
    CHECK(final.report.find("verify: unmarked build skipped (--verify=final)\n") != final.report.npos);
    CHECK_EQ(final.report.find("verify: compact build skipped (--verify=final)\n") != final.report.npos,shorten);
    for (const auto& p : final.processes) {
      CHECK(p.step != "unmarked checks");
      if (shorten) CHECK(p.step != "compact checks");
    }
    CHECK(std::none_of(final.checks.begin(),final.checks.end(),[&](const auto& c) {
      return c.artifact == "pruned without line markers" || (shorten && c.artifact == "pruned with compact whitespace");
    }));
  }
}

TEST(pipeline_verify_final_steps_back_through_failed_renderings) {
  struct Case { const char* fault; bool shorten; const char* fallback; std::vector<std::string> builds; };
  // Token rejection, a runtime mismatch, and a cascade of failed builds each
  // retain a checked predecessor. Linux also checks every individual step-back.
  for (const auto& c : equivalenceCases(
     {Case{"compact-tokens",false,"unmarked",{"unmarked"}},
      Case{"shortenNames-stdout",true,"compact",{"shortened","compact"}},
      Case{"rendering-builds",true,"pruned",{"shortened","compact","unmarked"}}},
     {
      Case{"compact-build",false,"unmarked",{"compact","unmarked"}},
      Case{"compact-preprocess",false,"unmarked",{"unmarked"}},
      Case{"compact-stdout",false,"unmarked",{"compact","unmarked"}},
      Case{"shortenNames-build",true,"compact",{"shortened","compact"}},
      Case{"compact-and-shortened-build",true,"unmarked",{"shortened","compact","unmarked"}}})) {
    Fixture f("// comment\nint unused(){return 7;}\n  int main(){int longLocalName=0;return longLocalName;}  \n\n");
    f.options.verifyFinal = true; f.options.shortenNames = c.shorten; f.options.compactWhitespace = !c.shorten;
    f.options.jobs = 4;
    // Exercise the judge's flags on the final check and all step-back checks.
    auto profile = take(testing::captureProfile(f.gcc,f.temp.path)); f.options.profile = &profile;
    const auto r = f.run(c.fault);
    CHECK_EQ(r.exitCode,0); CHECK_EQ(r.artifact,"pruned"); CHECK_EQ(r.bytes,f.built.at(c.fallback));
    CHECK_EQ(r.runtime,"compared 1 samples"); CHECK(!r.assumptions.contains("A15"));
    auto builds = std::vector<std::string>{"baseline","raw","original-flat","flat","pruned"};
    builds.insert(builds.end(),c.builds.begin(),c.builds.end());
    CHECK_EQ(buildStages(r),builds);
    const std::string fallback = c.fallback;
    CHECK_EQ(r.lineMarkers == "omitted",fallback != "pruned");
    CHECK_EQ(r.compactWhitespace == "compacted",fallback == "compact");
    const auto stage = fallback == "compact" ? "pruned with compact whitespace" :
                       fallback == "unmarked" ? "pruned without line markers" : "pruned";
    CHECK(r.report.find(std::string(stage) + ": passed\n") != r.report.npos);
    CHECK_EQ(r.report.find("verify: unmarked build skipped (--verify=final)\n"),
             r.report.rfind("verify: unmarked build skipped (--verify=final)\n"));
    for (const auto& p : r.processes) if (p.spec.argv.size() > 1 &&
        (p.step == "unmarked checks" || p.step == "compact checks" || p.step == "shorten-names checks") &&
        std::find(p.spec.argv.begin(),p.spec.argv.end(),"--internal-prune") == p.spec.argv.end())
      CHECK(std::find(p.spec.argv.begin(),p.spec.argv.end(),"-DDISTILL_FIXTURE_JUDGE=1") != p.spec.argv.end());
  }
}

TEST(pipeline_verify_final_accepts_checked_successor_of_failing_intermediate) {
  for (const auto* fault : equivalenceCases(
      {"unmarked-build"}, {"unmarked-stdout","compact-build","compact-tokens"})) {
    Fixture f("int unused(){return 7;}\n  int main(){int longLocalName=0;return longLocalName;}  \n\n");
    f.options.shortenNames = true;
    const auto all = f.run(fault);
    f.options.verifyFinal = true;
    const auto final = f.run(fault);
    CHECK_EQ(final.exitCode,0); CHECK(final.bytes != all.bytes);
    CHECK_EQ(final.bytes,f.built.at("shortened")); CHECK(final.assumptions.contains("A15"));
    CHECK(final.report.find("pruned with shortened names: passed\n") != final.report.npos);
    CHECK_EQ(buildStages(final),(std::vector<std::string>{"baseline","raw","original-flat","flat","pruned","shortened"}));
  }
}

TEST(pipeline_verify_final_checks_last_available_stage_and_preserves_core_gates) {
  for (const auto* selection : equivalenceCases(
      {"none","no-prune","position","shortening-refused"},
      {"strip","unmark","shortening-analysis"})) {
    const std::string mode = selection;
    Fixture f(mode == "position" ? "int main(){return __LINE__ > 0 ? 0 : 1;}\n" :
              "// comment\n  int main(){int longLocalName=0;return longLocalName;}  \n\n");
    f.options.stripComments = mode == "strip";
    f.options.noLineMarkers = mode == "unmark";
    f.options.shortenNames = mode == "shortening-refused" || mode == "shortening-analysis" || mode == "no-prune";
    f.options.compactWhitespace = mode == "position";
    f.options.noPrune = mode == "no-prune";
    f.options.assumeLibrarySpelledNames = mode != "shortening-refused";
    const auto fault = mode == "position" ? "position" : mode == "shortening-analysis" ? "shortenNames-library" : "";
    const auto all = f.run(fault);
    f.options.verifyFinal = true;
    const auto final = f.run(fault);
    CHECK_EQ(final.bytes,all.bytes); CHECK_EQ(final.exitCode,all.exitCode);
    if (mode == "shortening-refused" || mode == "shortening-analysis")
      CHECK_EQ(final.bytes,f.built.at("compact"));
    else {
      CHECK_EQ(buildStages(final),buildStages(all));
      CHECK(final.report.find("verify: ") == final.report.npos);
    }
  }
  // Preserve a raw, flat, pruned-runtime and rendering gate on every platform.
  for (const auto* fault : equivalenceCases(
      {"raw-preprocess","flat-build","stdout","render"},
      {"raw-stdout","flat-preprocess","flat-stdout"})) {
    Fixture f("int unused(){return 7;}\nint main(){return 0;}\n"); f.options.shortenNames = true;
    const auto all = f.run(fault);
    f.options.verifyFinal = true;
    const auto final = f.run(fault);
    CHECK_EQ(final.bytes,all.bytes); CHECK_EQ(final.exitCode,all.exitCode); CHECK_EQ(final.artifact,all.artifact);
    CHECK_EQ(buildStages(final),buildStages(all));
    CHECK(final.report.find("verify: ") == final.report.npos);
  }
}

TEST(pipeline_verify_final_jobs) {
  Fixture f("int unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n");
  f.options.shortenNames = true; f.options.samples.clear(); f.options.verifyFinal = true;
  for (const auto* fault : equivalenceCases(
      {"", "rendering-builds"}, {"shortenNames-build","compact-and-shortened-build"})) {
    f.options.jobs = 1;
    const auto serial = f.run(fault);
    f.options.jobs = 4;
    const auto parallel = f.run(fault);
    CHECK_EQ(parallel.bytes,serial.bytes); CHECK_EQ(stableReport(parallel.report),stableReport(serial.report));
    CHECK_EQ(parallel.exitCode,0); CHECK_EQ(parallel.runtime,"not requested");
    const auto builds = buildStages(parallel);
    CHECK(std::find(builds.begin(),builds.end(),"baseline") != builds.end());
    CHECK(parallel.report.find("option verify=final\n") != parallel.report.npos);
  }
}


TEST(pipeline_verify_final_squeezed_checks_last_stage_and_falls_back) {
  for (const auto* fault : {"", "squeezed-tokens", "squeezed-preprocess", "squeezed-build", "squeezed-stdout"}) {
    Fixture f("int unused(){return 7;}\n\n \t\n  int main(){return 0;}  \n\n\n");
    f.options.squeezeBlankLines = true;
    const auto all = f.run(fault);
    f.options.verifyFinal = true;
    const auto final = f.run(fault);
    CHECK_EQ(final.exitCode,0); CHECK_EQ(final.bytes,all.bytes); CHECK_EQ(final.runtime,all.runtime);
    CHECK_EQ(final.lineMarkers,"omitted"); CHECK_EQ(stableReport(final.squeezeBlankLines),stableReport(all.squeezeBlankLines));
    CHECK(final.report.find("verify: unmarked build skipped (--verify=final)\n") != final.report.npos);
    const bool passed = std::string_view(fault).empty();
    auto builds = std::vector<std::string>{"baseline","raw","original-flat","flat","pruned"};
    if (passed || std::string_view(fault) == "squeezed-build" || std::string_view(fault) == "squeezed-stdout") builds.push_back("squeezed");
    if (!passed) builds.push_back("unmarked");
    CHECK_EQ(buildStages(final),builds);
    CHECK_EQ(final.bytes,f.built.at(passed ? "squeezed" : "unmarked"));
  }
  Fixture f("int main(){return 0;}\n\n\n");
  f.options.squeezeBlankLines = true; f.options.verifyFinal = true;
  const auto r = f.run("rendering-timeouts");
  CHECK_EQ(r.exitCode,0); CHECK_EQ(r.bytes,f.built.at("pruned"));
  CHECK(r.lineMarkers.starts_with("kept: ")); CHECK(r.squeezeBlankLines.starts_with("kept: "));
}

TEST(pipeline_squeezed_is_subsumed_without_extra_checks) {
  for (bool shorten : {false,true}) {
    Fixture f("int unused(){return 7;}\n\n\n  int main(){int longLocalName=0;return longLocalName;}  \n\n\n");
    f.options.shortenNames = shorten; f.options.compactWhitespace = !shorten;
    for (bool verifyFinal : {false,true}) {
      f.options.verifyFinal = verifyFinal;
      f.options.squeezeBlankLines = false; const auto original = f.run();
      f.options.squeezeBlankLines = true; const auto combined = f.run();
      sameRenderingOutcome(combined,original);
      CHECK_EQ(combined.lineMarkers,original.lineMarkers);
      CHECK_EQ(combined.compactWhitespace,original.compactWhitespace);
      CHECK_EQ(combined.shortenNames,original.shortenNames);
      CHECK(combined.squeezeBlankLines.empty()); CHECK(!f.built.contains("squeezed"));
    }
  }
}

TEST(pipeline_jobs_matrix_rendering_squeezed_matches_serial) {
  for (const auto* fault : equivalenceCases(
      {"", "squeezed-tokens", "squeezed-build", "rendering-timeouts"},
      {"squeezed-preprocess", "squeezed-build-cap", "squeezed-build-throw", "unmarked-build"}))
    for (bool verifyFinal : {false,true}) {
    Fixture f("int unused(){return 7;}\n\n \t\n  int main(){return 0;}  \n\n\n");
    f.options.samples.clear(); f.options.squeezeBlankLines = true; f.options.verifyFinal = verifyFinal;
    std::vector<std::string> progress;
    f.options.progress = [&](std::string_view message) { progress.emplace_back(message); };
    f.options.jobs = 1; const auto serial = f.run(fault);
    const auto serialProgress = std::exchange(progress,{});
    for (unsigned jobs : {2u,4u}) {
      f.options.jobs = jobs;
      const auto parallel = f.run(fault);
      sameRenderingOutcome(parallel,serial);
      CHECK_EQ(stableReport(parallel.lineMarkers),stableReport(serial.lineMarkers));
      CHECK_EQ(stableReport(parallel.squeezeBlankLines),stableReport(serial.squeezeBlankLines));
      CHECK_EQ(progress,serialProgress); progress.clear();
    }
  }
}
