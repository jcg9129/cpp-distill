// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/extract.h"
#include "core/render/render.h"
#include "core/report/prune.h"
#include "core/path.h"
#include "core/temporary.h"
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
    TemporaryDirectory work(".discarded-arms-",std::filesystem::current_path());
    { std::ofstream f(work.path / "empty.cpp"); }
    auto command = take(parseCompileCommand({"g++","-std=gnu++20","empty.cpp"},work.path));
    ProbeOptions po; po.temporaryRoot = work.path;
    auto configuration = take(probeConfiguration(command,"D3g test",po));
    PruneWorkerOptions options; options.executable = std::filesystem::absolute(argv[1]); options.temporaryRoot = work.path;
    auto input = [&](const std::string& text, bool targetEqual = false, bool cpp23 = false) {
      ResolveResult flat; flat.text = text;
      for (std::size_t i = 0, line = 1; i < text.size(); ++i) if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"original.hpp",line++});
      auto m = take(preparePruning(configuration,{},flat));
      // Isolate the analysis from the pipeline's separately unit-tested gate.
      m.discardedArmsGate = "applied"; m.discardedArmsJudge = "GCC 15.2.0"; m.discardedArmsChecking = "Clang 22.1.8";
      if (cpp23) { m.dialect = "gnu++23"; for (auto& arg : m.parseArgv) if (arg == "-std=gnu++20") arg = "-std=gnu++23"; }
      if (targetEqual) {
        ProcessSpec spec; spec.cwd = work.path; spec.timeout = std::chrono::seconds(20);
        spec.argv = {"clang++","-std=c++20","-dM","-E","empty.cpp"};
        auto p = take(runProcess(spec)); if (p.exitCode) throw Error{p.stderrText};
        for (const auto& [name,value] : take(parseMacros(p.stdoutText))) m.judgeInitial[name] = {MacroState::known,value,{FactOrigin::compilerBuiltin}};
        for (const auto* name : {"__CHAR_UNSIGNED__","__SIZEOF_INT128__"}) if (!m.judgeInitial.contains(name)) m.judgeInitial[name] = {MacroState::undefined,{}, {FactOrigin::compilerBuiltin}};
        m.judgeProfile = true;
      }
      return m;
    };
    auto test = [&](const std::string& name, const std::string& text, const std::string& expected, bool targetEqual = false, bool cpp23 = false, bool a11 = true) {
      try {
        auto m = input(text,targetEqual,cpp23); m.assumeInstantiationEffects = a11;
        m = take(extractPruning(m,options));
        bool ok = false;
        for (const auto& a : m.constexprArms) if (expected == "would-remove" ? a.wouldRemove : (!a.wouldRemove && a.reason.find(expected) != a.reason.npos)) ok = true;
        if (!ok) {
          std::cerr << "FAIL " << name << ": expected " << expected << '\n';
          for (const auto& a : m.constexprArms) std::cerr << "  " << (a.thenArm ? "then" : "else") << " " << a.reason << '\n';
          for (const auto& r : m.disabledReasons) std::cerr << "  " << r << '\n';
          ++failed;
        } else { ++passed; std::cout << "PASS " << name << '\n'; }
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    test("non-template then","int main(){if constexpr(false){return 1;}return 0;}","would-remove");
    test("non-template else","int main(){if constexpr(true) return 0; else return 1;}","would-remove");
    test("bool template","template<bool B> int f(){if constexpr(B)return 1;else return 0;} int main(){return f<false>();}","would-remove");
    test("both values","template<bool B> int f(){if constexpr(B)return 1;else return 0;} int main(){return f<false>()+f<true>();}","both values");
    test("never instantiated","template<bool B> int f(){if constexpr(B)return 1;else return 0;}int main(){}","never instantiated");
    test("deduction only instance","template<bool B> auto f(){if constexpr(B)return 1;else return 0.0;}using X=decltype(f<true>());int main(){return f<false>();}","both values");
    test("auto return","template<bool B> auto f(){if constexpr(B)return 1;else return 0.0;}int main(){return f<false>();}","would-remove");
    test("init statement","int main(){if constexpr(int n=3;false){return n;}return 0;}","would-remove");
    test("else chain","int main(){if constexpr(true)return 0;else if constexpr(false)return 1;else return 2;}","would-remove");
    test("condition declaration","int main(){if constexpr(constexpr bool b=false){return b;}return 0;}","condition declaration");
    test("enum operator not","enum E{off,on};constexpr bool operator!(E){return false;}int main(){if constexpr(off)return 1;return 0;}","would-remove");
    test("enumerator taint","enum E{off=sizeof(long)==8,on=off+1};int main(){if constexpr(on==0)return 1;return 0;}","sizeof");
    test("prior enumerator taint","enum E{off=sizeof(long),on=0};int main(){if constexpr(on)return 1;return 0;}","sizeof");
    test("sizeof strict","int main(){if constexpr(sizeof(long)==8)return 0;else return 1;}","sizeof");
    test("sizeof target equal","int main(){if constexpr(sizeof(long)==8)return 0;else return 1;}","would-remove",true);
    test("alignof target equal","int main(){if constexpr(alignof(int)==4)return 0;else return 1;}","alignof",true);
    test("builtin category","#include <type_traits>\ntemplate<class T> int f(){if constexpr(std::is_integral_v<T>)return 0;else return 1;}int main(){return f<int>();}","would-remove");
    test("user identity","#include <type_traits>\nstruct A{};template<class T> int f(){if constexpr(std::is_same_v<T,A>)return 0;else return 1;}int main(){return f<A>();}","would-remove");
    test("integer identity strict","#include <type_traits>\ntemplate<class T> int f(){if constexpr(std::is_same_v<T,long long>)return 0;else return 1;}int main(){return f<long long>();}","builtin integer identity");
    test("int64 identity strict","#include <type_traits>\n#include <cstdint>\ntemplate<class T> int f(){if constexpr(std::is_same_v<T,long long>)return 0;else return 1;}int main(){return f<std::int64_t>();}","builtin integer identity");
    test("char signedness","#include <type_traits>\nint main(){if constexpr(std::is_signed_v<char>)return 0;else return 1;}","character type");
    test("extended integer","#include <type_traits>\nint main(){if constexpr(std::is_integral_v<__int128>)return 0;else return 1;}","character type");
    test("long double","#include <type_traits>\nint main(){if constexpr(std::is_floating_point_v<long double>)return 0;else return 1;}","character type");
    test("requires expression","int main(){if constexpr(requires{1+2;})return 0;else return 1;}","requires-expression");
    test("constant evaluated","#include <type_traits>\nint main(){if constexpr(std::is_constant_evaluated())return 0;else return 1;}","call");
    test("unlisted trait","#include <ranges>\nint main(){if constexpr(std::ranges::sized_range<int>)return 0;else return 1;}","library trait sized_range");
    test("conditional base","#include <type_traits>\nstruct A{};struct B{};struct D:std::conditional_t<sizeof(long)==8,A,B>{};int main(){if constexpr(std::is_base_of_v<A,D>)return 0;else return 1;}","sizeof");
    test("written NTTP sizeof","template<int N>int f(){if constexpr(N==8)return 0;else return 1;}int main(){return f<sizeof(long)>();}","sizeof");
    test("default NTTP sizeof","template<int N=sizeof(long)>int f(){if constexpr(N==8)return 0;else return 1;}int main(){return f<>();}","sizeof");
    test("library iterator identity","#include <set>\n#include <type_traits>\nint main(){if constexpr(std::is_same_v<std::set<int>::iterator,std::set<int>::const_iterator>)return 0;else return 1;}","library");
    test("trivial accessor","constexpr int mod(){return 7;}int main(){if constexpr(mod()==7)return 0;else return 1;}","would-remove");
    test("pure constexpr loop","template<int N>constexpr bool static_is_prime(){if(N<2)return false;for(int i=2;i*i<=N;++i)if(N%i==0)return false;return true;}int main(){if constexpr(static_is_prime<7>())return 0;else return 1;}","would-remove");
    test("pure constexpr long strict","template<int N>constexpr bool static_is_prime(){for(long i=2;i*i<=N;++i)if(N%i==0)return false;return N>1;}int main(){if constexpr(static_is_prime<7>())return 0;else return 1;}","integer width");
    test("capture default non-template","int main(){int x=1;auto l=[=]{if constexpr(false)return x;return 0;};return l();}","capture-default lambda");
    test("capture default generic","int main(){int x=1;auto l=[=]<bool B>(){if constexpr(B)return x;else return 0;};return l.template operator()<false>();}","capture-default lambda");
    test("lambda in arm","int main(){if constexpr(false){auto a=[]{};(void)a;}auto b=[]{};b();}","lambda-expression");
    test("static before23","int main(){auto l=[]{if constexpr(false){static int x;}return 0;};return l();}","implicit constexpr before C++23");
    test("static cpp23","int main(){auto l=[]{if constexpr(false){static int x;}return 0;};return l();}","would-remove",false,true);
    test("goto before23","int main(){if constexpr(false){goto label;label:;}return 0;}","implicit constexpr before C++23");
    test("try before23","int main(){if constexpr(false){try{}catch(...){}}return 0;}","implicit constexpr before C++23");
    test("asm before23","int main(){if constexpr(false){asm(\"\");}return 0;}","implicit constexpr before C++23");
    test("consteval function","consteval int immediate(){return 1;}int main(){if constexpr(false){immediate();}return 0;}","consteval reference");
    test("implicit consteval constructor","struct X{consteval X(){}};int main(){if constexpr(false){X x;}return 0;}","consteval reference",false,true);
    test("NRVO return","struct X{X(){} X(const X&){} };X f(){X a,b;if constexpr(false)return a;return b;}int main(){f();}","NRVO return");
    test("macro condition","#define C false\nint main(){if constexpr(C)return 1;return 0;}","macro");
    test("macro arm","#define BODY {return 1;}\nint main(){if constexpr(false)BODY return 0;}","macro");
    test("source directive","int main(){if constexpr(false){\n#define X 1\nreturn X;}return 0;}","macro");
    test("A11 opt out","template<class T>struct X{};int main(){if constexpr(false){X<int> x;}return 0;}","instantiation-effects disabled",false,false,false);
    test("nested generic lambda","template<bool B>int f(){auto l=[]<bool C>(){if constexpr(C)return 1;else return 0;};return l.template operator()<B>();}int main(){return f<false>();}","would-remove");
    test("system sort lambda","#include <algorithm>\nint main(){int a[2]={1,2};std::sort(a,a+2,[](auto x,auto y){if constexpr(sizeof(x)==4)return x<y;else return false;});}","system instantiation");
    test("system use after user use","#include <algorithm>\nstruct Compare{template<class T>bool operator()(T a,T b)const{if constexpr(true)return a<b;else return false;}};int main(){Compare c;c(1,2);int a[2]={1,2};std::sort(a,a+2,c);}","system instantiation");
    test("system class template argument","#include <vector>\ntemplate<bool B>struct X{int f(){if constexpr(B)return 1;else return 0;}};int main(){X<false> x;x.f();std::vector<X<false>> v;}","system instantiation");
    test("never instantiated nondependent","template<class T>int f(){if constexpr(false)return 1;return 0;}int main(){}","never instantiated");
    test("member template","struct X{template<bool B>int f(){if constexpr(B)return 1;else return 0;}};int main(){return X{}.f<false>();}","would-remove");
    test("class template member","template<bool B>struct X{int f(){if constexpr(B)return 1;else return 0;}};int main(){return X<false>{}.f();}","would-remove");
    test("partial specialization member","template<class T,bool B>struct X;template<bool B>struct X<void,B>{int f(){if constexpr(B)return 1;else return 0;}};int main(){return X<void,false>{}.f();}","would-remove");
    test("nested member template","template<bool B>struct X{template<bool C>int f(){if constexpr(B&&C)return 1;else return 0;}};int main(){return X<false>{}.f<true>();}","would-remove");
    test("dependent static accessor","struct A{static constexpr int mod(){return 7;}};template<class T>int f(){if constexpr(T::mod()==7)return 0;else return 1;}int main(){return f<A>();}","would-remove");
    test("user constexpr variable","constexpr bool value=false;int main(){if constexpr(value)return 1;return 0;}","would-remove");
    test("user static constexpr member","struct A{static constexpr bool value=false;};int main(){if constexpr(A::value)return 1;return 0;}","would-remove");
    test("user concept","template<class T>concept C=true;template<class T>int f(){if constexpr(C<T>)return 0;else return 1;}struct A{};int main(){return f<A>();}","would-remove");
    test("category concept","#include <concepts>\ntemplate<class T>int f(){if constexpr(std::signed_integral<T>)return 0;else return 1;}int main(){return f<int>();}","would-remove");
    test("same as concept","#include <concepts>\nstruct A{};template<class T>int f(){if constexpr(std::same_as<T,A>)return 0;else return 1;}int main(){return f<A>();}","would-remove");
    test("numeric limits strict","#include <limits>\nint main(){if constexpr(std::numeric_limits<int>::digits==31)return 0;else return 1;}","numeric_limits");
    test("numeric limits target equal","#include <limits>\nint main(){if constexpr(std::numeric_limits<int>::digits==31)return 0;else return 1;}","would-remove",true);
    test("numeric limits max target equal","#include <limits>\nint main(){if constexpr(std::numeric_limits<int>::max()>7)return 0;else return 1;}","would-remove",true);
    test("integer identity target equal","#include <type_traits>\nint main(){if constexpr(std::is_same_v<long,long>)return 0;else return 1;}","would-remove",true);
    test("library fast typedef","#include <cstdint>\n#include <type_traits>\nint main(){if constexpr(std::is_same_v<std::uint_fast32_t,unsigned long>)return 0;else return 1;}","library typedef",true);
    test("transitive conditional base","#include <type_traits>\nstruct A{};struct B{};struct D:std::conditional_t<sizeof(long)==8,A,B>{};struct E:D{};int main(){if constexpr(std::is_base_of_v<A,E>)return 0;else return 1;}","sizeof");
    test("remove cvref","#include <type_traits>\nstruct A{};int main(){if constexpr(std::is_same_v<std::remove_cvref_t<const A&>,A>)return 0;else return 1;}","would-remove");
    test("conditional type portable","#include <type_traits>\nstruct A{};struct B{};int main(){if constexpr(std::is_same_v<std::conditional_t<true,A,B>,A>)return 0;else return 1;}","would-remove");
    test("size of bool target equal","int main(){if constexpr(sizeof(bool)==1)return 0;else return 1;}","sizeof",true);
    test("size of class target equal","struct X{};int main(){if constexpr(sizeof(X)==1)return 0;else return 1;}","sizeof",true);
    test("floating arithmetic","int main(){if constexpr(1.0+2.0==3.0)return 0;else return 1;}","not portable");
    test("pointer pure local","constexpr bool f(){int a=0;int* p=&a;return *p==0;}int main(){if constexpr(f())return 0;else return 1;}","not portable");
    test("overloaded accessor","constexpr int f(){return 1;}constexpr int f(int){return 0;}int main(){if constexpr(f())return 0;else return 1;}","overloaded");
    test("accessor default argument","constexpr int f(int n=1){return n;}int main(){if constexpr(f())return 0;else return 1;}","call parameter");
    test("pure consteval condition","consteval bool f(){int n=0;while(n<3)++n;return n==3;}int main(){if constexpr(f())return 0;else return 1;}","would-remove");
    test("pure written sizeof argument","template<int N>constexpr int f(){return N;}int main(){if constexpr(f<sizeof(long)>()==8)return 0;else return 1;}","sizeof");
    test("pure dependent template call","template<int N>constexpr bool prime(){for(int i=2;i*i<=N;++i)if(N%i==0)return false;return N>1;}template<int N>int f(){if constexpr(prime<N>())return 0;else return 1;}int main(){return f<7>();}","would-remove");
    test("pure long target equal","constexpr bool f(){long i=0;while(i<3)++i;return i==3;}int main(){if constexpr(f())return 0;else return 1;}","would-remove",true);
    test("thread local before23","int main(){if constexpr(false){thread_local int x;}return 0;}","implicit constexpr before C++23");
    test("nonliteral before23","struct X{X(){}~X(){}};int main(){if constexpr(false){X x;}return 0;}","implicit constexpr before C++23");
    test("A11 function specialization","template<class T>void f(){};int main(){if constexpr(false){f<int>();}return 0;}","instantiation-effects disabled",false,false,false);
    test("macro whole statement","#define IF if constexpr(false){return 1;}\nint main(){IF return 0;}","macro");
    test("line macro shared line","int main(){if constexpr(false){int n=__LINE__;return n;}return __LINE__-1;}","macro");
    test("constraint deduction instance","template<bool B>auto f(){if constexpr(B)return 1;else return 0.0;}template<class T>requires requires{f<true>();}void g(){}int main(){g<int>();return f<false>();}","both values");
    test("noexcept deduction instance","template<bool B>auto f(){if constexpr(B)return 1;else return 0.0;}void g()noexcept(noexcept(f<true>())){}int main(){g();return f<false>();}","both values");
    test("default argument instance","template<bool B>auto f(){if constexpr(B)return 1;else return 0.0;}void g(int n=f<true>()){}int main(){g();return f<false>();}","both values");
    test("returned capture default lambda","struct X{int value()const{return 1;}};template<bool B>auto f(X x){return [=]{if constexpr(B)return 0;else return x.value();};}int main(){return f<true>(X{})();}","capture-default lambda");
    test("coroutine discarded return","#include <coroutine>\nstruct Task{struct promise_type{Task get_return_object(){return {};}std::suspend_never initial_suspend(){return {};}std::suspend_never final_suspend()noexcept{return {};}void return_void(){}void unhandled_exception(){}};};Task f(){if constexpr(false){co_return;}}int main(){f();}","coroutine");
    test("int64 identity target equal","#include <type_traits>\n#include <cstdint>\nint main(){if constexpr(std::is_same_v<std::int64_t,long>)return 0;else return 1;}","would-remove",true);
    test("numeric limits fast typedef","#include <limits>\n#include <cstdint>\nint main(){if constexpr(std::numeric_limits<std::uint_fast32_t>::digits>7)return 0;else return 1;}","library typedef",true);
    test("sizeof fast typedef","#include <cstdint>\nint main(){if constexpr(sizeof(std::uint_fast32_t)>1)return 0;else return 1;}","library typedef",true);
    test("trait value spelling","#include <type_traits>\nstruct A{};template<class T>int f(){if constexpr(std::is_same<T,A>::value)return 0;else return 1;}int main(){return f<A>();}","would-remove");
    test("transitive immediate escalation","struct X{int n;consteval X(int v):n(v){}};template<class T>constexpr int g(T n){X x(n);return 0;}int main(){if constexpr(false){g(1);}return 0;}","consteval reference",false,true);
    test("lambda numbering typeid","#include <typeinfo>\nint main(){if constexpr(false){auto a=[]{};(void)a;}auto b=[]{};return typeid(b).name()[0]==0;}","lambda-expression");
    test("alias argument sizeof","#include <type_traits>\nstruct A{};struct B{};using X=std::conditional_t<sizeof(long)==8,A,B>;template<class T>int f(){if constexpr(std::is_same_v<T,A>)return 0;else return 1;}int main(){return f<X>();}","sizeof");
    for (const auto* name : {"missing fact","different target","command fact","unverified gate","not listed gate","nested subsumption"}) {
      try {
        const bool nested = std::string_view(name) == "nested subsumption";
        auto m = input(nested ? "int main(){if constexpr(false){if constexpr(false){return 1;}return 2;}return 0;}" :
            "int main(){if constexpr(sizeof(long)==8)return 0;else return 1;}",true);
        if (std::string_view(name) == "missing fact") m.judgeInitial.erase("__UINT64_TYPE__");
        if (std::string_view(name) == "different target") m.judgeInitial["__LDBL_MANT_DIG__"].definition->replacement = "999";
        if (std::string_view(name) == "command fact") m.judgeInitial["__CHAR_BIT__"].provenance.push_back(FactOrigin::commandOperation);
        if (std::string_view(name) == "unverified gate") m.discardedArmsGate = "unverified";
        if (std::string_view(name) == "not listed gate") m.discardedArmsGate = "not listed";
        m = take(extractPruning(m,options));
        std::size_t count = std::count_if(m.constexprArms.begin(),m.constexprArms.end(),[](const auto& a){return a.wouldRemove;});
        if (count != (nested ? 1u : 0u) || (nested && m.constexprArms.size() != 1)) throw Error{"incorrect decided arm count"};
        ++passed; std::cout << "PASS " << name << '\n';
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    }
    test("pure reference to own local","constexpr bool f(){int n=0;int& r=n;++r;return n==1;}int main(){if constexpr(f())return 0;else return 1;}","would-remove");
    test("nullptr atom","int main(){if constexpr(nullptr)return 1;return 0;}","would-remove");
    test("sizeof pack","template<class...T>int f(){if constexpr(sizeof...(T)==1)return 0;else return 1;}struct A{};int main(){return f<A>();}","would-remove");
    test("array bound provenance","#include <type_traits>\nstruct A{};int main(){if constexpr(std::is_same_v<A[sizeof(long)],A[8]>)return 0;else return 1;}","sizeof");
    test("macro written argument","#include <type_traits>\n#define TYPE int\ntemplate<class T>int f(){if constexpr(std::is_integral_v<T>)return 0;else return 1;}int main(){return f<TYPE>();}","macro");
    test("accessor class argument taint","template<int N>struct X{static constexpr int f(){return N;}};int main(){if constexpr(X<sizeof(long)>::f()==8)return 0;else return 1;}","sizeof");
    test("static variable class argument taint","template<int N>struct X{static constexpr int value=N;};int main(){if constexpr(X<sizeof(long)>::value==8)return 0;else return 1;}","sizeof");
    test("alias template hidden sizeof","#include <type_traits>\nstruct A{};struct B{};template<class T>using X=std::conditional_t<sizeof(long)==8,T,B>;int main(){if constexpr(std::is_same_v<X<A>,A>)return 0;else return 1;}","sizeof");
    test("A11 variable specialization","template<class T>constexpr bool value=true;int main(){if constexpr(false){bool n=value<int>;(void)n;}return 0;}","instantiation-effects disabled",false,false,false);
    test("dependent numeric limits digits","#include <limits>\ntemplate<class T>int f(){if constexpr(std::numeric_limits<T>::digits>7)return 0;else return 1;}int main(){return f<int>();}","would-remove",true);
    test("dependent numeric limits max","#include <limits>\ntemplate<class T>int f(){if constexpr(std::numeric_limits<T>::max()>7)return 0;else return 1;}int main(){return f<int>();}","would-remove",true);
    test("template enum operator not","enum E{off,on};constexpr bool operator!(E){return false;}template<E V>int f(){if constexpr(V)return 1;else return 0;}int main(){return f<off>();}","would-remove");
    test("static call object expression","struct A{static constexpr bool value(){return true;}};constexpr A make(){return {};}int main(){if constexpr(make().value())return 0;else return 1;}","call object");
    // The original and rendered outputs are compiled and run under both host
    // compilers below, as well as comparing enabled/disabled rendering bytes.
    // Disabling A16 must preserve retention and all rendered bytes.
    try {
      auto m = input("int unused(){return 9;}int helper(){return 7;}int main(){if constexpr(false)return helper();return 0;}");
      auto enabled = take(extractPruning(m,options)); m.assumeDiscardedArms = false;
      auto disabled = take(extractPruning(m,options));
      const auto a = take(computeRetention(enabled)), b = take(computeRetention(disabled));
      bool same = !enabled.constexprArms.empty() && disabled.constexprArms.empty() && a.keptBytes == b.keptBytes && a.removedBytes == b.removedBytes;
      same &= take(renderSource(enabled,&a)).provenance.text == take(renderSource(disabled,&b)).provenance.text;
      same &= take(renderSource(enabled,nullptr)).provenance.text == take(renderSource(disabled,nullptr)).provenance.text;
      if (!same) throw Error{"analysis changed output bytes"};
      for (const auto* compiler : {"g++","clang++"}) for (bool original : {true,false}) {
        { std::ofstream f(work.path / "oracle.cpp"); f << (original ? m.text : take(renderSource(enabled,&a)).provenance.text); }
        ProcessSpec spec; spec.cwd = work.path; spec.timeout = std::chrono::seconds(20);
        spec.argv = {compiler,"-std=c++20","oracle.cpp","-o",pathToUtf8(work.path / "oracle")};
        auto built = take(runProcess(spec)); if (built.exitCode || built.timedOut || built.signal) throw Error{built.stderrText};
        spec.argv = {pathToUtf8(work.path / "oracle")}; spec.timeout = std::chrono::seconds(5);
        auto ran = take(runProcess(spec));
        if (ran.exitCode || ran.timedOut || ran.signal || !ran.stdoutText.empty() || !ran.stderrText.empty()) throw Error{"runtime oracle failed"};
      }
      ++passed; std::cout << "PASS opt-out byte identity and GCC/Clang runtime oracles\n";
    } catch (const Error& e) { ++failed; std::cerr << "FAIL byte identity: " << e.message << '\n'; }
  } catch (const Error& e) { ++failed; std::cerr << e.message << '\n'; }
  std::cout << passed << " discarded-arm cases passed, " << failed << " failed\n";
  return failed ? 1 : 0;
}
