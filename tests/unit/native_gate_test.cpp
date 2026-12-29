// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/prune/native_gate.h"
#include "core/validate/preprocess.h"
#include "core/names/names.h"
#include <algorithm>
#include <map>
using namespace distill;
namespace {
// Installed-file shapes of the audited sites (GCC 15.2 / glibc 2.41), reduced
// to the lines that matter. The raw system-header scan reads these from disk.
const std::map<std::string,std::string> judgeTree{
  {"include/bits/stdc++.h", "// <bits/stdc++.h>\n#include <cstddef>\n#include <cfloat>\n#include <cmath>\n#include <random>\n"},
  {"include/random", "#include <bits/opt_random.h>\n"},
  {"include/stdlib.h", "#include <cstdlib>\nusing std::abs;\nusing std::div;\n"},
  {"include/math.h", "/* Get the architecture specific values:\n    FP_FAST_FMA\n    FP_FAST_FMAF\n    FP_FAST_FMAL */\n#include <bits/fp-fast.h>\n"},
  {"include/x86_64-linux-gnu/bits/opt_random.h", "#ifndef _BITS_OPT_RANDOM_H\n#define _BITS_OPT_RANDOM_H 1\n#ifdef __SSE3__\n#include <pmmintrin.h>\n#endif\n"
    "namespace std {\n#ifdef __SSE3__\n  void __generate();\n#endif\n}\n#endif\n"},
  {"include/x86_64-linux-gnu/bits/fp-fast.h", "/* Define FP_FAST_* macros. */\n#ifndef _MATH_H\n# error \"Never use <bits/fp-fast.h> directly; include <math.h> instead.\"\n#endif\n\n"
    "#ifdef __USE_ISOC99\n\n/* The GCC 4.6 compiler will define __FP_FAST_FMA{,F,L} if the fma{,f,l}\n   builtins are supported.  */\n"
    "# ifdef __FP_FAST_FMA\n#  define FP_FAST_FMA 1\n# endif\n\n# ifdef __FP_FAST_FMAF\n#  define FP_FAST_FMAF 1\n# endif\n\n"
    "# ifdef __FP_FAST_FMAL\n#  define FP_FAST_FMAL 1\n# endif\n\n#endif\n"},
  {"gcc/stddef.h", "typedef struct { long long __max_align_ll __attribute__((__aligned__(__alignof__(long long)))); } max_align_t;\n"},
  {"gcc/float.h", "/* __FLT_EVAL_METHOD_TS_18661_3__\n   Which always permits the values. */\n#undef FLT_EVAL_METHOD\n#ifdef __STDC_WANT_IEC_60559_TYPES_EXT__\n"
    "#define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__\n#else\n#define FLT_EVAL_METHOD\t__FLT_EVAL_METHOD__\n#endif\n"},
  {"gcc/pmmintrin.h", "#include <emmintrin.h>\n#include <mwaitintrin.h>\n\n#ifndef __SSE3__\n#pragma GCC push_options\n#pragma GCC target(\"sse3\")\n#define __DISABLE_SSE3__\n#endif /* __SSE3__ */\n"},
  {"gcc/emmintrin.h", "#include <xmmintrin.h>\n#ifndef __SSE2__\n#endif\n"},
  {"gcc/xmmintrin.h", "#include <mmintrin.h>\n#include <mm_malloc.h>\n#define _MM_SHUFFLE(fp3,fp2,fp1,fp0) 0\n"},
  {"gcc/mmintrin.h", "typedef int __m64 __attribute__ ((__vector_size__ (8), __may_alias__));\n"},
  {"gcc/mwaitintrin.h", "#ifndef __MWAIT__\n#pragma GCC push_options\n#pragma GCC target(\"mwait\")\n#endif\n"},
  {"gcc/mm_malloc.h", "#include <stdlib.h>\n"},
};
struct Gate {
  test::TempDirectory temp;
  std::filesystem::path judgeRoot = temp.path / "judge";
  Configuration c;
  Profile judge;
  PruningModel m;
  PruneWorkerOptions options;
  std::string pp = test::fixture("native/plain.E"), du = test::fixture("native/plain.dU");
  int calls = 0;
  Gate() {
    c.command = parseCompileCommand({"g++", "main.cpp", "-std=c++23", "-O2", "-march=native"},temp.path).value();
    c.kind = "check";
    c.probe.identity = {CompilerFamily::gcc,15,2,0};
    c.probe.dialect = {"c++23",false,202302};
    c.probe.triple = "x86_64-linux-gnu";
    c.probe.macros["__x86_64__"] = {false,{},false,"1"};
    c.probe.searchLists.directories.push_back({judgeRoot / "include",IncludeKind::system});
    c.probe.searchLists.directories.push_back({judgeRoot / "gcc",IncludeKind::system,false,true});
    for (const auto& [name,text] : judgeTree) header(name,text);
    judge.compiler = c.probe.identity; judge.dialect = c.probe.dialect; judge.triple = c.probe.triple;
    judge.flags = {"-O2","-march=native"};
    options.temporaryRoot = temp.path;
    options.runner = [&](const ProcessSpec& s) -> Result<ProcessResult> {
      ++calls;
      CHECK_EQ(s.argv.front(),pathToUtf8(c.command.compiler));
      CHECK(std::find(s.argv.begin(),s.argv.end(),"-march=native") != s.argv.end() || std::find(s.argv.begin(),s.argv.end(),"-mtune=native") != s.argv.end());
      CHECK(std::find(s.argv.begin(),s.argv.end(),"-O2") != s.argv.end());
      CHECK(std::find(s.argv.begin(),s.argv.end(),"-E") != s.argv.end());
      CHECK(std::find(s.argv.begin(),s.argv.end(),"-dU") != s.argv.end() || std::find(s.argv.begin(),s.argv.end(),"-dD") != s.argv.end());
      CHECK(s.maxOutputBytes == options.maxOutputBytes);
      CHECK(s.timeout <= options.timeout);
      ProcessResult r; r.exitCode = 0;
      r.stdoutText = judgePaths(std::find(s.argv.begin(),s.argv.end(),"-dU") != s.argv.end() ? du : pp);
      return r;
    };
    source("#include <bits/stdc++.h>\nint main() { return 0; }\n");
  }
  void source(std::string text) {
    m = {}; m.text = std::move(text); m.disabledReasons = {"native gate: pending"};
    for (std::size_t n = 1, i = 0; i < m.text.size(); ++i)
      if (!i || m.text[i-1] == '\n') m.lineMap.push_back(SourceLocation{"main.cpp",n++});
  }
  // Fixture traces name /judge/...; the files live in the temporary tree.
  std::string judgePaths(std::string text) const {
    // Escape like GCC's line markers (Windows paths contain backslashes).
    std::string escaped;
    for (const char ch : pathToUtf8(judgeRoot)) { if (ch == '\\' || ch == '"') escaped += '\\'; escaped += ch; }
    const auto root = "\"" + escaped + '/';
    for (auto pos = text.find("\"/judge/"); pos != text.npos; pos = text.find("\"/judge/",pos + root.size()))
      text.replace(pos,8,root);
    return text;
  }
  void header(const std::string& name, const std::string& text) const {
    std::filesystem::create_directories((judgeRoot / name).parent_path());
    temp.write(std::filesystem::path("judge") / name,text);
  }
  void replace(std::string& text, std::string_view from, std::string_view to) const {
    const auto pos = text.find(from); CHECK(pos != text.npos);
    if (pos != text.npos) text.replace(pos,from.size(),to);
  }
  std::string run() { return applyNativeGate(m,c,&judge,options); }
  void blocked(std::string why) {
    if (why.find(pathToUtf8(judgeRoot)) == why.npos)
      for (auto pos = why.find("/judge/"); pos != why.npos; pos = why.find("/judge/",pos + 1)) {
        why.replace(pos,7,pathToUtf8(judgeRoot) + '/'); pos += pathToUtf8(judgeRoot).size();
      }
    const auto status = run();
    CHECK(status.starts_with("native gate: blocked:"));
    // Paths mix separators on Windows; compare them independently of that.
    auto slashes = [](std::string text) { std::replace(text.begin(),text.end(),'\\','/'); return text; };
    const bool found = slashes(status).find(slashes(why)) != std::string::npos;
    if (!found) std::cerr << "Expected " << why << "; got " << status << '\n';
    CHECK(found);
    CHECK(!m.disabledReasons.empty());
    CHECK(std::find(m.disabledReasons.begin(),m.disabledReasons.end(),"native gate: pending") == m.disabledReasons.end());
  }
};
}
TEST(native_gate_plain_bits_passes_and_preserves_argv_and_other_gates) {
  Gate g; const auto args = g.c.command.buildArgv("flat.cpp","a.out",true,{});
  g.m.disabledReasons.push_back("unrelated existing gate");
  CHECK_EQ(g.run(),"native gate: passed (A21; GCC 15.2 inventory)");
  CHECK_EQ(g.calls,2); CHECK_EQ(g.m.disabledReasons,std::vector<std::string>{"unrelated existing gate"});
  CHECK_EQ(g.c.command.buildArgv("flat.cpp","a.out",true,{}),args);
  for (const auto* option : {"-mtune=native", "-march=native"}) {
    Gate h; h.c.command.args.pop_back(); h.c.command.args.push_back({{option},Class::modelled, std::string(option).substr(0,7),"native"});
    CHECK(h.run().starts_with("native gate: passed"));
  }
  Gate timus; timus.judge.compiler.major = timus.c.probe.identity.major = 13;
  timus.judge.triple = timus.c.probe.triple = "x86_64-w64-mingw32";
  CHECK_EQ(timus.run(),"native gate: passed (A21; GCC 13.2 inventory)");
  Gate both;
  both.c.command.args.push_back({{"-mtune=native"},Class::modelled,"-mtune=","native"});
  both.m.disabledReasons.push_back("native gate: pending");
  CHECK(both.run().starts_with("native gate: passed")); CHECK(both.m.disabledReasons.empty());
}
TEST(native_gate_scope_fails_closed) {
  for (const auto* option : {"-mcpu=native", "-march=haswell", "-mtune=generic", "-m32", "-mavx2", "-mfpmath=sse", "-mlong-double-64", "--param=destructive-interference-size=128"}) {
    Gate g; g.c.command.args.push_back({{option},Class::unmodelled,option,{}}); g.blocked(option); CHECK_EQ(g.calls,0);
  }
  { Gate g; g.c.command.args.push_back({{"-m64"},Class::modelled,"-m64",{}}); CHECK(g.run().starts_with("native gate: passed")); }
  { Gate g; g.judge.compiler.major = 14; g.blocked("inventory"); }
  { Gate g; g.judge.compiler.minor = 3; g.blocked("inventory"); }
  { Gate g; g.judge.compiler.patch = 1; g.blocked("inventory"); }
  { Gate g; g.judge.compiler.family = CompilerFamily::clang; g.blocked("inventory"); }
  { Gate g; g.c.probe.identity.minor = 3; g.blocked("compiler unavailable"); }
  { Gate g; g.c.kind = "local"; g.blocked("compiler unavailable"); }
  { Gate g; g.judge.dialect.name = "gnu++23"; g.blocked("outside header inventory"); }
  { Gate g; g.c.probe.dialect.name = "gnu++23"; g.blocked("compiler unavailable"); }
  { Gate g; g.c.probe.triple = "aarch64-linux-gnu"; g.blocked("TARGET_64BIT"); }
  { Gate g; g.c.probe.macros.clear(); g.blocked("TARGET_64BIT"); }
  { Gate g; g.judge.triple = "x86_64-w64-mingw32"; g.blocked("outside header inventory"); }
  { Gate g; g.c.command.responseFile = true; g.blocked("opaque command"); }
  { Gate g; CHECK(applyNativeGate(g.m,g.c,nullptr,g.options).find("profile unavailable") != std::string::npos); }
  { Gate g; g.c.command.args.pop_back(); CHECK(g.run().empty()); CHECK_EQ(g.calls,0); }
}
TEST(native_gate_all_user_constructs_and_identifier_boundaries) {
  for (const auto* text : {"_mm_add_ps(a,b)", "__m64 a;", "__m128d a;", "__m256i a;", "__m512 a;", "__mmask16 a;",
      "__builtin_ia32_pause();", "__builtin_cpu_supports(\"avx\");", "#if __has_builtin(foo)\n#endif",
      "__attribute__((target(\"avx\"))) void f();", "[[gnu::target_clones(\"default\")]] void f();",
      "[[gnu::optimize(\"O3\")]] void f();", "__attribute__((__target__(\"sse\"))) void f();",
      "asm(\"\");", "__asm__(\"\");", "__asm(\"\");", "__attribute__((vector_size(16))) int a;",
      "__attribute__((__vector_size__(16))) int a;",
      "typedef int V __attribute__((mode(V8SI)));", "typedef int V __attribute__((__mode__(__V8SI__)));",
      "struct __attribute__((aligned)) S {};", "struct __attribute__((__aligned__)) S {};",
      "bool b = __atomic_always_lock_free(16, 0);", "bool b = __atomic_is_lock_free(16, 0);", "_Float16 a;", "__bf16 a;", "__float128 a;", "_Float128 a;", "__fp16 a;", "__float80 a;",
      "auto x = 1.0f16;", "auto x = 1.0bf16;", "auto x = 1.0Q;", "auto x = 0x1.fp2w;",
      "std::normal_distribution<double>::__generate(a,b,c);", "#pragma GCC target(\"avx2\")", "#pragma GCC optimize(\"O3\")",
      "#if __AVX2__\nint x;\n#endif", "#define ALIAS __AVX2__\n#if ALIAS\n#endif", "#ifdef __SSE3__\n#endif"}) {
    Gate g; g.source(std::string(text) + '\n'); g.blocked("main.cpp:1"); CHECK_EQ(g.calls,0);
  }
  Gate g; g.source("// __AVX2__ _mm_add_ps\nconst char* s = R\"(target __generate __has_builtin)\";\nint my__AVX2__name, optimize_count;\n");
  CHECK(g.run().starts_with("native gate: passed"));
}
TEST(native_gate_remaining_models_and_multiline_token_locations) {
  for (const auto major : {13,15}) {
    for (const auto& [name,scope] : nativeDependencies({CompilerFamily::gcc,major,2,0})) {
      (void)scope;
      Gate g;
      g.judge.compiler.major = g.c.probe.identity.major = major;
      if (major == 13) g.judge.triple = g.c.probe.triple = "x86_64-w64-mingw32";
      g.source("#if " + name + "\nint x;\n#endif\n");
      g.blocked("native-model identifier " + name + " at main.cpp:1");
      CHECK_EQ(g.calls,0);
    }
  }
  { Gate g; g.source("int x; /* comment\ncontinued */ __m128 y;\n"); g.blocked("main.cpp:2"); }
  { Gate g; g.pp = "# 48 \"user.hpp\"\nint x; /* comment\ncontinued */ __m128 y;\n"; g.blocked("user.hpp:49"); }
}
TEST(native_gate_pasted_queries_and_expanded_user_constructs) {
  { Gate g; g.source("#define CAT_(a,b) a##b\n#define CAT(a,b) CAT_(a,b)\n#if CAT(__has_,builtin)(foo)\n#endif\n"); g.blocked("token-pasting"); }
  // A macro in an included header can introduce forbidden user tokens. The
  // marker at expansion, rather than the definition, decides whose tokens.
  for (const auto* construct : {"__has_builtin(foo)", "_mm_add_ps(a,b)", "__generate(a,b,c)", "[[gnu::target(\"avx\")]] void f();", "#pragma GCC target(\"avx\")", "__builtin_cpu_init()"}) {
    Gate g; g.pp = "# 48 \"user.hpp\"\n" + std::string(construct) + '\n'; g.blocked("after preprocessing at user.hpp:48"); CHECK_EQ(g.calls,2);
  }
}
TEST(native_gate_headers_including_transitive_exclusions) {
  for (const auto* h : {"experimental/simd", "experimental/bits/simd.h", "experimental/bits/simd_detail.h", "bits/opt_random.h", "bits//opt_random.h", "bits/../bits/opt_random.h", "experimental/./simd"}) {
    Gate g; g.source("#include <" + std::string(h) + ">\nint main() {}\n"); g.blocked("excluded header"); CHECK_EQ(g.calls,0);
  }
  for (const auto* h : {"experimental/simd", "experimental/bits/simd_math.h"}) {
    Gate g; g.du = "# 1 \"/judge/include/" + std::string(h) + "\" 1 3\nint x;\n"; g.blocked("excluded transitive header");
  }
  { Gate g; g.source("#include HEADER\n"); g.blocked("computed include"); }
  // The native gate must never clear the existing nonstandard-header reason.
  { Gate g; g.m.disabledReasons.push_back("non-standard system header: x.h"); g.run(); CHECK_EQ(g.m.disabledReasons.size(),1u); }
}
TEST(native_gate_trace_consultations_are_attributed_and_inventory_limited) {
  for (const auto* line : {"#define __AVX2__ 1", "#undef __AVX2__", "#define __SSE3__ 1"}) {
    Gate g; g.du = "# 22 \"main.cpp\"\n" + std::string(line) + "\nint main(){}\n"; g.blocked("consultation");
  }
  for (const auto* path : {"/judge/include/bits/c++config.h", "/arbitrary/bits/opt_random.h", "user.hpp"}) {
    Gate g; g.du = "# 45 \"" + std::string(path) + "\" 1 3\n#undef __SSE3__\nint x;\n"; g.blocked(path == std::string_view("/arbitrary/bits/opt_random.h") ? "excluded transitive header" : "consultation");
  }
  { Gate g; g.du = test::fixture("native/plain.dU"); const auto pos = g.du.find("__SSE3__"); g.du.replace(pos,8,"__AVX2__"); g.blocked("consultation __AVX2__"); }
  { Gate g; g.du = "# 1 \"/judge/include/bits/opt_random.h\" 1 3\n#undef __SSE3__\nint x;\n"; g.blocked("excluded transitive header"); }
  // -dU omits the undefined model name itself when it is evaluated through an
  // alias. The reported alias body is still a CPU-dependent consultation.
  for (const auto* file : {"main.cpp", "/judge/include/bits/c++config.h"}) {
    Gate g; g.du = "# 22 \"" + std::string(file) + "\" 3\n#define ALIAS __AVX2__\n";
    g.blocked("CPU consultation __AVX2__ at " + std::string(file) + ":22");
  }
}

