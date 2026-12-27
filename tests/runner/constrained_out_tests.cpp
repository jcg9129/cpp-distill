// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/extract.h"
#include "core/render/render.h"
#include "core/report/prune.h"
#include "core/temporary.h"
#include "core/path.h"
#include <algorithm>
#include <fstream>
#include <iostream>
namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw Error{r.error().message}; return std::move(r.value()); }
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0, failed = 0;
  try {
    TemporaryDirectory work(".constrained-out-",std::filesystem::current_path());
    { std::ofstream f(work.path/"empty.cpp"); }
    { std::ofstream f(work.path/"system.hpp"); f << "template<class T> void library(T& x){x.template hook<int>();}\n"
        "template<template<bool>class T> struct Library{};\n"; }
    { std::ofstream f(work.path/"ctad-system.hpp"); f << "template<class T> void dormant_system(T t){X x(t);}\n"; }
    { std::ofstream f(work.path/"ctad-parameter-system.hpp"); f << "template<template<class>class C,class T>void dormant_system(T t){C x(t);}\n"; }
    auto command = take(parseCompileCommand({"g++","-std=c++20","empty.cpp"},work.path));
    ProbeOptions probe; probe.temporaryRoot = work.path;
    const auto configuration = take(probeConfiguration(command,"D3h test",probe));
    PruneWorkerOptions options; options.executable = std::filesystem::absolute(argv[1]); options.temporaryRoot = work.path;
    std::string inheritedGate; // Empty: the prepared model's own gate.
    // "each:" followed by '|'-separated expectations checks candidates in order.
    const auto expectation = [](std::string_view expected, std::size_t i) -> std::string_view {
      if (!expected.starts_with("each:")) return expected;
      expected.remove_prefix(5);
      for (; i; --i) expected = expected.substr(std::min(expected.size(),expected.find('|')+1));
      return expected.substr(0,expected.find('|'));
    };
    auto test = [&](const std::string& name, const std::string& text, std::string_view expected, std::size_t count = 1, bool a16 = true, bool targetEqual = false, bool a11 = true) {
      try {
        ResolveResult flat; flat.text = text;
        for (std::size_t i = 0, line = 1; i < text.size(); ++i)
          if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"constructors.hpp",line++});
        auto input = take(preparePruning(configuration,{},flat));
        if (name == "GCC 10 capability") input.constrainedOutGate = "GCC 10 unverified";
        input.assumeDiscardedArms = a16; input.assumeInstantiationEffects = a11;
        if (!inheritedGate.empty()) input.inheritedCtadGate = inheritedGate;
        if (targetEqual) {
          ProcessSpec spec; spec.cwd = work.path; spec.timeout = std::chrono::seconds(20);
          spec.argv = {"g++","-std=c++20","-dM","-E","empty.cpp"};
          const auto predefined = take(runProcess(spec)); if (predefined.exitCode) throw Error{predefined.stderrText};
          for (const auto& [name,value] : take(parseMacros(predefined.stdoutText)))
            input.judgeInitial[name] = {MacroState::known,value,{FactOrigin::compilerBuiltin}};
          for (const auto* name : {"__CHAR_UNSIGNED__","__SIZEOF_INT128__"}) if (!input.judgeInitial.contains(name))
            input.judgeInitial[name] = {MacroState::undefined,{}, {FactOrigin::compilerBuiltin}};
          input.judgeProfile = true;
        }
        input.parseArgv.insert(input.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
        auto enabled = take(extractPruning(input,options));
        if (!enabled.disabledReasons.empty()) throw Error{enabled.disabledReasons.front()};
        if (enabled.constrainedConstructors.size() != count) throw Error{"wrong candidate count: " + std::to_string(enabled.constrainedConstructors.size())};
        for (std::size_t i = 0; i < enabled.constrainedConstructors.size(); ++i) {
          const auto& c = enabled.constrainedConstructors[i];
          const auto want = expectation(expected,i);
          if (!want.empty() && (want == "would-remove" ? !c.wouldRemove : (c.wouldRemove || c.reason.find(want) == c.reason.npos)))
            throw Error{"unexpected decision " + std::to_string(i) + ": " + c.reason};
          if (c.declarations.empty() || !c.original || c.original->file != "constructors.hpp") throw Error{"missing source identity"};
          if (c.wouldRemove && (!c.deadConjunct || c.deadText.empty() || !c.specializationCount)) throw Error{"missing dead conjunct evidence"};
          if (name == "out-of-line" && c.declarations.size() != 2) throw Error{"missing out-of-line declaration"};
          if (name == "two-false-specializations" && c.specializationCount != 2) throw Error{"missing specialization"};
          if (name == "split-conjunct" && c.deadText != "B") throw Error{"wrong conjunct"};
          if (name == "concept-not-opened" && c.deadText != "Off<B>") throw Error{"concept-id was opened"};
        }
        if ((name == "joint-last-constructors" || name == "joint-inheritable-survivor" || name == "joint-constexpr-inheritable-survivor") &&
            std::count_if(enabled.constrainedConstructors.begin(),enabled.constrainedConstructors.end(),[](const auto& c) { return c.wouldRemove; }) != 1)
          throw Error{"joint removals lost required survivor"};
        if (name.starts_with("joint-") && enabled.constrainedConstructors.front().wouldRemove)
          throw Error{"joint survivor is not the first candidate"};
        if (name == "derived-survivor-fixpoint" &&
            (enabled.constrainedConstructors[0].wouldRemove || enabled.constrainedConstructors[1].wouldRemove ||
             enabled.constrainedConstructors[0].reason.find("inheriting constructors: literal type of D") == std::string::npos))
          throw Error{"derived keep did not preserve base literal type"};
        const auto encoded = take(serializePruningModel(enabled));
        if (take(parsePruningModel(encoded)).constrainedConstructors != enabled.constrainedConstructors) throw Error{"protocol round trip"};
        const auto report = take(renderPruningReport(enabled,take(computeRetention(enabled))));
        if (report.find("A18 constrained-out-members") == report.npos || report.find("constrained-out: removed=") == report.npos)
          throw Error{"missing report"};
        if (count && report.find("ctor constructors.hpp:") == report.npos) throw Error{"missing candidate report"};
        if (name == "successful conjunct history" &&
            report.find("sizeof(long)==0: not portable: sizeof; false: dead in every specialization") == report.npos)
          throw Error{"missing successful conjunct history"};
        if (name == "a6-judge-only-system-ctad-report") {
          const auto retained = take(computeRetention(enabled));
          if (retained.removedConstructors.size() != 1 || !retained.assumptions.contains("A6"))
            throw Error{"constructor removal must rely on (widened) A6: removed=" + std::to_string(retained.removedConstructors.size()) + " restored=" + std::to_string(retained.restoredConstructors.size()) + (retained.disabledReasons.empty() ? std::string() : " disabled: " + retained.disabledReasons.front())};
        }
        if (name == "bounded conjunct reasons" && enabled.constrainedConstructors.front().reason.size() > 2080)
          throw Error{"unbounded conjunct history"};
        input.assumeConstrainedOutMembers = false;
        const auto disabled = take(extractPruning(input,options));
        if (!disabled.constrainedConstructors.empty()) throw Error{"opt-out has decisions"};
        const auto er = take(computeRetention(enabled)), dr = take(computeRetention(disabled));
        const auto rendered = take(renderSource(enabled,er.disabledReasons.empty() ? &er : nullptr));
        if (!renderingInvariant(enabled,er.disabledReasons.empty() ? &er : nullptr,rendered.provenance.text).ok())
          throw Error{"rendering invariant"};
        if (take(renderSource(enabled,nullptr)).provenance.text != take(renderSource(disabled,nullptr)).provenance.text)
          throw Error{"analysis changed flat bytes"};
        auto beforeD3h = disabled; beforeD3h.constrainedConstructors.clear();
        if (take(renderSource(disabled,dr.disabledReasons.empty() ? &dr : nullptr)).provenance.text != take(renderSource(beforeD3h,dr.disabledReasons.empty() ? &dr : nullptr)).provenance.text)
          throw Error{"opt-out byte identity"};
        if (std::none_of(enabled.constrainedConstructors.begin(),enabled.constrainedConstructors.end(),[](const auto& c) { return c.wouldRemove; })) {
          auto comparable = enabled; comparable.constrainedConstructors.clear(); comparable.assumeConstrainedOutMembers = false;
          if (take(serializePruningModel(comparable)) != take(serializePruningModel(disabled))) throw Error{"kept analysis changed retention inputs"};
        }
        ++passed; std::cout << "PASS " << name << '\n';
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    const std::string prefix = "template<bool B> struct X{X(){} X(int) requires(B) {}};\n";
    const std::string provenanceChain = "#include <type_traits>\nstruct Split{};struct Value{};"
      "template<class L,class T=void>struct Pool{static constexpr bool has_tags=!std::is_void_v<T>;};"
      "template<class L,class V,class T>struct Impl{using pool_type=Pool<L,T>;"
      "static constexpr bool has_tags=pool_type::has_tags;Impl(){} template<class R>Impl(R){} Impl(double){} Impl(int)requires(has_tags){}};"
      "template<class V,class T>struct Public:Impl<Split,V,T>{using base=Impl<Split,V,T>;using base::base;};"
      "template<class V,class T=void>using Alias=Public<V,T>;";
    test("alias default member alias base provenance",provenanceChain+"Alias<Value> x(Value{});int main(){}","would-remove");
    test("alias dependent nested member type",provenanceChain+"template<class V>struct Set{using value_type=V;};template<class S,class T=void>using OfSet=Public<typename S::value_type,T>;template<class V>using SetAlias=OfSet<Set<V>>;SetAlias<Value> x(Value{});int main(){}","would-remove");
    test("alias pack provenance",provenanceChain+"template<class...V>using PackAlias=Public<V...>;PackAlias<Value,void> x(Value{});int main(){}","would-remove");
    test("alias member after expanded pack taint",provenanceChain+"template<class T>struct Set{using tag=std::conditional_t<sizeof(long)==8,Value,void>;};template<class A,class B,class C,class D>struct Quad:Public<A,B>{using base=Public<A,B>;using base::base;};template<class S,class...V>using MixedAlias=Quad<Value,V...,typename S::tag>;MixedAlias<Set<void>,void,Value> x(Value{});int main(){}","not portable");
    test("alias pack default taint",provenanceChain+"template<class V,class T=std::conditional_t<sizeof(long)==8,void,Value>>struct DefaultBase:Public<V,T>{using base=Public<V,T>;using base::base;};template<class...V>using PackDefault=DefaultBase<V...>;PackDefault<Value> x(Value{});int main(){}","sizeof");
    test("alias default taint",provenanceChain+"template<class V,class T=std::conditional_t<sizeof(long)==8,void,Value>>using DefaultAlias=Public<V,T>;DefaultAlias<Value> x(Value{});int main(){}","sizeof");
    test("alias expansion taint",provenanceChain+"template<class V>using HiddenAlias=Public<V,std::conditional_t<sizeof(long)==8,void,Value>>;HiddenAlias<Value> x(Value{});int main(){}","sizeof");
    test("alias argument taint",provenanceChain+"Alias<Value,std::conditional_t<sizeof(long)==8,void,Value>> x(Value{});int main(){}","sizeof");
    test("alias decltype stays tainted",provenanceChain+"template<class V>using DecltypeAlias=Public<decltype(V{}),void>;DecltypeAlias<Value> x(Value{});int main(){}","not portable");
    test("qualified alias empty pack default taint","#include <type_traits>\nnamespace n{template<class T=std::conditional_t<(sizeof(long)==8),bool,double>>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,n::C<bool>>) {}};X<A<>> x;int main(){}","sizeof");
    test("qualified alias pack supplies default","#include <type_traits>\nnamespace n{template<class T=std::conditional_t<(sizeof(long)==8),bool,double>>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,n::C<bool>>) {}};X<A<bool>> x;int main(){}","would-remove");
    test("qualified alias nonempty pack default taint","#include <type_traits>\nnamespace n{template<class V,class T=std::conditional_t<(sizeof(long)==8),bool,double>>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,n::C<bool,bool>>) {}};X<A<bool>> x;int main(){}","sizeof");
    test("qualified alias empty pack portable default","#include <type_traits>\nnamespace n{template<class T=bool>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,n::C<bool>>){}};X<A<>> x;int main(){}","would-remove");
    // Identity operands (reviews/2026-12-05-typedef-identity.md).
    test("identity: string conjunct","#include <string>\n#include <type_traits>\ntemplate<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,std::string>){}};X<std::string> x;int main(){}","would-remove");
    test("identity: char conjunct","#include <type_traits>\ntemplate<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,char>){}};X<char> x;int main(){}","would-remove");
    test("identity: wchar_t conjunct","#include <type_traits>\ntemplate<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,wchar_t>){}};X<wchar_t> x;int main(){}","extended or character type");
    test("identity: uint32_t conjunct target equal","#include <cstdint>\n#include <type_traits>\ntemplate<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,unsigned>){}};X<std::uint32_t> x;int main(){}","would-remove",1,true,true);
    test("identity: uint32_t conjunct strict","#include <cstdint>\n#include <type_traits>\ntemplate<class T>struct X{X(){} X(int)requires(!std::is_same_v<T,unsigned>){}};X<std::uint32_t> x;int main(){}","builtin integer identity");
    test("GCC 10 capability","template<class T>struct X{X(){} X(int)requires(sizeof(T)==0){}};X<bool> x;int main(){}","compiler capability: GCC 10 unverified");
    test("constrained template in conjunct","#include <type_traits>\ntemplate<class T>requires(sizeof(T)>0)struct G{};template<class T>struct X{X(){} X(int)requires(std::is_same_v<G<T>,int>){}};X<bool> x;int main(){}","constrained template in a constraint");
    test("alias pack unknown pattern arity","#include <type_traits>\nnamespace n{template<class T=bool>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class...Ts>struct X{X(){} X(int)requires(!std::is_same_v<A<Ts...>,n::C<bool>>){}};X<> x;int main(){}","alias expansion arity unavailable");
    const std::string memberCtor = "template<class T>struct X{X(){} X(int)requires(T::flag){}};";
    test("dependent user constexpr member", "template<class T>struct Flag{static constexpr bool flag=false;};"+memberCtor+"X<Flag<void>> x;int main(){}","would-remove");
    test("constrained selected member specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>requires(sizeof(long)==8)struct Flag<T>{static constexpr bool value=true;};template<class T>struct X{X(){} X(int)requires(!Flag<T>::value){}};X<bool> x;int main(){}","member specialization selection");
    test("constrained competing member specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>requires(sizeof(long)==4)struct Flag<T>{static constexpr bool value=true;};template<class T>struct X{X(){} X(int)requires(Flag<T>::value){}};X<bool> x;int main(){}","member specialization selection");
    test("deferred enumerator specialization selection","template<class T>struct Pick{enum{value=0};};template<class T>requires(sizeof(long)==8)struct Pick<T>{enum{value=1};};template<class T>struct X{X(){} X(int)requires(Pick<T>::value==0){}};X<bool>x;int main(){}","deferred member is not a user static constexpr data member");
    test("deferred enumerator primary","template<class T>struct Pick{enum{value=0};};template<class T>struct X{X(){} X(int)requires(Pick<T>::value!=0){}};X<bool>x;int main(){}","deferred member is not a user static constexpr data member");
    test("late declared member partial specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct X{X(){} X(int)requires(Flag<T>::value){}};X<bool> x;int main(){}template<class T>struct Flag<T*>;","member specialization selection");
    test("late declared member explicit specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct X{X(){} X(int)requires(Flag<T>::value){}};X<bool> x;int main(){}template<>struct Flag<double>;","member specialization selection");
    test("member template competing partial","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>template<class U>requires(sizeof(long)==4)struct Outer<T>::Inner<U>{static constexpr bool value=true;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::Inner<bool>> x;int main(){}","member specialization selection");
    test("enclosing template competing partial","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>requires(sizeof(long)==4)struct Outer<T>{template<class U>struct Inner{static constexpr bool value=true;};};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::Inner<bool>> x;int main(){}","member specialization selection");
    test("member template late explicit declaration","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::Inner<bool>> x;int main(){}template<>template<>struct Outer<double>::Inner<double>;","member specialization selection");
    test("member alias underlying competing partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>requires(sizeof(long)==4)struct Flag<T>{static constexpr bool value=true;};template<class T>struct Outer{using type=Flag<T>;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::type> x;int main(){}","member specialization selection");
    test("member alias enclosing competing partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=Flag<T>;};template<class T>requires(sizeof(long)==4)struct Outer<T>{using type=Flag<double>;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::type> x;int main(){}","member specialization selection");
    test("explicit member template definition","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<>template<class U>struct Outer<double>::Inner{static constexpr bool value=true;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::Inner<bool>> x;int main(){}","member specialization selection");
    test("member template primary only","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::Inner<bool>> x;int main(){}","would-remove");
    test("member alias primary only","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=Flag<T>;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::type> x;int main(){}","would-remove");
    test("member alias template competing outer partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{template<class U>using type=Flag<U>;};template<class T>requires(sizeof(long)==4)struct Outer<T>{template<class U>using type=Flag<double>;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::type<bool>> x;int main(){}","member specialization selection");
    test("member alias template primary only","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{template<class U>using type=Flag<U>;};template<class T>struct X{X(){} X(int)requires(T::value){}};X<Outer<bool>::type<bool>> x;int main(){}","would-remove");
    test("reexported member alias competing outer partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=T;};template<class T>requires(sizeof(long)==4)struct Outer<T>{using type=double;};template<class T>using Alias=Flag<typename Outer<T>::type>;template<class T>struct X{X(){} X(int)requires(T::value){}};X<Alias<bool>> x;int main(){}","member specialization selection");
    test("reexported member alias primary only","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=T;};template<class T>using Alias=Flag<typename Outer<T>::type>;template<class T>struct X{X(){} X(int)requires(T::value){}};X<Alias<bool>> x;int main(){}","would-remove");
    test("dependent user nonconstexpr member", "template<class T>struct Flag{static const bool flag=false;};"+memberCtor+"X<Flag<void>> x;int main(){}","variable");
    test("dependent user member strict sizeof", "template<class T>struct Flag{static constexpr bool flag=sizeof(long)==0;};"+memberCtor+"X<Flag<void>> x;int main(){}","sizeof");
    test("dependent member initializer cycle", "template<class T>struct Flag{static constexpr bool flag=false && flag;};"+memberCtor+"X<Flag<void>> x;int main(){}","certification cycle");
    test("dependent function stays tainted", "template<class T>struct Flag{static constexpr bool flag(){return false;}};"+memberCtor+"X<Flag<void>> x;int main(){}","conjunct evaluation unavailable");
    test("alias dependent member argument stays tainted", "template<class T>struct Source{static constexpr bool flag=sizeof(long)==0;};template<bool B>struct X{X(){} X(int)requires(B){}};template<class T>using Alias=X<T::flag>;Alias<Source<void>> x;int main(){}","not portable");
    test("dependent library static member", "#include <type_traits>\ntemplate<class T>struct X{X(){} X(int)requires(T::value){}};X<std::false_type> x;int main(){}","not portable");
    test("CTAD has no written class argument", "#include <type_traits>\nstruct V{};template<class T>struct X{X(T){} X(int)requires(std::is_void_v<T>){}};X x(V{});int main(){}","class template argument deduction");
    test("all conjunct reasons", "template<class T>struct X{X(){} X(int)requires(sizeof(long)==0 && true){}};X<void>x;int main(){}","no dead conjunct: sizeof(long)==0: not portable: sizeof; true: conjunct satisfied");
    test("dependent member checks every specialization", "struct A{};struct B{};template<class T>struct Flag{static constexpr bool flag=false;};template<>struct Flag<B>{static constexpr bool flag=sizeof(long)==0;};"+memberCtor+"X<Flag<A>> a;X<Flag<B>> b;int main(){}","member specialization selection");
    test("successful conjunct history", "template<class T>struct X{X(){} X(int)requires(sizeof(long)==0 && false){}};X<void>x;int main(){}","would-remove");
    std::string manyConjuncts = "true";
    for (unsigned i = 0; i < 80; ++i) manyConjuncts += " && true";
    test("bounded conjunct reasons", "template<class T>struct X{X(){} X(int)requires("+manyConjuncts+"){}};X<void>x;int main(){}","...");
    test("false-flag",prefix+"X<false> x; int main(){}", "would-remove");
    test("independent-of-a16",prefix+"X<false> x; int main(){}", "would-remove",1,false);
    test("only-declared",prefix+"X<false>* x; int main(){}", "would-remove");
    test("never-specialized",prefix+"int main(){}", "never specialized");
    test("true-flag",prefix+"X<true> x; int main(){}", "satisfied");
    test("different-flags",prefix+"X<false> x; X<true> y; int main(){}", "satisfied");
    test("two-false-specializations","template<bool B,bool D>struct X{X(){} X(int)requires(B){}};X<false,false>x;X<false,true>y;int main(){}", "would-remove");
    test("split-conjunct","template<bool B>struct X{X(){} X(int)requires((true && (B))) {}};X<false>x;int main(){}", "would-remove");
    test("disjunction-satisfied","template<bool B>struct X{X(){} X(int)requires(B || true){}};X<false>x;int main(){}", "satisfied");
    test("disjunction-dead","template<bool B>struct X{X(){} X(int)requires(B || false){}};X<false>x;int main(){}", "would-remove");
    test("constructor-template-head","template<bool B>struct X{X(){} template<class U>requires(B) X(U){}};X<false>x;int main(){}", "would-remove");
    test("constructor-parameter","template<bool B>struct X{X(){} template<bool D> X(int)requires(D){}};X<false>x;int main(){}", "constructor template parameter");
    test("constructor-type-parameter","#include <type_traits>\ntemplate<bool B>struct X{X(){} template<class U>X(U)requires(std::is_class_v<U>){}};X<false>x;int main(){}", "constructor template parameter");
    test("last-constructor","template<bool B>struct X{X(int)requires(B){}};X<false>*x;int main(){}", "last user-declared constructor");
    test("joint-last-constructors","template<bool B>struct X{X(int)requires(B){} X(double)requires(B){}};X<false>*x;int main(){}", "",2);
    test("literal-type-constexpr","template<bool B>struct X{X(){} constexpr X(int)requires(B){}};X<false>x;int main(){}", "literal-type constexpr constructor");
    test("literal-type-survivor","template<bool B>struct X{constexpr X(){} constexpr X(int)requires(B){}};X<false>x;int main(){}", "would-remove");
    test("inheritable-survivor","template<bool B>struct X{X(){} X(double){} X(int)requires(B){}};struct D:X<false>{using X<false>::X;};D x;int main(){}", "would-remove");
    test("inheritable-template-survivor","template<bool B>struct X{X(){} template<class T>X(T*){} X(int)requires(B){}};struct D:X<false>{using X<false>::X;};D x;int main(){}", "would-remove");
    test("inheriting-constructor","template<bool B>struct X{X(){} X(int)requires(B){}};struct D:X<false>{using X<false>::X;};D x;int main(){}", "inheriting constructors: no inheritable survivor");
    test("dependent-inheriting-constructors",prefix+"template<bool D>struct Derived:X<D>{using X<D>::X;};X<false>x;int main(){}", "inheriting constructors");
    test("unknown-inheriting-constructors",prefix+"template<class T>struct Derived:T{using T::T;};X<false>x;int main(){}", "inheriting constructors: unresolved");
    test("inherits-base","struct Base{Base(){} Base(int){}};template<bool B>struct X:Base{using Base::Base;X(){} X(int)requires(B){}};X<false>x;int main(){}", "inheriting constructors");
    // Condition 4 requires a non-default inheritable survivor; this exact
    // minimal example has only Impl() left after the proposed removal.
    test("atl-like-default-only","template<bool B>struct Impl{Impl(){} Impl(int)requires(B){auto f=[]{};}};template<bool B>struct Pub:Impl<B>{using base=Impl<B>;using base::base;};using P=Pub<false>;P p;int main(){}", "inheriting constructors: no inheritable survivor");
    test("atl-like-inheriting-survivor","template<bool B>struct Impl{Impl(){} Impl(double){} Impl(int)requires(B){auto f=[]{};}};template<bool B>struct Pub:Impl<B>{using base=Impl<B>;using base::base;};using P=Pub<false>;P p;int main(){}", "would-remove");
    test("derived-ctad","template<class T>struct X{X(){} X(double){} X(int)requires(false){}};template<class T>struct D:X<T>{using X<T>::X;D(T){}};D d(1);int main(){}", "inheriting constructors: CTAD on D");
    test("derived-alias-ctad","template<class T>struct X{X(){} X(double){} X(int)requires(false){}};template<class T>struct D:X<T>{using X<T>::X;D(T){}};template<class T>using Alias=D<T>;Alias d(1);int main(){}", "inheriting constructors: CTAD on D");
    test("derived-partial-ctad","template<bool B>struct X{X(){} X(double){} X(int)requires(false){}};template<class T>struct D{D(T){}};template<class T>struct D<T*>:X<false>{using X<false>::X;D(T*){}};D d(static_cast<int*>(nullptr));int main(){}", "inheriting constructors: CTAD on D");
    test("derived-literal-type","template<bool B>struct X{constexpr X(){} constexpr X(double){} constexpr X(int)requires(B){}};struct D:X<false>{using X<false>::X;D(){}};D d;int main(){}", "inheriting constructors: literal type of D");
    test("derived-literal-type-per-specialization","template<bool B>struct X{constexpr X(){} constexpr X(double){} constexpr X(int)requires(B){}};template<int N>struct D:X<false>{using X<false>::X;};template<>struct D<1>:X<false>{using X<false>::X;D(){}};D<0>d0;D<1>d1;int main(){}", "inheriting constructors: literal type of D<1>");
    test("derived-own-constexpr-copy","template<bool B>struct X{constexpr X(){} constexpr X(double){} constexpr X(int)requires(B){}};struct D:X<false>{using X<false>::X;D(){} constexpr D(const D&)=default;};D d;int main(){}", "inheriting constructors: literal type of D");
    test("derived-own-constexpr","template<bool B>struct X{constexpr X(){} X(double){} constexpr X(int)requires(B){}};struct D:X<false>{using X<false>::X;constexpr D(){}};D d;int main(){}", "would-remove");
    test("derived-inherited-constexpr","template<bool B>struct X{constexpr X(){} constexpr X(double){} constexpr X(int)requires(B){}};struct D:X<false>{using X<false>::X;};D d;int main(){}", "would-remove");
    test("derived-inherited-constexpr-template","template<bool B>struct X{constexpr X(){} template<class T>constexpr X(T*){} constexpr X(int)requires(B){}};struct D:X<false>{using X<false>::X;};D d;int main(){}", "would-remove");
    test("derived-no-inherited-constexpr","template<bool B>struct X{constexpr X(){} X(double){} constexpr X(int)requires(B){}};struct D:X<false>{using X<false>::X;};D d;int main(){}", "inheriting constructors: literal type of D");
    test("inheriting-chain","template<bool B>struct X{X(){} X(double){} X(int)requires(B){}};struct D:X<false>{using X<false>::X;};struct E:D{using D::D;};E e;int main(){}", "inheriting constructors: chain");
    test("inheriting-dependent-chain","template<bool B>struct X{X(){} X(double){} X(int)requires(B){}};template<bool B>struct D:X<B>{using X<B>::X;};template<bool B>struct E:D<B>{using D<B>::D;};D<false> d;int main(){}", "inheriting constructors: chain");
    test("dependent-inheriting-unformed","template<bool B>struct X{X(){} X(double){} X(int)requires(B){}};template<bool B>struct D:X<B>{using X<B>::X;};X<false> x;int main(){}", "inheriting constructors: unresolved");
    test("joint-inheritable-survivor","template<bool B>struct X{X(){} X(int)requires(B){} X(double)requires(B){}};struct D:X<false>{using X<false>::X;};D d;int main(){}", "",2);
    test("joint-constexpr-inheritable-survivor","template<bool B>struct X{constexpr X(){} constexpr X(int)requires(B){} constexpr X(double)requires(B){}};struct D:X<false>{using X<false>::X;};D d;int main(){}", "",2);
    test("derived-survivor-fixpoint","template<bool B>struct X{constexpr X(){} constexpr X(double){} constexpr X(int)requires(B){}};template<bool B>struct D:X<B>{using X<B>::X;D(int)requires(B){}};static_assert(sizeof(D<false>)>0);int main(){}", "",2);
    // Conditions 4/5 by arity: a removed constructor's guide that cannot
    // accept an attempt's argument count is never viable there.
    test("implicit-ctad-arity-dead","template<class T>struct X{X(T){} X(T,int)requires(false){}};X x(1);int main(){}", "would-remove");
    test("implicit-ctad","template<class T>struct X{X(T){} X(T,double){} X(T,int)requires(false){}};X x(1,2.0);int main(){}", "class template argument deduction: arity 2");
    test("implicit-ctad-default-argument","template<class T>struct X{X(T){} X(T,int,int=0)requires(false){}};X x(1);int main(){}", "would-remove");
    test("implicit-ctad-default-argument-live","template<class T>struct X{X(T){} X(T,double){} X(T,int=0)requires(false){}};X x(1,2.0);int main(){}", "class template argument deduction: arity 2");
    test("implicit-ctad-pack","template<class T>struct X{X(T){} template<class...A>X(T,A...)requires(false){}};X x(1);int main(){}", "class template argument deduction: parameter pack or ellipsis");
    test("implicit-ctad-ellipsis","template<class T>struct X{X(T){} X(T,int,...)requires(false){}};X x(1);int main(){}", "class template argument deduction: parameter pack or ellipsis");
    test("implicit-ctad-braced-one","template<class T>struct X{X(T){} X(T,double){} X(T*)requires(false){}};X x{1,2.0};int main(){}", "class template argument deduction: arity 1");
    test("implicit-ctad-braced-elements","template<class T>struct X{X(T){} X(T,double){} X(T,int,int)requires(false){}};X x{1,2.0};int main(){}", "would-remove");
    test("implicit-ctad-range-for","template<class T>struct X{X(T){} X(T,int)requires(false){}};int main(){int a[1]{};for(X x:a)(void)x;}", "class template argument deduction: unknown arity");
    test("implicit-ctad-pack-expansion","template<class T>struct X{X(T){} X(T,int)requires(false){}};template<class...A>void f(A...a){X x(a...);}int main(){f(1);}", "class template argument deduction: unknown arity");
    const std::string ctadClass = "template<class T>struct X{X(){} X(T){} X(T,double){} X(T,int)requires(false){}};";
    test("explicit-guide-no-ctad",ctadClass+"X(int)->X<int>;X<int>x;int main(){}","would-remove");
    test("implicit-guides-alias-no-ctad",ctadClass+"template<class T>using Alias=X<T>;Alias<int>x;int main(){}","would-remove");
    test("explicit-guide-ctad-arity-dead",ctadClass+"X(int)->X<int>;X x(1);int main(){}","would-remove");
    test("explicit-guide-ctad",ctadClass+"X(int,double)->X<int>;X x(1,2.0);int main(){}","class template argument deduction: arity 2");
    test("ctad-uninstantiated-body-arity-dead",ctadClass+"X<int>x;template<class T>void f(T t){X y(t);}int main(){}","would-remove");
    test("ctad-uninstantiated-body",ctadClass+"X<int>x;template<class T>void f(T t){X y(t,2.0);}int main(){}","class template argument deduction: arity 2");
    test("ctad-dependent-decltype",ctadClass+"X<int>x;template<class T>auto f(T t)->decltype(X(t,2.0));int main(){}","class template argument deduction: arity 2");
    test("ctad-decltype",ctadClass+"using Result=decltype(X(1,2.0));Result x;int main(){}","class template argument deduction: arity 2");
    test("ctad-new-expression-arity-dead",ctadClass+"X<int>x;void f(){delete new X(1);}int main(){}","would-remove");
    test("ctad-new-expression",ctadClass+"X<int>x;void f(){delete new X(1,2.0);}int main(){}","class template argument deduction: arity 2");
    test("ctad-functional-cast-arity-dead",ctadClass+"X<int>x;void f(){(void)X(1);}int main(){}","would-remove");
    test("ctad-functional-cast",ctadClass+"X<int>x;void f(){(void)X{1,2.0};}int main(){}","class template argument deduction: arity 2");
    test("ctad-template-argument",ctadClass+"template<class T>struct Holder{};Holder<decltype(X(1,2.0))>h;X<int>x;int main(){}","class template argument deduction: arity 2");
    test("ctad-nttp-placeholder",ctadClass+"template<X value>struct Holder{};X<int>x;int main(){}","class template argument deduction");
    test("ctad-system-body",ctadClass+"\n#include <ctad-system.hpp>\nX<int>x;int main(){}","class template argument deduction");
    test("ctad-alias-uninstantiated-body",ctadClass+"template<class T>using Alias=X<T>;X<int>x;template<class T>void f(T t){Alias y(t,2.0);}int main(){}","class template argument deduction");
    test("ctad-alias-chain",ctadClass+"template<class T>using A=X<T>;template<class T>using Alias=A<T>;Alias x(1);int main(){}","class template argument deduction");
    test("ctad-does-not-taint-other-template",ctadClass+"template<class T>struct Y{Y(T){}};Y y(1);X<int>x;int main(){}","would-remove");
    const std::string parameterCtad = "template<template<class>class C,class T>void f(T t){C x(t);}";
    test("ctad-parameter-no-arguments",ctadClass+"template<bool B>struct Y{Y(){} Y(int)requires(B){}};X<int>x;Y<false>y;"+parameterCtad+"int main(){}","would-remove",2);
    test("ctad-parameter-no-arguments-partial","template<class T>struct X{};template<class T>struct X<T*>{X(){} X(int)requires(false){}};X<int*>x;"+parameterCtad+"int main(){}","would-remove");
    test("ctad-system-parameter-no-arguments",ctadClass+"\n#include <ctad-parameter-system.hpp>\nX<int>x;int main(){}","would-remove");
    test("ctad-system-parameter-user-argument",ctadClass+"\n#include <ctad-parameter-system.hpp>\nX<int>x;int main(){dormant_system<X>(1);}","class template argument deduction");
    test("ctad-parameter-uninstantiated-argument",ctadClass+parameterCtad+"template<class T>void unused(){f<X>(T{});}X<int>x;int main(){}","class template argument deduction");
    test("template-argument-without-ctad",ctadClass+"template<template<class>class C>struct Holder{};Holder<X>h;X<int>x;int main(){}","would-remove");
    test("ctad-parameter-alias-template-default",ctadClass+parameterCtad+"template<template<class>class C=X>using Holder=int;X<int>x;int main(){}","class template argument deduction");
    test("ctad-parameter-class-default",ctadClass+parameterCtad+"template<template<class>class C=X>struct Holder{};X<int>x;int main(){}","class template argument deduction");
    test("ctad-parameter-function-default",ctadClass+parameterCtad+"template<template<class>class C=X>void unused();X<int>x;int main(){}","class template argument deduction");
    test("ctad-parameter-alias-default",ctadClass+parameterCtad+"template<class T>using A=X<T>;template<template<class>class C=A>struct Holder{};X<int>x;int main(){}","class template argument deduction");
    test("ctad-parameter-explicit-alias",ctadClass+parameterCtad+"template<class T>using A=X<T>;template<template<class>class C>struct Holder{};Holder<A> h;X<int>x;int main(){}","class template argument deduction");
    test("ctad-parameter-nondeducible-aliases",ctadClass+parameterCtad+"template<class T>using Member=typename T::type;template<class T>using Chain=Member<T>;template<class T>using Value=decltype(sizeof(T));template<template<class>class...C>struct Holder{};Holder<Member,Chain,Value>h;X<int>x;int main(){}","would-remove");
    test("ctad-parameter-unrelated-argument",ctadClass+parameterCtad+"template<class T>struct Y{};template<template<class>class C>struct Holder{};Holder<Y>h;X<int>x;int main(){}","would-remove");
    test("ctad-parameter-late-argument",parameterCtad+ctadClass+"template<template<class>class C>struct Holder{};Holder<X>h;X<int>x;int main(){}","class template argument deduction");
    { std::ofstream f(work.path/"ctad-argument-system.hpp"); f << "template<template<class>class C=X>struct SystemHolder{};\n"; }
    test("ctad-parameter-system-default",ctadClass+"\n#include <ctad-parameter-system.hpp>\n#include <ctad-argument-system.hpp>\nX<int>x;int main(){}","class template argument deduction");
    test("derived-ctad-arity-dead","template<class T>struct X{X(){} X(double){} X(int,int)requires(false){}};template<class T>struct D:X<T>{using X<T>::X;D(T){}};D d(1);int main(){}", "would-remove");
    const std::string topImpl = "#include <type_traits>\nstruct Tag{};template<class V,class R=void>struct Impl{static constexpr bool has_reverse=!std::is_void_v<R>;Impl(){}"
      "Impl(V,int,int,int,int,int,int){}"
      "Impl(V,int,int,int,int,int,int,int,int)requires(has_reverse){}"
      "Impl(V,int,int,int,int,int,int,int)requires(has_reverse){}"
      "Impl(V,int,int,int,int,int,int,int,int,int=0,int=0)requires(has_reverse){}"
      "Impl(V,int)requires(has_reverse){}"
      "Impl(V,int,int,int,int,int,double=0,double=0)requires(has_reverse){}"
      "Impl(V,int,int,int,int,int,double)requires(has_reverse){}"
      "template<class...A>Impl(Tag,A&&...)requires(has_reverse){}"
      "Impl(Tag,V,...)requires(has_reverse){}};"
      "template<class V,class R=void>struct Pub:Impl<V,R>{using base=Impl<V,R>;using base::base;};"
      "template<class V>Pub(V,int,int,int,int,int,int)->Pub<V>;";
    const std::string topImplExpected = "each:would-remove|would-remove|would-remove|would-remove|"
      "inheriting constructors: CTAD on Pub (arity 7)|inheriting constructors: CTAD on Pub (arity 7)|"
      "inheriting constructors: CTAD on Pub (parameter pack or ellipsis)|inheriting constructors: CTAD on Pub (parameter pack or ellipsis)";
    inheritedGate = "absent on judge";
    test("atl-like-ctad-arity",topImpl+"int main(){Pub p(1,2,3,4,5,6,7);}",topImplExpected,8);
    inheritedGate = "possible";
    test("atl-like-ctad-inherited-gate",topImpl+"int main(){Pub p(1,2,3,4,5,6,7);}","inherited-guide gate",8);
    inheritedGate.clear();
    // Codex counterexample (2026-12-05): a judge-only probe.hpp spelling
    // `X x(static_cast<int*>(nullptr),0);` would need X(T*,int). The checking
    // header performs no CTAD, so the parse-visible program removes it; only
    // widened A6 (headers never spell a user name) excludes the judge header.
    { std::ofstream f(work.path/"probe.hpp"); f << "inline int probe(){return 0;}\n"; }
    test("a6-judge-only-system-ctad","#include <type_traits>\ntemplate<class T>struct X{static constexpr bool on=std::is_integral_v<T>;X(){} X(void*,int){} X(T*,int)requires(on){int padding=0;padding+=1;padding+=2;padding+=3;(void)padding;}};"
      "X()->X<void>;X(void*,int)->X<void>;X seed;\n#include <probe.hpp>\nint main(){return probe();}","would-remove");
    // The same program with the checking probe written in user code (a test
    // system header disables retention): the removal is reported under A6.
    test("a6-judge-only-system-ctad-report","#include <type_traits>\ntemplate<class T>struct X{static constexpr bool on=std::is_integral_v<T>;X(){} X(void*,int){} X(T*,int)requires(on){int padding=0;padding+=1;padding+=2;padding+=3;(void)padding;}};"
      "X()->X<void>;X(void*,int)->X<void>;X seed;inline int probe(){return 0;}int main(){return probe();}","would-remove");
    const std::string ctadDerived = "template<class T>struct X{X(){} X(double){} X(int)requires(false){}};template<class T>struct D:X<T>{using X<T>::X;D(){} D(T){}};";
    test("derived-explicit-guide-no-ctad",ctadDerived+"D(int)->D<int>;D<int>d;int main(){}","would-remove");
    test("derived-implicit-guides-alias-no-ctad",ctadDerived+"template<class T>using Alias=D<T>;Alias<int>d;int main(){}","would-remove");
    test("derived-ctad-uninstantiated-body",ctadDerived+"D<int>d;template<class T>void f(T t){D y(t);}int main(){}","inheriting constructors: CTAD on D");
    test("derived-ctad-dependent-decltype",ctadDerived+"D<int>d;template<class T>auto f(T t)->decltype(D(t));int main(){}","inheriting constructors: CTAD on D");
    test("nested-template-ctad","template<bool B>struct Outer{template<class T>struct X{X(T){} X(T,double){} X(T,int)requires(B){}};};Outer<false>::X x(1,2.0);int main(){}", "class template argument deduction: arity 2");
    test("alias-ctad","template<class T>struct X{X(T){} X(T,int)requires(false){}};template<class T>using Y=X<T>;Y y(1);int main(){}", "class template argument deduction");
    test("lambda-default-argument","template<bool B>struct X{X(){} X(int,int=[] {return 0;}())requires(B){}};X<false>x;int main(){}", "lambda-expression");
    test("lambda-template-default","template<bool B>struct X{X(){} template<auto F=[]{}>X(int)requires(B){}};X<false>x;int main(){}", "lambda-expression");
    test("lambda-body","template<bool B>struct X{X(){} X(int)requires(B){auto f=[]{};}};X<false>x;int main(){}", "would-remove");
    test("lambda-ctor-initializer","template<bool B>struct X{int n;X():n(0){} X(int)requires(B):n([]{return 0;}()){}};X<false>x;int main(){}", "would-remove");
    test("lambda-requires-clause","template<bool B>struct X{X(){} X(int)requires(B && []{return true;}()){}};X<false>x;int main(){}", "lambda-expression");
    test("lambda-template-requires","template<bool B>struct X{X(){} template<class T>requires(B && []{return true;}())X(T){}};X<false>x;int main(){}", "lambda-expression");
    test("lambda-parameter-type","template<bool B>struct X{X(){} X(decltype([]{}))requires(B){}};X<false>x;int main(){}", "lambda-expression");
    test("out-of-line-lambda-body","template<bool B>struct X{X(){} X(int)requires(B);};template<bool B>X<B>::X(int)requires(B){auto f=[]{};} X<false>x;int main(){}", "would-remove");
    test("out-of-line-lambda-ctor-initializer","template<bool B>struct X{int n;X():n(0){} X(int)requires(B);};template<bool B>X<B>::X(int)requires(B):n([]{return 0;}()){} X<false>x;int main(){}", "would-remove");
    test("out-of-line-lambda-declarator","template<bool B>struct X{X(){} X(int,int=[] {return 0;}())requires(B);};template<bool B>X<B>::X(int,int)requires(B){auto f=[]{};} X<false>x;int main(){}", "lambda-expression");
    test("macro-constraint","#define OFF false\ntemplate<bool B>struct X{X(){} X(int)requires(OFF){}};X<false>x;int main(){}", "macro");
    test("macro-multiple-constructors","#define CTORS X(int)requires(B){} X(double)requires(B){}\ntemplate<bool B>struct X{X(){} CTORS};X<false>x;int main(){}", "macro",2);
    test("directive-in-body","template<bool B>struct X{X(){} X(int)requires(B){\n#define LOCAL 0\n}};X<false>x;int main(){}", "directive");
    test("names-class","#include <type_traits>\ntemplate<bool B>struct X{X(){} X(int)requires(std::is_same_v<X,X> && B){}};X<false>x;int main(){}", "would-remove");
    test("class-only-conjunct","#include <type_traits>\ntemplate<bool B>struct X{X(){} X(int)requires(!std::is_same_v<X,X>){}};X<false>x;int main(){}", "names class");
    test("class-other-specialization","#include <type_traits>\ntemplate<bool B>struct X{X(){} X(int)requires(!std::is_class_v<X<!B>>){}};X<false>x;int main(){}", "names class");
    test("base-of-class","#include <type_traits>\nstruct Base{};template<bool B>struct X{X(){} X(int)requires(std::is_base_of_v<Base,X>){}};X<false>x;int main(){}", "names class");
    test("class-constexpr-function","template<bool B>struct X{static constexpr bool flag(){return B;}X(){} X(int)requires(flag()){}};X<false>x;int main(){}", "needs complete class");
    test("non-member-flag","constexpr bool flag=false;template<bool B>struct X{X(){} X(int)requires(flag){}};X<false>x;int main(){}", "non-member variable");
    test("static-flag","template<bool B>struct X{static constexpr bool flag=B;X(){} X(int)requires(flag){}};X<false>x;int main(){}", "would-remove");
    test("static-flag-names-class","#include <type_traits>\ntemplate<bool B>struct X{static constexpr bool flag=!std::is_same_v<X,X>;X(){} X(int)requires(flag){}};X<false>x;int main(){}", "names class");
    test("partial-specialization","template<class T,bool B>struct X{};template<bool B>struct X<int,B>{X(){} X(int)requires(B){}};X<int,false>x;int main(){}", "would-remove");
    test("member-class","template<bool B>struct X{struct Inner{Inner(){} Inner(int)requires(B){}};};X<false>::Inner x;int main(){}", "would-remove");
    test("dependent-inheriting-partial","template<int N,class T>struct A;template<int N>struct A<N,int>{A()=default;A(int)requires(N==0){}};A<1,int>a;template<int N>struct B:A<N,int>{using A<N,int>::A;};int main(){}", "inheriting constructors: unresolved");
    test("constructor-template-survives","template<int N>struct A{A(int)requires(N==0){} template<class U>A(U*){}};A<1>a(static_cast<int*>(nullptr));int main(){}", "would-remove");
    test("out-of-line","template<bool B>struct X{X(){} X(int)requires(B);};template<bool B>X<B>::X(int)requires(B){} X<false>x;int main(){}", "would-remove");
    test("special-constructors-excluded","template<bool B>struct X{X()requires(B){} X(const X&)requires(B){} X(X&&)requires(B){}};X<false>*x;int main(){}", "",0);
    test("ordinary-function-excluded","template<bool B>struct X{void f()requires(B){}};X<false>x;int main(){}", "",0);
    test("system-s3","#include <system.hpp>\n"+prefix+"Library<X> lib;X<false>x;int main(){}", "system instantiation via X constructors.hpp:");
    test("system-new-specialization","#include <system.hpp>\ntemplate<bool B>struct X{X(){} X(int)requires(B){} template<class T>void hook(){X<!B>*p=nullptr;(void)p;}};X<false>x;int main(){library(x);}", "system instantiation via X::hook constructors.hpp:");
    test("system-current-specialization","#include <system.hpp>\ntemplate<bool B>struct X{X(){} X(int)requires(B){} template<class T>void hook(){X<B>*p=nullptr;(void)p;}};X<false>x;int main(){library(x);}", "would-remove");
    test("system-injected-name","#include <system.hpp>\ntemplate<bool B>struct X{X(){} X(int)requires(B){} template<class T>void hook(){X*p=nullptr;(void)p;}};X<false>x;int main(){library(x);}", "would-remove");
    test("constructor-friend","template<bool B>struct X{X(){} X(int)requires(B){}};struct Friend{template<bool D>friend X<D>::X(int);};X<false>x;int main(){}", "friend");
    test("constructor-explicit-instantiation","template<bool B>struct X{X(){} template<class U>requires(B)X(U){}};template X<true>::X(int);X<false>x;int main(){}", "instantiation");
    test("constructor-explicit-specialization","template<bool B>struct X{X(){} template<class U>requires(B)X(U){}};template<>template<>X<true>::X(int){} X<false>x;int main(){}", "specialization");
    test("partial-only-declared","template<class T,bool B>struct X{};template<bool B>struct X<int,B>{X(){} X(int)requires(B){}};X<int,false>*x;int main(){}", "specialization definition unavailable");
    test("partial-ctad","template<class T,bool B=false>struct X{X(T){}};template<bool B>struct X<int,B>{X(int){} X(double)requires(B){}};X x(1);int main(){}", "would-remove");
    test("partial-ctad-default-taint","template<class T,bool B=(sizeof(long)==4)>struct X{X(T){}};template<bool B>struct X<int,B>{X(int){} X(double)requires(B){}};X x(1);int main(){}", "sizeof");
    test("partial-ctad-literal","template<class T,bool B=false>struct X{X(T){}};template<bool B>struct X<int,B>{X(int){} X(double)requires(false){}};X x(1);int main(){}", "would-remove");
    test("primary-with-explicit-class-specialization",prefix+"template<>struct X<true>{X(){}};X<false>x;X<true>y;int main(){}", "would-remove");
    test("concept-not-opened","template<bool B>concept Off=B && false;template<bool B>struct X{X(){} X(int)requires(Off<B>){}};X<false>x;X<true>y;int main(){}", "would-remove");
    test("head-and-trailing","template<bool B>struct X{X(){} template<class U>requires(sizeof(U)>0) X(U)requires(B){}};X<false>x;int main(){}", "would-remove");
    test("macro-argument","#define FLAG false\ntemplate<bool B>struct X{X(){} X(int)requires(B){}};X<FLAG>x;int main(){}", "not portable: macro");
    test("nonportable-condition","template<class T>struct X{X(){} X(int)requires(sizeof(T)==0){}};X<int>x;int main(){}", "not portable: sizeof");
    test("target-equal-condition","template<class T>struct X{X(){} X(int)requires(sizeof(T)==0){}};X<int>x;int main(){}", "would-remove",1,true,true);
    test("unavailable-evaluation","#include <type_traits>\nstruct Base{};struct Incomplete;template<class T>struct X{X(){} X(int)requires(std::is_base_of_v<Base,T>){}};X<Incomplete>*x;int main(){}", "evaluation unavailable");
    test("a11-veto","#include <type_traits>\ntemplate<bool B>struct X{X(){} X(int)requires(std::is_same_v<void,void> && B){}};X<false>x;int main(){}", "instantiation-effects disabled",1,true,false,false);
    test("consteval-reference","consteval int immediate(){return 0;}template<bool B>struct X{X(){} X(int)requires(B){immediate();}};X<false>x;int main(){}", "consteval reference");
    test("inherited-class-parameter","template<bool B>struct X{template<bool D>struct Inner{Inner(){} Inner(int)requires(B || D){}};};X<false>::Inner<false>x;int main(){}", "would-remove");
    test("system-s2","#include <system.hpp>\ntemplate<bool B>struct X{X(){} X(int)requires(B){} void dormant(){X<!B>*p=nullptr;(void)p;} template<class T>void hook(){}};X<false>x;int main(){library(x);}", "system instantiation via X::dormant");
    test("system-template-argument","#include <system.hpp>\ntemplate<template<bool>class T>struct Holder{};template<bool B>struct X{X(){} X(int)requires(B){} template<class T>void hook(){Holder<X>h;}};X<false>x;int main(){library(x);}", "system instantiation via X::hook");
    test("member-class-system-s3","#include <system.hpp>\ntemplate<bool B>struct X{struct Inner{Inner(){} Inner(int)requires(B){}};};Library<X> lib;X<false>::Inner x;int main(){}", "system instantiation via X");
    // Per-member argument rule (§4.7, 2026-12-05): a library argument the
    // conjunct does not read (Op = std::plus<>, also deduced by CTAD from
    // std::plus<>{}) no longer taints it; every fallback keeps today's check.
    {
      const std::string head = "#include <type_traits>\n#include <concepts>\n#include <functional>\nstruct Split{};struct Value{};struct commutative_t{};";
      const std::string pool = "template<class L,class Op,class T=void>struct Pool{static constexpr bool has_tags=!std::is_void_v<T>;};";
      const auto impl = [](const std::string& ctors) {
        return "template<class L,class V,class Op,class T,class F>struct Impl{using pool_type=Pool<L,Op,T>;"
          "static constexpr bool has_tags=pool_type::has_tags;static constexpr bool is_commutative=std::same_as<F,commutative_t>;"
          "static constexpr bool op_void=std::is_void_v<Op>;static constexpr bool value_void=std::is_void_v<V>;Impl(){} Impl(V,Op){}" + ctors + "};"
          "template<class V,class Op,class T=void,class F=void>struct Public:Impl<Split,V,Op,T,F>{using base=Impl<Split,V,Op,T,F>;using base::base;};";
      };
      const std::string guide = "template<class V,class Op>Public(V,Op)->Public<V,Op>;";
      const std::string use = "Public x(Value{},std::plus<>{});int main(){}";
      const std::string tags = "Impl(int)requires(has_tags){}";
      inheritedGate = "absent on judge";
      test("per-member: unread library argument",head+pool+impl(tags+"Impl(char)requires(is_commutative){} Impl(long)requires(value_void){}")+guide+use,"would-remove",3);
      test("per-member: written library argument","#include <type_traits>\n#include <functional>\nstruct Split{};template<class L,class Op,class T=void>struct Pool{static constexpr bool has_tags=!std::is_void_v<T>;};"
        "template<class Op,class T>struct Impl{using pool_type=Pool<Split,Op,T>;static constexpr bool has_tags=pool_type::has_tags;Impl(){} Impl(double){} Impl(int)requires(has_tags){}};"
        "Impl<std::plus<>,void> x;int main(){}","would-remove");
      test("per-member: member reads the library argument",head+pool+impl("Impl(int)requires(op_void){}")+guide+use,"not portable");
      test("per-member: explicit member specialization",head+pool+"template<>constexpr bool Pool<int,int,int>::has_tags=true;"+impl(tags)+guide+use,"not portable");
      test("per-member: explicit specialization of another member",head+pool+impl(tags)+"template<>constexpr bool Impl<int,int,int,int,int>::is_commutative=true;"+guide+use,"not portable");
      test("per-member: dependent member type of the class",head+"template<class L,class Op,class T=void>struct Pool{using flag_t=bool;static constexpr typename Pool::flag_t has_tags=!std::is_void_v<T>;};"+impl(tags)+guide+use,"not portable");
      test("per-member: injected-class-name",head+"template<class L,class Op,class T=void>struct Pool{static constexpr bool has_tags=!std::is_void_v<T> && std::is_class_v<Pool>;};"+impl(tags)+guide+use,"not portable");
      test("per-member: class completeness",head+"template<class L,class Op,class T=void>struct Pool{static constexpr bool has_tags=sizeof(Pool)==0;};"+impl(tags)+guide+use,"not portable");
      test("per-member: dependent base",head+"template<class T>struct TagBase{static constexpr bool has_tags=!std::is_void_v<T>;};template<class L,class Op,class T=void>struct Pool:TagBase<T>{};"+impl(tags)+guide+use,"not portable");
      test("per-member: out-of-class definition",head+pool+"template<class L,class Op,class T>constexpr bool Pool<L,Op,T>::has_tags;"+impl(tags)+guide+use,"not portable");
      test("per-member: partial specialization",head+pool+"template<class L,class T>struct Pool<L,int,T>{static constexpr bool has_tags=true;};"+impl(tags)+guide+use,"not portable");
      test("per-member: competing guide of the same arity",head+pool+impl(tags)+guide+"template<class V>Public(V,int)->Public<V,int,Value>;"+use,"not portable");
      test("per-member: guide binds by reference",head+pool+impl(tags+"Impl(long)requires(value_void){}")+"template<class V,class Op>Public(const V&,Op)->Public<V,Op>;"+use,"each:would-remove|not portable",2);
      inheritedGate = "formed by checking compiler";
      test("per-member: inherited guides on the checking compiler fall back",head+pool+impl(tags)+guide+use,"not portable");
      inheritedGate.clear();
    }
    test("literal-copy-does-not-survive","template<bool B>struct X{X(){} constexpr X(const X&)=default;constexpr X(int)requires(B){}};X<false>x;int main(){}", "literal-type constexpr constructor");

  } catch (const Error& e) { ++failed; std::cerr << e.message << '\n'; }
  std::cout << passed << " constrained-out cases passed, " << failed << " failed\n";
  return failed ? 1 : 0;
}
