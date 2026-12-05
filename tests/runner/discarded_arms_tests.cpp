// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/extract.h"
#include "core/render/render.h"
#include "core/report/prune.h"
#include "core/path.h"
#include "core/temporary.h"
#include "core/process/process.h"
#include <algorithm>
#include <filesystem>
#include <functional>
#include <fstream>
#include <vector>
#include <cstdlib>
#include <optional>
#include <iostream>
namespace {
using namespace distill;
class TraceEnvironment {
  std::optional<std::string> saved;
public:
  TraceEnvironment() { if (const auto* value = std::getenv("DISTILL_D3G_TRACE")) saved = value; }
  static void set(const char* value) {
#ifdef _WIN32
    _putenv_s("DISTILL_D3G_TRACE",value ? value : "");
#else
    if (value) setenv("DISTILL_D3G_TRACE",value,1); else unsetenv("DISTILL_D3G_TRACE");
#endif
  }
  ~TraceEnvironment() { set(saved ? saved->c_str() : nullptr); }
};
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
    std::string inheritedGate; // Empty: the prepared model's own gate.
    auto input = [&](const std::string& text, bool targetEqual = false, bool cpp23 = false, const Configuration* other = nullptr) {
      ResolveResult flat; flat.text = text;
      for (std::size_t i = 0, line = 1; i < text.size(); ++i) if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"original.hpp",line++});
      auto m = take(preparePruning(other ? *other : configuration,{},flat));
      // Isolate the analysis from the pipeline's separately unit-tested gate.
      m.discardedArmsGate = "applied"; m.discardedArmsJudge = "GCC 15.2.0"; m.discardedArmsChecking = "Clang 22.1.8";
      if (!inheritedGate.empty()) m.inheritedCtadGate = inheritedGate;
      if (cpp23) { m.dialect = "gnu++23"; for (auto& arg : m.parseArgv) if (arg == "-std=gnu++20") arg = "-std=gnu++23"; }
      if (targetEqual) {
        ProcessSpec spec; spec.cwd = work.path; spec.timeout = std::chrono::seconds(20);
        // Host GCC stands in for the judge: same target as the parse, and its
        // spellings exercise the GCC/Clang type-specifier normalization.
        spec.argv = {"g++","-std=c++20","-dM","-E","empty.cpp"};
        auto p = take(runProcess(spec)); if (p.exitCode) throw Error{p.stderrText};
        for (const auto& [name,value] : take(parseMacros(p.stdoutText))) m.judgeInitial[name] = {MacroState::known,value,{FactOrigin::compilerBuiltin}};
        for (const auto* name : {"__CHAR_UNSIGNED__","__SIZEOF_INT128__"}) if (!m.judgeInitial.contains(name)) m.judgeInitial[name] = {MacroState::undefined,{}, {FactOrigin::compilerBuiltin}};
        m.judgeProfile = true;
      }
      return m;
    };
    auto test = [&](const std::string& name, const std::string& text, const std::string& expected, bool targetEqual = false, bool cpp23 = false, bool a11 = true, std::string_view marker = {}) {
      try {
        auto m = input(text,targetEqual,cpp23); m.assumeInstantiationEffects = a11;
        auto disabled = m; disabled.assumeDiscardedArms = false;
        m = take(extractPruning(m,options));
        bool ok = false;
        for (const auto& a : m.constexprArms) {
          if (!marker.empty() && a.ifOffset != text.find("if constexpr",text.find(marker))) continue;
          if (expected == "would-remove" ? a.wouldRemove : (!a.wouldRemove && a.reason.find(expected) != a.reason.npos)) ok = true;
        }
        if (!ok) {
          std::cerr << "FAIL " << name << ": expected " << expected << '\n';
          for (const auto& a : m.constexprArms) std::cerr << "  " << (a.thenArm ? "then" : "else") << " " << a.reason << '\n';
          for (const auto& r : m.disabledReasons) std::cerr << "  " << r << '\n';
          ++failed;
        } else {
          disabled = take(extractPruning(disabled,options));
          const auto enabledRetention = take(computeRetention(m)), disabledRetention = take(computeRetention(disabled));
          if (enabledRetention.disabledReasons != disabledRetention.disabledReasons ||
              take(renderSource(m,nullptr)).provenance.text != take(renderSource(disabled,nullptr)).provenance.text)
            throw Error{"D3g changed raw/flat bytes or pruning gates"};
          if (enabledRetention.disabledReasons.empty()) {
            const auto rendered = take(renderSource(m,&enabledRetention)).provenance.text;
            take(renderingInvariant(m,&enabledRetention,rendered));
            take(staticNameInvariant(m,enabledRetention,rendered));
          }
          ++passed; std::cout << "PASS " << name << '\n';
        }
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    // Exercise the worker environment and protocol, first-discovery provenance,
    // closure/seed ownership, and complete decision/output identity together.
    try {
      TraceEnvironment environment;
      { std::ofstream f(work.path / "trace-system.hpp"); f << "inline void library(){(void)factory();(void)factory();}\n"; }
      auto model = input("struct Leaf{template<class T>void op(){if constexpr(true){}else{}}};\n"
        "struct Root{Leaf item;};Root factory();\n#include <trace-system.hpp>\nint main(){}\n");
      model.parseArgv.insert(model.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
      TraceEnvironment::set(nullptr);
      const auto plain = take(extractPruning(model,options));
      TraceEnvironment::set("1");
      auto traced = take(extractPruning(model,options));
      const auto trace = traced.discardedArmsTrace;
      if (!plain.discardedArmsTrace.empty() || trace.empty()) throw Error{"trace environment gate failed"};
      const auto report = take(renderPruningReport(traced,take(computeRetention(traced))));
      for (const auto* expected : {"R 0 class=\"Root\"", "kind=\"call\"", "system=\"library\"",
           "trace-system.hpp:1", "R 1 class=\"Leaf\"", "kind=\"closure over a base, member or signature\"",
           "from=0 from-class=\"Root\"", "seed \"Leaf::op", "R=1 class=\"Leaf\""})
        if (report.find(expected) == report.npos) throw Error{std::string("trace missing ")+expected+"\n"+report};
      if (std::count_if(trace.begin(),trace.end(),[](const auto& line){return line.starts_with("R ");}) != 2)
        throw Error{"trace must record each R class once"};
      traced.discardedArmsTrace.clear();
      if (take(serializePruningModel(traced)) != take(serializePruningModel(plain)))
        throw Error{"tracing changed analysis decisions"};
      const auto retention = take(computeRetention(plain));
      const auto* enabled = retention.disabledReasons.empty() ? &retention : nullptr;
      if (take(renderSource(traced,enabled)).provenance.text != take(renderSource(plain,enabled)).provenance.text)
        throw Error{"tracing changed rendered bytes"};
      model.assumeDiscardedArms = false;
      if (!take(extractPruning(model,options)).discardedArmsTrace.empty()) throw Error{"disabled A16 traced"};
      model.assumeDiscardedArms = true;
      TraceEnvironment::set("true");
      if (!take(extractPruning(model,options)).discardedArmsTrace.empty()) throw Error{"trace requires exactly 1"};
      ++passed; std::cout << "PASS system-use trace first reasons, seeds and analysis/output identity\n";
    } catch (const Error& e) { ++failed; std::cerr << "FAIL system-use trace: " << e.message << '\n'; }
    try {
      TraceEnvironment environment;
      auto model = input("#include <vector>\n#include <type_traits>\n#include <ostream>\n"
        "namespace N{template<class T>int helper(T* =nullptr){if constexpr(true)return 1;else return 0;}"
        "struct Tag{template<class T>void init(){}};template<class T>void swap(Tag&,T&){helper<T>();}}"
        "template<class T>struct User{int value;void f(int value){}"
        "template<class U>int init(){if constexpr(true)return 1;else return 0;}};"
        "int main(){std::vector<N::Tag> v;return N::helper<int>()+User<int>{}.init<int>()!=2;}");
      TraceEnvironment::set(nullptr);
      const auto plain = take(extractPruning(model,options));
      TraceEnvironment::set("1");
      auto traced = take(extractPruning(model,options));
      const auto report = take(renderPruningReport(traced,take(computeRetention(traced))));
      for (const auto* expected : {"seed \"N::swap", "via=\"ADL-associated namespace template\"", "seed \"N::Tag::init"})
        if (report.find(expected) == report.npos) throw Error{std::string("A6 trace missing ")+expected};
      for (const auto* unexpected : {"seed \"N::helper", "seed \"User", "class=\"User"})
        if (report.find(unexpected) != report.npos) throw Error{std::string("spurious A6 trace ")+unexpected};
      if (std::none_of(traced.constexprArms.begin(),traced.constexprArms.end(),[](const auto& arm){return arm.reason.find("system instantiation via N::swap") != arm.reason.npos;}))
        throw Error{"A6 seed did not reach helper"};
      traced.discardedArmsTrace.clear();
      if (take(serializePruningModel(traced)) != take(serializePruningModel(plain)))
        throw Error{"A6 tracing changed analysis decisions"};
      const auto retention = take(computeRetention(plain));
      const auto* enabled = retention.disabledReasons.empty() ? &retention : nullptr;
      if (take(renderSource(traced,enabled)).provenance.text != take(renderSource(plain,enabled)).provenance.text)
        throw Error{"A6 tracing changed rendered bytes"};
      ++passed; std::cout << "PASS A6 and system dependent-name trace/analysis/output identity\n";
    } catch (const Error& e) { ++failed; std::cerr << "FAIL A6 trace: " << e.message << '\n'; }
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
    test("system class template argument already instantiated","#include <vector>\ntemplate<bool B>struct X{int f(){if constexpr(true)return 1;else return 0;}};int main(){X<false> x;x.f();std::vector<X<false>> v;}","would-remove");
    const std::string dormantLeaf = "#include <type_traits>\ntemplate<class T>int leaf(){/*leaf*/if constexpr(std::is_same_v<T,int>)return 1;else return 2;}\n";
    const std::string systemCallback = "\n# 1 \"system.hpp\" 1 3\nvoid system_use(){callback<int>();}\n# 1 \"original.hpp\" 2\nint main(){return leaf<int>()!=1;}";
    auto dormant = [&](const std::string& name, const std::string& callback, bool explicitArgument = false) {
      auto systemUse = systemCallback;
      if (explicitArgument) systemUse.replace(systemUse.find("callback<int>()"),15,"callback<int>(0)");
      test(name,dormantLeaf+callback+systemUse,"system instantiation via callback original.hpp:3",false,false,true,"/*leaf*/");
    };
    dormant("dormant discarded unresolved lookup","template<class T>void callback(){if constexpr(!std::is_same_v<T,int>)leaf<T>();}");
    dormant("dormant uninstantiated default argument","template<class T>void callback(int n=leaf<T>()){}",true);
    // The default is on a redeclaration distinct from the referenced definition.
    dormant("dormant inherited default argument","template<class T>void callback(int n=leaf<T>());template<class T>void callback(int n){}",true);
    dormant("dormant default non-type template argument","template<class T,int N=sizeof(leaf<T>())>void callback(){}");
    test("dormant unused variable template default",dormantLeaf+"template<class T,int N=sizeof(leaf<T>())>inline int value=0;\n# 1 \"system.hpp\" 1 3\nint system_use=value<int,0>;\n# 1 \"original.hpp\" 2\nint main(){return leaf<int>()!=1;}","system instantiation via value original.hpp:3",false,false,true,"/*leaf*/");
    dormant("dormant dependent qualified name","template<class T>void callback(){if constexpr(false)T::leaf();}");
    dormant("dormant dependent member name","template<class T>void callback(){if constexpr(false){T t{};t.leaf();}}");
    test("dormant later dependent name","#include <type_traits>\ntemplate<class T>void callback(){if constexpr(false)T::leaf();}\nnamespace N{template<class T>int leaf(){/*leaf*/if constexpr(std::is_same_v<T,int>)return 1;else return 2;}}\n# 1 \"system.hpp\" 1 3\nvoid system_use(){callback<int>();}\n# 1 \"original.hpp\" 2\nint main(){return N::leaf<int>()!=1;}","system instantiation via callback original.hpp:2",false,false,true,"/*leaf*/");
    test("dormant all unresolved lookup candidates","template<class T>int leaf(T){/*leaf*/if constexpr(true)return 1;else return 2;}template<class T>void leaf(T*){}\ntemplate<class T>void callback(){if constexpr(false)leaf(static_cast<T*>(nullptr));}"+systemCallback.substr(0,systemCallback.find("int main"))+"int main(){return leaf(1)!=1;}","system instantiation via callback original.hpp:2",false,false,true,"/*leaf*/");
    test("dormant all unresolved member candidates","struct X{template<class T>int leaf(T){/*leaf*/if constexpr(true)return 1;else return 2;}template<class T>void leaf(T*){}};\ntemplate<class T>void callback(){if constexpr(false)X{}.leaf(static_cast<T*>(nullptr));}"+systemCallback.substr(0,systemCallback.find("int main"))+"int main(){return X{}.leaf(1)!=1;}","system instantiation via callback original.hpp:2",false,false,true,"/*leaf*/");
    test("user unresolved lookup reaches same-named declarations",dormantLeaf+
      "namespace N{template<class T>int leaf(T){return 0;}}"
      "template<class T>void callback(){if constexpr(false)N::leaf(T{});}"+systemCallback,
      "system instantiation via callback",false,false,true,"/*leaf*/");
    const std::string unresolvedLeaf = "template<class T>int leaf(){/*leaf*/if constexpr(true)return 1;else return 2;}";
    test("system unresolved lookup does not seed dormant user candidate",unresolvedLeaf+
      "\n# 1 \"system.hpp\" 1 3\n"
      "template<class T>void dormant(){leaf<T>();}"
      "\n# 1 \"original.hpp\" 2\nint main(){return leaf<int>()!=1;}",
      "would-remove",false,false,true,"/*leaf*/");
    test("system concrete instantiation still seeds arbitrary user template",unresolvedLeaf+
      "\n# 1 \"system.hpp\" 1 3\n"
      "template<class T>void callback(){leaf<T>();}void library(){callback<int>();}"
      "\n# 1 \"original.hpp\" 2\nint main(){return leaf<int>()!=1;}",
      "system instantiation via leaf",false,false,true,"/*leaf*/");
    const std::string dormantBox = "template<class T>struct Box{int f(){/*box*/if constexpr(true)return 1;else return 2;}};\n";
    const std::string systemBox = systemCallback.substr(0,systemCallback.find("int main"))+"int main(){return Box<int>{}.f()!=1;}";
    for (const auto* body : {"if constexpr(false)(void)Box<T>();", "if constexpr(false){Box<T>* p=nullptr;(void)p;}"})
      test(std::string("dormant dependent construction/type ")+body,dormantBox+"template<class T>void callback(){"+body+"}"+systemBox,"system instantiation via callback original.hpp:2",false,false,true,"/*box*/");
    test("dormant dependent member type",dormantBox+"template<class T>void callback(){if constexpr(false){typename T::Box* p=nullptr;(void)p;}}"+systemBox,"system instantiation via callback original.hpp:2",false,false,true,"/*box*/");
    test("dormant default type template argument",dormantBox+"template<class T,class U=Box<T>>void callback(){}"+systemBox,"system instantiation via callback original.hpp:2",false,false,true,"/*box*/");
    test("dormant default template template argument",dormantBox+"template<class T,template<class>class U=Box>void callback(){}"+systemBox,"system instantiation via callback original.hpp:2",false,false,true,"/*box*/");
    test("dormant default alias template argument",dormantBox+"template<class T>using Alias=Box<T>;template<class T,class U=Alias<T>>void callback(){}"+systemBox,"system instantiation via callback original.hpp:2",false,false,true,"/*box*/");
    test("dependent system template argument","#include <vector>\n"+dormantBox+"template<class T>void unused(){using V=std::vector<Box<T>>;}int main(){return Box<int>{}.f()!=1;}","system instantiation via Box::f original.hpp:2",false,false,true,"/*box*/");
    const std::string dormantAlgorithm = dormantLeaf+"template<class T>void callback(){if constexpr(!std::is_same_v<T,int>)leaf<T>();}\n#include <algorithm>\nstruct Functor{void operator()(int)const{callback<int>();}};int main(){int xs[]={1,2};std::for_each(xs,xs+2,Functor{});return leaf<int>()!=1;}";
    test("instantiated non-template callback reached by algorithm",dormantAlgorithm,"would-remove",true,false,true,"/*leaf*/");
    const std::string reduce = "#include <numeric>\n#include <type_traits>\nstruct Acc{int n;};int number(int n){return n;}int number(Acc a){return a.n;}\nnamespace Detail{template<class L,class R>Acc combine(L l,R r){/*combine*/if constexpr(std::is_pointer_v<L>)return {*l+*r};else return {number(l)+number(r)};}}\ntemplate<class Tag>struct Op{Acc operator()(Acc l,int r)const{return {l.n+r};}template<class L,class R>Acc operator()(L l,R r)const{return Detail::combine(l,r);}};\nint main(){auto a=Op<void>{}(Acc{1},Acc{2});int xs[]={1,2,3,4};auto b=std::reduce(xs,xs+4,Acc{0},Op<void>{});return a.n!=3||b.n!=10;}";
    test("reduce dormant member template",reduce,"system instantiation via Op::operator()",false,false,true,"/*combine*/");
    test("iterator R closure over postfix return type",
      "#include <algorithm>\n#include <iterator>\ntemplate<bool B>struct Post{int* p;int& operator*()const{/*post*/if constexpr(B)return *p;else return *p;}};"
      "struct It{using value_type=int;using difference_type=long;using pointer=int*;using reference=int&;using iterator_category=std::input_iterator_tag;int* p;"
      "int& operator*()const{return Post<true>{p}.operator*();}It& operator++(){++p;return *this;}Post<false> operator++(int){return {p++};}"
      "bool operator==(It b)const{return p==b.p;}bool operator!=(It b)const{return p!=b.p;}};"
      "int main(){int a[]={1,2},b[2];std::copy(It{a},It{a+2},b);}","system instantiation via Post::operator*",false,false,true,"/*post*/");
    test("virtual class template member explicit instantiation",
      "template<bool B>struct V{virtual void f(){if constexpr(B){}else{}}};template void V<true>::f();V<false>* formed;int main(){return sizeof(V<false>)==0;}","virtual member");
    test("sort instantiated non-generic lambda helper",
      "#include <algorithm>\n#include <type_traits>\ntemplate<class T>bool helper(int x,int y){/*helper*/if constexpr(std::is_integral_v<T>)return x<y;else return false;}"
      "int main(){int a[]={2,1};std::sort(a,a+2,[](int x,int y){return helper<int>(x,y);});}","would-remove",false,false,true,"/*helper*/");
    test("vector dormant move despite instantiated copy",
      "#include <vector>\ntemplate<bool B>int helper(){/*helper*/if constexpr(B)return 1;else return 0;}"
      "template<bool B>struct Box{Box(){}Box(const Box&){}Box(Box&&){helper<B>();}};"
      "int main(){Box<true> a;Box<true> b(a);std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation via Box::Box",false,false,true,"/*helper*/");
    test("user specialization of system hash",
      "#include <functional>\ntemplate<bool B>unsigned helper(){/*helper*/if constexpr(B)return 1;else return 0;}struct UserT{};"
      "template<>struct std::hash<UserT>{unsigned operator()(UserT)const{return helper<true>();}};int main(){return helper<true>()!=1;}","system instantiation via std::hash",false,false,true,"/*helper*/");
    test("system hash dormant member of templated specialization",
      "#include <functional>\ntemplate<bool B>unsigned helper(){/*helper*/if constexpr(B)return 1;else return 0;}template<bool B>struct UserT{};"
      "template<bool B>struct std::hash<UserT<B>>{unsigned operator()(UserT<B>)const{return helper<B>();}};int main(){std::hash<UserT<true>> h;return helper<true>()!=1;}","system instantiation via std::hash",false,false,true,"/*helper*/");
    test("system type sizeof template argument",
      "#include <string>\ntemplate<unsigned long N>int f(){if constexpr(N>0)return 0;else return 1;}int main(){return f<sizeof(std::string)>();}","not portable");
    const std::string s2Leaf = "#include <vector>\ntemplate<bool B>int helper(){/*helper*/if constexpr(B)return 1;else return 0;}";
    test("R dormant default member initializer",s2Leaf+
      "template<bool B>struct Box{int n=helper<B>();};int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation",false,false,true,"/*helper*/");
    test("R dormant static initializer",s2Leaf+
      "template<bool B>struct Box{inline static int n=helper<B>();};int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation",false,false,true,"/*helper*/");
    test("R dormant default argument of instantiated member",s2Leaf+
      "template<bool B>struct Box{void f(int n=helper<B>()){}};int main(){Box<true> b;b.f(0);std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation",false,false,true,"/*helper*/");
    test("R hidden friend template",s2Leaf+
      "template<bool B>struct Box{template<class T>friend int swap(Box,T){return helper<B>();}};int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation",false,false,true,"/*helper*/");
    test("R ADL namespace function template",s2Leaf+
      "namespace N{struct Tag{};template<class T>int swap(Tag,T){return helper<true>();}}int main(){std::vector<N::Tag> v;return helper<true>()!=1;}","system instantiation via N::swap",false,false,true,"/*helper*/");
    for (const auto* parameters : {"", "T* =nullptr"})
      test(std::string("R namespace helper is not an A6 hook ")+parameters,
        "#include <vector>\nnamespace N{struct Tag{};template<class T>int helper("+std::string(parameters)+
        "){/*helper*/if constexpr(true)return 1;else return 0;}}"
        "int main(){std::vector<N::Tag> v;return N::helper<int>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("R namespace A6 swap reaches helper",s2Leaf+
      "namespace N{struct Tag{};template<class T>void swap(Tag&,T&){helper<true>();}}"
      "int main(){std::vector<N::Tag> v;return helper<true>()!=1;}",
      "system instantiation via N::swap",false,false,true,"/*helper*/");
    test("R member template with arbitrary name stays a seed",s2Leaf+
      "struct Box{template<class T>int init(){return helper<true>();}};"
      "int main(){std::vector<Box> v;return helper<true>()!=1;}",
      "system instantiation via Box::init",false,false,true,"/*helper*/");
    const std::string traitUser =
      "struct U{U(int=0){}void operator()(){}template<class T>int arm(){/*trait-arm*/"
      "if constexpr(true)return 1;else return 0;}};";
    for (const auto* use : {"static_assert(std::is_class_v<U>);", "static_assert(std::is_class<U>::value);",
         "using A=std::conditional_t<true,U,int>;", "using A=std::conditional_t<false,int,U>;",
         "using A=std::enable_if_t<true,U>;", "using A=std::type_identity_t<U>;",
         "using A=std::remove_reference_t<U&>;", "using A=std::remove_cv_t<const U>;",
         "using A=std::decay_t<U&>;", "using A=std::remove_cvref_t<const U&>;",
         "static_assert(std::same_as<U,U>);", "static_assert(std::derived_from<U,U>);",
         "static_assert(!std::integral<U>);", "static_assert(!std::signed_integral<U>);",
         "static_assert(!std::unsigned_integral<U>);", "static_assert(!std::floating_point<U>);"})
      test(std::string("opaque standard trait ")+use,"#include <type_traits>\n#include <concepts>\n"+
        traitUser+use+"int main(){return U{}.arm<int>()!=1;}","would-remove",false,false,true,"/*trait-arm*/");
    for (const auto* use : {"static_assert(std::constructible_from<U,int>);",
         "static_assert(std::is_invocable_v<U&>);", "static_assert(std::invocable<U&>);",
         "static_assert(std::is_nothrow_destructible_v<U>);",
         "static_assert(std::is_class_v<U> && std::is_invocable_v<U&>);"})
      test(std::string("operation standard trait ")+use,"#include <type_traits>\n#include <concepts>\n"+
        traitUser+use+"int main(){return U{}.arm<int>()!=1;}","system instantiation via U::arm",false,false,true,"/*trait-arm*/");
    test("opaque trait object in a system container","#include <vector>\n#include <type_traits>\n"+
      traitUser+"int main(){std::vector<std::is_class<U>> v;return U{}.arm<int>()!=1;}",
      "would-remove",false,false,true,"/*trait-arm*/");
    test("opaque alias result exposed to a system container","#include <vector>\n#include <type_traits>\n"+
      traitUser+"int main(){std::vector<std::conditional_t<true,U,int>> v;return U{}.arm<int>()!=1;}",
      "system instantiation via U::arm",false,false,true,"/*trait-arm*/");
    test("opaque arithmetic trait with an unrelated operation","#include <vector>\n#include <concepts>\n"+
      traitUser+"static_assert(!std::integral<U> && !std::is_invocable_v<int>);"
      "int main(){std::vector<int> v;return U{}.arm<int>()!=1;}",
      "would-remove",false,false,true,"/*trait-arm*/");
    // These instantiated helpers are namespace siblings of the standard trait.
    // A lexical-context test (or only checking the helper's own name) misses
    // their opaque origin. One helper is shared with an operation-testing trait.
    try {
      TraceEnvironment environment;
      { std::ofstream f(work.path / "opaque-system.hpp"); f <<
        "namespace std{namespace __detail{template<class T>constexpr bool __or_fn(){return __is_class(T);}}"
        "template<class T>struct __and_{using type=__and_;static constexpr bool value=__detail::__or_fn<T>();};"
        "template<class T>using __alias=typename __and_<T>::type;"
        "template<class T>inline constexpr bool is_class_v=__alias<T>::value;"
        "template<class T>inline constexpr bool is_invocable_v=__alias<T>::value;"
        "namespace nested{template<class T>struct is_class{};}"
        "inline namespace abi{template<class T>struct type_identity{using type=T;};}}\n"
        "namespace other{template<class T>struct is_class{};}\n"; }
      for (const auto& [use,expected] : std::vector<std::pair<std::string,std::string>>{
           {"static_assert(std::is_class_v<U>);","would-remove"},
           {"static_assert(std::is_class_v<U> && !std::is_invocable_v<int>);","would-remove"},
           {"static_assert(!std::is_invocable_v<int> && std::is_class_v<U>);","would-remove"},
           {"static_assert(std::is_class_v<U> && std::is_invocable_v<U>);","system instantiation"},
           {"using A=std::abi::type_identity<U>;","would-remove"},
           {"using A=std::nested::is_class<U>;","system instantiation"},
           {"using A=other::is_class<U>;","system instantiation"}}) {
        auto model = input(traitUser+"\n#include <opaque-system.hpp>\n"+use+
          "int main(){return U{}.arm<int>()!=1;}");
        model.parseArgv.insert(model.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
        TraceEnvironment::set(nullptr);
        const auto plain = take(extractPruning(model,options));
        TraceEnvironment::set("1");
        auto traced = take(extractPruning(model,options));
        const bool opaque = expected == "would-remove";
        if (plain.constexprArms.size() != 1 || plain.constexprArms[0].wouldRemove != opaque ||
            (!opaque && plain.constexprArms[0].reason.find(expected) == std::string::npos))
          throw Error{"helper evaluation decision: "+use};
        const auto report = take(renderPruningReport(traced,take(computeRetention(traced))));
        if ((report.find("class=\"U\"") == report.npos) != opaque ||
            (report.find("seed \"U::arm") == report.npos) != opaque)
          throw Error{"helper evaluation R/seed trace: "+use+"\n"+report};
        traced.discardedArmsTrace.clear();
        if (take(serializePruningModel(traced)) != take(serializePruningModel(plain)))
          throw Error{"opaque tracing changed analysis"};
        auto disabled = model; disabled.assumeDiscardedArms = false;
        disabled = take(extractPruning(disabled,options));
        auto rendered = [&](const PruningModel& m) {
          const auto retention = take(computeRetention(m));
          return take(renderSource(m,retention.disabledReasons.empty() ? &retention : nullptr)).provenance.text;
        };
        if (rendered(traced) != rendered(plain) || take(renderSource(plain,nullptr)).provenance.text != take(renderSource(disabled,nullptr)).provenance.text)
          throw Error{"opaque analysis changed output bytes"};
        ++passed; std::cout << "PASS opaque helper graph/trace/bytes " << use << '\n';
      }
    } catch (const Error& e) { ++failed; std::cerr << "FAIL opaque helper graph: " << e.message << '\n'; }
    test("R arbitrary hidden friend template is not an A6 hook",s2Leaf+
      "template<bool B>struct Box{template<class T>friend int invoke(Box,T){return helper<B>();}};"
      "int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("R arbitrary hidden friend is not an A6 hook",s2Leaf+
      "template<bool B>struct Box{friend int invoke(Box){return helper<B>();}};"
      "int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("associated arbitrary hidden friend template is not an A6 hook",s2Leaf+
      "template<bool B>struct Associated{template<class T>friend int invoke(Associated,T){return helper<B>();}};template<class T>struct Node{};"
      "int main(){std::vector<Node<Associated<true>>> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("enclosing arbitrary hidden friend is not an A6 hook",s2Leaf+
      "template<bool B>struct Outer{struct Node{};friend int invoke(Node){return helper<B>();}};"
      "int main(){std::vector<Outer<true>::Node> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    for (const auto* member : {"void f(int value){}", "int value=0;", ""})
      test(std::string("system dependent value/init does not expose user class ")+member,
        "#include <type_traits>\n#include <ostream>\ntemplate<class T>struct User{"+std::string(member)+
        "template<class U>int init(){/*init*/if constexpr(true)return 1;else return 0;}};"
        "int main(){return User<int>{}.init<int>()!=1;}","would-remove",false,false,true,"/*init*/");
    test("R closure does not instantiate incomplete associated class",
      "#include <vector>\ntemplate<bool B>struct Poison{static_assert(B);};template<class T>struct Holder{};"
      "template<bool B>int helper(){/*helper*/if constexpr(B)return 0;else return 1;}"
      "int main(){Holder<Poison<false>> h;std::vector<Holder<Poison<false>>> v;return helper<true>();}","would-remove",false,false,true,"/*helper*/");
    test("enclosing ADL class hidden friend seeds helper",s2Leaf+
      "template<bool B>struct Outer{struct Node{};static int run(){return helper<B>();}friend bool operator==(Node,Node){return run()!=0;}};"
      "int main(){std::vector<Outer<true>::Node> v;return helper<true>()!=1;}","system instantiation via operator==",false,false,true,"/*helper*/");
    test("enclosing class members stay outside R",s2Leaf+
      "template<bool B>struct Outer{struct Node{};static int run(){return helper<B>();}};"
      "int main(){std::vector<Outer<true>::Node> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("ADL type argument members stay outside R",s2Leaf+
      "template<bool B>struct Associated{static int run(){return helper<B>();}};template<class T>struct Node{};"
      "int main(){std::vector<Node<Associated<true>>> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("ADL type argument hidden friend template seeds helper",s2Leaf+
      "template<bool B>struct Associated{template<class T>friend int swap(Associated,T){return helper<B>();}};template<class T>struct Node{};"
      "int main(){std::vector<Node<Associated<true>>> v;return helper<true>()!=1;}","system instantiation via swap",false,false,true,"/*helper*/");
    for (bool memberTemplate : {false,true})
      test(memberTemplate ? "R base member template" : "R base uninstantiated member",s2Leaf+
        "template<bool B>struct Base{"+(memberTemplate ? std::string("template<class T>") : std::string{})+
        "int operator()(){return helper<B>();}};template<bool B>struct Node:Base<B>{};"
        "int main(){std::vector<Node<true>> v;return helper<true>()!=1;}","system instantiation via Base::operator()",false,false,true,"/*helper*/");
    test("completed member cutoff preserves unused default argument",
      "#include <functional>\nstruct Tag{};template<class T>int deferred_default(){/*default*/if constexpr(true)return 1;else return 0;}"
      "template<class T>struct Fixed{static void f(int x=deferred_default<T>()){(void)x;}};"
      "struct Functor{template<class T>void operator()(T)const{Fixed<Tag>::f(7);}};"
      "int main(){Fixed<Tag>::f(7);std::invoke(Functor{},0);return deferred_default<Tag>()!=1;}",
      "system instantiation via Functor::operator()",false,false,true,"/*default*/");
    test("completed member body stops helper edge",s2Leaf+
      "struct Tag{};template<class T>struct Fixed{static int f(){return helper<true>();}};"
      "struct Functor{template<class T>int operator()(T)const{return Fixed<Tag>::f();}};"
      "int main(){Fixed<Tag>::f();std::vector<Functor> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("attached member pattern is not a completed definition",s2Leaf+
      "struct Tag{};template<class T>struct Fixed{static int f(){return helper<true>();}};"
      "struct Functor{template<class T>int operator()(T)const{return Fixed<Tag>::f();}};"
      "int main(){std::vector<Functor> v;return helper<true>()!=1;}","system instantiation",false,false,true,"/*helper*/");
    test("completed non-template free function cutoff",s2Leaf+
      "int fixed(){return helper<true>();}struct Functor{template<class T>int operator()(T)const{return fixed();}};"
      "int main(){std::vector<Functor> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("completed enclosing ADL friend is not a body seed",s2Leaf+
      "template<bool B>struct Outer{struct Node{};friend bool operator==(Node,Node){return helper<B>()!=0;}};"
      "int main(){Outer<true>::Node n;bool same=n==n;std::vector<Outer<true>::Node> v;return !same;}","would-remove",false,false,true,"/*helper*/");
    // A dormant hidden friend forwarding through C<args>::read reaches only
    // the members of C's specializations (and their bases), not every
    // unrelated user declaration spelled `read` (atl mod_int / io::reader).
    const std::string streamFriend = "template<bool B>struct Box{friend int operator>>(int,Box&b){return D::Stream<Box>::read(b);}};";
    test("qualified dependent name does not reach unrelated same-named member",s2Leaf+
      "namespace D{template<class M>struct Stream{static int read(M&){return 0;}};}"
      "struct Reader{template<class T>static int read(T&){return helper<true>();}};"+streamFriend+
      "int main(){Box<true> x;Reader::read(x);std::vector<Box<true>> v;return helper<true>()!=1;}","would-remove",false,false,true,"/*helper*/");
    test("qualified dependent name reaches its own member",s2Leaf+
      "namespace D{template<class M>struct Stream{static int read(M&){return helper<true>();}};}"+streamFriend+
      "int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation via operator>>",false,false,true,"/*helper*/");
    test("qualified dependent name reaches a later partial specialization",s2Leaf+
      "namespace D{template<class M>struct Stream{static int read(M&){return 0;}};}"+streamFriend+
      "namespace D{template<bool B>struct Stream<Box<B>>{static int read(Box<B>&){return helper<B>();}};}"
      "int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation via operator>>",false,false,true,"/*helper*/");
    test("qualified dependent name reaches a base member",s2Leaf+
      "struct Reader{template<class T>static int read(T&){return helper<true>();}};"
      "namespace D{template<class M>struct Stream:Reader{};}"+streamFriend+
      "int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation via operator>>",false,false,true,"/*helper*/");
    test("qualified dependent name reaches a dependent base member",s2Leaf+
      "struct Reader{template<class T>static int read(T&){return helper<true>();}};"
      "namespace D{template<class M,class Base=Reader>struct Stream:Base{};}"+streamFriend+
      "int main(){std::vector<Box<true>> v;return helper<true>()!=1;}","system instantiation via operator>>",false,false,true,"/*helper*/");
    const std::string cutoffSpec =
      "#include <vector>\nstruct Tag{};template<class T>constexpr bool deferred(){/*deferred*/if constexpr(true)return true;else return false;}";
    for (const auto* specification : {"noexcept(deferred<T>())", "requires(deferred<T>())"}) {
      const bool constraint = std::string_view(specification).starts_with("requires");
      const auto member = constraint ? std::string("static void f() requires(deferred<T>()){}") :
        std::string("static void f() noexcept(deferred<T>()){}");
      test(std::string("completed body preserves ")+specification,cutoffSpec+
        "template<class T>struct Fixed{"+member+"};struct Functor{template<class T>void operator()(T)const{Fixed<Tag>::f();}};"
        "int main(){Fixed<Tag>::f();std::vector<Functor> v;return !deferred<Tag>();}",
        "system instantiation via Functor::operator()",false,false,true,"/*deferred*/");
    }
    for (const auto* initializer : {"int value=deferred<T>();", "inline static int value=deferred<T>();"})
      test(std::string("completed body preserves initializer ")+initializer,cutoffSpec+
        "template<class T>struct Fixed{"+initializer+"static void f(){}};"
        "struct Functor{template<class T>void operator()(T)const{Fixed<Tag>::f();}};"
        "int main(){Fixed<Tag>::f();std::vector<Functor> v;return !deferred<Tag>();}",
        "system instantiation",false,false,true,"/*deferred*/");
    test("dependent member reference does not cut off",s2Leaf+
      "template<bool B>struct Fixed{static int f(){return helper<B>();}};"
      "template<bool B>struct Functor{template<class T>int operator()(T)const{return Fixed<B>::f();}};"
      "int main(){Fixed<true>::f();std::vector<Functor<true>> v;return helper<true>()!=1;}","system instantiation",false,false,true,"/*helper*/");
    test("invoke completed non-generic lambda in function template",
      "#include <functional>\ntemplate<class T>int helper(){/*helper*/if constexpr(true)return 1;else return 0;}"
      "template<class T>int run(){return std::invoke([]{return helper<int>();});}int main(){return run<int>()!=1;}",
      "would-remove",false,false,true,"/*helper*/");
    test("algorithm completed non-generic lambda in function template",
      "#include <algorithm>\ntemplate<class T>bool helper(int x,int y){/*helper*/if constexpr(true)return x<y;else return false;}"
      "template<class T>void run(){int a[]={2,1};std::sort(a,a+2,[](int x,int y){return helper<int>(x,y);});}int main(){run<int>();}",
      "would-remove",false,false,true,"/*helper*/");
    const std::string bfs = "template<bool B>int leaf(){/*leaf*/if constexpr(B)return 1;else return 2;}\nnamespace N{template<class T>void first(){leaf<true>();}template<class T>void second(){leaf<true>();}}\n# 1 \"system.hpp\" 1 3\nvoid system_use(){N::first<int>();N::second<int>();}\n# 1 \"original.hpp\" 2\nint main(){return leaf<true>()!=1;}";
    test("system seed first in BFS order",bfs,"system instantiation via N::first original.hpp:2",false,false,true,"/*leaf*/");
    test("system seed shortest path",bfs.substr(0,bfs.find("# 1"))+"template<class T>void indirect(){N::first<T>();}\n# 1 \"system.hpp\" 1 3\nvoid system_use(){indirect<int>();N::second<int>();}\n# 1 \"original.hpp\" 2\nint main(){return leaf<true>()!=1;}","system instantiation via N::second original.hpp:2",false,false,true,"/*leaf*/");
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
    // Typedef resolution and identity operands (2026-12-05,
    // reviews/2026-12-05-typedef-identity.md): reader-like dispatch.
    const std::string reader = "#include <cstdint>\n#include <string>\n#include <type_traits>\n#include <concepts>\n"
      "struct M{};template<class U,U V>struct Mod{};\n"
      "template<class T>int read_one(){/*b*/if constexpr(std::is_same_v<T,bool>)return 1;else /*c*/if constexpr(std::is_same_v<T,char>)return 2;"
      "else /*s*/if constexpr(std::is_same_v<T,std::string>)return 3;else return 4;}\n";
    test("identity: char operand",reader+"int main(){return read_one<M>()!=4;}","would-remove",false,false,true,"/*c*/");
    test("identity: string operand",reader+"int main(){return read_one<M>()!=4;}","would-remove",false,false,true,"/*s*/");
    test("identity: char and string instances",reader+"int main(){return read_one<char>()+read_one<std::string>()!=5;}","would-remove",false,false,true,"/*b*/");
    test("identity: uint32_t argument target equal",reader+"int main(){return read_one<Mod<std::uint32_t,998244353>>()!=4;}","would-remove",true,false,true,"/*b*/");
    test("identity: uint32_t argument strict",reader+"int main(){return read_one<Mod<std::uint32_t,998244353>>()!=4;}","builtin integer identity",false,false,true,"/*b*/");
    test("identity: uint32_t instance target equal",reader+"int main(){return read_one<std::uint32_t>()!=4;}","would-remove",true,false,true,"/*s*/");
    test("identity: deduced char source","#include <type_traits>\nstruct M{};template<class T>int g(T){if constexpr(std::is_same_v<T,M>)return 0;else return 1;}int main(){char c=0;return g(c)!=1;}","would-remove");
    test("identity: same_as char","#include <concepts>\nstruct M{};template<class T>int f(){if constexpr(std::same_as<T,char>)return 0;else return 1;}int main(){return f<M>()!=1;}","would-remove");
    test("identity: user template over char","#include <type_traits>\ntemplate<class U>struct S{};template<class T>int f(){if constexpr(std::is_same_v<T,S<signed char>>)return 0;else return 1;}int main(){return f<S<char>>()!=1;}","builtin integer identity");
    test("identity: user template over char target equal","#include <type_traits>\ntemplate<class U>struct S{};template<class T>int f(){if constexpr(std::is_same_v<T,S<signed char>>)return 0;else return 1;}int main(){return f<S<char>>()!=1;}","would-remove",true);
    test("identity: uint8_t strict","#include <cstdint>\n#include <type_traits>\nint main(){if constexpr(std::is_same_v<std::uint8_t,unsigned char>)return 0;else return 1;}","library typedef uint8_t");
    test("identity: uint8_t target equal","#include <cstdint>\n#include <type_traits>\nint main(){if constexpr(std::is_same_v<std::uint8_t,unsigned char>)return 0;else return 1;}","would-remove",true);
    test("identity: uint16_t global typedef target equal","#include <stdint.h>\n#include <type_traits>\nint main(){if constexpr(std::is_same_v<uint16_t,unsigned short>)return 0;else return 1;}","would-remove",true);
    // Library typedefs from a real -isystem header (line markers keep the
    // main file, so they would stay user declarations).
    auto systemTypedef = [&](const std::string& name, const std::string& header, const std::string& text, const std::string& expected) {
      try {
        { std::ofstream f(work.path / "typedef-system.hpp"); f << header; }
        auto m = input("#include <typedef-system.hpp>\n" + text,true);
        m.parseArgv.insert(m.parseArgv.begin(),{"-isystem",pathToUtf8(work.path)});
        m = take(extractPruning(m,options));
        bool ok = false;
        for (const auto& arm : m.constexprArms) ok |= !arm.wouldRemove && arm.reason.find(expected) != arm.reason.npos;
        if (!ok) {
          std::cerr << "FAIL " << name << ": expected " << expected << '\n';
          for (const auto& arm : m.constexprArms) std::cerr << "  " << arm.reason << '\n';
          ++failed;
        } else { ++passed; std::cout << "PASS " << name << '\n'; }
      } catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    systemTypedef("identity: typedef in another library namespace","namespace lib{typedef unsigned uint32_t;}\n",
      "#include <type_traits>\nint main(){if constexpr(std::is_same_v<lib::uint32_t,unsigned>)return 0;else return 1;}","library typedef uint32_t");
    systemTypedef("identity: global typedef not the predefined type","typedef unsigned long uint16_t;\n",
      "#include <type_traits>\nint main(){if constexpr(std::is_same_v<uint16_t,unsigned long>)return 0;else return 1;}","library typedef uint16_t");
    // Codex review of bfd8c31: a vendor -isystem header defining a global
    // uint32_t per compiler is not the standard typedef.
    systemTypedef("identity: vendor uint32_t per compiler","#ifdef __clang__\nusing uint32_t = unsigned int;\n#else\nusing uint32_t = unsigned long;\n#endif\n",
      "#include <type_traits>\nint main(){if constexpr(std::is_same_v<uint32_t,unsigned int>)return 1;else return 0;}","library typedef uint32_t");
    systemTypedef("identity: vendor std uint32_t","namespace std{using uint32_t = unsigned int;}\n",
      "#include <type_traits>\nint main(){if constexpr(std::is_same_v<std::uint32_t,unsigned int>)return 1;else return 0;}","library typedef uint32_t");
    systemTypedef("identity: vendor uint8_t category","typedef unsigned char uint8_t;\n",
      "#include <type_traits>\nint main(){if constexpr(std::is_signed_v<uint8_t>)return 1;else return 0;}","library typedef uint8_t");
    // Codex review of ec1db66: provenance is the search entry that found the
    // header, real paths under command roots are rejected, and command roots
    // overlapping a compiler directory disable the shortcut. `inc` stands in
    // for a compiler system directory.
    const std::string vendorHeader = "#ifdef __clang__\nusing uint32_t = unsigned int;\n#else\nusing uint32_t = unsigned long;\n#endif\n";
    const std::string vendorUse = "#include <type_traits>\n#include <cstdint>\nint main(){if constexpr(std::is_same_v<uint32_t,unsigned int>)return 1;else return 0;}";
    int provenanceCase = 0;
    auto provenance = [&](const std::string& name, const std::function<void(PruningModel&,const std::filesystem::path&)>& setup, const std::string& expected) {
      try {
        const auto root = work.path / ("provenance-" + std::to_string(++provenanceCase));
        std::filesystem::create_directories(root / "inc");
        auto m = input(vendorUse,true);
        setup(m,root);
        m = take(extractPruning(m,options));
        bool ok = false;
        for (const auto& arm : m.constexprArms)
          ok |= expected == "would-remove" ? arm.wouldRemove : (!arm.wouldRemove && arm.reason.find(expected) != arm.reason.npos);
        if (!ok) {
          std::cerr << "FAIL " << name << ": expected " << expected << '\n';
          for (const auto& arm : m.constexprArms) std::cerr << "  " << arm.reason << '\n';
          ++failed;
        } else { ++passed; std::cout << "PASS " << name << '\n'; }
      } catch (const std::exception& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.what() << '\n'; }
      catch (const Error& e) { ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    auto write = [](const std::filesystem::path& p, const std::string& text) { std::filesystem::create_directories(p.parent_path()); std::ofstream(p) << text; };
    auto searchFirst = [](PruningModel& m, const std::filesystem::path& dir) { m.parseArgv.insert(m.parseArgv.begin(),{"-isystem",pathToUtf8(dir)}); };
    provenance("provenance: header in a compiler directory (control)",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "inc/cstdint",vendorHeader); searchFirst(m,root / "inc"); m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc"));
    },"would-remove");
    provenance("provenance: nested vendor directory",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "inc/vendor/cstdint",vendorHeader); searchFirst(m,root / "inc/vendor");
      m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc")); m.commandIncludeRoots.push_back(pathToUtf8(root / "inc/vendor"));
    },"library typedef uint32_t");
    provenance("provenance: nested vendor directory found by its own entry",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "inc/vendor/cstdint",vendorHeader); searchFirst(m,root / "inc/vendor"); m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc"));
    },"library typedef uint32_t");
    provenance("provenance: symlink into a vendor root",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "vendor/cstdint",vendorHeader); std::filesystem::create_symlink("../vendor/cstdint",root / "inc/cstdint");
      searchFirst(m,root / "inc"); m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc")); m.commandIncludeRoots.push_back(pathToUtf8(root / "vendor"));
    },"library typedef uint32_t");
    provenance("provenance: symlinked command root alias",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "inc/cstdint",vendorHeader); std::filesystem::create_directory_symlink("inc",root / "alias");
      searchFirst(m,root / "inc"); m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc")); m.commandIncludeRoots.push_back(pathToUtf8(root / "alias"));
    },"library typedef uint32_t");
    provenance("provenance: command root ancestor of a compiler directory",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "inc/cstdint",vendorHeader); searchFirst(m,root / "inc");
      m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc")); m.commandIncludeRoots.push_back(pathToUtf8(root));
    },"library typedef uint32_t");
    provenance("provenance: unmodelled include option",[&](PruningModel& m, const std::filesystem::path& root) {
      write(root / "inc/cstdint",vendorHeader); searchFirst(m,root / "inc");
      m.compilerSystemDirectories.push_back(pathToUtf8(root / "inc")); m.standardProvenanceRefused = true;
    },"library typedef uint32_t");
    // Codex review of ee2ea78: the shortcut needs every command argument on a
    // positive allowlist, no response file and no search-path environment;
    // otherwise no compiler directory is recorded and every arm is kept.
    { std::ofstream(work.path / "flags.rsp") << "-std=gnu++20\n"; }
    const auto vendor = pathToUtf8(work.path / "vendor");
    std::filesystem::create_directories(work.path / "empty-root");
    std::filesystem::create_directories(work.path / "vendor/include");
    { std::ofstream(work.path / "vendor/cstdint") << vendorHeader; std::ofstream(work.path / "vendor/include/cstdint") << vendorHeader; }
    // expectRefused: the run refuses the shortcut (no compiler directory);
    // a vendor directory never becomes a compiler directory, and its fake
    // <cstdint> (searched first when `searchVendor`) never qualifies.
    auto commandCase = [&](const std::string& name, std::vector<std::string> argv, bool refusedExpected, const char* environment = nullptr,
                           bool searchVendor = false, std::optional<bool> replacedOverride = std::nullopt) {
      std::optional<std::string> saved;
      if (environment) if (const char* v = std::getenv(environment)) saved = v;
      auto restore = [&] {
        if (!environment) return;
#ifndef _WIN32
        if (saved) setenv(environment,saved->c_str(),1); else unsetenv(environment);
#endif
      };
      try {
#ifndef _WIN32
        if (environment) setenv(environment,pathToUtf8(work.path / "vendor").c_str(),1);
#endif
        auto command = parseCompileCommand(argv,work.path);
        if (!command.ok()) {
          restore();
          if (refusedExpected) { ++passed; std::cout << "PASS " << name << " (command rejected)\n"; }
          else { ++failed; std::cerr << "FAIL " << name << ": " << command.error().message << '\n'; }
          return;
        }
        auto probe = probeConfiguration(command.value(),name,po);
        if (!probe.ok()) {
          restore();
          if (refusedExpected) { ++passed; std::cout << "PASS " << name << " (compiler rejected the command)\n"; }
          else { ++failed; std::cerr << "FAIL " << name << ": " << probe.error().message << '\n'; }
          return;
        }
        auto probed = std::move(probe.value());
        auto m = input(vendorUse,true,false,&probed);
        restore();
        const bool refused = m.standardProvenanceRefused && m.compilerSystemDirectories.empty();
        for (const auto& dir : m.compilerSystemDirectories)
          if (std::error_code ec; std::filesystem::equivalent(pathFromUtf8(dir),work.path / "vendor",ec) || dir.find("vendor") != dir.npos)
            throw Error{"command root recorded as a compiler directory: " + dir};
        if (searchVendor) m.parseArgv.insert(m.parseArgv.begin(),{"-isystem",vendor});
        m = take(extractPruning(m,options));
        bool replaced = false;
        for (const auto& arm : m.constexprArms) replaced |= arm.wouldRemove;
        if (refused == refusedExpected && replaced == replacedOverride.value_or(!refusedExpected && !searchVendor)) { ++passed; std::cout << "PASS " << name << '\n'; }
        else {
          ++failed; std::cerr << "FAIL " << name << ": refused=" << refused << " replaced=" << replaced << '\n';
          for (const auto& arm : m.constexprArms) std::cerr << "  " << arm.reason << '\n';
          for (const auto& r : m.disabledReasons) std::cerr << "  " << r << '\n';
        }
      } catch (const Error& e) { restore(); ++failed; std::cerr << "FAIL " << name << ": " << e.message << '\n'; }
    };
    commandCase("allowlist: plain command (control)",{"g++","-std=gnu++20","-O2","-Wall","-DLOCAL","empty.cpp"},false);
    commandCase("allowlist: -B vendor prefix",{"g++","-std=gnu++20","-B" + vendor + "/","empty.cpp"},true);
    commandCase("allowlist: response file",{"g++","@flags.rsp","empty.cpp"},true);
    commandCase("allowlist: -nostdinc++ with a vendor directory",{"g++","-std=gnu++20","-nostdinc++","-isystem",vendor,"empty.cpp"},true);
    commandCase("allowlist: -I root with a fake cstdint",{"g++","-std=gnu++20","-I",vendor,"empty.cpp"},false,nullptr,true);
    commandCase("allowlist: -isystem root with a fake cstdint",{"g++","-std=gnu++20","-isystem",vendor,"empty.cpp"},false,nullptr,true);
    commandCase("allowlist: -isystem root without the fake header",{"g++","-std=gnu++20","-isystem",pathToUtf8(work.path / "empty-root"),"empty.cpp"},false);
    commandCase("allowlist: sysroot-prefixed -I",{"g++","-std=gnu++20","-I=/vendor","empty.cpp"},true);
    commandCase("allowlist: -stdlib",{"g++","-std=gnu++20","-stdlib=libc++","empty.cpp"},true);
    commandCase("allowlist: -m64",{"g++","-std=gnu++20","-m64","empty.cpp"},true);
    // Codex review of e85e3e0: the embedded resource directory as a command
    // root (a fake <cstdint> there cannot be created in the test VM, so the
    // overlap rule alone must refuse: the real <cstdint> arm is kept too).
    const auto resourceInclude = std::string(pruningResourceDirectory) + "/include";
    commandCase("provenance: -isystem the resource directory",{"g++","-std=gnu++20","-isystem",resourceInclude,"empty.cpp"},false,nullptr,false,false);
    commandCase("provenance: -I the resource directory",{"g++","-std=gnu++20","-I",resourceInclude,"empty.cpp"},false,nullptr,false,false);
    commandCase("provenance: -I inside the resource directory",{"g++","-std=gnu++20","-I",resourceInclude + "/sub","empty.cpp"},false,nullptr,false,false);
    commandCase("provenance: -I containing the resource directory",{"g++","-std=gnu++20","-I",std::string(pruningResourceDirectory),"empty.cpp"},false,nullptr,false,false);
    commandCase("allowlist: unknown option",{"g++","-std=gnu++20","-fno-strict-aliasing","empty.cpp"},true);
    commandCase("allowlist: reserved -D",{"g++","-std=gnu++20","-D__UINT32_TYPE__=unsigned long","empty.cpp"},true);