TEST(native_gate_system_macro_generated_queries_do_not_escape_token_scans) {
  for (const auto* body : {"#define SYS_CAT(a,b) a ## b\n", "#define SYS_CAT(a,b) __has_builtin(a)\n", "#define SYS_CAT(a,b) __AVX2__\n"}) {
    Gate g;
    g.source("#if INDIRECT(__has_,builtin)(__builtin_expect)\nint x;\n#endif\nint main(){}\n");
    g.pp = "# 1 \"/judge/include/sys/cdefs.h\" 1 3\n" + std::string(body) +
      "#define INDIRECT SYS_CAT\n#undef SYS_CAT\n# 1 \"main.cpp\" 2\nint main(){}\n";
    g.blocked("user macro INDIRECT at main.cpp:1 can expand to");
  }
}
TEST(native_gate_attribute_names_count_only_inside_attribute_specifiers) {
  // Library Checker sweep false blocks: ordinary identifiers named like
  // attributes (uint64 const target, mode, aligned) are not attributes.
  { Gate g; g.source("using uint64 = unsigned long long;\nuint64 const target = 1; int mode = 2, aligned = 3, optimize = 4, vector_size = 5;\n"
      "struct S { int target_clones; int __mode__; } s;\nint __attribute__((aligned(16))) a; alignas(16) int b; [[gnu::aligned(8)]] int c;\n"
      "int __attribute__((__aligned__ (__alignof__(long long)), cleanup(target))) d;\n"
      "int f(int target) { return s.target_clones + target; }\n#define TARGET target\nint g() { return TARGET + mode; }\nint main() {}\n");
    CHECK(g.run().starts_with("native gate: passed")); CHECK_EQ(g.calls,2); }
  for (const auto* text : {"__attribute__((target(\"avx\"))) void f();", "[[gnu::target(\"avx\")]] void f();",
      "[[__gnu__::__target__(\"avx\")]] void f();", "[[using gnu: target(\"avx\")]] void f();", "[[target(\"avx\")]] void f();",
      "__attribute((mode(V8SI))) typedef int V;", "typedef int V __attribute__((__mode__(__DI__)));",
      "struct __attribute__((packed, aligned)) S {};", "int x __attribute__((aligned()));", "[[gnu::aligned()]] int y;", "[[gnu::aligned]] int a;", "[[gnu::__aligned__, gnu::unused]] int a;",
      "__declspec(target(\"avx\")) void f();", "int v __attribute__((vector_size(16)));", "<:<:gnu::optimize(\"O3\"):>:> void f();",
      "#define ATTR __attribute__((target_clones(\"avx2\",\"default\")))", "_Pragma(\"GCC optimize(\\\"O3\\\")\")",
      "#pragma GCC push_options\n#pragma GCC target(\"avx2\")"}) {
    Gate g; g.source(std::string(text) + '\n'); g.blocked("main.cpp:"); CHECK_EQ(g.calls,0);
  }
  { Gate g; g.source("void f() __attribute__((\n  __optimize__(\"O3\")));\n"); g.blocked("forbidden attribute __optimize__ at main.cpp:2"); }
  // Macro-supplied attributes are checked in the expanded user tokens, also
  // when the attribute spans lines.
  { Gate g; g.pp = "# 48 \"user.hpp\"\nint x __attribute__((__aligned__));\n"; g.blocked("bare __aligned__ attribute after preprocessing at user.hpp:48"); CHECK_EQ(g.calls,2); }
  { Gate g; g.pp = "# 48 \"user.hpp\"\nvoid f() __attribute__((\n__target__(\"avx\")));\n"; g.blocked("forbidden attribute __target__ after preprocessing at user.hpp:49"); }
  { Gate g; g.pp = "# 48 \"user.hpp\"\n#pragma GCC optimize(\"O3\")\n"; g.blocked("pragma after preprocessing at user.hpp:48"); }
  // System macros: attribute context makes them dangerous, plain names do not.
  { Gate g; g.source("SYS_TARGET(\"avx\") void f();\nint main(){}\n");
    g.pp = "# 1 \"/judge/include/sys/cdefs.h\" 1 3\n#define SYS_TARGET(x) __attribute__((__target__(x)))\n# 1 \"main.cpp\" 2\nint main(){}\n";
    g.blocked("user macro SYS_TARGET at main.cpp:1 can expand to forbidden attribute __target__"); }
  { Gate g; g.header("include/sys/cdefs.h","#define SYS_ID(target) (target)\n"); g.source("int main() { return SYS_ID(0); }\n");
    g.pp = "# 1 \"/judge/include/sys/cdefs.h\" 1 3\n#define SYS_ID(target) (target)\n# 1 \"main.cpp\" 2\nint main() { return (0); }\n";
    CHECK(g.run().starts_with("native gate: passed")); }
}
TEST(native_gate_trusts_gcc_internal_headers_and_confines_intrinsics) {
  // Sweep false block: max_align_t's __aligned__ in GCC's stddef.h.
  { Gate g; CHECK(g.pp.find("__aligned__(__alignof__(long long))") != std::string::npos);
    CHECK(g.pp.find("__vector_size__") != std::string::npos); CHECK(g.run().starts_with("native gate: passed")); }
  // Pruning refuses these as direct user includes (non-standard system header).
  for (const auto* h : {"immintrin.h", "x86intrin.h", "pmmintrin.h", "emmintrin.h", "mm_malloc.h", "intrin.h", "cpuid.h"})
    CHECK(!isStandardHeader(h));
  // Transitively, intrinsic headers are confined to opt_random.h under <random>.
  for (const auto* h : {"/judge/gcc/immintrin.h", "/judge/gcc/x86intrin.h", "/judge/include/intrin.h", "/judge/gcc/pmmintrin.h"}) {
    Gate g; g.du = "# 0 \"flat.cpp\"\n# 1 \"/judge/include/bits/stdc++.h\" 1 3\n# 1 \"" + std::string(h) + "\" 1 3\n"
      "# 2 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"main.cpp\" 2\nint main(){}\n";
    g.blocked("outside the audited <random> SSE3 path");
  }
  { Gate g; g.replace(g.du,"# 1 \"/judge/gcc/pmmintrin.h\" 1 3\n","# 1 \"/judge/gcc/pmmintrin.h\" 1 3\n# 1 \"/judge/gcc/immintrin.h\" 1 3\n# 2 \"/judge/gcc/pmmintrin.h\" 2 3\n");
    g.blocked("included only on the SSE3 <random> path"); }
  // Any other first inclusion on the SSE3 branch differs between CPUs.
  { Gate g; g.replace(g.du,"# 2 \"/judge/gcc/mm_malloc.h\" 2 3\n","# 2 \"/judge/gcc/mm_malloc.h\" 2 3\n# 1 \"/judge/include/errno.h\" 1 3\n# 3 \"/judge/gcc/mm_malloc.h\" 2 3\n");
    g.blocked("/judge/include/errno.h included only on the SSE3 <random> path"); }
  // A host without SSE3 cannot show what the judge's SSE3 branch includes.
  { Gate g; g.du = "# 0 \"flat.cpp\"\n# 1 \"/judge/include/bits/stdc++.h\" 1 3\n# 1 \"/judge/include/random\" 1 3\n"
      "# 3 \"/judge/include/x86_64-linux-gnu/bits/opt_random.h\" 1 3\n#undef __SSE3__\n# 2 \"/judge/include/random\" 2 3\n"
      "# 2 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"main.cpp\" 2\nint main(){}\n";
    g.blocked("analysis host CPU without SSE3"); }
  // The libstdc++ <stdlib.h> wrapper, first reached through the SSE3 branch,
  // adds std::abs/std::div overloads to the global namespace.
  for (const auto* use : {"abs(-1)", "::abs(-1)", "div(7,2).quot"}) {
    Gate g; g.replace(g.pp,"int main() { return 0; }","int main() { return " + std::string(use) + "; }");
    g.blocked("global " + std::string(std::string_view(use).substr(std::string_view(use).find_first_not_of(':'),3)) + " at main.cpp:1: the SSE3-only <stdlib.h> wrapper");
  }
  for (const auto* use : {"std::abs(-1)", "::std::div(7,2).quot", "s.abs", "p->div"}) {
    Gate g; g.replace(g.pp,"int main() { return 0; }","int main() { return " + std::string(use) + "; }");
    CHECK(g.run().starts_with("native gate: passed"));
  }
  { Gate g; // Included before <random> (as on MinGW), the wrapper adds nothing.
    for (auto* trace : {&g.du, &g.pp})
      g.replace(*trace,"# 1 \"/judge/gcc/stddef.h\" 1 3\n","# 1 \"/judge/include/stdlib.h\" 1 3\n# 2 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/gcc/stddef.h\" 1 3\n");
    g.replace(g.pp,"int main() { return 0; }","int main() { return abs(-1); }");
    CHECK(g.run().starts_with("native gate: passed")); }
  // Names declared only by the SSE3-path intrinsic headers stay forbidden.
  for (const auto* name : {"_m_empty", "__m16", "__m32_u", "__v4sf", "_MM_SHUFFLE", "_CMP_EQ_OQ", "__x86_float_u", "__DISABLE_SSE3__", "_PMMINTRIN_H_INCLUDED"}) {
    Gate g; g.source("int " + std::string(name) + ";\n"); g.blocked("target intrinsic/type " + std::string(name) + " at main.cpp:1");
  }
}
TEST(native_gate_raw_scan_of_traced_system_headers) {
  // Soundness gap: -dU reports nothing for an undefined name tested in a
  // C/CRT header; the raw scan reads the file itself.
  for (const auto* body : {"#ifdef __AVX2__\nint fast;\n#endif\n", "#if 0\n#if __AVX512F__\n#endif\n#endif\n", "/* __AVX2__ */\n",
      "#define WIDE_OK __SSE4_2__\n", "#if __AV\\\nX2__\n#endif\n", "#ifdef FP_FAST_FMA\n#endif\n"}) {
    Gate g; g.header("include/sys/cpu.h",body);
    g.replace(g.du,"# 4 \"/judge/include/bits/stdc++.h\" 2 3\n","# 4 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/include/sys/cpu.h\" 1 3\n# 5 \"/judge/include/bits/stdc++.h\" 2 3\n");
    g.blocked("in system header " + pathToUtf8(g.judgeRoot / "include/sys/cpu.h") + ":");
  }
  { Gate g; g.replace(g.pp,"# 1 \"/judge/gcc/stddef.h\" 1 3\n","# 1 \"/judge/include/missing.h\" 1 3\n# 2 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/gcc/stddef.h\" 1 3\n");
    g.blocked("cannot read system header"); }
  // Audited sites are matched on content, not only on the file name.
  const std::vector<std::pair<std::string,std::string>> changed{
    {"include/x86_64-linux-gnu/bits/fp-fast.h", "\n#ifdef __FP_FAST_FMA\n#define FAST 1\n#endif\n"},
    {"include/x86_64-linux-gnu/bits/opt_random.h", "\n#ifdef __SSE3__\n#endif\n"},
    {"include/x86_64-linux-gnu/bits/opt_random.h", "\n#if __AVX2__\n#endif\n"},
    {"gcc/pmmintrin.h", "\n#ifdef __SSE4_1__\n#endif\n"},
    {"gcc/float.h", "\nconst char* s = \"__FLT_EVAL_METHOD_TS_18661_3__\";\n"},
    {"gcc/float.h", "\nint x = __FLT_EVAL_METHOD_TS_18661_3__;\n"},
    {"include/math.h", "\n#ifdef FP_FAST_FMA\n#endif\n"},
    {"include/math.h", "\n/* __FP_FAST_FMA */\n"}};
  for (const auto& [file,suffix] : changed) {
    Gate g; g.header(file,judgeTree.at(file) + suffix); g.blocked(pathToUtf8(g.judgeRoot / file));
  }
  // The audited FLT_EVAL_METHOD definition blocks once it is active.
  { Gate g; g.replace(g.pp,"#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__","#define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__");
    g.blocked("system macro FLT_EVAL_METHOD expands to native-model name __FLT_EVAL_METHOD_TS_18661_3__"); }
  // Sweep false block: glibc's __FP_FAST_FMA consultation passes; others do not.
  { Gate g; CHECK(g.du.find("#define __FP_FAST_FMA 1") != std::string::npos); CHECK(g.run().starts_with("native gate: passed")); }
  { Gate g; g.replace(g.du,"# 1 \"/judge/include/random\" 1 3\n","namespace std {}\n# 7 \"/judge/include/cmath\" 1 3\n#define __FP_FAST_FMAF 1\n# 5 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/include/random\" 1 3\n");
    g.blocked("CPU consultation __FP_FAST_FMAF at /judge/include/cmath:7"); }
  // GCC prints queued -dU records at the next text line or #define, which can
  // be inside the next included header (opt_random.h:33 -> pmmintrin.h:1) or
  // back in the includer: such delayed records of the audited names pass.
  { Gate g; g.replace(g.du,"#define __SSE3__ 1\n# 1 \"/judge/gcc/pmmintrin.h\" 1 3\n","# 1 \"/judge/gcc/pmmintrin.h\" 1 3\n#define __SSE3__ 1\n");
    g.replace(g.du,"#undef __FP_FAST_FMAF\n#undef __FP_FAST_FMAL\n# 5 \"/judge/include/math.h\" 2 3\n","# 5 \"/judge/include/math.h\" 2 3\n#undef __FP_FAST_FMAF\n#undef __FP_FAST_FMAL\n");
    CHECK(g.run().starts_with("native gate: passed")); }
  { Gate g; g.replace(g.du,"#define __SSE3__ 1\n# 1 \"/judge/gcc/pmmintrin.h\" 1 3\n","# 1 \"/judge/gcc/pmmintrin.h\" 1 3\nvoid f();\n#define __SSE3__ 1\n");
    g.blocked("CPU consultation __SSE3__ at /judge/gcc/pmmintrin.h:2"); }
  // Unspelled names: system directives that paste or query CPU builtins.
  const std::vector<std::pair<std::string,std::string>> generated{
    {"#define SYS_CAT(a,b) a ## b\n#if SYS_CAT(__AV,X2__)\n#endif\n", "can generate a native-model name through SYS_CAT (paste a ## b"},
    {"#define SYS_CAT(a,b) a ## b\n#define SYS_WRAP(x) SYS_CAT(__,x)\n#if 0\n#elif SYS_WRAP(AVX2__)\n#endif\n", "through SYS_WRAP"},
    {"#define SYS_TUNE(x) __tune_ ## x ## __\n#if SYS_TUNE(znver4)\n#endif\n", "through SYS_TUNE (paste __tune_ ## x ## __"},
    {"#if __has_builtin(__builtin_ia32_pause)\n#endif\n", "CPU builtin __builtin_ia32_pause in system directive"},
    {"#define SYS_B(x) __builtin_ ## x\n#if __has_builtin(SYS_B(ia32_pause))\n#endif\n", "through SYS_B"},
    {"#define CPU_NAME __builtin_ia32_addps256\n#define HAS_CPU(x) __has_builtin(x)\n#if HAS_CPU(CPU_NAME)\n#endif\n", "can query a CPU builtin through CPU_NAME"},
    {"#define CPU_NAME __builtin_ia32_addps256\n#define CPU_ALIAS CPU_NAME\n#if __has_builtin(CPU_ALIAS)\n#endif\n", "through CPU_ALIAS"}};
  for (const auto& [body,why] : generated) {
    Gate g; g.header("include/sys/cpu.h",body);
    g.replace(g.du,"# 4 \"/judge/include/bits/stdc++.h\" 2 3\n","# 4 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/include/sys/cpu.h\" 1 3\n# 5 \"/judge/include/bits/stdc++.h\" 2 3\n");
    std::string defines;
    for (std::size_t pos = 0; (pos = body.find("#define",pos)) != body.npos; pos = body.find('\n',pos)) defines += body.substr(pos,body.find('\n',pos) + 1 - pos);
    g.replace(g.pp,"# 4 \"/judge/include/bits/stdc++.h\" 2 3\n","# 4 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/include/sys/cpu.h\" 1 3\n" + defines + "# 5 \"/judge/include/bits/stdc++.h\" 2 3\n");
    g.blocked(why);
  }
  // Pastes that cannot spell such a name, and definedness tests, pass.
  { Gate g; const std::string body = "#define __GLIBC_USE(F) __GLIBC_USE_ ## F\n#define SYS_CAT(a,b) a ## b\n#if __GLIBC_USE (ISOC2X)\n#endif\n#if defined SYS_CAT || defined(SYS_CAT)\n#endif\n#ifdef SYS_CAT\n#endif\n";
    g.header("include/sys/cpu.h",body);
    g.replace(g.du,"# 4 \"/judge/include/bits/stdc++.h\" 2 3\n","# 4 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/include/sys/cpu.h\" 1 3\n# 5 \"/judge/include/bits/stdc++.h\" 2 3\n");
    g.replace(g.pp,"# 4 \"/judge/include/bits/stdc++.h\" 2 3\n","# 4 \"/judge/include/bits/stdc++.h\" 2 3\n# 1 \"/judge/include/sys/cpu.h\" 1 3\n"
      "#define __GLIBC_USE(F) __GLIBC_USE_ ## F\n#define SYS_CAT(a,b) a ## b\n# 5 \"/judge/include/bits/stdc++.h\" 2 3\n");
    CHECK(g.run().starts_with("native gate: passed")); }
  { Gate g; g.replace(g.du,"#undef __FP_FAST_FMAL\n","#undef __FP_FAST_FMAL\n#define FP_FAST_FMA 1\n"); g.blocked("CPU consultation FP_FAST_FMA"); }
  for (const auto* text : {"#ifdef FP_FAST_FMA\n#endif", "int x = FP_FAST_FMAF;", "#if defined(FP_FAST_FMAL)\n#endif"}) {
    Gate g; g.source(std::string(text) + '\n'); g.blocked("native-derived identifier FP_FAST_FMA"); CHECK_EQ(g.calls,0);
  }
  // Both audited judges: the MinGW GCC 13.2 tree has the same sites minus glibc.
  { Gate g; g.judge.compiler.major = g.c.probe.identity.major = 13; g.judge.triple = g.c.probe.triple = "x86_64-w64-mingw32";
    CHECK_EQ(g.run(),"native gate: passed (A21; GCC 13.2 inventory)"); }
}
TEST(native_gate_preprocessor_limits_and_unavailability) {
  for (int failure = 0; failure < 8; ++failure) {
    Gate g; g.options.runner = [failure](const ProcessSpec&) -> Result<ProcessResult> {
      if (failure == 0) return Error{"compiler missing"};
      ProcessResult r; r.exitCode = failure == 1 ? 1 : 0;
      r.timedOut = failure == 2; r.stdoutTruncated = failure == 3; r.stderrTruncated = failure == 4;
      if (failure == 5) r.signal = 9;
      r.stdoutText = failure == 6 ? "# 1 malformed\n" : "int x;\n";
      return r;
    }; g.blocked(failure == 0 ? "unavailable" : failure < 6 ? "limit" : failure == 6 ? "invalid judge line marker" : "incomplete");
  }
  { Gate g; g.options.timeout = std::chrono::milliseconds(0); g.blocked("deadline"); CHECK_EQ(g.calls,0); }
  { Gate g; g.options.deadline = std::chrono::steady_clock::now(); g.blocked("deadline"); CHECK_EQ(g.calls,0); }
  { Gate g; auto traceRunner = g.options.runner;
    g.options.runner = [&](const ProcessSpec& s) -> Result<ProcessResult> {
      if (std::find(s.argv.begin(),s.argv.end(),"-dD") != s.argv.end()) return Error{"expanded output unavailable"};
      return traceRunner(s);
    };
    g.blocked("expanded output unavailable");
  }
}
TEST(native_gate_prepare_leaves_pending_and_build_flags_intact) {
  Gate g; ResolveResult flat; flat.text = g.m.text; flat.lineMap = g.m.lineMap;
  const auto prepared = preparePruning(g.c,{},flat,&g.judge); CHECK(prepared.ok());
  if (!prepared.ok()) return;
  CHECK(std::find(prepared.value().disabledReasons.begin(),prepared.value().disabledReasons.end(),"native gate: pending") != prepared.value().disabledReasons.end());
  CHECK(std::find(prepared.value().untranslatedOptions.begin(),prepared.value().untranslatedOptions.end(),"-march=native") != prepared.value().untranslatedOptions.end());
  const auto argv = g.c.command.buildArgv("flat.cpp","a.out",true,{});
  CHECK(std::find(argv.begin(),argv.end(),"-march=native") != argv.end());
}
TEST(native_gate_real_gcc15_preprocessing_plumbing_and_du_blind_spots) {
  test::TempDirectory temp;
  const auto compiler = resolveExecutable("g++-15",temp.path);
  if (!compiler.ok()) throw test::Skip{"g++-15 unavailable"};
  temp.write("probe.cpp", "#include <bits/stdc++.h>\n#define ALIAS __AVX2__\n#if __AVX2__\nint direct;\n#endif\n#if ALIAS\nint alias;\n#endif\n#define CAT_(a,b) a##b\n#define CAT(a,b) CAT_(a,b)\n#if CAT(__has_,builtin)(__builtin_ia32_pause)\nint query;\n#endif\nint main(){}\n");
  ProcessSpec spec; spec.cwd = temp.path; spec.maxOutputBytes = 32*1024*1024;
  spec.argv = {pathToUtf8(compiler.value()),"-std=c++23","-march=native","-U__AVX2__","-E","probe.cpp"};
  auto pp = runProcess(spec); CHECK(pp.ok()); if (!pp.ok()) return;
  CHECK_EQ(pp.value().exitCode,0); CHECK(!pp.value().stdoutTruncated); CHECK(parsePreprocessed(pp.value().stdoutText).ok());
  temp.write("queries.cpp",test::read(temp.path / "probe.cpp").substr(std::string("#include <bits/stdc++.h>\n").size()));
  spec.argv.back() = "queries.cpp";
  spec.argv.push_back("-dU"); auto du = runProcess(spec); CHECK(du.ok()); if (!du.ok()) return;
  CHECK_EQ(du.value().exitCode,0); CHECK(!du.value().stdoutTruncated);
  CHECK(du.value().stdoutText.find("#undef __AVX2__") == std::string::npos);
  CHECK(du.value().stdoutText.find("#define ALIAS __AVX2__") != std::string::npos);
  CHECK(du.value().stdoutText.find("#define __has_builtin") == std::string::npos);
}

TEST(native_gate_real_check_configuration_refuses_non_x86_target) {
  Gate g; const auto compiler = resolveExecutable("g++-15",g.temp.path);
  if (!compiler.ok()) throw test::Skip{"g++-15 unavailable"};
  g.c.command.compiler = compiler.value();
  ProbeOptions options; options.temporaryRoot = g.temp.path;
  const auto probe = probeCompiler(compiler.value(),g.c.command,options);
  CHECK(probe.ok()); if (!probe.ok()) return;
  g.c.probe = probe.value(); g.options.runner = runProcess;
  if (!g.c.probe.triple.starts_with("x86_64-")) g.blocked("TARGET_64BIT");
  else if (g.c.probe.identity.major != 15 || g.c.probe.identity.minor != 2 || g.c.probe.identity.patch != 0)
    g.blocked("compiler unavailable");
  else CHECK(g.run().starts_with("native gate: passed"));
}
