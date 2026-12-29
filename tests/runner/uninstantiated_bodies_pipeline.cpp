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
struct Fixture {
  const char* name;
  std::string text;
  std::size_t stubbed, restored = 0, constructors = 0;
  std::vector<std::string> keep = {"dormant"};
};
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0;
  try {
    TemporaryDirectory work(".uninstantiated-bodies-pipeline-",std::filesystem::current_path());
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
    const std::string body = "{ int dead_payload = 1; dead_payload += 2; dead_payload += 3; return dead_payload; }";
    const std::string ctorBody = "{ int dead_payload = 1; dead_payload += 2; dead_payload += 3; }";
    const std::string main = "extern \"C\" int puts(const char*); int main(){ puts(\"body oracle\"); return 0; }\n";
    const std::string classMain = "int main(){X<int> x;return x.value==7?0:1;}\n";
    const std::vector<Fixture> fixtures = {
      {"class member","template<class T> struct X { int dormant()"+body+" };\nint main(){X<int> x;(void)x;}\n",1},
      {"function template","template<class T> int dormant()"+body+"\n"+main,1},
      {"out of line","template<class T> struct X { int dormant(); };\ntemplate<class T> int X<T>::dormant()"+body+"\nint main(){X<int> x;(void)x;}\n",1},
      {"constructor initializer","struct InitializerOnly {static constexpr int value=7;};\ntemplate<class T>struct X { int value=7; X()=default; X(int):value(InitializerOnly::value)"+ctorBody+" };\n"+classMain,1,0,0,{"X"}},
      {"constructor try initializer","struct InitializerOnly {static constexpr int value=7;};\ntemplate<class T>struct X { int value=7; X()=default; X(int)try:value(InitializerOnly::value)"+ctorBody+"catch(...){throw;} };\n"+classMain,1,0,0,{"X"}},
      {"function try block","template<class T>int dormant()try "+body+"catch(...){return 0;}\n"+main,1},
      {"body-only reference","struct BodyOnly {static int hook(){return 8;}};\ntemplate<class T>int dormant(){int dead_payload=BodyOnly::hook();dead_payload+=123;return dead_payload;}\n"+main,1},
      {"dependent body-only reference","template<class T>struct BodyOnly:T{using T::hidden_hook;};\ntemplate<class T>int dormant(){BodyOnly<T> dead_payload;dead_payload.hidden_hook();dead_payload.hidden_hook();return 0;}\n"+main,1},
      {"restore no gain","template<class T>int dormant(){return 0;}\n"+main,0,1},
      {"restore equal cost","template<class T>int dormant(){return 123456789012345678L;}\n"+main,0,1},
      {"no gain but dependency gain","struct BodyOnly{};template<class T>void dormant(){BodyOnly x;}\n"+main,1},
      {"subsumed arm","template<class T>int dormant(){if constexpr(false)"+ctorBody+" int dead_payload=1;dead_payload+=2;return dead_payload;}\n"+main,1},
      {"removed constructor","template<bool B>struct X { X(){} X(int)requires(B)"+ctorBody+" };\nint main(){X<false>x;}\n",0,0,1,{}},
      {"source positions","template<class T>int dormant(){\nint dead_payload=1;\ndead_payload+=2;\nreturn dead_payload;\n}\nint main(){return __LINE__==6?0:1;}\n",1},
      {"signature references","struct DefaultOnly{};struct ExceptionOnly{static constexpr bool value=true;};struct ConstraintOnly{static constexpr bool value=true;};\ntemplate<class T>int dormant(DefaultOnly = {}) noexcept(ExceptionOnly::value) requires(ConstraintOnly::value) "+body+"\n"+main,1},
      {"explicit and member initializer","struct ExplicitOnly{static constexpr bool value=true;};struct MemberOnly{static constexpr int value=7;};\ntemplate<class T>struct X {int value=MemberOnly::value; X()=default;explicit(ExplicitOnly::value) X(int)"+ctorBody+"};\n"+classMain,1,0,0,{"X"}},
    };
    for (const auto& compiler : compilers) {
      const auto command = take(parseCompileCommand({pathToUtf8(compiler),"-std=c++23","main.cpp"},work.path));
      for (const auto& f : fixtures) {
        options.keep = f.keep;
        write(work.path/"main.cpp",f.text);
        const auto enabled = take(distillProgram(command,options,*evaluator));
        check(enabled.exitCode == 0 && enabled.artifact == "pruned",std::string(f.name)+": "+enabled.report);
        const auto& r = *enabled.retention;
        check(r.stubbedBodies.size() == f.stubbed && r.restoredBodies.size() == f.restored &&
              r.removedConstructors.size() == f.constructors,std::string(f.name)+": wrong edits/restorations\n"+enabled.report);
        check(enabled.report.find("stubbed-bodies: stubbed="+std::to_string(f.stubbed)+" ") != enabled.report.npos,"missing count");
        check(r.replacedArms.empty(),"subsumed arm replacement survived");
        if (f.stubbed) {
          check(enabled.assumptions.contains("A19"),"missing A19 assumption");
          check(enabled.bytes.find("dead_payload") == enabled.bytes.npos && enabled.bytes.find("BodyOnly") == enabled.bytes.npos,
                "stubbed text or body-only declaration survived\n"+enabled.report);
          auto corrupt = enabled.bytes;
          const auto at = corrupt.find(uninstantiatedBodyStub); check(at != corrupt.npos,"missing exact stub");
          corrupt.replace(at,uninstantiatedBodyStub.size(),"{static_assert(true);throw;}");
          check(!renderingInvariant(*enabled.pruningModel,&r,corrupt).ok(),"invariant accepted corrupt stub");
          check(!renderingInvariant(*enabled.pruningModel,&r,enabled.bytes+"int extra;\n").ok(),"invariant accepted extra tokens");
        }
        for (const char* name : {"InitializerOnly","DefaultOnly","ExceptionOnly","ConstraintOnly","ExplicitOnly","MemberOnly"})
          if (f.text.find(name) != f.text.npos) check(enabled.bytes.find(name) != enabled.bytes.npos,std::string("lost outside reference: ")+name);
        if (std::string_view(f.name) == "subsumed arm") {
          const auto& m = *enabled.pruningModel;
          check(m.constexprArms.size() == 1,"missing enclosed arm decision");
          const auto& b = m.uninstantiatedBodies[r.stubbedBodies.at(0)];
          const auto arm = m.constexprArms.front().arm;
          check(b.bodies.front().begin <= arm.begin && arm.end <= b.bodies.back().end,"arm not inside stubbed body");
        }
        if (f.constructors) check(enabled.report.find("subsumed by removed constructor") != enabled.report.npos,"constructor did not subsume body");
        const auto encoded = take(serializePruningModel(*enabled.pruningModel));
        check(take(serializePruningModel(take(parsePruningModel(encoded)))) == encoded,"protocol round trip");
        auto disabledOptions = options; disabledOptions.assumeUninstantiatedBodies = false;
        const auto disabled = take(distillProgram(command,disabledOptions,*evaluator));
        check(disabled.exitCode == 0 && disabled.artifact == "pruned" && !disabled.assumptions.contains("A19"),"opt-out failed");
        auto old = *disabled.pruningModel; old.uninstantiatedBodies.clear();
        check(disabled.bytes == take(renderSource(old,&*disabled.retention)).provenance.text,"opt-out byte identity");
        if (f.restored) check(enabled.bytes == disabled.bytes,"restoration changed bytes");
        check(enabled.runtime == "compared 1 samples" && disabled.runtime == "compared 1 samples","missing runtime oracle");
        ++passed;
        if (std::string_view(f.name) == "restore no gain") {
          auto noArms = options; noArms.assumeDiscardedArms = false;
          const auto restored = take(distillProgram(command,noArms,*evaluator));
          check(restored.artifact == "pruned" && restored.retention->restoredBodies.size() == 1 &&
                restored.bytes == disabled.bytes,"A19 restoration without A16 failed\n"+restored.report);
          ++passed;
        }
        if (std::string_view(f.name) == "class member") {
          auto shortenedOptions = options; shortenedOptions.shortenNames = true;
          const auto shortened = take(distillProgram(command,shortenedOptions,*evaluator));
          check(shortened.artifact == "pruned" && shortened.retention->stubbedBodies.size() == 1 && shortened.runtime == "compared 1 samples",
                "shortened stub failed\n"+shortened.report);
          ++passed;
          auto noArms = options; noArms.assumeDiscardedArms = false;
          const auto independent = take(distillProgram(command,noArms,*evaluator));
          check(independent.artifact == "pruned" && independent.retention->stubbedBodies.size() == 1 && independent.runtime == "compared 1 samples",
                "A19 without A16 failed\n"+independent.report);
          ++passed;
        }
      }
      // Under the closed-body certificate an eligible stub cannot fire. Forge
      // eligibility at the worker boundary and exercise the real checking
      // compiler, exactly as the D3g/D3h fallback regression tests do.
      options.keep.clear();
      write(work.path/"main.cpp","template<class T>int dormant()"+body+"\nint main(){return dormant<int>()==6?0:1;}\n");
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
            if (m.assumeUninstantiatedBodies) {
              auto& b = m.uninstantiatedBodies.at(0); b.wouldStub = true; b.reason = "test certificate";
              m.armRestoration.reset(); result.value().stdoutText = take(serializePruningModel(m));
            } else check(!m.assumeDiscardedArms && !m.assumeConstrainedOutMembers,"retry must disable all three assumptions");
          }
          if (result.value().exitCode && result.value().stderrText.find("static assertion failed") != std::string::npos) failedAssertion = true;
          return result;
        };
        const auto fallback = take(distillProgram(command,options,*evaluator,runner));
        check(extractions == 2 && failedAssertion,"stub did not force exactly one retry\n"+fallback.report);
        check(fallback.artifact == "pruned" && fallback.exitCode == 0 && fallback.runtime == "compared 1 samples","second rung failed\n"+fallback.report);
        for (const char* a : {"A16","A18","A19"}) check(!fallback.assumptions.contains(a),"fallback assumptions");
        check(fallback.report.find("stubbed-bodies: candidate failed (build), retried without A16, A18, A19 and D3j") != fallback.report.npos,"missing failed check");
        check(std::count_if(fallback.checks.begin(),fallback.checks.end(),[](const auto& c) { return c.artifact == "pruned"; }) == 2,"candidate check records");
        auto disabledOptions = options; disabledOptions.assumeUninstantiatedBodies = false;
        disabledOptions.assumeConstrainedOutMembers = false; disabledOptions.assumeDiscardedArms = false;
        check(fallback.bytes == take(distillProgram(command,disabledOptions,*evaluator)).bytes,"fallback differs from opt-out");
        ++passed;
      }
      options.verifyFinal = false;
    }
    std::cout << passed << " uninstantiated-body pipeline fixtures passed\n";
    return 0;
  } catch (const Error& e) { std::cerr << "FAIL " << e.message << '\n'; return 1; }
}
