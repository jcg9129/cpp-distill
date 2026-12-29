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
#include <iostream>
#include <vector>

namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw r.error(); return std::move(r.value()); }
void check(bool ok, std::string why) { if (!ok) throw Error{std::move(why)}; }
void write(const std::filesystem::path& p, std::string_view text) { std::ofstream f(p); f << text; check(bool(f),"write fixture"); }
struct Fixture { const char* name; std::string text; std::size_t removed, tripwires, restored = 0; };
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0;
  try {
    TemporaryDirectory work(".constrained-out-pipeline-",std::filesystem::current_path());
    write(work.path/"main.cpp","int main(){}\n"); write(work.path/"sample.in","");
    const auto gcc = testing::testGcc(), clang = testing::testClang();
    check(bool(gcc),"GCC runtime oracle required");
    if (!clang) std::cout << "SKIP Clang pipeline runs: clang++ unavailable\n";
    std::vector<std::filesystem::path> compilers = {*gcc};
    if (clang) compilers.push_back(*clang);
    auto profile = take(testing::captureProfile(*gcc,work.path)); profile.check.clear();
    auto evaluator = testing::testEvaluator(work.path);
    DistillOptions options; options.profile = &profile; options.temporaryRoot = work.path;
    options.pruningWorker = std::filesystem::absolute(argv[1]); options.samples = {{"empty",work.path/"sample.in"}};
    const std::string body = "{ int dead_payload = 1; dead_payload += 2; dead_payload += 3; dead_payload += 4; }";
    const std::string main = "extern \"C\" int puts(const char*); int main(){ X<false> x; puts(\"constructor oracle\"); return 0; }\n";
    const std::vector<Fixture> fixtures = {
      {"one specialization","template<bool B> struct X { X(){} X(int) requires(B) "+body+" };\n"+main,1,1},
      {"two conjuncts","template<bool B> struct X { X(){} X(int) requires(B) "+body+" X(double) requires(!(!B)) "+body+" };\n"+main,2,2},
      {"duplicate conjunct","template<bool B> struct X { X(){} X(int) requires(B) "+body+" X(double) requires(B) "+body+" };\n"+main,2,1},
      {"whole removal set","template<bool B> struct X { X(){} X(int) requires(B){} X(double) requires(!(!B)) "+body+" };\n"+main,2,2},
      {"out of line","template<bool B> struct X { X(){} X(int) requires(B); };\ntemplate<bool B> X<B>::X(int) requires(B) "+body+"\n"+main,1,1},
      {"constructor-only family","struct DeadOnly { static int hidden_hook(){return 9;} };\ntemplate<bool B> struct X { X(){} X(int) requires(B) { DeadOnly::hidden_hook(); int dead_payload = 0; dead_payload += 1; dead_payload += 2; } };\n"+main,1,1},
      {"constructor-only dependent names","template<class T> struct DeadOnly:T{using T::hidden_hook;};\nstruct Base{void hidden_hook(){}};\ntemplate<bool B> struct X { X(){} template<class T> X(T) requires(B) { DeadOnly<T> dead_payload; dead_payload.hidden_hook(); dead_payload.hidden_hook(); } };\n"+main,1,1},
      {"subsumed arm","template<bool B> struct X { X(){} X(int) requires(B) { if constexpr(false) "+body+" int dead_payload = 0; dead_payload += 2; } };\n"+main,1,1},
      {"whole class restoration","template<bool B> struct X { X(){} X(int) requires(B){} X(double) requires(!(!B)){} };\n"+main,0,0,2},
      {"restore despite inner arm","template<bool B> struct X { X(){} X(int) requires(B){if constexpr(false); } };\n"+main,0,0,1},
      {"tripwire member names","template<bool B> struct X { static constexpr bool off=B; X(){} X(int) requires(off) "+body+" };\n"+main,1,1},
      {"multiline conjunct","template<bool B> struct X { X(){} X(int) requires(B\n && true) "+body+" };\n"+main,1,1},
      {"multiline copied conjunct","template<bool B> concept Off = B;\ntemplate<bool B> struct X { X(){} X(int) requires(Off<\n B>) "+body+" };\n"+main,1,1},
      {"source positions","template<bool B> struct X { X(){} X(int) requires(B) "+body+"\n static int line(){return __LINE__;} };\nint main(){X<false>x;return X<false>::line()==2?0:1;}\n",1,1},
      {"no gain but dependency gain","struct DeadOnly{};\ntemplate<bool B> struct X { X(){} X(int)requires(B){DeadOnly x;} };\n"+main,1,1},
    };
    for (const auto& compiler : compilers) {
      const auto command = take(parseCompileCommand({pathToUtf8(compiler),"-std=c++23","main.cpp"},work.path));
      for (const auto& f : fixtures) {
        write(work.path/"main.cpp",f.text);
        const auto enabled = take(distillProgram(command,options,*evaluator));
        check(enabled.exitCode == 0 && enabled.artifact == "pruned",std::string(f.name)+": "+enabled.report);
        const auto& r = *enabled.retention;
        check(r.removedConstructors.size() == f.removed && r.restoredConstructors.size() == f.restored,std::string(f.name)+": wrong removals/restorations\n"+enabled.report);
        check(enabled.report.find("tripwires="+std::to_string(f.tripwires)+" ") != enabled.report.npos,"wrong tripwire count\n"+enabled.report);
        if (f.removed) {
          check(enabled.bytes.find("dead_payload") == enabled.bytes.npos,"constructor text survived");
          check(enabled.bytes.find("DeadOnly") == enabled.bytes.npos,"constructor-only family survived");
          check(r.replacedArms.empty(),"subsumed arm replacement survived");
          auto corrupt = enabled.bytes;
          const auto at = corrupt.find("static_assert(!requires"); check(at != corrupt.npos,"missing tripwire");
          corrupt.replace(at,13,"static_assert(true || ");
          check(!renderingInvariant(*enabled.pruningModel,&r,corrupt).ok(),"invariant accepted corrupt tripwire");
          check(!renderingInvariant(*enabled.pruningModel,&r,enabled.bytes+"int extra;\n").ok(),"invariant accepted extra tokens");
        }
        const auto encoded = take(serializePruningModel(*enabled.pruningModel));
        check(take(serializePruningModel(take(parsePruningModel(encoded)))) == encoded,"protocol round trip");
        auto disabledOptions = options; disabledOptions.assumeConstrainedOutMembers = false;
        const auto disabled = take(distillProgram(command,disabledOptions,*evaluator));
        check(disabled.exitCode == 0 && disabled.artifact == "pruned" && !disabled.assumptions.contains("A18"),"opt-out failed");
        auto old = *disabled.pruningModel; old.constrainedConstructors.clear();
        check(disabled.bytes == take(renderSource(old,&*disabled.retention)).provenance.text,"opt-out byte identity");
        if (f.restored) check(enabled.bytes == disabled.bytes,"restoration changed bytes");
        check(enabled.runtime == "compared 1 samples" && disabled.runtime == "compared 1 samples","missing runtime oracle");
        ++passed;
        if (std::string_view(f.name) == "one specialization") {
          auto shortenedOptions = options; shortenedOptions.shortenNames = true;
          const auto shortened = take(distillProgram(command,shortenedOptions,*evaluator));
          check(shortened.artifact == "pruned" && shortened.retention->removedConstructors.size() == 1 &&
                shortened.runtime == "compared 1 samples", "shortened constructor removal failed\n"+shortened.report);
          ++passed;
        }
        if (std::string_view(f.name) == "whole class restoration") {
          auto noArms = options; noArms.assumeDiscardedArms = false;
          const auto restored = take(distillProgram(command,noArms,*evaluator));
          check(restored.artifact == "pruned" && restored.retention->restoredConstructors.size() == 2 &&
                restored.bytes == disabled.bytes,"A18 restoration without A16 failed\n"+restored.report);
          ++passed;
        }
      }
      // A gate discovered only in a removed subtree must disappear too; the
      // unfiltered certification pass must not veto the fresh extraction.
      write(work.path/"main.cpp","template<bool B> struct X { X(){} X(int) requires(B) { int dead_payload=({int local=1;local+2;}); dead_payload+=3; dead_payload+=4; } };\n"+main);
      const auto filtered = take(distillProgram(command,options,*evaluator));
      check(filtered.artifact == "pruned" && filtered.retention->removedConstructors.size() == 1 &&
            filtered.runtime == "compared 1 samples","removed subtree disabled pruning\n"+filtered.report);
      auto unfilteredOptions = options; unfilteredOptions.assumeConstrainedOutMembers = false;
      unfilteredOptions.assumeUninstantiatedBodies = false;
      const auto unfiltered = take(distillProgram(command,unfilteredOptions,*evaluator));
      check(unfiltered.artifact == "flat" && unfiltered.report.find("GNU statement expression") != unfiltered.report.npos &&
            unfiltered.runtime == "compared 1 samples","opt-out lost subtree gate\n"+unfiltered.report);
      ++passed;
      // A compiler-profile branch that creates a hidden specialization would
      // violate the closed-set certificate. Exercise that failure directly at
      // the worker boundary instead: forge a dead certificate for a live C.
      write(work.path/"main.cpp","template<bool B> struct X { X(){} X(int) requires(!B) "+body+" };\n"+main);
      for (bool final : {false,true}) {
        options.verifyFinal = final;
        unsigned extractions = 0; bool failedAssertion = false;
        const auto runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
          // Default --jobs 2 may call runners concurrently; this one records shared state.
          static std::mutex serial; const std::lock_guard<std::mutex> lock(serial);
          auto result = runProcess(spec); if (!result.ok()) return result;
          if (spec.argv.size() == 3 && spec.argv[1] == "--internal-prune" && !result.value().exitCode) {
            ++extractions;
            auto m = take(parsePruningModel(result.value().stdoutText));
            if (m.assumeConstrainedOutMembers) {
              auto& c = m.constrainedConstructors.at(0); c.wouldRemove = true; c.reason = "test certificate";
              const auto at = m.text.find("!B"); c.deadConjunct = EditRange{at,at+2}; c.deadText = "!B"; c.specializationCount = 1;
              // The forged removal must also subsume its A19 body, as the
              // real certification pass does before serializing the model.
              for (auto& b : m.uninstantiatedBodies) if (b.wouldStub)
                for (auto range : c.declarations)
                  if (range.begin <= b.bodies.front().begin && b.bodies.back().end <= range.end) {
                    b.wouldStub = false; b.reason = "subsumed by removed constructor";
                  }
              m.armRestoration.reset(); result.value().stdoutText = take(serializePruningModel(m));
            } else check(!m.assumeDiscardedArms && !m.assumeUninstantiatedBodies,"retry must disable A16, A18 and A19 together");
          }
          if (result.value().exitCode && result.value().stderrText.find("static assertion failed") != std::string::npos) failedAssertion = true;
          return result;
        };
        const auto fallback = take(distillProgram(command,options,*evaluator,runner));
        check(extractions == 2 && failedAssertion,"tripwire did not force exactly one retry\n"+fallback.report);
        check(fallback.artifact == "pruned" && fallback.exitCode == 0 && fallback.runtime == "compared 1 samples","second rung failed\n"+fallback.report);
        check(!fallback.assumptions.contains("A16") && !fallback.assumptions.contains("A18"),"fallback assumptions");
        check(fallback.report.find("constrained-out: candidate failed (build), retried without A16, A18, A19 and D3j") != fallback.report.npos,"missing failed check");
        check(std::count_if(fallback.checks.begin(),fallback.checks.end(),[](const auto& c) { return c.artifact == "pruned"; }) == 2,"candidate check records");
        auto disabledOptions = options; disabledOptions.assumeConstrainedOutMembers = false; disabledOptions.assumeDiscardedArms = false;
        disabledOptions.assumeUninstantiatedBodies = false;
        check(fallback.bytes == take(distillProgram(command,disabledOptions,*evaluator)).bytes,"fallback differs from opt-out");
        ++passed;
      }
      options.verifyFinal = false;
    }
    std::cout << passed << " constrained-out pipeline fixtures passed (GCC and Clang)\n";
    return 0;
  } catch (const Error& e) { std::cerr << "FAIL " << e.message << '\n'; return 1; }
}
