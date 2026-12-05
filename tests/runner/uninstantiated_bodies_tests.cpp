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
struct Expected { std::string name, reason; };
}
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::size_t passed = 0, failed = 0;
  try {
    TemporaryDirectory work(".uninstantiated-bodies-",std::filesystem::current_path());
    { std::ofstream f(work.path/"empty.cpp"); }
    { std::ofstream f(work.path/"system.hpp"); f << "template<class T>void library(T& t){t.template hook<int>();}\n"; }
    { std::ofstream f(work.path/"cutoff.hpp"); f << "template<class T>void library(T& t){t.done();}\n"; }
    { std::ofstream f(work.path/"seed.hpp"); f << "template<template<class>class T>struct Library{};\n"; }
    auto command = take(parseCompileCommand({"g++","-std=c++23","empty.cpp"},work.path));
    ProbeOptions probe; probe.temporaryRoot = work.path;
    const auto configuration = take(probeConfiguration(command,"D3i test",probe));
    PruneWorkerOptions options; options.executable = std::filesystem::absolute(argv[1]); options.temporaryRoot = work.path;
    const std::string large = "{ int result = 123; result += 456; return result; }";
    auto test = [&](const std::string& name, const std::string& text, const std::vector<Expected>& expected,
                    long judgeCplusplus = 202302, bool a16 = true, std::string gate = "applied", bool a11 = true) {
      try {
        ResolveResult flat; flat.text = text;
        for (std::size_t i = 0, line = 1; i < text.size(); ++i)
          if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"bodies.hpp",line++});
        auto input = take(preparePruning(configuration,{},flat));
        // Isolate body classification from the separately tested profile gate.
        input.discardedArmsGate = gate; input.uninstantiatedBodiesJudgeCplusplus = judgeCplusplus;
        input.assumeDiscardedArms = a16; input.assumeInstantiationEffects = a11;
        input.parseArgv.insert(input.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
        // Expectations describe the policy without A20 (every S1/S2 seed);
        // the A20 run may only add flagged stubs.
        const auto bounded = take(extractPruning(input,options));
        input.assumeRequirementBoundedOperations = false;
        auto enabled = take(extractPruning(input,options));
        for (const auto& b : bounded.uninstantiatedBodies) {
          const auto same = std::find_if(enabled.uninstantiatedBodies.begin(),enabled.uninstantiatedBodies.end(),[&](const auto& x) { return x.bodies == b.bodies && x.entityName == b.entityName; });
          if (same == enabled.uninstantiatedBodies.end() || (same->wouldStub ? !b.wouldStub : b.wouldStub != b.requirementBounded))
            throw Error{"A20 changed a body decision without its flag: " + b.entityName + ": " + b.reason};
        }
        if (!enabled.disabledReasons.empty() && name != "uninstantiated coroutine") throw Error{enabled.disabledReasons.front()};
        if (enabled.uninstantiatedBodies.size() != expected.size()) {
          std::string found;
          for (const auto& b : enabled.uninstantiatedBodies) found += b.entityName+": "+b.reason+"; ";
          throw Error{"wrong candidate count: " + std::to_string(enabled.uninstantiatedBodies.size())+" "+found};
        }
        for (const auto& e : expected) {
          auto it = std::find_if(enabled.uninstantiatedBodies.begin(),enabled.uninstantiatedBodies.end(),[&](const auto& b) { return b.entityName == e.name; });
          if (it == enabled.uninstantiatedBodies.end()) {
            std::string found; for (const auto& b : enabled.uninstantiatedBodies) found += b.entityName+"; ";
            throw Error{"missing candidate " + e.name+" (found "+found+")"};
          }
          if (e.reason == "would-stub" ? !it->wouldStub : (it->wouldStub || it->reason.find(e.reason) == it->reason.npos))
            throw Error{"unexpected decision for "+e.name+": "+it->reason};
          if (!it->original || it->original->file != "bodies.hpp" || it->bodies.empty()) throw Error{"missing body identity"};
          std::size_t bytes = 0; for (auto r : it->bodies) bytes += r.end-r.begin;
          if (bytes != it->byteCount) throw Error{"wrong body byte count"};
          if (name == "constructor try initializer" && (it->bodies.size() != 2 ||
              text.substr(it->bodies[1].begin,it->bodies[1].end-it->bodies[1].begin).find("value(1)") != text.npos))
            throw Error{"initializer included in body"};
        }
        if (name == "equal cost" && enabled.uninstantiatedBodies.front().byteCount != uninstantiatedBodyStub.size())
          throw Error{"equal-cost fixture is not equal"};
        const auto encoded = take(serializePruningModel(enabled));
        if (take(parsePruningModel(encoded)).uninstantiatedBodies != enabled.uninstantiatedBodies) throw Error{"protocol round trip"};
        const auto er = take(computeRetention(enabled));
        const auto report = take(renderPruningReport(enabled,er));
        if (report.find("A19 uninstantiated-bodies") == report.npos || report.find("stubbed-bodies: stubbed=") == report.npos ||
            (!expected.empty() && report.find("body bodies.hpp:") == report.npos)) throw Error{"missing report"};
        input.assumeUninstantiatedBodies = false;
        const auto disabled = take(extractPruning(input,options));
        if (!disabled.uninstantiatedBodies.empty()) throw Error{"opt-out has decisions"};
        const auto dr = take(computeRetention(disabled));
        if (!take(renderSource(enabled,er.disabledReasons.empty() ? &er : nullptr)).provenance.uninstantiatedBodies.empty())
          throw Error{"rendered provenance retains stale body ranges"};
        auto old = disabled; old.uninstantiatedBodies.clear();
        if (take(renderSource(disabled,dr.disabledReasons.empty() ? &dr : nullptr)).provenance.text !=
            take(renderSource(old,dr.disabledReasons.empty() ? &dr : nullptr)).provenance.text)
          throw Error{"opt-out changed output bytes"};
        if (er.disabledReasons.empty()) {
          const auto rendered = take(renderSource(enabled,&er)).provenance.text;
          take(renderingInvariant(enabled,&er,rendered));
          take(staticNameInvariant(enabled,er,rendered));
        }
        if (take(renderPruningReport(disabled,dr)).find("pruning assumption disabled: A19 uninstantiated-bodies") == std::string::npos)
          throw Error{"missing disabled report"};
        ++passed; std::cout << "PASS " << name << '\n';
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    const std::string member = "template<class T>struct X{int body()"+large+"};";
    const std::string function = "template<class T>int body()"+large;
    test("member never called",member+"X<int> x;int main(){}",{{"X::body","would-stub"}});
    test("function never called",function+"int main(){}",{{"body","would-stub"}});
    test("no class specialization",member+"int main(){}",{{"X::body","would-stub"}});
    test("independent of A16",member+"int main(){}",{{"X::body","would-stub"}},202302,false);
    test("out of line","template<class T>struct X{int body();};template<class T>int X<T>::body()"+large+"int main(){}",{{"X::body","would-stub"}});
    test("called member",member+"int main(){return X<int>{}.body();}",{{"X::body","instantiated definition"}});
    test("called function",function+"int main(){return body<int>();}",{{"body","instantiated definition"}});
    test("late pending instantiation",member+"template<class T>int call(){return X<T>{}.body();}int main(){return call<int>();}",{{"X::body","instantiated definition"},{"call","instantiated definition"}});
    test("declaration is not definition",function+"using F=decltype(&body<int>);int main(){}",{{"body","would-stub"}});
    test("deduced auto","template<class T>auto body()"+large+"int main(){}",{{"body","deduced return type"}});
    test("deduced decltype auto","template<class T>decltype(auto) body()"+large+"int main(){}",{{"body","deduced return type"}});
    test("deduced trailing auto","template<class T>auto body()->auto "+large+"int main(){}",{{"body","deduced return type"}});
    test("virtual member","template<class T>struct X{virtual int body()"+large+"};int main(){}",{{"X::body","virtual member"}});
    test("generic lambda capture","int main(){int i=1;auto f=[=](auto x){return i;};return sizeof(f);}",{});
    test("local class member","int main(){struct Local{int body()"+large+"};}",{});
    test("local class in template","template<class T>int body(){struct Local{int inner()"+large+"};return 0;}int main(){}",{{"body","would-stub"}});
    test("hidden friend","template<class T>struct X{friend int body(X)"+large+"};int main(){}",{});
    test("friend template","template<class T>struct X{template<class U>friend int body(X,U)"+large+"};int main(){}",{});
    test("class explicit instantiation",member+"extern template struct X<int>;int main(){}",{{"X::body","explicit"}});
    test("class explicit definition",member+"template struct X<int>;int main(){}",{{"X::body","explicit"}});
    test("function explicit instantiation",function+"extern template int body<int>();int main(){}",{{"body","explicit specialization or instantiation"}});
    test("function explicit specialization",function+"template<>int body<int>(){return 0;}int main(){}",{{"body","explicit specialization or instantiation"}});
    test("member explicit specialization",member+"template<>int X<int>::body(){return 0;}int main(){}",{{"X::body","explicit specialization or instantiation"}});
    test("constexpr C++20 judge","template<class T>constexpr int body()"+large+"int main(){}",{{"body","constexpr before C++23"}},202002);
    test("constexpr C++23 judge","template<class T>constexpr int body()"+large+"int main(){}",{{"body","would-stub"}});
    test("consteval C++20 judge","template<class T>consteval int body()"+large+"int main(){}",{{"body","constexpr before C++23"}},202002);
    test("consteval C++23 judge","template<class T>consteval int body()"+large+"int main(){}",{{"body","would-stub"}});
    test("system member template","#include <vector>\ntemplate<class T>struct X{template<class U>int body()"+large+"};std::vector<X<int>> x;int main(){}",{{"X::body","system instantiation via"}});
    test("system operation trait","#include <type_traits>\ntemplate<class T>struct X{template<class U>int body()"+large+"};static_assert(std::is_constructible_v<X<int>>);int main(){}",{{"X::body","system instantiation via"}});
    test("opaque trait","#include <type_traits>\n"+member+"static_assert(std::is_class_v<X<int>>);int main(){}",{{"X::body","would-stub"}});
    test("seed reaches dormant body","#include <system.hpp>\ntemplate<class T>int body()"+large+"struct X{template<class U>void hook(){if constexpr(sizeof(U)==0)body<U>();}};int main(){X x;library(x);}",{{"body","system instantiation via"},{"X::hook","instantiated definition"}});
    test("completed body cutoff","#include <cutoff.hpp>\n"+function+"struct X{void done(){if constexpr(false)body<int>();}};int main(){X x;library(x);}",{{"body","would-stub"}});
    test("S3 class seed","#include <seed.hpp>\n"+member+"Library<X> lib;int main(){}",{{"X::body","system instantiation via"}});
    // C<args>::read in a dormant hidden friend reaches C's members only, not
    // an unrelated same-named member template (atl mod_int / io::reader).
    test("qualified dependent name in friend","#include <vector>\nnamespace D{template<class M>struct Stream{static int read(M&)"+large+"};}"
      "struct Reader{template<class T>static int read(T&)"+large+"};"
      "template<class T>struct X{friend int operator>>(int,X&x){return D::Stream<X>::read(x);}};std::vector<X<int>> v;int main(){}",
      {{"D::Stream::read","system instantiation via"},{"Reader::read","would-stub"}});
    test("macro spanning body","#define RET return 123\ntemplate<class T>int body(){int result=456;result+=789;RET;}int main(){}",{{"body","macro or source directive"}});
    test("macro defines two bodies","#define BODIES int left(){int result=123;result+=456;return result;} int right(){int result=123;result+=456;return result;}\ntemplate<class T>struct X{BODIES};int main(){}",{{"X::left","macro or source directive"},{"X::right","macro or source directive"}});
    test("macro whole body","#define BODY {int result=123;result+=456;return result;}\ntemplate<class T>int body()BODY\nint main(){}",{{"body","macro or source directive"}});
    test("source directive","template<class T>int body(){\n#define VALUE 123\nint result=VALUE;result+=456;return result;}int main(){}",{{"body","macro or source directive"}});
    test("no gain","template<class T>int body(){return 0;}int main(){}",{{"body","would-stub"}});
    test("equal cost","template<class T>int body(){return 123456789012345678L;}int main(){}",{{"body","would-stub"}});
    test("unverified gate",function+"int main(){}",{{"body","gate"}},202302,true,"unverified");
    test("unlisted gate",function+"int main(){}",{{"body","gate"}},202302,true,"not listed");
    test("no profile constexpr","template<class T>constexpr int body()"+large+"int main(){}",{{"body","constexpr before C++23"}},0);
    test("member class","template<class T>struct X{struct Inner{int body()"+large+"};};int main(){}",{{"X::Inner::body","would-stub"}});
    test("partial class","template<class T>struct X;template<class T>struct X<T*>{int body()"+large+"};int main(){}",{{"X<type-parameter-0-0 *>::body","would-stub"}});
    test("constructor and destructor","template<class T>struct X{X(){int value=123;value+=456;(void)value;}~X(){int value=123;value+=456;(void)value;}};int main(){}",{{"X::X<T>","would-stub"},{"X::~X<T>","would-stub"}});
    test("defaulted deleted implicit","template<class T>struct X{X()=default;X(int)=delete;};X<int> x;int main(){}",{});
    test("function try block","template<class T>int body()try "+large+"catch(...){return 0;}int main(){}",{{"body","would-stub"}});
    test("constructor try initializer","template<class T>struct X{int value;X()try:value(1){value+=123;value+=456;value+=789;}catch(...){throw;}};int main(){}",{{"X::X<T>","would-stub"}});
    test("member template instantiated","template<class T>struct X{template<class U>int body()"+large+"};int main(){return X<int>{}.body<char>();}",{{"X::body","instantiated definition"}});
    test("nested member instantiated","template<class T>struct X{struct Inner{template<class U>int body()"+large+"};};int main(){return X<int>::Inner{}.body<char>();}",{{"X::Inner::body","instantiated definition"}});
    test("out of line instantiated","template<class T>struct X{int body();};template<class T>int X<T>::body()"+large+"int main(){return X<int>{}.body();}",{{"X::body","instantiated definition"}});
    test("one of two overloads instantiated","template<class T>int body()"+large+"template<class T>int other()"+large+"int main(){return body<int>();}",{{"body","instantiated definition"},{"other","would-stub"}});
    test("explicit specialization declaration",function+"template<>int body<int>();int main(){}",{{"body","explicit specialization or instantiation"}});
    test("explicit class specialization",member+"template<>struct X<int>{};int main(){}",{{"X::body","enclosing class explicit"}});
    test("explicit class specialization and partial","template<class T>struct X;template<class T>struct X<T*>{int body()"+large+"};template<>struct X<int*>{};int main(){}",{{"X<type-parameter-0-0 *>::body","enclosing class explicit"}});
    test("enclosing explicit instantiation","template<class T>struct X{struct Inner{template<class U>int body()"+large+"};};extern template struct X<int>;int main(){}",{{"X::Inner::body","enclosing class explicit"}});
    test("source ordinary functions excluded","struct X{int body()"+large+"};int other()"+large+"int main(){}",{});
    test("non generic lambda excluded","int main(){auto f=[](){int result=123;result+=456;return result;};}",{});
    test("constructor initializer stays","template<class T>struct X{int value;X():value(1){value+=123;value+=456;value+=789;}};int main(){}",{{"X::X<T>","would-stub"}});
    test("source directive without expansion","template<class T>int body(){\n#define UNUSED 123\nint result=456;result+=789;return result;}int main(){}",{{"body","macro or source directive"}});
    test("uninstantiated coroutine","#include <coroutine>\nstruct Task{struct promise_type{Task get_return_object(){return {};}std::suspend_never initial_suspend(){return {};}std::suspend_never final_suspend()noexcept{return {};}void return_void(){}void unhandled_exception(){}};};template<class T>Task body(){int result=123;result+=456;(void)result;co_return;}int main(){}",{{"body","coroutine"}});
    test("A11 opt-out without effects",function+"int main(){}",{{"body","would-stub"}},202302,true,"applied",false);
    test("A11 opt-out nondependent construction","template<class T>struct Effect{int value;};template<class T>int body(){Effect<int> x{};int result=123;result+=456;return result+x.value;}int main(){}",{{"body","instantiation-effects disabled"}},202302,true,"applied",false);
    test("A11 opt-out nondependent member call","template<class T>struct C{constexpr int size()const{return 2;}};constexpr C<int> c{};template<class T>int body(){int a[c.size()+30]={};int result=123;result+=456;return result+(int)sizeof(a);}int main(){}",{{"C::size","instantiated definition"},{"body","instantiation-effects disabled"}},202302,true,"applied",false);
    test("A11 opt-out dependent construction","template<class T>struct Effect{int value;};template<class T>int body(){Effect<T> x{};int result=123;result+=456;return result+x.value;}int main(){}",{{"body","would-stub"}},202302,true,"applied",false);
    test("no-gain with arm","template<class T>int body(){if constexpr(sizeof(T)==1){return 1;}else{return 2;}}int main(){return body<int>();}",{{"body","instantiated definition"}});
  } catch (const Error& e) { std::cerr << e.message << '\n'; return 1; }
  std::cout << passed << " uninstantiated-body cases passed, " << failed << " failed\n";
  return failed ? 1 : 0;
}
