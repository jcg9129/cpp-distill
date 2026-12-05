// SPDX-License-Identifier: GPL-3.0-or-later
// Policy D3j (arity-dead deduction guides): worker decisions, one fixture per
// keep rule (design §4.7, proposal 2026-12-05 Part B and §8).
#include "core/prune/extract.h"
#include "core/render/render.h"
#include "core/report/prune.h"
#include "core/temporary.h"
#include "core/path.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw Error{r.error().message}; return std::move(r.value()); }
// k guides Tree(A, int x (i-1)) -> Tree<A> for i = 1..k, in order.
std::string guides(const std::string& name, unsigned k) {
  std::string out;
  for (unsigned i = 1; i <= k; ++i) {
    out += "template<class A>" + name + "(A";
    for (unsigned j = 1; j < i; ++j) out += ",int";
    out += ")->" + name + "<A>;\n";
  }
  return out;
}
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0, failed = 0;
  try {
    TemporaryDirectory work(".arity-dead-guides-",std::filesystem::current_path());
    { std::ofstream f(work.path/"empty.cpp"); }
    // Codex finding 1: the checking header leaves API::Item alone; a judge
    // header could reach it as A::template Item from the type passed here.
    { std::ofstream f(work.path/"sys_api.hpp"); f << "namespace sys{template<class A>int probe(){return 0;}template<class X>int use(X){return 0;}}\n"; }
    { std::ofstream f(work.path/"sys_guide.hpp"); f << "template<class T>struct S{S(T){}};template<class T>S(T,int)->S<T>;\n"; }
    { std::ofstream f(work.path/"sys_ttp.hpp"); f << "namespace sys{template<template<class>class TT>int inspect(){return 0;}}\n"; }
    auto command = take(parseCompileCommand({"g++","-std=c++23","empty.cpp"},work.path));
    ProbeOptions probe; probe.temporaryRoot = work.path;
    const auto configuration = take(probeConfiguration(command,"D3j test",probe));
    PruneWorkerOptions options; options.executable = std::filesystem::absolute(argv[1]); options.temporaryRoot = work.path;
    // "each:" followed by '|'-separated expectations checks guides in order.
    const auto expectation = [](std::string_view expected, std::size_t i) -> std::string_view {
      if (!expected.starts_with("each:")) return expected;
      expected.remove_prefix(5);
      for (; i; --i) expected = expected.substr(std::min(expected.size(),expected.find('|')+1));
      return expected.substr(0,expected.find('|'));
    };
    // Judge-side runtime oracle: compile the original and the rendered
    // pruned program with GCC against a judge-only header (A6-conforming:
    // it never spells a user name) and require the same exit status.
    const auto judgeRun = [&](const std::string& tag, const std::string& source, const std::string& judgeHeader) {
      const auto dir = work.path/("judge-" + tag);
      std::filesystem::create_directories(dir/"include");
      { std::ofstream f(dir/"include"/"sys_probe.hpp"); f << judgeHeader; }
      { std::ofstream f(dir/"main.cpp"); f << source; }
      ProcessSpec build; build.cwd = dir; build.timeout = std::chrono::seconds(60);
      build.argv = {"g++","-std=c++23","-w","-isystem","include","-o","main","main.cpp"};
      const auto built = take(runProcess(build));
      if (built.exitCode) throw Error{"judge build failed (" + tag + "): " + built.stderrText};
      ProcessSpec run; run.cwd = dir; run.timeout = std::chrono::seconds(10); run.argv = {pathToUtf8(dir/"main")};
      return take(runProcess(run)).exitCode;
    };
    auto test = [&](const std::string& name, const std::string& text, std::string_view expected, std::size_t count, bool a11 = true,
                    const std::string& judgeHeader = {}, bool a19 = true) {
      try {
        ResolveResult flat; flat.text = text;
        for (std::size_t i = 0, line = 1; i < text.size(); ++i)
          if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"guides.hpp",line++});
        auto input = take(preparePruning(configuration,{},flat));
        input.assumeInstantiationEffects = a11; input.assumeUninstantiatedBodies = a19;
        input.parseArgv.insert(input.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
        auto enabled = take(extractPruning(input,options));
        if (!enabled.disabledReasons.empty()) throw Error{enabled.disabledReasons.front()};
        std::string found;
        for (const auto& g : enabled.arityDeadGuides) found += "\n  " + g.className + ": " + (g.wouldRemove ? "remove " : "keep ") + g.reason;
        if (enabled.arityDeadGuides.size() != count) throw Error{"wrong guide count: " + std::to_string(enabled.arityDeadGuides.size()) + found};
        for (std::size_t i = 0; i < count; ++i) {
          const auto& g = enabled.arityDeadGuides[i];
          const auto want = expectation(expected,i);
          const bool removal = want == "remove" || want.starts_with("arity-dead");
          if (!want.empty() && (removal ? (!g.wouldRemove || (want != "remove" && g.reason != want)) : (g.wouldRemove || g.reason.find(want) == g.reason.npos)))
            throw Error{"unexpected decision " + std::to_string(i) + ": " + g.reason + found};
          if (g.declarations.empty() || !g.original || g.original->file != "guides.hpp") throw Error{"missing source identity"};
          const auto spelled = text.substr(g.declarations.front().begin,g.declarations.front().end-g.declarations.front().begin);
          if (g.wouldRemove && (spelled.find("->") == spelled.npos || !spelled.ends_with(";"))) throw Error{"wrong guide range: " + spelled};
          if (name.starts_with("explicit") && !spelled.starts_with("template<class T>explicit") && !spelled.starts_with("explicit"))
            throw Error{"guide range misses its explicit-specifier: " + spelled};
        }
        const auto encoded = take(serializePruningModel(enabled));
        if (take(parsePruningModel(encoded)).arityDeadGuides != enabled.arityDeadGuides) throw Error{"protocol round trip"};
        const auto er = take(computeRetention(enabled));
        const auto report = take(renderPruningReport(enabled,er));
        if (report.find("arity-dead-guides: removed=") == report.npos) throw Error{"missing report"};
        if (count && report.find("guide guides.hpp:") == report.npos) throw Error{"missing guide report"};
        const auto removable = std::count_if(enabled.arityDeadGuides.begin(),enabled.arityDeadGuides.end(),[](const auto& g) { return g.wouldRemove; });
        if (er.disabledReasons.empty()) {
          // A removable guide is either removed by D3j or with its family.
          if (er.removedGuides.size() > static_cast<std::size_t>(removable)) throw Error{"uncertified guide removal"};
          if (!er.removedGuides.empty() && (!er.assumptions.contains("A6") || report.find("removed (arity-dead") == report.npos)) throw Error{"guide removal must report A6"};
          if (!er.assumptions.contains("D3j")) throw Error{"missing D3j policy"};
          const auto rendered = take(renderSource(enabled,&er));
          if (!renderingInvariant(enabled,&er,rendered.provenance.text).ok()) throw Error{"rendering invariant"};
          for (const auto& g : enabled.arityDeadGuides) if (g.wouldRemove) {
            const auto r = g.declarations.front();
            if (rendered.provenance.text.find(text.substr(r.begin,r.end-r.begin)) != std::string::npos) throw Error{"guide text survived"};
          }
        }
        if (!judgeHeader.empty()) {
          const auto pruned = take(renderSource(enabled,er.disabledReasons.empty() ? &er : nullptr)).provenance.text;
          const auto original = judgeRun(name + "-original",text,judgeHeader), result = judgeRun(name + "-pruned",pruned,judgeHeader);
          if (original != result) throw Error{"judge run changed: " + std::to_string(original) + " -> " + std::to_string(result)};
          // The judge selects H's user guide in the original (H<long>).
          if ((name.starts_with("codex-") || name.starts_with("adv-")) && original != 1) throw Error{"judge counterexample inactive: " + std::to_string(original)};
        }
        input.assumeArityDeadGuides = false;
        const auto disabled = take(extractPruning(input,options));
        if (!disabled.arityDeadGuides.empty()) throw Error{"opt-out has decisions"};
        const auto dr = take(computeRetention(disabled));
        if (dr.assumptions.contains("D3j") || !dr.removedGuides.empty()) throw Error{"opt-out still reports D3j"};
        if (take(renderSource(enabled,nullptr)).provenance.text != take(renderSource(disabled,nullptr)).provenance.text)
          throw Error{"analysis changed flat bytes"};
        if (!removable) {
          // Kept guides change no retention input.
          auto comparable = enabled; comparable.arityDeadGuides.clear(); comparable.assumeArityDeadGuides = false;
          if (take(serializePruningModel(comparable)) != take(serializePruningModel(disabled))) throw Error{"kept analysis changed retention inputs"};
        }
        ++passed; std::cout << "PASS " << name << (std::getenv("DISTILL_D3J_TEST_VERBOSE") ? found : std::string()) << '\n';
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    // atl-like top_tree: inherited constructors from an engine class, 18
    // guides of distinct arity, one used.
    const std::string engine = "template<class V,class R=void>struct Engine{Engine(){} template<class...A>Engine(V,A...){}};\n"
      "template<class V,class R=void>struct Tree:Engine<V,R>{using Engine<V,R>::Engine;};\n";
    std::string topExpected = "each:";
    for (unsigned i = 1; i <= 18; ++i) topExpected += std::string(i == 1 ? "" : "|") + (i == 3 ? "arity 3" : "remove");
    test("top-tree-one-arity",engine+guides("Tree",18)+"int main(){Tree t(1,2,3);(void)t;}",topExpected,18);
    test("top-tree-alias-built",engine+guides("Tree",18)+"template<class V>using sum_tree=Tree<V,void>;int main(){sum_tree<int> t(1,2,3);(void)t;}","remove",18);
    test("no-attempt-reason",engine+guides("Tree",1)+"Tree<int> t;int main(){}","arity-dead: no CTAD attempt",1);
    // Accepted counts: defaults, packs, ellipsis, braced (k and 1).
    const std::string c = "template<class T>struct C{C(T){} C(T,int){} C(T,int,int){}};\n";
    test("default-argument-range",c+"template<class T>C(T,int,int=0)->C<T>;template<class T>C(T,int,int,int=0)->C<T>;int main(){C x(1,2);(void)x;}","each:arity 2|remove",2);
    test("pack-possibly-empty",c+"template<class T,class...A>C(T,A...)->C<T>;template<class T,class...A>C(T,int,int,A...)->C<T>;template<class T>void use(T t){C x(t);(void)x;}int main(){}","each:arity 1|remove",2);
    test("ellipsis-unbounded",c+"C(int,int,...)->C<long>;template<class T>void use(T t){C x(t,t,t,t,t);(void)x;}int main(){}","arity 5",1);
    test("ellipsis-required",c+"C(int,int,...)->C<long>;int main(){C x(1);(void)x;}","remove",1);
    test("braced-counts-one",c+"template<class T>C(T)->C<T>;template<class T>C(T,int,int)->C<T>;template<class T>C(T,int,int,int)->C<T>;int main(){C x{1,2,3};(void)x;}","each:arity 1|arity 3|remove",3);
    test("copy-list-initialization",c+"template<class T>C(T,int)->C<T>;template<class T>C(T,int,int,int)->C<T>;int main(){C x={1,2};(void)x;}","each:arity 2|remove",2);
    test("functional-cast-and-new",c+"template<class T>C(T,int)->C<T>;template<class T>C(T,int,int,int)->C<T>;int main(){delete new C(1,2);(void)C{1};}","each:arity 2|remove",2);
    // Every attempt counts, in any context.
    const std::string two = c+"template<class T>C(T,int)->C<T>;template<class T>C(T,int,int,int)->C<T>;\n";
    test("uninstantiated-template",two+"template<class T>void f(T t){C x(t,2);(void)x;}int main(){}","each:arity 2|remove",2);
    test("decltype",two+"using D=decltype(C(1,2));int main(){D d(1);(void)d;}","each:arity 2|remove",2);
    test("requires-expression",two+"template<class T>concept K=requires(T t){C(t,t);};static_assert(K<int>);int main(){}","each:arity 2|remove",2);
    test("template-default-argument",two+"template<class T=decltype(C(1,2))>struct H{};H<> h;int main(){}","each:arity 2|remove",2);
    test("discarded-arm",two+"template<class T>void f(T t){if constexpr(sizeof(T)==0){C x(t,2);(void)x;}}int main(){f(1);}","each:arity 2|remove",2);
    test("range-for",two+"int main(){int v[1]{};for(C c:v)(void)c;}","unknown arity",2);
    test("class-type-nttp","template<class T>struct N{T v;constexpr N(T x):v(x){} constexpr N(T x,int):v(x){}};template<class T>N(T,int,int,int)->N<T>;template<N x>struct H{};int main(){}","unknown arity",1);
    test("template-template-placeholder",two+"template<template<class>class TT,class T>void f(T t){TT x(t);(void)x;}template<template<class>class>struct Holder{};Holder<C> h;int main(){}","unknown arity",2);
    test("pack-expansion-attempt",two+"template<class...A>void f(A...a){C x(a...);(void)x;}int main(){f(1);}","unknown arity",2);
    test("alias-ctad",two+"template<class T>using Y=C<T>;int main(){Y y(1,2);(void)y;}","class template argument deduction",2);
    test("alias-template-without-attempt",two+"template<class T>struct O{template<class U>using Z=C<U>;};int main(){}","each:remove|remove",2);
    // R-reachability quarantine (Codex finding 1, widened A6).
    const std::string api = "#include <type_traits>\nstruct API{template<class T>struct Item{Item(T){} static constexpr bool tag=std::is_same_v<T,long>;};Item(int)->Item<long>;};\n";
    test("member-template-of-passed-type",api+"#include <sys_api.hpp>\nint main(){return sys::probe<API>();}","system-reachable",1);
    test("member-template-not-passed",api+"int main(){API a;(void)a;}","remove",1);
    test("member-alias-of-passed-type","template<class T>struct Item{Item(T){}};Item(int)->Item<long>;\nstruct API{template<class T>using Alias=Item<T>;};\n#include <sys_api.hpp>\nint main(){return sys::probe<API>();}","system-reachable",1);
    test("template-template-argument-to-system","template<class T>struct Item{Item(T){}};Item(int)->Item<long>;\n#include <sys_ttp.hpp>\nint main(){return sys::inspect<Item>();}","system-reachable",1);
    test("auto-return-of-passed-type","template<class T>struct Item{Item(T){}};Item(int)->Item<long>;\nstruct API{auto make(){return Item<int>(1);}};\n#include <sys_api.hpp>\nint main(){return sys::probe<API>();}","system-reachable",1);
    test("dependent-system-call","template<class T>struct Item{Item(T){}};Item(int)->Item<long>;\n#include <sys_api.hpp>\ntemplate<class T>int g(){Item<T>* p=nullptr;return sys::use(p);}int main(){}","system-reachable",1);
    test("specialization-passed-to-system","#include <vector>\ntemplate<class T>struct Item{Item(T){}};Item(int,int)->Item<long>;\nint main(){std::vector<Item<int>> v;(void)v;}","system-reachable",1);
    test("template-argument-of-passed-type","#include <vector>\ntemplate<class T>struct Item{Item(T){}};Item(int,int)->Item<long>;template<class T>struct Box{};\nint main(){std::vector<Box<Item<int>>> v;(void)v;}","system-reachable",1);
    test("derived-reachable","#include <vector>\ntemplate<class T>struct B{B(T){}};template<class T>B(T,int,int)->B<T>;template<class T>struct D:B<T>{using B<T>::B;};\nint main(){std::vector<D<int>> v;(void)v;}","system-reachable",1);
    // Codex review of 20793f2 (P1 x3): judge-only headers reaching H through
    // a template default, an unused partial specialization and a callback.
    // The checking header is sys_probe.hpp: probe(A) returns 0.
    { std::ofstream f(work.path/"sys_probe.hpp"); f << "namespace sys{template<class A>int probe(A){return 0;}}\n"; }
    const std::string h = "template<class T=int>struct H{H(int){} static constexpr bool value=__is_same(T,long);};H(int)->H<long>;\n";
    const std::string inspect = "namespace sys{template<template<class>class C,class T>int inspect(C<T>*){using R=decltype(C(0));return R::value;}\n";
    test("codex-template-default",h+"struct API{template<class T=H<int>>using value_type=T;};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,inspect+"template<class A>int probe(A){using V=typename A::template value_type<>;return inspect(static_cast<V*>(nullptr));}}\n",false);
    test("codex-unused-partial-specialization",h+"template<class T>struct API{};template<class T>struct API<T*>{using value_type=H<int>;};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API<int>{});}",
         "system-reachable",1,true,inspect+"template<template<class>class C,class T>int probe(C<T>){using V=typename C<T*>::value_type;return inspect(static_cast<V*>(nullptr));}}\n",false);
    test("codex-callback-body",h+"struct API{template<class F>void operator()(F f){f(static_cast<H<int>*>(nullptr));}};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,inspect+"template<class A>int probe(A a){int result=-1;a([&](auto* p){result=inspect(p);});return result;}}\n");
    // Codex round 2: explicit function-template and variable-template
    // specializations reached through a reachable callable (bodies kept:
    // --no-assume=uninstantiated-bodies, as in the review).
    const std::string callProbe = inspect+"template<class A>int probe(A a){auto h=a(a);return inspect(&h);}}\n";
    test("codex-function-explicit-specialization",h+"template<class T>auto hidden(T){return 0;}\nstruct API{template<class T>auto operator()(T x)const{return hidden(x);}};\n"
         "template<>auto hidden<API>(API){return H<int>(0);}\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}","system-reachable",1,true,callProbe,false);
    test("codex-variable-explicit-specialization",h+"template<class T>inline auto hidden=0;\nstruct API{template<class T>auto operator()(T)const{return hidden<T>;}};\n"
         "template<>inline auto hidden<API> =H<int>(0);\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}","system-reachable",1,true,callProbe,false);
    // Codex round 3: a reachable template's own guide names H; a user
    // specialization of a system template (customization lookup) names H.
    test("codex-guide-of-reachable-template",h+"template<class T>struct K{using value_type=T;K(int){}};K(int)->K<H<int>>;\n#include <sys_probe.hpp>\nint main(){return sys::probe(K<int>(0));}",
         "system-reachable",2,true,inspect+"template<template<class>class C,class T>int probe(C<T>){using D=decltype(C(0));using V=typename D::value_type;return inspect(static_cast<V*>(nullptr));}}\n",false);
    test("codex-system-template-specialization","#include <tuple>\n"+h+"struct API{};template<>struct std::tuple_element<0,API>{using type=H<int>;};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,"#include <tuple>\n"+inspect+"template<class A>int probe(A){using V=typename std::tuple_element<0,A>::type;return inspect(static_cast<V*>(nullptr));}}\n",false);
    test("std-hash-specialization","#include <functional>\n"+h+"struct API{};template<>struct std::hash<API>{H<int> operator()(API)const{return H<int>(0);}};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,"#include <functional>\n"+inspect+"template<class A>int probe(A a){auto x=std::hash<A>{}(a);return inspect(&x);}}\n");
    // Codex round 4: a local class of a function template specialization
    // and an out-of-class member variable-template head with a default.
    const std::string typeProbe = inspect+"template<class A>int probe(A){using V=typename A::value_type;return inspect(static_cast<V*>(nullptr));}}\n";
    test("codex-local-class-of-specialization",h+"template<class T>auto make(){struct API{using value_type=T;};return API{};}\n#include <sys_probe.hpp>\nint main(){return sys::probe(make<H<int>>());}",
         "system-reachable",1,true,typeProbe,false);
    test("codex-member-variable-template-head",h+"struct API{template<class T,class U>static U value;};\ntemplate<class T,class U=H<int>>U API::value=U(0);\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1); // GCC 15.2 rejects the judge program (it ignores the out-of-class default), so no judge-header run.
    // Own adversarial cases of the same family ("one declaration chosen where
    // the language allows several"), each with the judge-header oracle.
    const std::string callProbe0 = inspect+"template<class A>int probe(A a){auto x=a(0);return inspect(&x);}}\n";
    test("adv-friend-template-default",h+"struct API{template<int I,class U=H<int>>friend U get(API){return U(0);}};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,inspect+"template<class A>int probe(A a){auto x=get<0>(a);return inspect(&x);}}\n",false);
    test("adv-function-default-in-later-redeclaration",h+"template<class U,class A>U conv(A);\ntemplate<class U=H<int>,class A>U conv(A);\nstruct API{template<class X>auto operator()(X)const{return conv(X{});}};\ntemplate<class U,class A>U conv(A){return U(0);}\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,callProbe0,false);
    test("adv-member-class-template-out-of-class",h+"struct API{template<class T>struct Box;};\ntemplate<class T>struct API::Box{using value_type=H<int>;};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,inspect+"template<class A>int probe(A){using V=typename A::template Box<int>::value_type;return inspect(static_cast<V*>(nullptr));}}\n",false);
    test("adv-lambda-in-default-member-initializer",h+"struct API{decltype([]{return H<int>(0);}) fn{};template<class X>auto operator()(X)const{return fn();}};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,callProbe0,false);
    test("adv-explicit-instantiation-declaration",h+"template<class T>struct W{template<class U=H<int>>static U get();};\ntemplate<class T>template<class U>U W<T>::get(){return U(0);}\nextern template struct W<int>;struct API:W<int>{};\n#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}",
         "system-reachable",1,true,inspect+"template<class A>int probe(A){auto x=A::template get<>();return inspect(&x);}}\n",false);
    test("adv-local-class-in-lambda",h+"template<class T>auto make(){auto f=[]{struct API{using value_type=T;};return API{};};return f();}\n#include <sys_probe.hpp>\nint main(){return sys::probe(make<H<int>>());}",
         "system-reachable",1,true,typeProbe,false);
    // A closure passed to std exposes its members, not the enclosing body.
    test("lambda-in-main-does-not-expose-main","#include <algorithm>\ntemplate<class T>struct Item{Item(T){}};Item(int,int)->Item<long>;\nint main(){Item<int> i(1);int a[2]{};std::sort(a,a+2,[](int x,int y){return x<y;});(void)i;}","remove",1);
    test("capturing-lambda-exposes-captures","#include <algorithm>\ntemplate<class T>struct Item{Item(T){}};Item(int,int)->Item<long>;\nint main(){Item<int> i(1);int a[2]{};std::sort(a,a+2,[i](int x,int y){(void)i;return x<y;});}","system-reachable",1);
    test("variable-partial-specialization",h+"template<class T>inline auto hidden=0;template<class T>inline auto hidden<T*> =H<int>(0);\nstruct API{template<class T>auto operator()(T)const{return hidden<T>;}};\n"
         "#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}","system-reachable",1);
    test("member-explicit-specialization",h+"template<class T>struct W{static int get(){return 0;}};template<>int W<int>::get(){H<int> x(0);(void)x;return 1;}\nstruct API{int operator()(int)const{return W<int>::get();}};\n"
         "#include <sys_probe.hpp>\nint main(){return sys::probe(API{});}","system-reachable",1);
    test("category-trait-argument","#include <type_traits>\ntemplate<class T>struct Item{Item(T){}};Item(int)->Item<long>;\nint main(){return std::is_same_v<Item<int>,int>;}","system-reachable",1);
    test("body-reference-from-reachable-class","#include <vector>\ntemplate<class T>struct Item{Item(T){}};Item(int)->Item<long>;struct Node{void f(){Item<int>* p=nullptr;(void)p;}};\nint main(){std::vector<Node> v;(void)v;}","system-reachable",1);
    test("unrelated-class-not-reachable","#include <vector>\ntemplate<class T>struct Item{Item(T){}};Item(int,int)->Item<long>;struct Node{};\nint main(){std::vector<Node> v;Item<int> i(1);(void)v;(void)i;}","remove",1);
    // Aggregate deduction suppression.
    test("aggregate-capable","template<class T>struct Agg{T a;int b;};template<class T>Agg(T,int,int)->Agg<T>;Agg<int> x{1,2};int main(){}","aggregate deduction possible",1);
    test("aggregate-undefined","template<class T>struct Fwd;template<class T>Fwd(T,int)->Fwd<T>;int main(){}","aggregate deduction possible",1);
    test("aggregate-dependent-base","template<class T>struct Base{};template<class T>struct Agg:Base<T>{T a;};template<class T>Agg(T,int,int)->Agg<T>;int main(){}","aggregate deduction possible",1);
    test("inheriting-not-aggregate","template<class T>struct Base{Base(T){}};template<class T>struct D:Base<T>{using Base<T>::Base;};template<class T>D(T,int,int)->D<T>;int main(){}","remove",1);
    // Spelling vetoes.
    test("macro-guide","template<class T>struct C{C(T){}};\n#define GUIDE template<class T>C(T,int,int)->C<T>;\nGUIDE\nint main(){}","macro",1);
    test("macro-argument-in-guide","template<class T>struct C{C(T){}};\n#define INT int\ntemplate<class T>C(T,INT,int)->C<T>;\nint main(){}","macro",1);
    test("lambda-in-guide","template<class T>struct C{C(T){}};template<class T>C(T,decltype([]{}),int)->C<T>;int main(){}","lambda-expression",1);
    test("system-header-guide","#include <sys_guide.hpp>\nint main(){S s(1);(void)s;}","",0);
    test("explicit-guide","template<class T>struct C{C(T){}};template<class T>explicit C(T,int,int)->C<T>;C<int> x(1);int main(){}","remove",1);
    test("explicit-non-template-guide","template<class T>struct C{C(T){}};explicit C(int,int)->C<long>;C<int> x(1);int main(){}","remove",1);
    test("non-template-guide-a11","template<class T=int>struct C{C(){} C(T){}};C(int,int)->C<long>;C<> x;int main(){}","instantiation-effects disabled",1,false);
    test("non-template-guide","template<class T=int>struct C{C(){} C(T){}};C(int,int)->C<long>;C<> x;int main(){}","remove",1);
    // Inherited guides (P2582, GCC >= 14 in C++23): an attempt on D counts
    // for B's guides whatever the inherited-CTAD gate says.
    test("inherited-guides-p2582","template<class T>struct B{B(T,int){} B(T,int,int){}};template<class T>B(T,long)->B<int>;template<class T>B(T,int,int,int)->B<int>;"
      "template<class T>struct D:B<T>{using B<T>::B;};template<class T>D(T,long)->D<int>;int main(){D d(1.5,2);(void)d;}","each:arity 2 (CTAD on D|remove|arity 2",3);
    test("inherited-chain","template<class T>struct B{B(T,int){}};template<class T>B(T,long)->B<int>;template<class T>struct D:B<T>{using B<T>::B;};"
      "template<class T>struct E:D<T>{using D<T>::D;};template<class T>E(T,long)->E<int>;int main(){E e(1.5,2);(void)e;}","each:arity 2 (CTAD on E|arity 2",2);
    test("member-class-template-guides","template<bool B>struct Outer{template<class T>struct X{X(T){} X(T,double){}};X(int,int,int)->X<long>;};Outer<false>::X x(1,2.0);int main(){}","remove",1);
    test("member-class-template-guides-live","template<bool B>struct Outer{template<class T>struct X{X(T){} X(T,double){}};X(int,int)->X<long>;};Outer<false>::X x(1,2.0);int main(){}","arity 2",1);
  } catch (const Error& e) { ++failed; std::cerr << e.message << '\n'; }
  std::cout << passed << " arity-dead-guides cases passed, " << failed << " failed\n";
  return failed ? 1 : 0;
}