#ifndef _WIN32
    commandCase("allowlist: CPATH",{"g++","-std=gnu++20","empty.cpp"},true,"CPATH");
#endif
    systemTypedef("identity: string typedef outside std","#include <string>\nnamespace lib{typedef std::string string;}\n",
      "#include <type_traits>\nstruct M{};template<class T>int f(){if constexpr(std::is_same_v<T,lib::string>)return 0;else return 1;}int main(){return f<M>()!=1;}","library typedef string");
    test("identity: wchar_t operand","#include <type_traits>\nstruct M{};template<class T>int f(){if constexpr(std::is_same_v<T,wchar_t>)return 0;else return 1;}int main(){return f<M>()!=1;}","extended or character type");
    test("identity: char signedness concept","#include <concepts>\ntemplate<class T>int f(){if constexpr(std::signed_integral<T>)return 0;else return 1;}int main(){return f<char>();}","character type");
    test("identity: char in category and identity","#include <type_traits>\ntemplate<class T>int f(){if constexpr(!std::is_integral_v<T>&&std::is_same_v<T,char>)return 0;else return 1;}int main(){return f<char>()!=1;}","character type");
    test("identity: char through arithmetic alias","#include <type_traits>\ntemplate<bool>struct S{};template<class U>using A=S<(U(-1)<0)>;template<class T>int f(){if constexpr(std::is_same_v<T,S<true>>)return 0;else return 1;}int main(){return f<A<char>>()<0;}","character type");
    test("identity: char through alias operand","#include <type_traits>\ntemplate<bool>struct S{};template<class U>using A=S<(U(-1)<0)>;struct M{};template<class T>int f(){if constexpr(std::is_same_v<T,A<char>>)return 0;else return 1;}int main(){return f<M>()!=1;}","character type");
    test("identity: char member typedef","#include <type_traits>\ntemplate<class U>struct S{using type=U;};struct M{};template<class T>int f(){if constexpr(std::is_same_v<T,S<char>::type>)return 0;else return 1;}int main(){return f<M>()!=1;}","character type");
    test("identity: u8 literal type","#include <type_traits>\nint main(){if constexpr(std::is_same_v<decltype(u8'a'),char>)return 0;else return 1;}","not portable");
    test("identity: char8_t operand","#include <type_traits>\nint main(){if constexpr(std::is_same_v<char8_t,char>)return 0;else return 1;}","would-remove");
    test("identity: string sizeof","#include <string>\ntemplate<class T>int f(){if constexpr(sizeof(T)==1)return 0;else return 1;}int main(){return f<std::string>()!=1;}","not portable",true);
    test("identity: string category","#include <string>\n#include <type_traits>\ntemplate<class T>int f(){if constexpr(!std::is_class_v<T>)return 0;else return 1;}int main(){return f<std::string>()!=1;}","library type");
    test("identity: string value_type","#include <string>\n#include <type_traits>\nstruct M{};template<class T>int f(){if constexpr(std::is_same_v<T,std::string::value_type>)return 0;else return 1;}int main(){return f<M>()!=1;}","library typedef");
    test("identity: spelled basic_string","#include <string>\n#include <type_traits>\nstruct M{};template<class T>int f(){if constexpr(std::is_same_v<T,std::basic_string<char>>)return 0;else return 1;}int main(){return f<M>()!=1;}","library trait basic_string");
    test("identity: wstring","#include <string>\n#include <type_traits>\nstruct M{};template<class T>int f(){if constexpr(std::is_same_v<T,std::wstring>)return 0;else return 1;}int main(){return f<M>()!=1;}","library typedef wstring");
    test("identity: string through remove_cvref","#include <string>\n#include <type_traits>\nstruct M{};template<class T>int f(){if constexpr(std::is_same_v<std::remove_cvref_t<T>,M>)return 0;else return 1;}int main(){return f<const std::string&>()!=1;}","library type");
    test("identity: library concept regular","#include <concepts>\nstruct M{};template<class T>int f(){if constexpr(!std::regular<T>)return 0;else return 1;}int main(){return f<M>()!=1;}","library trait regular");
    // User variable templates in dependent conditions and concepts.
    const std::string variable = "#include <type_traits>\nstruct M{};struct N{};template<class T>constexpr bool is_m_v=std::is_same_v<T,M>;\n";
    test("variable template in dependent condition",variable+"template<class T>int f(){if constexpr(is_m_v<T>)return 0;else return 1;}int main(){return f<N>()!=1;}","would-remove");
    test("variable template in concept",variable+"template<class T>concept IsM=is_m_v<T>;template<class T>int f(){if constexpr(IsM<T>)return 0;else return 1;}int main(){return f<N>()!=1;}","would-remove");
    test("variable template partial specialization",variable+"template<class T>constexpr bool is_m_v<T*> =true;template<class T>concept IsM=is_m_v<T>;template<class T>int f(){if constexpr(IsM<T>)return 0;else return 1;}int main(){return f<N>()!=1;}","variable template specialization");
    test("variable template explicit specialization",variable+"template<>constexpr bool is_m_v<int> =true;template<class T>concept IsM=is_m_v<T>;template<class T>int f(){if constexpr(IsM<T>)return 0;else return 1;}int main(){return f<N>()!=1;}","variable template specialization");
    test("explicitly specialized member variable template in concept",
      "struct X{};template<class T>struct A{template<class U>static constexpr bool flag=true;};"
      "template<>template<class U>inline constexpr bool A<X>::flag=char(-1)<0;"
      "template<class U>concept C=A<X>::flag<U>;template<class T>int f(){if constexpr(C<T>)return 1;else return 0;}int main(){return f<X>()<0;}","variable template specialization");
    test("member variable template of a primary in concept",
      "struct X{};template<class T>struct A{template<class U>static constexpr bool flag=false;};"
      "template<class U>concept C=A<X>::flag<U>;template<class T>int f(){if constexpr(C<T>)return 1;else return 0;}int main(){return f<X>();}","would-remove");
    test("variable template over library base member",
      "#include <type_traits>\nstruct M{};struct N{};template<class T>struct is_m:std::bool_constant<std::is_same_v<T,M>>{};template<class T>constexpr bool is_m_v=is_m<T>::value;"
      "template<class T>concept IsM=is_m_v<T>;template<class T>int f(){if constexpr(IsM<T>)return 0;else return 1;}int main(){return f<N>()!=1;}","dependent member access");
    // Codex 2026-12-05: inside a constraint, forming a specialization of a
    // constrained template can fail substitution and decide the value.
    test("constrained variable template in concept","struct X{};template<class T>requires(sizeof(T)>0&&char(-1)<0)inline constexpr bool flag=true;"
      "template<class T>concept C=flag<T>;template<class T>constexpr int f(){if constexpr(C<T>)return 1;else return 0;}int main(){return f<X>()<0;}","constrained");
    test("constrained class template in concept","#include <type_traits>\nstruct X{};template<class T>requires(sizeof(T)>0&&char(-1)<0)struct G{};"
      "template<class T>concept C=std::is_same_v<G<T>,G<T>>;template<class T>constexpr int f(){if constexpr(C<T>)return 1;else return 0;}int main(){return f<X>()<0;}","constrained template in a constraint");
    test("constrained alias template in concept","#include <type_traits>\nstruct X{};template<class T>requires(sizeof(T)>0&&char(-1)<0)using G=T;"
      "template<class T>concept C=std::is_same_v<G<T>,X>;template<class T>constexpr int f(){if constexpr(C<T>)return 1;else return 0;}int main(){return f<X>()<0;}","constrained template in a constraint");
    test("constrained class template outside a constraint","#include <type_traits>\nstruct X{};struct M{};template<class T>requires(sizeof(T)>0)struct G{};"
      "template<class T>constexpr int f(){if constexpr(std::is_same_v<T,G<M>>)return 1;else return 0;}int main(){return f<X>();}","would-remove");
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

    // Review regressions: written provenance, bounded traversal, and opaque containers.
    std::string chain = "constexpr bool b0=false;";
    for (int i=1;i<=40;++i) chain += "constexpr bool b"+std::to_string(i)+"=b"+std::to_string(i-1)+"||b"+std::to_string(i-1)+";";
    test("memoized repeated initializer",chain+"int main(){if constexpr(b40)return 1;return 0;}","would-remove");
    chain = "constexpr bool b0=false;";
    for (int i=1;i<=1000;++i) chain += "constexpr bool b"+std::to_string(i)+"=b"+std::to_string(i-1)+";";
    test("deep initializer budget",chain+"int main(){if constexpr(b1000)return 1;return 0;}","analysis budget");
    // A balanced expression avoids making the parser's own stack the test.
    std::vector<std::string> leaves(9000,"false");
    while (leaves.size()>1) {
      std::vector<std::string> next;
      for (std::size_t i=0;i<leaves.size();i+=2) next.push_back(i+1<leaves.size()?"("+leaves[i]+"||"+leaves[i+1]+")":leaves[i]);
      leaves=std::move(next);
    }
    test("wide expression budget","int main(){if constexpr("+leaves.front()+")return 1;return 0;}","analysis budget");
    test("integer local type selection","#include <chrono>\n#include <type_traits>\ntemplate<class T>int f(){constexpr T n=-1;if constexpr(n<0)return 0;else return 1;}int main(){return f<std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::system_clock>,int,unsigned>>();}","not portable",true);
    test("default despite unrelated function argument","template<bool B=(sizeof(long)==8)>int f(int){if constexpr(B)return 0;else return 1;}int main(){return f(0);}","sizeof");
    test("portable default despite unrelated argument","template<bool B=true>int f(int){if constexpr(B)return 0;else return 1;}int main(){return f(0);}","would-remove");
    test("mixed deduced and default argument","struct U{};template<class T,bool B=(sizeof(long)==8)>int f(T){if constexpr(B)return 0;else return 1;}int main(){return f(U{});}","sizeof");
    test("deduction expression keeps sizeof","struct User{};template<class T>int g(T){if constexpr(true || sizeof(T)==1)return 0;else return 1;}int main(){return g((sizeof(long),User{}));}","sizeof");
    test("deduction written comma source","struct User{static constexpr int mod(){return 7;}};template<class T>int g(T){if constexpr(T::mod()==7)return 0;else return 1;}int main(){return g((sizeof(long),User{}));}","sizeof");
    test("deduction stable object","struct User{static constexpr int mod(){return 7;}};template<class T>int g(T){if constexpr(T::mod()==7)return 0;else return 1;}int main(){return g(User{});}","would-remove");
    test("sizeof tainted alias selection","#include <chrono>\n#include <type_traits>\nint main(){if constexpr(sizeof(std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::system_clock>,int,double>)==sizeof(int))return 0;else return 1;}","library type",true);
    test("sizeof substituted fast typedef","#include <cstdint>\ntemplate<class T>int f(){if constexpr(sizeof(T)>1)return 0;else return 1;}int main(){return f<std::uint_fast32_t>();}","library typedef",true);
    test("macro base spelling","#include <type_traits>\n#define BASE A\nstruct A{};struct D:BASE{};int main(){if constexpr(std::is_base_of_v<A,D>)return 0;else return 1;}","macro");
    test("system macro base spelling","#include <type_traits>\n# 1 \"system.hpp\" 1 3\n#define BASE A\n# 1 \"original.hpp\" 2\nstruct A{};struct D:BASE{};int main(){if constexpr(std::is_base_of_v<A,D>)return 0;else return 1;}","macro");
    for (const auto* declaration : {"C<false>* p;", "using Alias=C<false>;", "void system_f(C<false>*);", "typedef C<false> Alias;"})
      test(std::string("system specialization ")+declaration,std::string("template<bool B>struct C{int f(){if constexpr(B)return 1;else return 0;}};\n# 1 \"system.hpp\" 1 3\n")+declaration+"\n# 1 \"original.hpp\" 2\nint main(){C<false> c;return c.f();}","system instantiation");
    test("overloaded enum operator","namespace N{enum E{off};constexpr bool operator==(E,E){return true;}}int main(){if constexpr(N::off==N::off)return 0;else return 1;}","operator call");
    test("ADL enum function","namespace N{enum E{off};constexpr bool f(E){return true;}}int main(){if constexpr(f(N::off))return 0;else return 1;}","ADL call");
    test("qualified enum function","namespace N{enum E{off};constexpr bool f(E){return true;}}int main(){if constexpr(N::f(N::off))return 0;else return 1;}","integer type");
    const std::string containerHeader = "#include <vector>\n#include <deque>\n#include <array>\n#include <span>\n#include <ranges>\n#include <cstddef>\nstruct U{static constexpr unsigned mod(){return 998244353;}};";
    for (const auto* container : {"std::vector<U>","std::deque<U>","std::array<U,2>","std::span<U>"}) {
      for (const auto* projection : {"std::ranges::range_value_t<R const>","std::iter_value_t<std::ranges::iterator_t<R const>>","typename R::value_type"})
        test(std::string("registered element ")+container+" "+projection,containerHeader+"namespace Proof{template<class R>int f(R const&){using C="+projection+";if constexpr(C::mod()>=7)return 0;else return 1;}}int main(){"+container+" r{};return Proof::f(r);}","would-remove",true);
    }
    const std::string rangeFixture = containerHeader+"namespace Proof{template<class R>int f(R const&){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>=(std::size_t{1}<<22))return 0;else return 1;}}int main(){std::vector<U> r;return Proof::f(r);}";
    test("registered vector size_t target equal",rangeFixture,"would-remove",true);
    test("registered vector size_t strict",rangeFixture,"library typedef");
    test("opaque container sizeof",containerHeader+"template<class R>int f(){if constexpr(sizeof(R)>1)return 0;else return 1;}int main(){return f<std::vector<U>>();}","opaque container property",true);
    test("opaque container concept",containerHeader+"template<class R>int f(){if constexpr(std::ranges::sized_range<R>)return 0;else return 1;}int main(){return f<std::vector<U>>();}","library trait",true);
    test("opaque container size_type",containerHeader+"template<class R>int f(){if constexpr(sizeof(typename R::size_type)>1)return 0;else return 1;}int main(){return f<std::vector<U>>();}","dependent member type",true);
    test("container custom allocator",containerHeader+"template<class T>struct A:std::allocator<T>{};template<class R>int f(){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}int main(){return f<std::vector<U,A<U>>>();}","container allocator",true);
    test("container tainted element",containerHeader+"\n#include <chrono>\ntemplate<class R>int f(){using C=std::ranges::range_value_t<R const>;if constexpr(std::is_class_v<C>)return 0;else return 1;}int main(){return f<std::vector<std::chrono::high_resolution_clock>>();}","library type",true);

    test("integer local macro type","#define INT int\nint main(){constexpr INT n=-1;if constexpr(n<0)return 0;else return 1;}","macro",true);
    test("integer conversion macro type","#define INT int\nint main(){if constexpr(static_cast<INT>(1)>0)return 0;else return 1;}","macro",true);
    test("integer operand alias taint","#include <chrono>\n#include <type_traits>\nusing T=std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::system_clock>,int,unsigned>;int main(){constexpr T n=-1;if constexpr(n<0)return 0;else return 1;}","not portable",true);
    test("type default despite unrelated argument","#include <chrono>\n#include <type_traits>\ntemplate<class T=std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::system_clock>,int,unsigned>>int f(int){constexpr T n=-1;if constexpr(n<0)return 0;else return 1;}int main(){return f(0);}","not portable",true);
    test("macro template default","#define FLAG true\ntemplate<bool B=FLAG>int f(int){if constexpr(B)return 0;else return 1;}int main(){return f(0);}","macro");
    test("deduced auto expression taint","struct U{static constexpr int mod(){return 7;}};template<class T>int f(T){if constexpr(T::mod()==7)return 0;else return 1;}int main(){auto u=(sizeof(long),U{});return f(u);}","sizeof");
    test("deduced auto object","struct U{static constexpr int mod(){return 7;}};template<class T>int f(T){if constexpr(T::mod()==7)return 0;else return 1;}int main(){auto u=U{};return f(u);}","would-remove");
    // The arm reads both L and T, so a taint in T (written, defaulted or
    // expanded through aliases and packs) keeps it under the per-member
    // argument rule; the "unread" variants below read only L.
    const std::string provenanceChain = "#include <type_traits>\nstruct Split{};struct Interleaved{};struct Value{};"
      "template<class L,class T=void>struct Pool{static constexpr bool interleaved=std::is_same_v<L,Interleaved>;"
      "int run(){if constexpr(interleaved||!std::is_void_v<T>)return 1;else return 0;}};"
      "template<class L,class V,class T>struct Impl{using pool_type=Pool<L,T>;pool_type pool;Impl(){} template<class R>Impl(R){} int run(){return pool.run();}};"
      "template<class V,class T>struct Public:Impl<Split,V,T>{using base=Impl<Split,V,T>;using base::base;};"
      "template<class V,class T=void>using Alias=Public<V,T>;";
    test("alias default member alias base provenance",provenanceChain+"int main(){Alias<Value> x(Value{});return x.run();}","would-remove");
    test("alias dependent nested member type",provenanceChain+"template<class V>struct Set{using value_type=V;};template<class S,class T=void>using OfSet=Public<typename S::value_type,T>;template<class V>using SetAlias=OfSet<Set<V>>;int main(){SetAlias<Value> x(Value{});return x.run();}","would-remove");
    test("alias pack provenance",provenanceChain+"template<class...V>using PackAlias=Public<V...>;int main(){PackAlias<Value,void> x(Value{});return x.run();}","would-remove");
    test("alias member after expanded pack taint",provenanceChain+"template<class T>struct Set{using tag=std::conditional_t<sizeof(long)==8,Value,void>;};template<class A,class B,class C,class D>struct Quad:Public<A,D>{using base=Public<A,D>;using base::base;};template<class S,class...V>using MixedAlias=Quad<Value,V...,typename S::tag>;int main(){MixedAlias<Set<void>,void,Value> x(Value{});return x.run();}","not portable");
    test("alias pack default taint",provenanceChain+"template<class V,class T=std::conditional_t<sizeof(long)==8,void,Value>>struct DefaultBase:Public<V,T>{using base=Public<V,T>;using base::base;};template<class...V>using PackDefault=DefaultBase<V...>;int main(){PackDefault<Value> x(Value{});return x.run();}","sizeof");
    test("alias default taint",provenanceChain+"template<class V,class T=std::conditional_t<sizeof(long)==8,void,Value>>using DefaultAlias=Public<V,T>;int main(){DefaultAlias<Value> x(Value{});return x.run();}","sizeof");
    test("alias expansion taint",provenanceChain+"template<class V>using HiddenAlias=Public<V,std::conditional_t<sizeof(long)==8,void,Value>>;int main(){HiddenAlias<Value> x(Value{});return x.run();}","sizeof");
    test("alias argument taint",provenanceChain+"int main(){Alias<Value,std::conditional_t<sizeof(long)==8,void,Value>> x(Value{});return x.run();}","sizeof");
    test("alias decltype stays tainted",provenanceChain+"template<class V>using DecltypeAlias=Public<V,decltype(V{})>;int main(){DecltypeAlias<Value> x(Value{});return x.run();}","not portable");
    {
      std::string unread = provenanceChain;
      const std::string readsT = "interleaved||!std::is_void_v<T>";
      unread.replace(unread.find(readsT),readsT.size(),"interleaved");
      test("per-member: unread alias default taint",unread+"template<class V,class T=std::conditional_t<sizeof(long)==8,void,Value>>using DefaultAlias=Public<V,T>;int main(){DefaultAlias<Value> x(Value{});return x.run();}","would-remove");
      test("per-member: unread decltype argument",unread+"template<class V>using DecltypeAlias=Public<decltype(V{}),void>;int main(){DecltypeAlias<Value> x(Value{});return x.run();}","would-remove");
    }
    test("qualified alias empty pack default taint","#include <type_traits>\nnamespace n{template<class T=std::conditional_t<(sizeof(long)==8),bool,double>>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>int f(){if constexpr(std::is_same_v<T,n::C<bool>>)return 0;else return 1;}int main(){return f<A<>>();}","sizeof");
    test("qualified alias pack supplies default","#include <type_traits>\nnamespace n{template<class T=std::conditional_t<(sizeof(long)==8),bool,double>>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>int f(){if constexpr(std::is_same_v<T,n::C<bool>>)return 0;else return 1;}int main(){return f<A<bool>>();}","would-remove");
    test("qualified alias nonempty pack default taint","#include <type_traits>\nnamespace n{template<class V,class T=std::conditional_t<(sizeof(long)==8),bool,double>>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>int f(){if constexpr(std::is_same_v<T,n::C<bool,bool>>)return 0;else return 1;}int main(){return f<A<bool>>();}","sizeof");
    test("qualified alias empty pack portable default","#include <type_traits>\nnamespace n{template<class T=bool>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class T>int f(){if constexpr(std::is_same_v<T,n::C<bool>>)return 0;else return 1;}int main(){return f<A<>>();}","would-remove");
    // Per-member argument rule (§4.7, 2026-12-05): Op = std::plus<> (written,
    // or deduced from std::plus<>{}) is never read by these conditions.
    {
      const std::string head = "#include <type_traits>\n#include <concepts>\n#include <functional>\nstruct Split{};struct Value{};struct commutative_t{};";
      const std::string pool = "template<class L,class Op,class T=void>struct Pool{static constexpr bool has_tags=!std::is_void_v<T>;"
        "int run(){if constexpr(has_tags)return 1;else return 0;}};";
      const std::string impl = "template<class L,class V,class Op,class T,class F>struct Impl{using pool_type=Pool<L,Op,T>;pool_type pool;"
        "static constexpr bool has_tags=pool_type::has_tags;static constexpr bool is_commutative=std::same_as<F,commutative_t>;"
        "static constexpr bool op_void=std::is_void_v<Op>;static constexpr bool both=pool_type::has_tags||has_tags;Impl(){} Impl(V,Op){}"
        "int run(){int r=pool.run();if constexpr(is_commutative)r+=2;else r+=4;if constexpr(has_tags)r+=8;if constexpr(op_void)r+=16;"
        "if constexpr(both||pool_type::has_tags)r+=32;return r;}};"
        "template<class V,class Op,class T=void,class F=void>struct Public:Impl<Split,V,Op,T,F>{using base=Impl<Split,V,Op,T,F>;using base::base;};"
        "template<class V,class Op>Public(V,Op)->Public<V,Op>;";
      const std::string use = "int main(){Public x(Value{},std::plus<>{});return x.run()!=4;}";
      inheritedGate = "absent on judge";
      test("per-member: pool arm, library argument unread",head+pool+impl+use,"would-remove",false,false,true,"struct Pool{");
      test("per-member: commutative arm",head+pool+impl+use,"would-remove",false,false,true,"int r=pool.run();");
      test("per-member: member alias arm",head+pool+impl+use,"would-remove",false,false,true,"else r+=4;");
      test("per-member: overlapping member reads",head+pool+impl+use,"would-remove",false,false,true,"r+=16;");
      test("per-member: arm reads the library argument",head+pool+impl+use,"not portable",false,false,true,"r+=8;");
      test("per-member: written library argument","#include <type_traits>\n#include <functional>\nstruct Split{};"+pool+
        "template<class Op,class T>struct Impl{using pool_type=Pool<Split,Op,T>;int run(){if constexpr(pool_type::has_tags)return 1;else return 0;}};"
        "int main(){return Impl<std::plus<>,void>{}.run();}","would-remove");
      test("per-member: explicit member specialization",head+pool+"template<>constexpr bool Pool<int,int,int>::has_tags=true;"+impl+use,"not portable",false,false,true,"struct Pool{");
      test("per-member: explicit member function specialization",head+pool+"template<>int Pool<int,int,int>::run(){return 2;}"+impl+use,"not portable",false,false,true,"struct Pool{");
      test("per-member: partial specialization",head+pool+"template<class L,class T>struct Pool<L,int,T>{static constexpr bool has_tags=true;int run(){return 1;}};"+impl+use,"not portable",false,false,true,"else r+=4;");
      test("per-member: dependent base",head+"template<class T>struct TagBase{static constexpr bool has_tags=!std::is_void_v<T>;};template<class L,class Op,class T=void>struct Pool:TagBase<T>{int run(){return 0;}};"+impl+use,"not portable",false,false,true,"else r+=4;");
      test("per-member: competing guide of the same arity",head+pool+impl+"template<class V>Public(V,int)->Public<V,int,Value>;"+use,"not portable",false,false,true,"else r+=4;");
      test("per-member: competing guide agrees at the read position",head+pool+impl+"template<class V>Public(V,int)->Public<V,int,Value>;"+use,"would-remove",false,false,true,"int r=pool.run();");
      inheritedGate.clear();
      // Codex counterexamples (2026-12-05): a member enum's fixed underlying
      // type and a template-template name both carry a dependence.
      test("per-member: member enum underlying type","#include <chrono>\n#include <type_traits>\ntemplate<bool B,class U>struct C{enum E:U{zero=0};"
        "static constexpr bool flag=B&&(zero-1<0);int run(){if constexpr(flag)return 1;else return 0;}};"
        "using Word=std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::steady_clock>,long long,unsigned long long>;"
        "int main(){return C<true,Word>{}.run();}","not portable",true);
      test("per-member: template-template name","#include <chrono>\n#include <type_traits>\nstruct Token{};struct Yes{template<class>struct F{static constexpr bool value=true;};};"
        "struct No{template<class>struct F{static constexpr bool value=false;};};"
        "using Choice=std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::steady_clock>,Yes,No>;"
        "template<template<class>class F,bool B>struct C{int run(){if constexpr(B&&F<Token>::value)return 1;else return 0;}};"
        "int main(){return C<Choice::template F,true>{}.run();}","not portable",true);
      test("per-member: namespace template-template name","#include <chrono>\n#include <type_traits>\nstruct Token{};template<class>struct Yes{static constexpr bool value=true;};"
        "template<class>struct No{static constexpr bool value=false;};template<class T>using Choice=std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::steady_clock>,Yes<T>,No<T>>;"
        "template<template<class>class F,bool B>struct C{int run(){if constexpr(B&&F<Token>::value)return 1;else return 0;}};"
        "int main(){return C<Choice,true>{}.run();}","not portable",true);
      // Codex review of caa8fd9: P1, a self-site reading an unneeded position
      // (here Unstable is Stable on libstdc++, so Next names the same
      // specialization) must not be skipped; P2, mutually recursive members
      // must terminate and fall back.
      test("per-member: self-site outside the certified positions","#include <chrono>\n#include <type_traits>\nstruct Stable{};struct Other{};"
        "using Unstable=std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::system_clock>,Stable,Other>;"
        "template<class A,class B>struct C{using Next=C<B,B>;int run(){if constexpr(std::is_same_v<A,Stable>)return 1;else return 0;}};"
        "int main(){return C<Stable,Unstable>::Next{}.run();}","not portable",true);
      test("per-member: mutually recursive members","template<class T>struct A;template<class T>struct B{static constexpr bool flag=false&&A<T>::flag;};"
        "template<class T>struct A{static constexpr bool flag=false&&B<T>::flag;};"
        "template<class T>int run(){if constexpr(A<T>::flag)return 1;else return 0;}int main(){return run<int>();}","not portable",true);
    }
    test("alias pack unknown pattern arity","#include <type_traits>\nnamespace n{template<class T=bool>struct C{};}template<class...Ts>using A=n::C<Ts...>;template<class...Ts>int f(){if constexpr(std::is_same_v<A<Ts...>,n::C<bool>>)return 0;else return 1;}int main(){return f<>();}","alias expansion arity unavailable");
    const std::string memberArm = "template<class T>int run(){if constexpr(T::flag)return 1;else return 0;}";
    test("dependent user constexpr member", "template<class T>struct Flag{static constexpr bool flag=false;};"+memberArm+"int main(){return run<Flag<void>>();}","would-remove");
    test("constrained selected member specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>requires(sizeof(long)==8)struct Flag<T>{static constexpr bool value=true;};template<class T>int f(){if constexpr(Flag<T>::value)return 0;else return 1;}int main(){return f<bool>();}","member specialization selection");
    test("constrained competing member specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>requires(sizeof(long)==4)struct Flag<T>{static constexpr bool value=true;};template<class T>int f(){if constexpr(Flag<T>::value)return 0;else return 1;}int main(){return f<bool>();}","member specialization selection");
    test("deferred enumerator specialization selection","template<class T>struct Pick{enum{value=0};};template<class T>requires(sizeof(long)==8)struct Pick<T>{enum{value=1};};template<class T>int f(){if constexpr(Pick<T>::value)return 1;else return 2;}int main(){return f<bool>();}","deferred member is not a user static constexpr data member");
    test("deferred enumerator primary","template<class T>struct Pick{enum{value=0};};template<class T>int f(){if constexpr(Pick<T>::value)return 1;else return 2;}int main(){return f<bool>();}","deferred member is not a user static constexpr data member");
    test("late declared member partial specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>int f(){if constexpr(Flag<T>::value)return 0;else return 1;}int main(){return f<bool>();}template<class T>struct Flag<T*>;","member specialization selection");
    test("late declared member explicit specialization","template<class T>struct Flag{static constexpr bool value=false;};template<class T>int f(){if constexpr(Flag<T>::value)return 0;else return 1;}int main(){return f<bool>();}template<>struct Flag<double>;","member specialization selection");
    test("member template competing partial","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>template<class U>requires(sizeof(long)==4)struct Outer<T>::Inner<U>{static constexpr bool value=true;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::Inner<bool>>();}","member specialization selection");
    test("enclosing template competing partial","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>requires(sizeof(long)==4)struct Outer<T>{template<class U>struct Inner{static constexpr bool value=true;};};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::Inner<bool>>();}","member specialization selection");
    test("member template late explicit declaration","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::Inner<bool>>();}template<>template<>struct Outer<double>::Inner<double>;","member specialization selection");
    test("member alias underlying competing partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>requires(sizeof(long)==4)struct Flag<T>{static constexpr bool value=true;};template<class T>struct Outer{using type=Flag<T>;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::type>();}","member specialization selection");
    test("member alias enclosing competing partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=Flag<T>;};template<class T>requires(sizeof(long)==4)struct Outer<T>{using type=Flag<double>;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::type>();}","member specialization selection");
    test("explicit member template definition","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<>template<class U>struct Outer<double>::Inner{static constexpr bool value=true;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::Inner<bool>>();}","member specialization selection");
    test("member template primary only","template<class T>struct Outer{template<class U>struct Inner{static constexpr bool value=false;};};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::Inner<bool>>();}","would-remove");
    test("member alias primary only","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=Flag<T>;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::type>();}","would-remove");
    test("member alias template competing outer partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{template<class U>using type=Flag<U>;};template<class T>requires(sizeof(long)==4)struct Outer<T>{template<class U>using type=Flag<double>;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::type<bool>>();}","member specialization selection");
    test("member alias template primary only","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{template<class U>using type=Flag<U>;};template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Outer<bool>::type<bool>>();}","would-remove");
    test("reexported member alias competing outer partial","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=T;};template<class T>requires(sizeof(long)==4)struct Outer<T>{using type=double;};template<class T>using Alias=Flag<typename Outer<T>::type>;template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Alias<bool>>();}","member specialization selection");
    test("reexported member alias primary only","template<class T>struct Flag{static constexpr bool value=false;};template<class T>struct Outer{using type=T;};template<class T>using Alias=Flag<typename Outer<T>::type>;template<class T>int f(){if constexpr(T::value)return 1;else return 0;}int main(){return f<Alias<bool>>();}","would-remove");
    test("dependent user nonconstexpr member", "template<class T>struct Flag{static const bool flag=false;};"+memberArm+"int main(){return run<Flag<void>>();}","variable");
    test("dependent user member strict sizeof", "template<class T>struct Flag{static constexpr bool flag=sizeof(long)==0;};"+memberArm+"int main(){return run<Flag<void>>();}","sizeof");
    test("dependent member initializer cycle", "template<class T>struct Flag{static constexpr bool flag=false && flag;};"+memberArm+"int main(){return run<Flag<void>>();}","certification cycle");
    test("dependent function stays tainted", "template<class T>struct Flag{static constexpr bool flag(){return false;}};"+memberArm+"int main(){return run<Flag<void>>();}","conversion");
    test("CTAD mixed with an explicit class use", "#include <type_traits>\nstruct V{};template<class T>struct Box{Box(T){} int run(){if constexpr(std::is_void_v<T>)return 1;else return 0;}};int main(){Box<V> explicit_box(V{});Box deduced_box(V{});return explicit_box.run()+deduced_box.run();}","would-remove");
    test("alias dependent member argument stays tainted", "template<class T>struct Source{static constexpr bool flag=sizeof(long)==0;};template<bool B>struct X{int run(){if constexpr(B)return 1;else return 0;}};template<class T>using Alias=X<T::flag>;int main(){Alias<Source<void>> x;return x.run();}","not portable");
    test("dependent library static member", "#include <type_traits>\ntemplate<class T>int run(){if constexpr(T::value)return 1;else return 0;}int main(){return run<std::false_type>();}","not portable");
    test("dependent member checks every specialization", "struct A{};struct B{};template<class T>struct Flag{static constexpr bool flag=false;};template<>struct Flag<B>{static constexpr bool flag=sizeof(long)==0;};"+memberArm+"int main(){return run<Flag<A>>()+run<Flag<B>>();}","member specialization selection");
    test("CTAD implicit guide from a written source", "#include <type_traits>\nstruct V{};template<class T>struct Box{Box(T){} int run(){if constexpr(std::is_void_v<T>)return 1;else return 0;}};int main(){Box b(V{});return b.run();}","would-remove");
    // Part A (CTAD argument provenance, 2026-12-04). Closures are opaque user
    // records; every attempt forming the specialization must certify.
    const std::string box = "#include <type_traits>\n#include <functional>\n#include <vector>\n#include <iterator>\nstruct V{};"
      "template<class T>struct Box{Box(T){} int run(){if constexpr(std::is_void_v<T>)return 1;else return 0;}};";
    test("CTAD closure through an auto local",box+"int main(){auto f=[]{};Box b(f);return b.run();}","would-remove");
    test("CTAD inline closure",box+"int main(){Box b([]{});return b.run();}","would-remove");
    test("CTAD generic closure",box+"int main(){Box b([](auto x){return x;});return b.run();}","would-remove");
    test("CTAD explicit capture",box+"int main(){int n=0;Box b([n]{return n;});return b.run();}","would-remove");
    test("CTAD copy deduction",box+"int main(){Box a(V{});Box b(a);Box c=b;return a.run()+b.run()+c.run();}","would-remove");
    test("CTAD braced elements",box+"int main(){Box b{V{}};return b.run();}","would-remove");
    test("CTAD two closures identity","#include <type_traits>\ntemplate<class F,class G>struct Pair{Pair(F,G){} int run(){if constexpr(std::is_same_v<F,G>)return 1;else return 0;}};int main(){Pair p([]{},[]{});return p.run();}","would-remove");
    test("CTAD class default","#include <type_traits>\nstruct V{};template<class T,class D=void>struct Box{Box(T){} int run(){if constexpr(!std::is_void_v<D>)return 1;else return 0;}};int main(){Box b(V{});return b.run();}","would-remove");
    test("CTAD class default taint","#include <type_traits>\nstruct V{};template<class T,bool B=(sizeof(long)==8)>struct Box{Box(T){} int run(){if constexpr(B && std::is_void_v<T>)return 1;else return 0;}};int main(){Box b(V{});return b.run();}","sizeof");
    test("CTAD capture-default closure",box+"int main(){int n=0;Box b([=]{return n;});return b.run();}","capture-default lambda");
    test("CTAD closure in a default argument",box+"struct S{static int h(int x=Box([]{}).run()){return x;}};int main(){return S::h();}","argument provenance unavailable");
    test("CTAD closure in a default member initializer",box+"struct S{int x=Box([]{}).run();};int main(){return S{}.x;}","lambda in a default argument");
    test("CTAD closure type from decltype",box+"using F=decltype([]{});int main(){Box b(F{});return b.run();}","not portable");
    test("CTAD alias template",box+"template<class T>using A=Box<T>;int main(){A b(V{});return b.run();}","CTAD:");
    test("CTAD aggregate deduction","#include <type_traits>\nstruct V{};template<class T>struct Agg{T t;int run(){if constexpr(std::is_void_v<T>)return 1;else return 0;}};int main(){Agg a{V{}};return a.run();}","CTAD: aggregate deduction");
    test("CTAD range-for declaration",box+"int main(){V values[1];int r=0;for(Box b:values)r+=b.run();return r;}","CTAD: range-for declaration");
    test("CTAD library function object",box+"int main(){Box b(std::plus<>{});return b.run();}","library type");
    test("CTAD library container",box+"int main(){Box b(std::vector<V>{});return b.run();}","not portable");
    test("CTAD guide through a library typedef",box+"template<class T>struct R{template<class It>R(It,It){} int run(){if constexpr(std::is_void_v<T>)return 1;else return 0;}};"
      "template<class It>R(It,It)->R<typename std::iterator_traits<It>::value_type>;int main(){V v[2];R r(v,v+2);return r.run();}","not portable");
    test("CTAD closure arm in a coroutine","#include <coroutine>\n#include <type_traits>\nstruct Task{struct promise_type{Task get_return_object(){return {};}std::suspend_never initial_suspend()noexcept{return {};}"
      "std::suspend_never final_suspend()noexcept{return {};}void return_void(){}void unhandled_exception(){}};};"
      "template<class F>struct Box{Box(F){}};template<class F>Task run(Box<F>){if constexpr(!std::is_class_v<F>){co_return;}co_return;}int main(){Box b([]{});run(b);}","coroutine");
    // atl's top_tree shape (dynamic-tree-vertex-set-path-composite): a class
    // inheriting its base's constructors, deduced from a registered container
    // and closures by a user guide; conditions on closure-dependent traits.
    const auto topTree = [](bool liveInherited) {
      return std::string("#include <vector>\n#include <ranges>\n#include <cstddef>\n#include <type_traits>\n"
        "struct affine{int a=1;};struct point{int p=0;};"
        "template<class Value,class Path,class Point,class Compress,class Rake,class Reverse=void>struct top_impl{"
        "static constexpr bool has_reverse=!std::is_void_v<Reverse>;static constexpr bool shared=std::is_same_v<Compress,Rake>;"
        "Compress compress;Rake rake;top_impl(std::size_t,Value,Path,Point,Compress c,Rake r):compress(c),rake(r){}") +
        (liveInherited ? "top_impl(Value,Path,Point,Compress c,Rake r):compress(c),rake(r){}" : "") +
        "int run(){if constexpr(has_reverse)return 1;if constexpr(shared)return 2;else return 0;}};"
        "template<class Value,class Path,class Point,class Compress,class Rake,class Reverse=void>"
        "struct top_tree:top_impl<Value,Path,Point,Compress,Rake,Reverse>{using base=top_impl<Value,Path,Point,Compress,Rake,Reverse>;using base::base;"
        "template<class R>top_tree(R&& r,Path p,Point q,Compress c,Rake k):base(std::ranges::size(r),Value{},p,q,c,k){}};"
        "template<class R,class Path,class Point,class Compress,class Rake>"
        "top_tree(R&&,Path,Point,Compress,Rake)->top_tree<std::ranges::range_value_t<R>,Path,Point,Compress,Rake>;"
        "int main(){std::vector<affine> values(3);auto compress=[](const affine& x,const affine&){return x;};"
        "top_tree tree(values,affine{},point{},compress,[](const point& p,const affine&){return p;});return tree.run();}";
    };
    inheritedGate = "absent on judge";
    test("CTAD top_tree shape, judge without inherited guides (cses)",topTree(true),"would-remove",false,true,true,"int run(){");
    test("CTAD top_tree shape closure identity, judge without inherited guides",topTree(true),"would-remove",false,true,true,"return 1;if");
    inheritedGate = "formed by checking compiler";
    test("CTAD top_tree shape, checking compiler forms inherited guides",topTree(true),"would-remove",false,true,true,"int run(){");
    inheritedGate = "possible";
    test("CTAD top_tree shape, GCC >= 14 judge, inherited candidate arity-live",topTree(true),"inherited-guide gate (inherited candidate of arity 5)",false,true,true,"int run(){");
    test("CTAD top_tree shape, GCC >= 14 judge, inherited candidates arity-dead",topTree(false),"would-remove",false,true,true,"int run(){");
    inheritedGate.clear();
    // The original and the pruned top_tree shape compile and agree on GCC
    // (forming inherited guides in C++23) and Clang.
    try {
      inheritedGate = "absent on judge";
      auto m = take(extractPruning(input(topTree(false),false,true),options));
      inheritedGate.clear();
      if (std::count_if(m.constexprArms.begin(),m.constexprArms.end(),[](const auto& a) { return a.wouldRemove; }) != 2)
        throw Error{"top_tree shape: expected two replaced arms"};
      const auto retention = take(computeRetention(m));
      const auto rendered = take(renderSource(m,retention.disabledReasons.empty() ? &retention : nullptr)).provenance.text;
      std::vector<std::string> compilers = {"g++"};
      if (resolveExecutable("clang++",work.path).ok()) compilers.push_back("clang++");
      for (const auto& compiler : compilers) for (const auto& bytes : {m.text,rendered}) {
        { std::ofstream f(work.path / "oracle.cpp"); f << bytes; }
        ProcessSpec spec; spec.cwd = work.path; spec.timeout = std::chrono::seconds(60);
        spec.argv = {compiler,"-std=c++23","oracle.cpp","-o",pathToUtf8(work.path / "oracle")};
        auto built = take(runProcess(spec)); if (built.exitCode || built.timedOut || built.signal) throw Error{built.stderrText};
        spec.argv = {pathToUtf8(work.path / "oracle")}; spec.timeout = std::chrono::seconds(5);
        auto ran = take(runProcess(spec));
        if (ran.exitCode || ran.timedOut || ran.signal) throw Error{"top_tree shape runtime oracle failed with " + compiler};
      }
      ++passed; std::cout << "PASS CTAD top_tree shape GCC/Clang C++23 runtime oracle\n";
    } catch (const Error& e) { inheritedGate.clear(); ++failed; std::cerr << "FAIL CTAD top_tree shape oracle: " << e.message << '\n'; }
    test("class omitted default taint","template<bool B=(sizeof(long)==8)>struct X{static constexpr bool value=B;};int main(){if constexpr(X<>::value)return 0;else return 1;}","sizeof");
    test("class macro default","#define FLAG true\ntemplate<bool B=FLAG>struct X{static constexpr bool value=B;};int main(){if constexpr(X<>::value)return 0;else return 1;}","macro");
    test("sizeof macro operand","#define INT int\nint main(){if constexpr(sizeof(INT)==4)return 0;else return 1;}","macro",true);
    test("macro function return type","#define INT int\nconstexpr INT f(){return 7;}int main(){if constexpr(f()==7)return 0;else return 1;}","macro",true);
    test("macro function parameter type","#define INT int\nconstexpr int f(INT n){return n;}int main(){if constexpr(f(7)==7)return 0;else return 1;}","macro",true);
    test("registered array strict element",containerHeader+"namespace Proof{template<class R>int f(R const&){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}}int main(){std::array<U,2> r{};return Proof::f(r);}","would-remove");
    test("registered span strict element",containerHeader+"namespace Proof{template<class R>int f(R const&){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}}int main(){std::span<U> r{};return Proof::f(r);}","would-remove");
    test("registered vector strict element",containerHeader+"namespace Proof{template<class R>int f(R const&){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}}int main(){std::vector<U> r;return Proof::f(r);}","would-remove");
    test("registered vector explicit allocator",containerHeader+"template<class R>int f(){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}int main(){return f<std::vector<U,std::allocator<U>>>();}","would-remove",true);
    test("registered element macro",containerHeader+"\n#define ELEMENT U\ntemplate<class R>int f(){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}int main(){return f<std::vector<ELEMENT>>();}","macro",true);
    test("element selection qualifier",containerHeader+"\n#include <chrono>\nusing X=typename std::conditional_t<std::is_same_v<std::chrono::high_resolution_clock,std::chrono::system_clock>,std::vector<U>,std::deque<U>>::value_type;int main(){if constexpr(X::mod()>7)return 0;else return 1;}","not portable",true);
    test("unregistered member element",containerHeader+"struct R{using value_type=U;};template<class T>int f(){using C=typename T::value_type;if constexpr(C::mod()>7)return 0;else return 1;}int main(){return f<R>();}","element requires registered container",true);

    const std::string atlPattern = containerHeader+"template<class Range>using series_coefficient_t=std::ranges::range_value_t<Range const>;template<class T,T Mod>struct mod_int{static constexpr T mod(){return Mod;}};struct default_engine{};inline constexpr std::size_t maximum_series_length=std::size_t{1}<<22;namespace Proof{template<class Engine=default_engine,class Series>int inverse(Series const&){using Coefficient=series_coefficient_t<Series>;if constexpr(Coefficient::mod()>=maximum_series_length)return 0;else return 1;}}int main(){std::vector<mod_int<unsigned,998244353>> const inner{};return Proof::inverse(inner);}";
    test("atl alias and default engine target equal",atlPattern,"would-remove",true);
    test("atl alias and default engine strict",atlPattern,"library typedef");
    test("registered array tainted extent",containerHeader+"template<class R>int f(){using C=std::ranges::range_value_t<R const>;if constexpr(C::mod()>7)return 0;else return 1;}int main(){return f<std::array<U,sizeof(long)>>();}","sizeof");
    test("registered iterator macro source",containerHeader+"\n#define RANGE R const\ntemplate<class R>int f(){using C=std::iter_value_t<std::ranges::iterator_t<RANGE>>;if constexpr(C::mod()>7)return 0;else return 1;}int main(){return f<std::vector<U>>();}","macro",true);
    const std::string integerAlias = "#include <type_traits>\nusing T=std::conditional_t<std::is_same_v<int,unsigned>,unsigned,int>;int main(){constexpr T n=-1;if constexpr(n<0)return 0;else return 1;}";
    test("integer alias preserves identity context",integerAlias,"builtin integer identity");
    test("integer alias target equal",integerAlias,"would-remove",true);
    test("variable template omitted default taint","template<bool B=(sizeof(long)==8)>inline constexpr bool value=B;int main(){if constexpr(value<>)return 0;else return 1;}","sizeof");
    test("variable template portable default","template<bool B=true>inline constexpr bool value=B;int main(){if constexpr(value<>)return 0;else return 1;}","would-remove");
    test("concept omitted default taint","struct U{};template<class T,bool B=(sizeof(long)==8)>concept C=B;int main(){if constexpr(C<U>)return 0;else return 1;}","sizeof");
    test("concept portable default","struct U{};template<class T,bool B=true>concept C=B;int main(){if constexpr(C<U>)return 0;else return 1;}","would-remove");
    // Compile/run original, A16 and opt-out bytes under both host compilers.
    // Raw/flat identity and monotonicity remain required; part 2 deliberately
    // changes pruned bytes when a certified arm drops the last helper use.
    for (const auto& fixture : {std::string("int unused(){return 9;}int helper(){return 7;}int main(){if constexpr(false)return helper();return 0;}"),dormantAlgorithm,reduce}) try {
      auto m = input(fixture);
      auto enabled = take(extractPruning(m,options)); m.assumeDiscardedArms = false;
      auto disabled = take(extractPruning(m,options));
      const auto a = take(computeRetention(enabled)), b = take(computeRetention(disabled));
      if (enabled.constexprArms.empty() || !disabled.constexprArms.empty() ||
          take(renderSource(enabled,nullptr)).provenance.text != take(renderSource(disabled,nullptr)).provenance.text)
        throw Error{"raw/flat identity or opt-out decisions changed"};
      for (std::size_t i = 0; i < a.families.size(); ++i)
        if (a.families[i].kept && !b.families[i].kept) throw Error{"A16 retention is not monotone"};
      const auto rendered = take(renderSource(enabled,&a)).provenance.text;
      take(renderingInvariant(enabled,&a,rendered)); take(staticNameInvariant(enabled,a,rendered));
      std::vector<std::string> compilers = {"g++"};
      if (resolveExecutable("clang++",work.path).ok()) compilers.push_back("clang++");
      else std::cout << "SKIP Clang runtime oracle: clang++ is not on PATH\n";
      for (const auto& compiler : compilers) for (const auto& bytes : {m.text,rendered,take(renderSource(disabled,&b)).provenance.text}) {
        { std::ofstream f(work.path / "oracle.cpp"); f << bytes; }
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
