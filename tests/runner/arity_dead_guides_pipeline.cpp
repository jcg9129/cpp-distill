// SPDX-License-Identifier: GPL-3.0-or-later
// Policy D3j end to end: pruned programs build and behave like flat on GCC
// (mandatory) and Clang (when available), C++23 (GCC >= 14 forms P2582
// inherited guides there).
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
struct Fixture { const char* name; std::string text; std::size_t removed, kept; };
std::string guides(unsigned k) {
  std::string out;
  for (unsigned i = 1; i <= k; ++i) {
    out += "template<class F> Tree(F";
    for (unsigned j = 1; j < i; ++j) out += ", int";
    out += ") -> Tree<F, " + std::to_string(i) + ">;\n";
  }
  return out;
}
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0;
  try {
    TemporaryDirectory work(".arity-dead-guides-pipeline-",std::filesystem::current_path());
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
    // atl-like top_tree: an engine with a forwarding constructor, a public
    // class inheriting it, 18 guides built from a lambda; the tag records
    // which guide the deduction selected.
    const std::string engine =
      "#include <cstdio>\n"
      "template<class F, int N> struct Engine { F f; template<class... A> Engine(F g, A...) : f(g) {} int tag() const { return N * 100 + f(); } };\n"
      "template<class F, int N = 0> struct Tree : Engine<F, N> { using Engine<F, N>::Engine; };\n";
    const std::vector<Fixture> fixtures = {
      {"top-tree one arity",engine+guides(18)+
        "int main() { Tree t([] { return 7; }, 1, 2); std::printf(\"%d\\n\", t.tag()); }\n",17,1},
      {"top-tree alias built",engine+guides(18)+
        "struct Seven { int operator()() const { return 7; } };\ntemplate<int N> using sum_tree = Tree<Seven, N>;\n"
        "int main() { sum_tree<3> t(Seven{}, 1, 2); std::printf(\"%d\\n\", t.tag()); }\n",18,0},
      // P2582 (GCC >= 14, C++23): D's attempt draws on B's guides. The live
      // arity-2 base guide stays; the arity-4 one is removed.
      {"inherited guides",
        "#include <cstdio>\n#include <type_traits>\n"
        "template<class T> struct B { static constexpr int tag = int(sizeof(T)); B(T, int) {} B(T, int, int, int) {} };\n"
        "template<class T> B(T, long) -> B<int>;\ntemplate<class T> B(T, int, int, int) -> B<int>;\n"
        "template<class T> struct D : B<T> { using B<T>::B; };\ntemplate<class T> D(T, long) -> D<int>;\n"
        "int main() { D d(1.5, 2); std::printf(\"%d\\n\", d.tag); }\n",1,2},
      {"braced and default arguments",
        "#include <cstdio>\n"
        "template<class T> struct C { int n; C(T) : n(1) {} C(T, int, int) : n(3) {} C(T, int, int, int) : n(4) {} };\n"
        "template<class T> C(T) -> C<T>;\ntemplate<class T> C(T, int, int = 0) -> C<long>;\ntemplate<class T> C(T, int, int, int) -> C<T>;\n"
        "template<class T> C(T, int, int, int, int, int) -> C<T>;\n"
        "int main() { C c{1, 2, 3}; std::printf(\"%d %d\\n\", c.n, int(sizeof(c.n))); }\n",2,2},
    };
    for (const auto& compiler : compilers) {
      const auto command = take(parseCompileCommand({pathToUtf8(compiler),"-std=c++23","main.cpp"},work.path));
      for (const auto& f : fixtures) {
        write(work.path/"main.cpp",f.text);
        const auto enabled = take(distillProgram(command,options,*evaluator));
        check(enabled.exitCode == 0 && enabled.artifact == "pruned",std::string(f.name)+": "+enabled.report);
        const auto& r = *enabled.retention;
        const auto& m = *enabled.pruningModel;
        check(r.removedGuides.size() == f.removed && m.arityDeadGuides.size()-r.removedGuides.size() == f.kept,
              std::string(f.name)+": wrong guide removals\n"+enabled.report);
        check(enabled.report.find("arity-dead-guides: removed="+std::to_string(f.removed)+" ") != enabled.report.npos,"missing D3j report\n"+enabled.report);
        check(!f.removed || (r.assumptions.contains("A6") && r.assumptions.contains("D3j")),"guide removal must report A6 and D3j");
        for (auto i : r.removedGuides) {
          const auto range = m.arityDeadGuides[i].declarations.front();
          check(enabled.bytes.find(m.text.substr(range.begin,range.end-range.begin)) == enabled.bytes.npos,"guide text survived");
        }
        check(enabled.runtime == "compared 1 samples","missing runtime oracle");
        check(!renderingInvariant(m,&r,enabled.bytes+"int extra;\n").ok(),"invariant accepted extra tokens");
        const auto encoded = take(serializePruningModel(m));
        check(take(serializePruningModel(take(parsePruningModel(encoded)))) == encoded,"protocol round trip");
        auto disabledOptions = options; disabledOptions.assumeArityDeadGuides = false;
        const auto disabled = take(distillProgram(command,disabledOptions,*evaluator));
        check(disabled.exitCode == 0 && disabled.artifact == "pruned" && !disabled.assumptions.contains("D3j") &&
              disabled.pruningModel->arityDeadGuides.empty(),"opt-out failed");
        auto old = *disabled.pruningModel; old.assumeArityDeadGuides = true;
        check(disabled.bytes == take(renderSource(old,&*disabled.retention)).provenance.text,"opt-out byte identity");
        check(enabled.bytes.size() < disabled.bytes.size() || !f.removed,"removal did not shrink the output");
        check(disabled.runtime == "compared 1 samples","missing opt-out runtime oracle");
        ++passed;
        if (std::string_view(f.name) == "top-tree one arity") {
          auto shortenedOptions = options; shortenedOptions.shortenNames = true;
          const auto shortened = take(distillProgram(command,shortenedOptions,*evaluator));
          check(shortened.artifact == "pruned" && shortened.retention->removedGuides.size() == f.removed &&
                shortened.runtime == "compared 1 samples","shortened guide removal failed\n"+shortened.report);
          ++passed;
        }
      }
      // The second rung of the ladder disables D3j with A16, A18 and A19:
      // forge a removal of the live guide at the worker boundary, so the
      // pruned build fails, and expect exactly one retry without D3j.
      write(work.path/"main.cpp",
        "template<class T> struct Q { Q(int) {} };\nQ(int) -> Q<long>;\nint main() { Q q(1); (void)q; return 0; }\n");
      unsigned extractions = 0;
      const auto runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
        // Default --jobs 2 may call runners concurrently; this one records shared state.
        static std::mutex serial; const std::lock_guard<std::mutex> lock(serial);
        auto result = runProcess(spec); if (!result.ok()) return result;
        if (spec.argv.size() == 3 && spec.argv[1] == "--internal-prune" && !result.value().exitCode) {
          ++extractions;
          auto m = take(parsePruningModel(result.value().stdoutText));
          if (m.assumeArityDeadGuides) {
            for (auto& g : m.arityDeadGuides) if (g.className == "Q") { g.wouldRemove = true; g.reason = "test certificate"; }
            m.armRestoration.reset(); result.value().stdoutText = take(serializePruningModel(m));
          } else check(!m.assumeDiscardedArms && !m.assumeConstrainedOutMembers && !m.assumeUninstantiatedBodies,"retry must disable A16, A18, A19 and D3j together");
        }
        return result;
      };
      const auto fallback = take(distillProgram(command,options,*evaluator,runner));
      check(extractions == 2,"forged guide removal did not force exactly one retry\n"+fallback.report);
      check(fallback.artifact == "pruned" && fallback.exitCode == 0 && fallback.runtime == "compared 1 samples","second rung failed\n"+fallback.report);
      check(!fallback.assumptions.contains("D3j"),"fallback still reports D3j");
      check(fallback.report.find("arity-dead-guides: candidate failed (build), retried without A16, A18, A19 and D3j") != fallback.report.npos,"missing failed check\n"+fallback.report);
      ++passed;
    }
    std::cout << passed << " arity-dead-guides pipeline fixtures passed (GCC and Clang)\n";
    return 0;
  } catch (const Error& e) { std::cerr << "FAIL " << e.message << '\n'; return 1; }
}
