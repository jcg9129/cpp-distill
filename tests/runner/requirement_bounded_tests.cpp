// SPDX-License-Identifier: GPL-3.0-or-later
// A20 requirement-bounded operations (design §1.3, §4.7 System use): worker
// decisions for narrowed and fail-closed classes, and GCC/Clang runtime
// checks of the pruned positive cases.
#include "core/pipeline/pipeline.h"
#include "core/prune/extract.h"
#include "core/render/render.h"
#include "core/report/prune.h"
#include "core/temporary.h"
#include "core/path.h"
#include "evaluate.h"
#include "profile.h"
#include <algorithm>
#include <fstream>
#include <iostream>
namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw Error{r.error().message}; return std::move(r.value()); }
void check(bool ok, std::string why) { if (!ok) throw Error{std::move(why)}; }
void write(const std::filesystem::path& p, std::string_view text) { std::ofstream f(p); f << text; check(bool(f),"write fixture"); }
// A body expectation: "would-stub" or a reason substring; bounded: stubbed
// only because of A20 (kept by a system-use seed without it).
struct Expected { std::string name, reason; bool bounded = false; };
// A class report expectation: a substring of the class name and of its state.
struct State { std::string name, state; };
const std::string payload = "{ int dead_payload = 1; dead_payload += 2; dead_payload += 3; return T(dead_payload); }";
// The mod_int shape: core operations, a used operator and a library-spelled
// named member template that nothing instantiates.
// A converting constructor template's body reaches its whole class through
// its self type (a graph rule outside A20), so some fixtures use long.
std::string mint(const std::string& name = "Mint", const std::string& extra = "", bool templateConstructor = true) {
  return "template<unsigned M> struct " + name + " {\n"
    "  unsigned v = 0;\n"
    "  constexpr " + name + "() = default;\n"
    "  " + (templateConstructor ? "template<class I> constexpr " + name + "(I x)" : "constexpr " + name + "(long x)") + " : v(unsigned(x % M)) {}\n"
    "  " + name + "& operator+=(const " + name + "& o) { v = (v + o.v) % M; return *this; }\n"
    "  friend " + name + " operator+(" + name + " a, const " + name + "& b) { return a += b; }\n"
    "  bool operator==(const " + name + "& o) const { return v == o.v; }\n"
    "  template<class T> static T unchecked(T)" + payload + "\n" + extra +
    "};\n";
}
const std::string headers = "#include <algorithm>\n#include <functional>\n#include <numeric>\n#include <optional>\n#include <ranges>\n#include <span>\n#include <vector>\n";
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0, failed = 0;
  try {
    TemporaryDirectory work(".requirement-bounded-",std::filesystem::current_path());
    { std::ofstream f(work.path/"empty.cpp"); }
    // A system header declaring a global namesake of a registered entity.
    { std::ofstream f(work.path/"vendor.hpp"); f << "template<class T> struct vector { T value; };\n"; }
    auto command = take(parseCompileCommand({"g++","-std=c++23","empty.cpp"},work.path));
    ProbeOptions probe; probe.temporaryRoot = work.path;
    const auto configuration = take(probeConfiguration(command,"A20 test",probe));
    PruneWorkerOptions options; options.executable = std::filesystem::absolute(argv[1]); options.temporaryRoot = work.path;
    auto test = [&](const std::string& name, const std::string& text, const std::vector<Expected>& expected, const std::vector<State>& states) {
      try {
        ResolveResult flat; flat.text = text;
        for (std::size_t i = 0, line = 1; i < text.size(); ++i)
          if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"bounded.hpp",line++});
        auto input = take(preparePruning(configuration,{},flat));
        input.parseArgv.insert(input.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
        input.discardedArmsGate = "applied"; input.uninstantiatedBodiesJudgeCplusplus = 202302;
        const auto enabled = take(extractPruning(input,options));
        auto off = input; off.assumeRequirementBoundedOperations = false;
        const auto disabled = take(extractPruning(off,options));
        std::string found;
        for (const auto& b : enabled.uninstantiatedBodies) found += b.entityName + ": " + b.reason + (b.requirementBounded ? " [A20]" : "") + "; ";
        for (const auto& line : enabled.requirementBoundedClasses) found += "\n  " + line;
        for (const auto& e : expected) {
          const auto it = std::find_if(enabled.uninstantiatedBodies.begin(),enabled.uninstantiatedBodies.end(),[&](const auto& b) { return b.entityName == e.name; });
          check(it != enabled.uninstantiatedBodies.end(),"missing candidate " + e.name + " (found " + found + ")");
          check(e.reason == "would-stub" ? it->wouldStub : !it->wouldStub && it->reason.find(e.reason) != it->reason.npos,
                "unexpected decision for " + e.name + ": " + it->reason + "\n" + found);
          check(it->requirementBounded == e.bounded,"wrong A20 flag for " + e.name + "\n" + found);
          const auto off = std::find_if(disabled.uninstantiatedBodies.begin(),disabled.uninstantiatedBodies.end(),[&](const auto& b) { return b.entityName == e.name; });
          check(off != disabled.uninstantiatedBodies.end() && !off->requirementBounded,"missing opt-out candidate " + e.name);
          if (e.bounded) check(!off->wouldStub && off->reason.starts_with("system instantiation via"),"A20 was not needed for " + e.name + ": " + off->reason);
        }
        for (const auto& s : states) {
          const auto line = std::find_if(enabled.requirementBoundedClasses.begin(),enabled.requirementBoundedClasses.end(),[&](const auto& l) {
            return l.starts_with("requirement-bounded class " + s.name);
          });
          check(line != enabled.requirementBoundedClasses.end() && line->find(s.state) != line->npos,"class " + s.name + " not " + s.state + found);
        }
        // Without a narrowed decision, A20 changes no decision at all.
        if (std::none_of(expected.begin(),expected.end(),[](const auto& e) { return e.bounded; })) {
          check(enabled.uninstantiatedBodies.size() == disabled.uninstantiatedBodies.size(),"opt-out changed candidates");
          for (std::size_t i = 0; i < enabled.uninstantiatedBodies.size(); ++i)
            check(enabled.uninstantiatedBodies[i].wouldStub == disabled.uninstantiatedBodies[i].wouldStub &&
                  enabled.uninstantiatedBodies[i].reason == disabled.uninstantiatedBodies[i].reason,"A20 changed a fail-closed decision");
        }
        check(disabled.requirementBoundedClasses.empty() && !disabled.assumeRequirementBoundedOperations,"opt-out has A20 data");
        const auto encoded = take(serializePruningModel(enabled));
        check(take(parsePruningModel(encoded)).requirementBoundedClasses == enabled.requirementBoundedClasses,"protocol round trip");
        const auto retention = take(computeRetention(enabled));
        const auto report = take(renderPruningReport(enabled,retention));
        check(report.find("pruning assumption: A20 requirement-bounded-operations") != report.npos,"missing report line");
        check(retention.assumptions.contains("A20") == std::any_of(expected.begin(),expected.end(),[](const auto& e) { return e.bounded; }),
              "A20 reported iff relied on");
        check(take(renderPruningReport(disabled,take(computeRetention(disabled)))).find(
          "pruning assumption disabled: A20 requirement-bounded-operations (--no-assume=requirement-bounded-operations)") != std::string::npos,"missing disabled report");
        ++passed; std::cout << "PASS " << name << '\n';
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    const std::string mainEnd = "int main(){}\n";
    // Positive: the mod_int shape.
    test("vector element",headers+mint()+"std::vector<Mint<7>> v(3);\nint main(){v.push_back(Mint<7>(5));return int(v.size());}\n",
         {{"Mint::unchecked","would-stub",true}},{{"Mint<7","narrowed (K"}});
    test("ranges algorithms span optional",headers+mint()+
         "int main(){std::vector<Mint<7>> a(4),b(4);std::ranges::fill(a,Mint<7>(2));std::ranges::copy(a,b.begin());std::ranges::reverse(b);\n"
         "std::ranges::swap(a[0],b[1]);std::span<const Mint<7>> s(a);std::optional<Mint<7>> o=s[1];return int(o->v);}\n",
         {{"Mint::unchecked","would-stub",true}},{{"Mint<7","narrowed (K"}});
    test("regular in a user concept",headers+mint("Mint","",false)+"template<class Z> concept modular = std::regular<Z> && std::constructible_from<Z,long>;\n"
         "template<modular Z> int f(Z z){return z == z;}\nint main(){std::vector<Mint<7>> v(2);return f(v[0]);}\n",
         {{"Mint::unchecked","would-stub",true}},{{"Mint<7","=="}});
    // K: deduced return types and class allocation functions keep their bodies.
    test("deduced return and operator new",headers+mint("Mint","  auto twice() const { Mint r = *this; r += *this; return r; }\n"
         "  static void* operator new(std::size_t n) { return ::operator new(n); }\n")+"std::vector<Mint<7>> v(3);\n"+mainEnd,
         {{"Mint::unchecked","would-stub",true},{"Mint::twice","system instantiation via"},{"Mint::operator new","system instantiation via"}},
         {{"Mint<7","narrowed (K"}});
    // Closure: a defaulted == of a narrowed class needs the member's comparisons.
    test("closure comparisons",headers+mint("Inner")+"struct Outer { Inner<7> in; bool operator==(const Outer&) const = default; };\n"
         "static_assert(std::regular<Outer>);\nstd::vector<Outer> v(2);\n"+mainEnd,
         {{"Inner::unchecked","would-stub",true},{"Inner::operator==","system instantiation via"}},{{"Outer","narrowed (K"},{"Inner<7","=="}});
    // Negative: fail closed.
    test("unregistered entity",headers+"#include <deque>\n"+mint()+"std::deque<Mint<7>> d(2);\n"+mainEnd,
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (unregistered deque)"}});
    test("std::sort needs operator<",headers+mint("Mint","  bool operator<(const Mint& o) const { return v < o.v; }\n")+
         "int main(){std::vector<Mint<7>> v(3);std::sort(v.begin(),v.end());return int(v[0].v);}\n",
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (unregistered sort)"}});
    test("std::accumulate needs operator+",headers+mint()+"int main(){std::vector<Mint<7>> v(3);return int(std::accumulate(v.begin(),v.end(),Mint<7>{}).v);}\n",
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full ("}});
    test("hash specialization",headers+mint()+"template<> struct std::hash<Mint<7>> { std::size_t operator()(const Mint<7>& m) const { return m.v; } };\n"
         "std::vector<Mint<7>> v(2);\n"+mainEnd,
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (user specialization of a standard template)"}});
    test("comparison returning a proxy",headers+
         "template<class T> struct Flag { bool b; operator bool() const { return b; } Flag operator!() const { Flag f{!b}; f.b = !f.b; f.b = !f.b; return f; } };\n"
         "template<unsigned M> struct Mint { unsigned v = 0; Flag<Mint> operator==(const Mint& o) const { return {v == o.v}; }\n"
         "  Flag<Mint> operator!=(const Mint& o) const { return {v != o.v}; }\n"
         "  template<class T> static T unchecked(T)" + payload + " };\n"
         "static_assert(std::equality_comparable<Mint<7>>);\nstd::vector<Mint<7>> v(2);\n"+mainEnd,
         {{"Mint::unchecked","would-stub",true},{"Flag::operator!","system instantiation via"}},{{"Flag<Mint<7","full (result of"}});
    test("template template trait",headers+mint()+"template<template<class...> class Trait, class... Ts> concept Check = Trait<Ts...>::value;\n"
         "static_assert(!Check<std::is_invocable, Mint<7>>);\nstd::vector<Mint<7>> v(2);\n"+mainEnd,
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (template template argument is_invocable)"}});
    test("virtual functions",headers+"template<unsigned M> struct Poly { unsigned v = 0; virtual ~Poly() = default;\n"
         "  template<class T> static T unchecked(T)" + payload + " };\nstd::vector<Poly<7>> v(2);\n"+mainEnd,
         {{"Poly::unchecked","system instantiation via"}},{{"Poly<7","full (polymorphic)"}});
    test("invoke through a member pointer",headers+mint()+
         "template<class T> struct Handle { T* p; T& operator*() const { T& r = *p; return r; }\n"
         "  template<class U> static U get(U)" + payload + " };\n"
         "int main(){Mint<7> m(3);Handle<Mint<7>> h{&m};return int(std::invoke(&Mint<7>::v,h));}\n",
         {{"Handle::get","system instantiation via"}},{{"Handle<Mint<7","full (invoke: member pointer)"}});
    // Codex review round 1.
    test("reverse_iterator over a user iterator",headers+"#include <iterator>\n"+
         "template<unsigned M> struct It { int* p; using value_type = int; using difference_type = long;\n"
         "  int& operator*() const { return *p; } It& operator++() { ++p; return *this; } It operator++(int) { It t = *this; ++p; return t; }\n"
         "  It& operator--() { --p; return *this; } It operator--(int) { It t = *this; --p; return t; } bool operator==(const It&) const = default;\n"
         "  template<class T> static T unchecked(T)" + payload + " };\n"
         "using R = std::reverse_iterator<It<7>>;\nstatic_assert(sizeof(R) > 0);\n"+mainEnd,
         {{"It::unchecked","system instantiation via"}},{{"It<7","full (reverse_iterator: iterator"}});
    test("registered wrapper inside an unregistered one",headers+mint()+
         "int main(){std::vector<Mint<7>> a(1),b(1);auto r=std::ranges::copy(a,b.begin());auto&& s=std::move(r);(void)s;return 0;}\n",
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (move: unregistered position in ranges::in_out_result"}});
    test("global namesake of a registered entity","#include <vendor.hpp>\n"+mint()+"::vector<Mint<7>> g;\n"+mainEnd,
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (unregistered ::vector"}});
    // Codex review round 2.
    test("dependent call with a known iterator argument",headers+
         "template<int> struct Out { using difference_type = long; int* p = nullptr;\n"
         "  int& operator*() const { return *p; } Out& operator++() { ++p; return *this; } Out operator++(int) { auto old = *this; ++p; return old; }\n"
         "  template<class T> static T unchecked(T)" + payload + " };\n"
         "struct C { Out<0> out; template<class R> auto copy(R&& r) { return std::ranges::copy(static_cast<R&&>(r), out); } };\n"
         "std::vector<C> v;\n"+mainEnd,
         {{"Out::unchecked","system instantiation via"}},{{"Out<0","full ("}});
    test("user allocator of a vector",headers+
         "template<class T> struct Alloc { using value_type = T; Alloc() = default; template<class U> Alloc(const Alloc<U>&) {}\n"
         "  T* allocate(std::size_t n) { return new T[n]; } void deallocate(T* p, std::size_t) { delete[] p; }\n"
         "  template<class U> bool operator==(const Alloc<U>&) const { return true; }\n"
         "  template<class X> static X unchecked(X)" + std::string("{ int dead_payload = 1; dead_payload += 2; dead_payload += 3; return X(dead_payload); }") + " };\n"
         "static_assert(sizeof(std::vector<int, Alloc<int>>) > 0);\n"+mainEnd,
         {{"Alloc::unchecked","system instantiation via"}},{{"Alloc<int","full (vector: container parameter"}});
    test("comparison returning its own class",headers+
         "template<int> struct X { int value = 0; operator bool() const { return value != 0; }\n"
         "  X operator<(const X& b) const { return {value < b.value}; }\n"
         "  bool operator!() const { const bool positive = value > 0; const bool negative = value < 0; return !positive && !negative; } };\n"
         "int main(){X<0> a, b; return std::min(a, b).value;}\n",
         {{"X::operator!","system instantiation via"}},{{"X<0","full ("}});
    // Codex review round 3.
    test("dependent member call on a standard container",headers+
         "template<int> struct It { int* p; using value_type = int; using difference_type = long; using iterator_category = std::input_iterator_tag;\n"
         "  int& operator*() const { return *p; } It& operator++() { ++p; return *this; } It operator++(int) { It t = *this; ++p; return t; }\n"
         "  bool operator==(const It&) const = default; template<class T> static T unchecked(T)" + payload + " };\n"
         "template<class I> struct C { I first, last; C() = default; C(C&&) noexcept = default;\n"
         "  C(const C& r) : first(r.first), last(r.last) { std::vector<int> values; values.assign(r.first, r.last); } };\n"
         "std::vector<C<It<0>>> v;\n"+mainEnd,
         {{"It::unchecked","system instantiation via"}},{{"It<0","full ("}});
    test("dependent allocator argument",headers+
         "template<class T> struct Alloc { using value_type = T; Alloc() = default; template<class U> Alloc(const Alloc<U>&) {}\n"
         "  T* allocate(std::size_t n) { return new T[n]; } void deallocate(T* p, std::size_t) { delete[] p; }\n"
         "  template<class U> bool operator==(const Alloc<U>&) const { return true; }\n"
         "  template<class X> static X unchecked(X){ int dead_payload = 1; dead_payload += 2; return X(dead_payload); } };\n"
         "template<class A> struct Box { A allocator; Box() = default; Box(Box&&) noexcept = default;\n"
         "  Box(const Box& o) : allocator(o.allocator) { std::vector<int, A> values(allocator); values.push_back(1); } };\n"
         "std::vector<Box<Alloc<int>>> v;\n"+mainEnd,
         {{"Alloc::unchecked","system instantiation via"}},{{"Alloc<int","full ("}});
    test("constraint global root",headers+mint()+"template<std::totally_ordered T> int f(T){return 0;}\nstd::vector<Mint<7>> v(2);\nint main(){return f(1);}\n",
         {{"Mint::unchecked","system instantiation via"}},{{"Mint<7","full (global unregistered totally_ordered"}});
    std::cout << passed << " requirement-bounded worker cases passed, " << failed << " failed\n";

    // GCC/Clang runtime: the pruned positive cases build and run.
    write(work.path/"main.cpp","int main(){}\n"); write(work.path/"sample.in","");
    const auto gcc = testing::testGcc(), clang = testing::testClang();
    check(bool(gcc),"GCC runtime oracle required");
    if (!clang) std::cout << "SKIP Clang pipeline runs: clang++ unavailable\n";
    std::vector<std::filesystem::path> compilers = {*gcc};
    if (clang) compilers.push_back(*clang);
    auto profile = take(testing::captureProfile(*gcc,work.path)); profile.check.clear();
    auto evaluator = testing::testEvaluator(work.path);
    DistillOptions pipeline; pipeline.profile = &profile; pipeline.temporaryRoot = work.path;
    pipeline.pruningWorker = std::filesystem::absolute(argv[1]); pipeline.samples = {{"empty",work.path/"sample.in"}};
    pipeline.keep = {"unchecked"};
    struct Program { const char* name; std::string text; bool narrowed; };
    const std::vector<Program> programs = {
      {"vector element",headers+mint()+"int main(){std::vector<Mint<7>> v(3);v.push_back(Mint<7>(5));return v.size()==4?0:1;}\n",true},
      {"ranges algorithms",headers+mint()+
        "int main(){std::vector<Mint<7>> a(4),b(4);std::ranges::fill(a,Mint<7>(2));std::ranges::copy(a,b.begin());std::ranges::reverse(b);\n"
        "std::ranges::swap(a[0],b[1]);std::span<const Mint<7>> s(a);std::optional<Mint<7>> o=s[1];return o->v==2?0:1;}\n",true},
      {"unregistered entity",headers+"#include <deque>\n"+mint()+"int main(){std::deque<Mint<7>> d(2);return int(d.size())-2;}\n",false},
    };
    for (const auto& compiler : compilers) {
      const auto cmd = take(parseCompileCommand({pathToUtf8(compiler),"-std=c++23","main.cpp"},work.path));
      for (const auto& p : programs) {
        try {
          write(work.path/"main.cpp",p.text);
          const auto enabled = take(distillProgram(cmd,pipeline,*evaluator));
          check(enabled.exitCode == 0 && enabled.artifact == "pruned" && enabled.runtime == "compared 1 samples",std::string(p.name)+": "+enabled.report);
          auto offOptions = pipeline; offOptions.assumeRequirementBoundedOperations = false;
          const auto disabled = take(distillProgram(cmd,offOptions,*evaluator));
          check(disabled.exitCode == 0 && disabled.artifact == "pruned" && disabled.runtime == "compared 1 samples","opt-out failed");
          check(!disabled.assumptions.contains("A20") && disabled.report.find("pruning assumption disabled: A20") != disabled.report.npos,"opt-out report");
          check(disabled.bytes.find("dead_payload") != disabled.bytes.npos,"opt-out stubbed the unchecked body");
          if (p.narrowed) {
            check(enabled.assumptions.contains("A20") && enabled.bytes.find("dead_payload") == enabled.bytes.npos &&
                  enabled.bytes.find(uninstantiatedBodyStub) != enabled.bytes.npos,"A20 stub missing\n"+enabled.report);
          } else check(!enabled.assumptions.contains("A20") && enabled.bytes == disabled.bytes,"fail-closed case changed bytes");
          ++passed; std::cout << "PASS pipeline " << p.name << ' ' << compiler.filename().string() << '\n';
        } catch (const Error& e) { ++failed; std::cerr << "FAIL pipeline " << p.name << ' ' << compiler.filename().string() << ": " << e.message << '\n'; }
      }
    }
  } catch (const Error& e) { std::cerr << e.message << '\n'; return 1; }
  std::cout << passed << " requirement-bounded cases passed, " << failed << " failed\n";
  return failed ? 1 : 0;
}
