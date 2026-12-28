// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/prune/native_gate.h"
#include "core/validate/preprocess.h"
#include <algorithm>
using namespace distill;
namespace {
struct Gate {
  test::TempDirectory temp;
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
    c.probe.searchLists.directories.push_back({"/judge/include",IncludeKind::system});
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
      r.stdoutText = std::find(s.argv.begin(),s.argv.end(),"-dU") != s.argv.end() ? du : pp;
      return r;
    };
    source("#include <bits/stdc++.h>\nint main() { return 0; }\n");
  }
  void source(std::string text) {
    m = {}; m.text = std::move(text); m.disabledReasons = {"native gate: pending"};
    for (std::size_t n = 1, i = 0; i < m.text.size(); ++i)
      if (!i || m.text[i-1] == '\n') m.lineMap.push_back(SourceLocation{"main.cpp",n++});
  }
  std::string run() { return applyNativeGate(m,c,&judge,options); }
  void blocked(std::string_view why) {
    const auto status = run();
    CHECK(status.starts_with("native gate: blocked:"));
    if (status.find(why) == status.npos) std::cerr << "Expected " << why << "; got " << status << '\n';
    CHECK(status.find(why) != status.npos);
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
