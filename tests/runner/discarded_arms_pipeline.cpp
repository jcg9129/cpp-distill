// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/pipeline/pipeline.h"
#include "core/render/render.h"
#include "core/path.h"
#include "core/temporary.h"
#include "evaluate.h"
#include "profile.h"
#include <mutex>
#include <algorithm>
#include <fstream>
#include <vector>
#include <iostream>

namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw r.error(); return std::move(r.value()); }
void check(bool ok, std::string why) { if (!ok) throw Error{std::move(why)}; }
std::string read(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary); check(bool(f),"cannot read "+pathToUtf8(p));
  return {std::istreambuf_iterator<char>(f),{}};
}
void write(const std::filesystem::path& p, std::string_view s) {
  std::ofstream f(p,std::ios::binary); f << s; check(bool(f),"cannot write fixture");
}
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0;
  try {
    TemporaryDirectory work(".discarded-arms-pipeline-",std::filesystem::current_path());
    write(work.path/"main.cpp","int main(){}\n"); write(work.path/"sample.in","");
    auto gcc = testing::testGcc(); check(bool(gcc),"GCC runtime oracle required");
    auto clang = testing::testClang();
    if (!clang) std::cout << "SKIP Clang pipeline runs: clang++ unavailable\n";
    auto profile = take(testing::captureProfile(*gcc,work.path));
    profile.check.clear();
    auto evaluator = testing::testEvaluator(work.path);
    DistillOptions options; options.profile = &profile;
    options.temporaryRoot = work.path; options.pruningWorker = std::filesystem::absolute(argv[1]);
    options.samples = {{"empty",work.path/"sample.in"}};
    std::vector<std::filesystem::path> compilers = {*gcc};
    if (clang) compilers.push_back(*clang);
    for (const auto& compiler : compilers) {
      auto command = take(parseCompileCommand({pathToUtf8(compiler),"-std=gnu++20","main.cpp"},work.path));
      for (const auto* name : {"then","else","nested","helper","restore","dependent","shared-line","init-enum","chain","semicolon","multiline-condition","directive-gap","dependent-using"}) {
        const auto source = read(std::filesystem::path(DISTILL_ARM_CASES)/(std::string(name)+".cpp"));
        write(work.path/"main.cpp",source);
        auto enabled = take(distillProgram(command,options,*evaluator));
        check(enabled.exitCode == 0 && enabled.artifact == "pruned",std::string(name)+": "+enabled.report);
        check(enabled.retention.has_value(),"missing retention");
        const auto& r = *enabled.retention;
        if (std::string_view(name) == "restore") {
          check(r.replacedArms.empty() && r.restoredArms == 2,"all short arms must be restored together");
        } else if (std::string_view(name) == "directive-gap") {
          check(r.replacedArms.empty() && enabled.report.find("directive before arm") != enabled.report.npos,"condition re-spelled across a directive");
        } else if (std::string_view(name) == "multiline-condition") {
          check(r.replacedArms.empty() && enabled.report.find("multiline condition") != enabled.report.npos,"unsafe condition layout replaced");
        } else {
          const auto expected = std::string_view(name) == "nested" || std::string_view(name) == "helper" || std::string_view(name) == "chain" ? 2u : 1u;
          check(r.replacedArms.size() == expected,std::string(name)+": wrong replacement count\n"+enabled.report);
          check(enabled.bytes.find("dead_payload") == enabled.bytes.npos,"dead payload survived");
          check(enabled.bytes.find("chain_tail_payload") == enabled.bytes.npos && enabled.bytes.find("chain_other_payload") == enabled.bytes.npos,
                "dead else-chain survived");
          const auto assertion = std::string_view(name) == "else" ? "static_assert(static_cast<bool>(true));" :
              std::string_view(name) == "dependent" ? "static_assert(!static_cast<bool>(B));" :
              std::string_view(name) == "init-enum" ? "static_assert(!static_cast<bool>(off));" :
              "static_assert(!static_cast<bool>(false));";
          check(enabled.bytes.find(assertion) != enabled.bytes.npos,std::string(name)+": wrong tripwire");
          auto corrupted = enabled.bytes;
          corrupted.replace(corrupted.find(assertion),std::string(assertion).size(),"static_assert(true);");
          check(!renderingInvariant(*enabled.pruningModel,&r,corrupted).ok(),"arm invariant accepted wrong wrapper/condition");
        }
        if (std::string_view(name) == "dependent-using") {
          check(enabled.bytes.find("Derived") == enabled.bytes.npos && enabled.bytes.find("hidden_hook") == enabled.bytes.npos,
                "dependent references from replaced arm retained declarations");
        }
        if (std::string_view(name) == "helper") {
          check(enabled.bytes.find("dead_helper") == enabled.bytes.npos,"dead-only helper retained");
          check(r.restoredArms == 0,"joint last references must prevent restoration");
        }
        auto disabledOptions = options; disabledOptions.assumeDiscardedArms = false;
        const auto disabled = take(distillProgram(command,disabledOptions,*evaluator));
        check(disabled.artifact == "pruned" && disabled.retention->replacedArms.empty(),"opt-out failed");
        // The pre-D3g output is the unchanged renderer with no analysis input.
        auto oldModel = *disabled.pruningModel;
        oldModel.constexprArms.clear(); oldModel.armRestoration.reset();
        check(disabled.bytes == take(renderSource(oldModel,&*disabled.retention)).provenance.text,"opt-out byte identity failed");
        check(!disabled.assumptions.contains("A16"),"opt-out relied on A16");
        if (std::string_view(name) == "restore") check(enabled.bytes == disabled.bytes,"restoration changed bytes");
        auto noProfile = options; noProfile.profile = nullptr;
        const auto gated = take(distillProgram(command,noProfile,*evaluator));
        check(gated.artifact == "pruned" && gated.retention->replacedArms.empty(),"no-profile gate removed arms");
        check(gated.report.find("CWG2518 unverified") != gated.report.npos,"no-profile gate not reported");
        check(gated.bytes == disabled.bytes,"no-profile gate changed bytes");
        ++passed;
      }
      // Test hook at the worker boundary: forge a certificate for the live then
      // arm. The real compiler must reject its real tripwire, then the pipeline
      // must re-extract with A16 disabled and check the second pruned candidate.
      const auto source = read(std::filesystem::path(DISTILL_ARM_CASES)/"else.cpp");
      // Make the selected live block long enough that restoration cannot mask
      // the deliberately false certificate.
      auto forcedSource = source;
      const std::string live = "{ int live_payload = 0; live_payload += 0; live_payload += 0; return live_payload; }";
      forcedSource.replace(forcedSource.find("return 0;"),9,live);
      write(work.path/"main.cpp",forcedSource);
      bool forced = false, failedAssertion = false; unsigned extractions = 0;
      const auto runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
        // Default --jobs 2 may call runners concurrently; this one records shared state.
        static std::mutex serial; const std::lock_guard<std::mutex> lock(serial);
        auto process = runProcess(spec);
        if (!process.ok()) return process;
        if (spec.argv.size() == 3 && spec.argv[1] == "--internal-prune" && !process.value().exitCode) {
          ++extractions;
          auto m = take(parsePruningModel(process.value().stdoutText));
          if (m.assumeDiscardedArms) {
            check(!forced,"A16 candidate repeated"); forced = true;
            auto& arm = m.constexprArms.at(0);
            arm.arm.begin = m.text.find(live); arm.arm.end = arm.arm.begin+live.size();
            arm.thenArm = true; arm.instances = {0}; arm.instanceCount = 1; arm.wouldRemove = true;
            m.armRestoration.reset();
            process.value().stdoutText = take(serializePruningModel(m));
          }
        }
        if (process.value().exitCode && process.value().stderrText.find("static assertion failed") != std::string::npos)
          failedAssertion = true;
        return process;
      };
      for (bool final : {false,true}) {
        options.verifyFinal = final; forced = false; failedAssertion = false; extractions = 0;
        const auto fallback = take(distillProgram(command,options,*evaluator,runner));
        check(forced && failedAssertion && extractions == 2,"tripwire did not force exactly one retry\n"+fallback.report);
        check(fallback.artifact == "pruned" && fallback.exitCode == 0,"fallback was not pruned\n"+fallback.report);
        check(!fallback.assumptions.contains("A16") && fallback.retention->replacedArms.empty(),"fallback retained A16");
        check(fallback.report.find("discarded-arms: candidate failed (build), retried without A16, A18, A19 and D3j") != fallback.report.npos &&
              fallback.report.find("), retried without A16, A18, A19 and D3j") != fallback.report.npos,"retry report missing");
        check(std::count_if(fallback.checks.begin(),fallback.checks.end(),[](const auto& c) {return c.artifact == "pruned";}) == 2,
              "each candidate must get its own checks");
        auto disabledOptions = options; disabledOptions.assumeDiscardedArms = false;
        disabledOptions.assumeConstrainedOutMembers = false; disabledOptions.assumeUninstantiatedBodies = false;
        check(fallback.bytes == take(distillProgram(command,disabledOptions,*evaluator)).bytes,"fallback differs from opt-out");
        ++passed;
      }
      options.verifyFinal = false;
    }
    std::cout << passed << " discarded-arm pipeline fixtures passed (GCC and Clang)\n";
    return 0;
  } catch (const Error& e) { std::cerr << "FAIL " << e.message << '\n'; return 1; }
}
