// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/profile/profile.h"
#include "core/resolve/facts.h"
#include "core/profile/toml.h"
#include "core/profile/sha256.h"
#include "core/report/report.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <iomanip>
#include <sstream>
#include <tuple>
using namespace distill;
namespace {
std::filesystem::path profileFixture(const char* file) { return std::filesystem::path(DISTILL_PROFILE_FIXTURES) / file; }
std::string replace(std::string text, std::string_view before, std::string_view after) {
  auto pos = text.find(before);
  if (pos == text.npos) throw std::runtime_error("test replacement not found");
  text.replace(pos, before.size(), after);
  return text;
}
std::string quotedPath(const std::filesystem::path& path) {
  std::ostringstream out; out << std::quoted(pathToUtf8(path)); return out.str();
}
std::string allowProfile() {
  auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  text = replace(text, "predefined = \"mingw-predefined.txt\"", "");
  return text;
}
Result<Profile> synthetic(std::string text, std::string snapshot = test::read(profileFixture("mingw-predefined.txt"))) {
  return parseProfile(text, "mingw-gcc14-cpp23.toml", [snapshot](const auto&) -> Result<std::string> { return snapshot; });
}
void badProfile(const std::string& text, std::string_view reason) {
  auto result = synthetic(text);
  CHECK(!result.ok());
  if (!result.ok()) {
    CHECK(result.error().message.starts_with("mingw-gcc14-cpp23.toml:"));
    CHECK(result.error().message.find(reason) != std::string::npos);
  }
}
}
TEST(profile_toml_accepted_strings_keys_comments_arrays_tables) {
  const auto result = parseProfileToml(R"toml(# comment
bare-key = "é # still string" # trailing comment
"quoted key" = 'literal \n " #'
'key2' = "\\ \" \n \t \u03b1 \U0001F600"
array = ["a", # comment
 'b',
]
empty = []
compiler = { family = "gcc", 'version' = '14.2' }
table = {}
)toml", "test");
  CHECK(result.ok()); if (!result.ok()) return;
  const auto& d = result.value();
  CHECK_EQ(std::get<std::string>(d.at("bare-key").value), "é # still string");
  CHECK_EQ(std::get<std::string>(d.at("quoted key").value), "literal \\n \" #");
  CHECK_EQ(std::get<std::string>(d.at("key2").value), "\\ \" \n \t α 😀");
  CHECK_EQ(std::get<TomlStrings>(d.at("array").value), (TomlStrings{"a", "b"}));
  CHECK(std::get<TomlStrings>(d.at("empty").value).empty());
  CHECK_EQ(std::get<TomlTable>(d.at("compiler").value).at("version"), "14.2");
  CHECK(std::get<TomlTable>(d.at("table").value).empty());
  CHECK_EQ(d.at("compiler").line, 9u);
  CHECK(parseProfileToml("\xef\xbb\xbf\"\" = ''\r\n\t# comment\r\nx = [\r\n\"z\",\r\n]\r\n", "bom").ok());
  CHECK(parseProfileToml("x='a'", "no-newline").ok());
}
TEST(profile_toml_booleans_and_integers) {
  auto r = parseProfileToml("a=true\nb=false\nx=+42\ny=-0\nz=-9223372036854775808\nw=9223372036854775807\n", "test");
  CHECK(r.ok()); if (!r.ok()) return;
  CHECK(std::get<bool>(r.value().at("a").value)); CHECK(!std::get<bool>(r.value().at("b").value));
  CHECK_EQ(std::get<std::int64_t>(r.value().at("x").value), 42);
  CHECK_EQ(std::get<std::int64_t>(r.value().at("y").value), 0);
  CHECK_EQ(std::get<std::int64_t>(r.value().at("z").value), std::numeric_limits<std::int64_t>::min());
  CHECK_EQ(std::get<std::int64_t>(r.value().at("w").value), std::numeric_limits<std::int64_t>::max());
}
TEST(profile_toml_integer_bases_and_separators) {
  auto r = parseProfileToml("a=0xDEAD_beef\nb=0o7_55\nc=0b1_01\nd=+1_000\ne=-9_223_372_036_854_775_808", "test");
  CHECK(r.ok()); if (!r.ok()) return;
  CHECK_EQ(std::get<std::int64_t>(r.value().at("a").value), 0xdeadbeefLL);
  CHECK_EQ(std::get<std::int64_t>(r.value().at("b").value), 0755);
  CHECK_EQ(std::get<std::int64_t>(r.value().at("c").value), 5);
  CHECK_EQ(std::get<std::int64_t>(r.value().at("d").value), 1000);
  CHECK_EQ(std::get<std::int64_t>(r.value().at("e").value), std::numeric_limits<std::int64_t>::min());
}
TEST(profile_toml_rejects_every_unsupported_form_and_malformed_syntax) {
  for (const auto* text : {"[x]", "[[x]]", "x.y=1", "x=2026-11-15", "x=1.2", "x=inf", "x=nan", "x=1e3", "x=0X12", "x=1__000", "x=1_", "x=_1", "x=0_1", "x=+0x12", "x=0o8", "x=0b2", "x=0x_FF", "x=0x", "x=0x8000000000000000", "x=01", "x=+", "x=", "x=TRUE", "x=null", "x=bare", "x 1", "=1", "x=1 x=2", "x=1\nx=2", "x=1\n'x'=2", "x=[1]", "x=[true]", "x=[['a']]", "x=['a' 'b']", "x=['a',,]", "x=['a'", "x={a='1', a='2'}", "x={a=1}", "x={a=true}", "x={a=['a']}", "x={a='1',}", "x={\na='1'}", "x={a '1'}", "x={a='1' b='2'}", "x={a='1'", "x='unterminated", "x=\"bad\\q\"", "x=\"bad\\r\"", "x=\"bad\\b\"", "x=\"bad\\f\"", "x=\"bad\\", "x=\"\\u12\"", "x=\"\\uQQQQ\"", "x=\"\\uD800\"", "x=\"\\U00110000\"", "x=\"\\UFFFFFFFF\"", "x=\"\"\"multi\"\"\"", "x='''multi'''", "x='a\nb'", "x=\"a\nb\"", "x=9223372036854775808", "x=-9223372036854775809"}) {
    auto r = parseProfileToml(text, "test"); CHECK(!r.ok());
    if (!r.ok()) CHECK(r.error().message.starts_with("test:"));
  }
}
TEST(profile_toml_utf8_controls_and_error_line_numbers) {
  for (const std::string& text : {std::string("x='\xff'"), std::string("#\xc0\xaf"), std::string("#\xed\xa0\x80"), std::string("#\xf4\x90\x80\x80"), std::string("#\xe2\x82"), std::string("#\x80"), std::string("#\x7f"), std::string("#\0", 2), std::string("#\r")}) CHECK(!parseProfileToml(text, "test").ok());
  const auto r = parseProfileToml("# first\n\nx = [\n 'a',\n 2\n]\n", "file");
  CHECK(!r.ok()); CHECK(r.error().message.starts_with("file:5:"));
  const auto u = parseProfileToml("# ok\n#\xff", "file"); CHECK(u.error().message.starts_with("file:2:"));
}
TEST(profile_loads_reproduced_and_approximate_fixtures) {
  auto r = loadProfile(profileFixture("mingw-gcc14-cpp23.toml")); CHECK(r.ok()); if (!r.ok()) return;
  const auto& p = r.value();
  CHECK(p.reproduced); CHECK_EQ(p.triple, "x86_64-w64-mingw32");
  CHECK_EQ(p.compiler.major, 14); CHECK_EQ(p.compiler.minor, 2); CHECK(!p.patchSpecified);
  CHECK_EQ(p.dialect.name, "c++23"); CHECK(!p.dialect.gnu);
  CHECK(p.predefined.at("FUNCTION").functionLike); CHECK(p.predefined.at("FUNCTION").variadic);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").definition->replacement, "1");
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  CHECK_EQ(p.initialState("__absent_reserved").state, MacroState::undefined);
  CHECK_EQ(p.initialState("__absent_reserved").provenance.front(), FactOrigin::a4);
  CHECK_EQ(p.initialState("LOCAL").provenance.front(), FactOrigin::a5);
  CHECK_EQ(p.libraries, (std::vector<std::string>{"mingw-w64", "libstdc++"}));
  auto linux = loadProfile(profileFixture("linux-gcc15-gnupp23.toml")); CHECK(linux.ok()); if (!linux.ok()) return;
  CHECK(!linux.value().reproduced); CHECK(linux.value().predefined.size() > 400);
  CHECK_EQ(linux.value().initialState("__aarch64__").state, MacroState::known);
  CHECK_EQ(linux.value().initialState("__aarch64__").provenance.back(), FactOrigin::allowList);
  CHECK_EQ(linux.value().initialState("__OPTIMIZE__").state, MacroState::unknown);
  CHECK_EQ(linux.value().initialState("__CHAR_UNSIGNED__").state, MacroState::known);
  CHECK_EQ(linux.value().initialState("__absent_reserved").state, MacroState::unknown);
  CHECK_EQ(linux.value().initialState("LOCAL").state, MacroState::undefined);
  CHECK_EQ(linux.value().initialState("EMPTY").definition->replacement, "");
}
TEST(profile_embedded_shipped_codeforces_snapshot) {
  const auto loaded = lookupProfile("codeforces");
  if (!loaded.ok()) throw std::runtime_error(loaded.error().message);
  const auto& p = loaded.value();
  CHECK_EQ(p.provenance.file, pathFromUtf8("embedded/codeforces-gcc14-cpp23.toml"));
  CHECK(!p.reproduced);
  for (const auto* name : {"_WIN32", "_WIN64", "__MINGW64__", "__x86_64__", "__STRICT_ANSI__"})
    CHECK_EQ(p.initialState(name).state, MacroState::known);
  const auto linux = p.initialState("__linux__");
  CHECK_EQ(linux.state, MacroState::undefined);
  CHECK_EQ(linux.provenance, (std::vector{FactOrigin::allowList}));
  for (const auto& [name, value] : {std::pair{"__SIZEOF_LONG__", "4"}, {"ONLINE_JUDGE", "1"}}) {
    const auto fact = p.initialState(name);
    CHECK_EQ(fact.state, MacroState::known);
    CHECK(fact.definition.has_value());
    if (fact.definition) CHECK_EQ(fact.definition->replacement, value);
  }
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance, (std::vector{FactOrigin::commandOperation}));
  const auto local = p.initialState("LOCAL");
  CHECK_EQ(local.state, MacroState::undefined);
  CHECK_EQ(local.provenance, (std::vector{FactOrigin::a5}));
  CHECK(!approximateAllowed("__SOME_VENDOR_MACRO__"));
  CHECK(!p.snapshotFacts.contains("__SOME_VENDOR_MACRO__"));
  CHECK_EQ(p.initialState("__SOME_VENDOR_MACRO__").state, MacroState::unknown);
  const auto hasInclude = p.initialState("__has_include");
  CHECK_EQ(hasInclude.state, MacroState::definedUnknown);
  CHECK(!hasInclude.definition);
  CHECK(hasInclude.activeSpecialBuiltin());
}
TEST(profile_approximate_identity_absence_and_derived_constants) {
  for (const auto* selector : {"qoj", "cses", "codeforces", "baekjoon", "spoj", "timus"}) {
    auto loaded = lookupProfile(selector); CHECK(loaded.ok()); if (!loaded.ok()) continue;
    const auto& p = loaded.value(); CHECK(!p.reproduced);
    for (const auto* name : {"_MSC_VER", "_MSC_FULL_VER", "_MSC_BUILD", "_M_X64", "_M_AMD64", "_M_IX86",
         "_M_ARM", "_M_ARM64", "_M_ARM64EC", "__clang__", "__clang_major__", "__clang_minor__",
         "__clang_patchlevel__", "__INTEL_COMPILER", "__INTEL_LLVM_COMPILER", "__NVCC__", "__CUDACC__", "__EMSCRIPTEN__"}) {
      CHECK(approximateAllowed(name));
      CHECK_EQ(p.initialState(name).state, MacroState::undefined);
      CHECK_EQ(p.initialState(name).provenance, (std::vector{FactOrigin::allowList}));
    }
    const bool mingw = p.triple.find("mingw") != p.triple.npos;
    for (const auto& [name, body] : std::vector<std::pair<std::string, std::string>>{
         {"__INT8_C", "c"}, {"__INT16_C", "c"}, {"__INT32_C", "c"},
         {"__INT64_C", mingw ? "c ## LL" : "c ## L"},
         {"__UINT8_C", "c"}, {"__UINT16_C", "c"}, {"__UINT32_C", "c ## U"},
         {"__UINT64_C", mingw ? "c ## ULL" : "c ## UL"},
         {"__INTMAX_C", mingw ? "c ## LL" : "c ## L"}, {"__UINTMAX_C", mingw ? "c ## ULL" : "c ## UL"}}) {
      CHECK(approximateAllowed(name));
      const auto fact = p.initialState(name);
      CHECK_EQ(fact.state, MacroState::known); CHECK(fact.definition.has_value());
      if (fact.definition) {
        CHECK(fact.definition->functionLike); CHECK(!fact.definition->variadic);
        CHECK_EQ(fact.definition->parameters, (std::vector<std::string>{"c"}));
        CHECK_EQ(fact.definition->replacement, body);
      }
      CHECK_EQ(fact.provenance, (std::vector{FactOrigin::compilerBuiltin, FactOrigin::allowList}));
    }
  }
  CHECK(!approximateAllowed("_M_IA64")); CHECK(!approximateAllowed("__UINT128_C"));
}
TEST(profile_approximate_x86_64_sse_math_a22) {
  for (const auto* selector : {"qoj", "cses", "codeforces", "timus", "library-checker", "kattis"}) {
    auto loaded = lookupProfile(selector); CHECK(loaded.ok()); if (!loaded.ok()) continue;
    const auto& p = loaded.value(); CHECK(!p.reproduced); CHECK(p.triple.starts_with("x86_64-"));
    for (const auto* name : {"__SSE_MATH__", "__SSE2_MATH__"}) {
      CHECK(!approximateAllowed(name));
      const auto fact = p.initialState(name);
      CHECK_EQ(fact.state, MacroState::known);
      if (fact.definition) CHECK_EQ(fact.definition->replacement, "1");
      CHECK_EQ(fact.provenance.back(), FactOrigin::allowList);
    }
    // Options that can change the x86-64 fpmath default keep the names unknown.
    for (const auto* option : {"-mfpmath=387", "-mfpmath=sse", "-m32", "-m16", "-Wp,-m32", "-Wp,-mfpmath=387", "-Xpreprocessor"}) {
      auto changed = p; changed.flags.push_back(option);
      CHECK_EQ(changed.initialState("__SSE2_MATH__").state, MacroState::unknown);
    }
    // Other ISA and floating-evaluation settings stay outside the allowlist.
    for (const auto* name : {"__SSE2__", "__FLT_EVAL_METHOD__", "__OPTIMIZE__"})
      CHECK_EQ(p.initialState(name).state, MacroState::unknown);
  }
}
TEST(profile_approximate_forged_constant_snapshot_stays_unknown) {
  auto files = embeddedProfileFiles();
  auto& snapshot = files.at("qoj-gcc15-cpp23-predefined.txt");
  snapshot = replace(snapshot, "#define __UINT64_C(c) c ## UL", "#define __UINT64_C(c) c ## ULL");
  const auto loaded = lookupProfile("qoj", {}, files); CHECK(loaded.ok()); if (!loaded.ok()) return;
  const auto& p = loaded.value();
  CHECK_EQ(p.initialState("__UINT64_TYPE__").state, MacroState::known);
  CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  CHECK(!p.initialState("__UINT64_C").definition);
  // Preserve the forged bytes for drift/probe comparisons.
  CHECK_EQ(p.snapshotFacts.at("__UINT64_C").definition->replacement, "c ## ULL");
  CHECK_EQ(p.predefined.at("__UINT64_C").replacement, "c ## ULL");
}
TEST(profile_approximate_derivation_requires_builtin_prerequisites_and_shape) {
  auto loaded = lookupProfile("qoj"); CHECK(loaded.ok()); if (!loaded.ok()) return;
  for (const auto& name : {"__UINT64_TYPE__", "__UINT_LEAST64_TYPE__"}) {
    auto p = loaded.value(); p.snapshotFacts.erase(name);
    CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
    p = loaded.value(); p.snapshotFacts.at(name).provenance = {FactOrigin::commandOperation};
    CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
    p = loaded.value(); p.snapshotFacts.at(name).definition->replacement = "unsigned int";
    CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  }
  for (const auto& macro : {Macro{false, {}, false, "c ## UL"}, Macro{true, {"x"}, false, "x ## UL"},
       Macro{true, {"c", "extra"}, false, "c ## UL"}, Macro{true, {"c"}, true, "c ## UL"},
       Macro{true, {"c"}, false, "c ## UL + 0"}}) {
    auto p = loaded.value(); p.snapshotFacts.at("__UINT64_C").definition = macro;
    CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  }
  auto p = loaded.value(); p.snapshotFacts.erase("__UINT64_C");
  CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  p.snapshotFacts["__UINT64_C"] = {MacroState::undefined, {}, {FactOrigin::nativeModel}};
  CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  for (const auto& type : {"unsigned __int128", "char"}) {
    p = loaded.value(); p.snapshotFacts.at("__UINTMAX_TYPE__").definition->replacement = type;
    CHECK_EQ(p.initialState("__UINTMAX_C").state, MacroState::unknown);
  }
  for (int major : {10, 11, 12, 17}) {
    p = loaded.value(); p.compiler.major = major;
    if (major == 10) p.compiler.minor = 3;
    CHECK_EQ(p.initialState("_MSC_VER").state, MacroState::unknown);
    CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  }
  p = loaded.value(); p.compiler.family = CompilerFamily::clang;
  CHECK_EQ(p.initialState("_MSC_VER").state, MacroState::unknown);
  CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
  p = loaded.value(); p.snapshotFacts["_MSC_VER"] = {MacroState::known, Macro{false, {}, false, "1930"}, {FactOrigin::compilerBuiltin}};
  CHECK_EQ(p.initialState("_MSC_VER").state, MacroState::unknown);
  p = Profile{}; p.compiler = loaded.value().compiler;
  CHECK_EQ(p.initialState("_MSC_VER").state, MacroState::unknown);
  CHECK_EQ(p.initialState("__UINT64_C").state, MacroState::unknown);
}
TEST(profile_approximate_constant_integer_promotions) {
  auto loaded = lookupProfile("qoj"); CHECK(loaded.ok()); if (!loaded.ok()) return;
  for (const auto& [name, widthName] : {std::pair{"__UINT8_C", "__SCHAR_WIDTH__"}, {"__UINT16_C", "__SHRT_WIDTH__"}}) {
    auto p = loaded.value();
    p.snapshotFacts.at("__INT_WIDTH__").definition->replacement = p.snapshotFacts.at(widthName).definition->replacement;
    CHECK_EQ(p.initialState(name).state, MacroState::unknown); // c is wrong at equal precision.
    p.snapshotFacts.at(name).definition->replacement = "c ## U";
    CHECK_EQ(p.initialState(name).state, MacroState::known);
    for (const auto& prerequisite : {"__INT_WIDTH__", widthName}) {
      auto missing = p; missing.snapshotFacts.erase(prerequisite);
      CHECK_EQ(missing.initialState(name).state, MacroState::unknown);
      auto overridden = p; overridden.snapshotFacts.at(prerequisite).provenance = {FactOrigin::commandOperation};
      CHECK_EQ(overridden.initialState(name).state, MacroState::unknown);
    }
    p.snapshotFacts.at("__INT_WIDTH__").definition->replacement = "invalid";
    CHECK_EQ(p.initialState(name).state, MacroState::unknown);
  }
}
TEST(profile_approximate_identity_and_constant_command_precedence) {
  auto text = replace(test::read(profileFixture("mingw-gcc14-cpp23.toml")),
      "flags = [\"-DONLINE_JUDGE\"]", "flags = [\"-DONLINE_JUDGE\", \"-U_MSC_VER\", \"-D_MSC_VER=1930\", \"-D__UINT64_C(c)=c\", \"-U__UINT64_C\"]");
  auto snapshot = replace(test::read(profileFixture("mingw-predefined.txt")), "# reproduced: yes", "# reproduced: no");
  snapshot = replace(snapshot, "# flag: -DONLINE_JUDGE", "# flag: -DONLINE_JUDGE\n# flag: -U_MSC_VER\n# flag: -D_MSC_VER=1930\n# flag: -D__UINT64_C(c)=c\n# flag: -U__UINT64_C");
  snapshot += "# command-operation #define _MSC_VER 1930\n# state __UINT64_C undefined command-operation\n";
  auto loaded = synthetic(text, snapshot); CHECK(loaded.ok()); if (!loaded.ok()) return;
  CHECK_EQ(loaded.value().initialState("_MSC_VER").state, MacroState::known);
  CHECK_EQ(loaded.value().initialState("_MSC_VER").definition->replacement, "1930");
  CHECK_EQ(loaded.value().initialState("__UINT64_C").state, MacroState::undefined);
  CHECK_EQ(loaded.value().initialState("__UINT64_C").provenance, (std::vector{FactOrigin::commandOperation}));
  text = replace(text, "\"-D__UINT64_C(c)=c\", \"-U__UINT64_C\"", "\"-U__UINT64_C\", \"-D__UINT64_C(c)=c\"");
  snapshot = replace(snapshot, "# flag: -D__UINT64_C(c)=c\n# flag: -U__UINT64_C", "# flag: -U__UINT64_C\n# flag: -D__UINT64_C(c)=c");
  snapshot = replace(snapshot, "# state __UINT64_C undefined command-operation", "# command-operation #define __UINT64_C(c) c");
  loaded = synthetic(text, snapshot); CHECK(loaded.ok()); if (!loaded.ok()) return;
  CHECK_EQ(loaded.value().initialState("__UINT64_C").state, MacroState::known);
  CHECK_EQ(loaded.value().initialState("__UINT64_C").definition->replacement, "c");
}
TEST(profile_embedded_shipped_atcoder_snapshot) {
  const auto loaded = lookupProfile("atcoder");
  if (!loaded.ok()) throw std::runtime_error(loaded.error().message);
  const auto& p = loaded.value();
  CHECK_EQ(p.provenance.file, pathFromUtf8("embedded/atcoder-gcc15-gnupp23.toml"));
  CHECK(p.reproduced);
  CHECK_EQ(p.snapshotMetadata.dumpmachine, "x86_64-pc-linux-gnu");
  for (const auto* name : {"__linux__", "_OPENMP", "_REENTRANT", "__OPTIMIZE__", "__cpp_modules"})
    CHECK_EQ(p.initialState(name).state, MacroState::known);
  // Audited CPU-independent names keep their ordinary snapshot definitions.
  for (const auto* name : {"__x86_64__", "__code_model_small__"}) {
    const auto fact = p.initialState(name);
    CHECK_EQ(fact.state, MacroState::known);
    CHECK(fact.definition.has_value());
  }
  // The A21 recapture (L1c run 52468774352) records the baseline-fixed names
  // with their compiler definitions; model names such as __SHSTK__ stay unknown.
  for (const auto& [name, value] : {std::pair{"__SSE2__", "1"}, {"__SSE2_MATH__", "1"}, {"__GCC_DESTRUCTIVE_SIZE", "64"}}) {
    const auto fact = p.initialState(name);
    CHECK_EQ(fact.state, MacroState::known);
    CHECK(fact.definition.has_value());
    if (fact.definition) CHECK_EQ(fact.definition->replacement, value);
  }
  const auto shstk = p.initialState("__SHSTK__");
  CHECK_EQ(shstk.state, MacroState::unknown);
  CHECK_EQ(shstk.provenance, (std::vector{FactOrigin::nativeModel}));
  CHECK(!nativeDependencies(p.compiler).contains("__SSE2__"));
  CHECK(!nativeDependencies(p.compiler).contains("__GCC_DESTRUCTIVE_SIZE"));
  const auto win32 = p.initialState("_WIN32");
  CHECK_EQ(win32.state, MacroState::undefined);
  CHECK_EQ(win32.provenance, (std::vector{FactOrigin::a4}));
  const auto avx2 = p.initialState("__AVX2__");
  CHECK_EQ(avx2.state, MacroState::unknown);
  CHECK_EQ(avx2.provenance, (std::vector{FactOrigin::nativeModel}));
  for (const auto& [name, value] : {std::pair{"ATCODER", "1"}, {"OR_PROTO_DLL", ""}}) {
    const auto fact = p.initialState(name);
    CHECK_EQ(fact.state, MacroState::known);
    CHECK(fact.definition.has_value());
    if (fact.definition) CHECK_EQ(fact.definition->replacement, value);
    CHECK_EQ(fact.provenance, (std::vector{FactOrigin::commandOperation}));
  }
  const auto local = p.initialState("LOCAL");
  CHECK_EQ(local.state, MacroState::undefined);
  CHECK_EQ(local.provenance, (std::vector{FactOrigin::a5}));
  CHECK_EQ(p.initialState("__STRICT_ANSI__").state, MacroState::undefined);
}
TEST(profile_mode_requires_matching_build_and_complete_registry) {
  auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  auto snapshot = test::read(profileFixture("mingw-predefined.txt"));
  for (const auto& other : {replace(text, "build = { package = \"synthetic:fixture=14.2.0-1\" }", ""),
                           replace(text, "synthetic:fixture=14.2.0-1", "other:build=1")}) {
    const auto inventory = other.find("build =") == std::string::npos ? replace(snapshot, "# reproduced: yes", "# reproduced: no") : snapshot;
    auto r = synthetic(other, inventory); CHECK(r.ok()); if (r.ok()) {
      CHECK(!r.value().reproduced);
      CHECK_EQ(r.value().initialState("__has_include").state, MacroState::definedUnknown);
      CHECK_EQ(r.value().initialState("__GNUC__").state, MacroState::known);
    }
  }
  auto r = synthetic(text, replace(snapshot, "# reproduced: yes", "# reproduced: no"));
  CHECK(r.ok()); if (r.ok()) CHECK(!r.value().reproduced);
  auto unsupportedText = replace(text, "version = \"14.2\"", "version = \"14.9\"");
  auto unsupportedSnapshot = replace(snapshot, "# gcc-version: 14.2.0", "# gcc-version: 14.9.0");
  unsupportedSnapshot = replace(unsupportedSnapshot, "# builtin-registry: gcc-14.2", "# builtin-registry: none");
  unsupportedSnapshot = replace(unsupportedSnapshot, "#define __GNUC_MINOR__ 2", "#define __GNUC_MINOR__ 9");
  for (const auto& name : specialBuiltins({CompilerFamily::gcc, 14, 2, 0})) {
    unsupportedSnapshot = replace(unsupportedSnapshot, "# state " + name + " defined-unknown special-builtin", "");
    unsupportedSnapshot = replace(unsupportedSnapshot, "# probe " + name + " defined", "");
  }
  auto unsupported = synthetic(unsupportedText, unsupportedSnapshot); CHECK(unsupported.ok());
  if (unsupported.ok()) { CHECK(!unsupported.value().reproduced); CHECK_EQ(unsupported.value().initialState("__new_builtin").state, MacroState::unknown); }
  CHECK(specialBuiltins({CompilerFamily::gcc, 99, 1, 0}).empty());
  CHECK(!approximateAllowed("__AVX2__")); CHECK(!approximateAllowed("__OPTIMIZE__"));
  for (const auto* n : {"__GNUC__", "_WIN32", "__SIZEOF_INT__", "__INT_MAX__", "__CHAR_UNSIGNED__", "__cplusplus"}) CHECK(approximateAllowed(n));
}
TEST(profile_approximate_feature_macro_snapshot_facts) {
  Profile p; p.snapshot = "synthetic-empty-source.txt";
  p.snapshotFacts["__cpp_constexpr"] = {MacroState::known, Macro{false, {}, false, "201907L"}, {FactOrigin::compilerBuiltin}};
  CHECK(!p.reproduced);
  // The allow-list's __cpp_[a-z0-9_]+ includes library features too. Their
  // absence is evidence only for the initial, header-free environment.
  for (const auto* name : {"__cpp_lib_mdspan", "__cpp_lib_ranges", "__cpp_lib_zzz_future"}) {
    CHECK(approximateAllowed(name)); CHECK(!p.snapshotFacts.contains(name));
    const auto fact = p.initialState(name);
    CHECK_EQ(fact.state, MacroState::undefined);
    CHECK_EQ(fact.provenance, (std::vector{FactOrigin::allowList}));
  }
  CHECK(approximateAllowed("__cpp_constexpr"));
  const auto language = p.initialState("__cpp_constexpr");
  CHECK_EQ(language.state, MacroState::known);
  CHECK_EQ(language.definition->replacement, "201907L");
  CHECK_EQ(language.provenance, (std::vector{FactOrigin::compilerBuiltin, FactOrigin::allowList}));
  p.snapshot.reset();
  CHECK_EQ(p.initialState("__cpp_lib_mdspan").state, MacroState::unknown);
  p.reproduced = true;
  CHECK_EQ(p.initialState("__cpp_lib_mdspan").state, MacroState::undefined);
  CHECK_EQ(p.initialState("__cpp_lib_mdspan").provenance, (std::vector{FactOrigin::a4}));
}
TEST(profile_snapshot_compiler_is_approximate_and_cannot_claim_reproduction) {
  const auto original = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  const auto text = replace(original, "build = { package = \"synthetic:fixture=14.2.0-1\" }",
                            "snapshot_compiler = { package = \"msys2:mingw-w64-x86_64-gcc=14.2.0-3\" }");
  const auto snapshot = replace(test::read(profileFixture("mingw-predefined.txt")),
      "# build: package=synthetic:fixture=14.2.0-1", "# build: none\n# snapshot-compiler: package=msys2:mingw-w64-x86_64-gcc=14.2.0-3");
  auto r = synthetic(text, replace(snapshot, "# reproduced: yes", "# reproduced: no"));
  CHECK(r.ok()); if (!r.ok()) return;
  CHECK(!r.value().build); CHECK(r.value().snapshotCompiler.has_value()); CHECK(!r.value().reproduced);
  CHECK_EQ(r.value().snapshotMetadata.snapshotCompiler, "package=msys2:mingw-w64-x86_64-gcc=14.2.0-3");
  CHECK_EQ(r.value().initialState("__GNUC__").state, MacroState::known);
  CHECK_EQ(r.value().initialState("__has_include").state, MacroState::definedUnknown);
  CHECK_EQ(r.value().initialState("__absent_reserved").state, MacroState::unknown);
  auto claimed = synthetic(text, snapshot); CHECK(!claimed.ok());
  if (!claimed.ok()) CHECK(claimed.error().message.find("requires build provenance") != std::string::npos);
  CHECK(!synthetic(replace(original, "build =", "snapshot_compiler =")).ok()); // header must record it
  CHECK(!synthetic(text, replace(snapshot, "gcc=14.2.0-3", "gcc=14.2.0-2")).ok());
  for (const auto* value : {"{}", "{package=''}", "{package='gcc'}", "{package='gcc=1 2'}", "{recipe='not-url'}", "{typo='x'}", "{package='gcc=1',recipe='https://x'}", "[]"})
    badProfile(allowProfile() + "\nsnapshot_compiler = " + value, "snapshot_compiler:");
}
TEST(profile_gcc103_registry_exact_set_and_audit_boundaries) {
  const std::set<std::string, std::less<>> expected{
      "_Pragma", "__BASE_FILE__", "__COUNTER__", "__DATE__", "__FILE__", "__INCLUDE_LEVEL__",
      "__LINE__", "__STDC__", "__TIMESTAMP__", "__TIME__", "__has_attribute", "__has_builtin",
      "__has_cpp_attribute", "__has_include", "__has_include_next"};
  CHECK_EQ(expected.size(), 15u);
  CHECK_EQ(specialBuiltins({CompilerFamily::gcc, 10, 3, 0}), expected);
  CHECK_EQ(specialBuiltins({CompilerFamily::gcc, 10, 3, 1}), expected); // major.minor key
  auto newer = expected;
  newer.insert("__FILE_NAME__"); newer.insert("__has_c_attribute");
  CHECK_EQ(specialBuiltins({CompilerFamily::gcc, 13, 2, 0}), newer);
  for (int major : {10, 11, 12}) for (int minor = 0; minor <= 9; ++minor) {
    if (major == 10 && minor == 3) continue;
    CHECK(specialBuiltins({CompilerFamily::gcc, major, minor, 0}).empty());
  }
  CHECK(specialBuiltins({CompilerFamily::clang, 10, 3, 0}).empty());
  CHECK(nativeDependencies({CompilerFamily::gcc, 10, 3, 0}).empty());
}
TEST(profile_gcc103_nominal_edition_and_actual_macro_snapshot) {
  // Synthetic protocol fixtures only; no bundled profile or captured judge data.
  for (const bool gnu : {false, true}) for (const bool cpp20 : {false, true}) {
    const std::string std = std::string(gnu ? "gnu++" : "c++") + (cpp20 ? "20" : "17");
    const std::string name = std::string("fixture-gcc10-") + (gnu ? "gnupp" : "cpp") + (cpp20 ? "20" : "17");
    const std::string text = "name = '" + name + "'\ndescription = 'Synthetic GCC 10.3'\n"
        "compiler = { family = 'gcc', version = '10.3.0' }\ntriple = 'x86_64-linux-gnu'\n"
        "std = '" + std + "'\nflags = []\nlibraries = ['libstdc++', 'glibc']\ncheck = []\n"
        "predefined = 'synthetic.txt'\nupdated = '2026-12-26'\nsources = ['https://gcc.gnu.org/']\n";
    std::string snapshot = "# distill-snapshot: 1\n# compiler-path: /synthetic/g++-10\n"
        "# compiler-version: synthetic GCC 10.3.0\n# gcc-version: 10.3.0\n"
        "# dumpmachine: x86_64-linux-gnu\n# profile-triple: x86_64-linux-gnu\n"
        "# build: none\n# reproduced: no\n# std: " + std +
        "\n# builtin-registry: gcc-10.3\n# native-model: none\n# end-header\n"
        "#define __GNUC__ 10\n#define __GNUC_MINOR__ 3\n#define __GNUC_PATCHLEVEL__ 0\n"
        "#define __x86_64__ 1\n#define __linux__ 1\n#define __cplusplus " + (cpp20 ? "201709L\n" : "201703L\n");
    if (!gnu) snapshot += "#define __STRICT_ANSI__ 1\n";
    for (const auto& n : specialBuiltins({CompilerFamily::gcc, 10, 3, 0})) {
      // __STDC__ normally comes from the ordinary dump; it still has a probe.
      snapshot += n == "__STDC__" ? "#define __STDC__ 1\n" : "# state " + n + " defined-unknown special-builtin\n";
      snapshot += "# probe " + n + " defined\n";
    }
    auto load = [&](const std::string& bytes, const std::string& declaration) {
      return parseProfile(declaration, name + ".toml", [&](const auto&) -> Result<std::string> { return bytes; });
    };
    auto valid = load(snapshot, text); CHECK(valid.ok()); if (!valid.ok()) continue;
    const auto& p = valid.value();
    CHECK(!p.reproduced); CHECK(!p.build);
    CHECK_EQ(p.dialect.name, std); CHECK_EQ(p.dialect.gnu, gnu);
    CHECK_EQ(p.dialect.cplusplus, cpp20 ? 202002 : 201703);
    CHECK_EQ(p.initialState("__cplusplus").definition->replacement, cpp20 ? "201709L" : "201703L");
    CHECK(p.initialState("__has_include").activeSpecialBuiltin());
    CHECK_EQ(p.snapshotFacts.at("__STDC__").state, MacroState::known);
    CHECK_EQ(p.snapshotFacts.at("__STDC__").provenance, (std::vector{FactOrigin::compilerBuiltin}));
    CHECK_EQ(p.initialState("__STDC__").state, MacroState::unknown); // outside the approximate allowlist
    for (const auto* n : {"__FILE_NAME__", "__has_c_attribute", "__has_embed", "__has_feature",
                          "__has_extension", "_MSC_VER", "__clang__", "__INT64_C", "__UINT64_C"})
      CHECK_EQ(p.initialState(n).state, MacroState::unknown);
    for (const auto* wrong : {"201703L", "201709L", "202002L"}) {
      const auto actual = cpp20 ? "201709L" : "201703L";
      if (std::string_view(wrong) != actual) CHECK(!load(replace(snapshot, actual, wrong), text).ok());
    }
    CHECK(!load(gnu ? snapshot + "#define __STRICT_ANSI__ 1\n" : replace(snapshot, "#define __STRICT_ANSI__ 1\n", ""), text).ok());
    for (const auto& [before, after] : std::vector<std::pair<std::string, std::string>>{
         {"# probe __has_include defined\n", ""},
         {"# probe __has_include defined", "# probe __has_include undefined"},
         {"# state __has_include defined-unknown special-builtin\n", ""},
         {"# builtin-registry: gcc-10.3", "# builtin-registry: none"},
         {"# reproduced: no", "# reproduced: yes"}})
      CHECK(!load(replace(snapshot, before, after), text).ok());
    CHECK(!load(snapshot + "# probe __has_embed undefined\n", text).ok());
    const auto state = "# state __has_include defined-unknown special-builtin";
    // Both special availability states are valid; ordinary definitions and
    // ordered -D/-U operations supersede special handling.
    auto absent = replace(snapshot, state, "# state __has_include undefined special-builtin");
    absent = replace(absent, "# probe __has_include defined", "# probe __has_include undefined");
    auto no = load(absent, text); CHECK(no.ok());
    if (no.ok()) CHECK_EQ(no.value().initialState("__has_include").state, MacroState::undefined);
    auto ordinary = load(replace(snapshot, state, "#define __has_include(x) 0"), text);
    CHECK(ordinary.ok());
    if (ordinary.ok()) {
      CHECK(!ordinary.value().initialState("__has_include").activeSpecialBuiltin());
      CHECK_EQ(ordinary.value().initialState("__has_include").definition->replacement, "0");
    }
    for (bool define : {false, true}) {
      auto commandText = replace(text, "flags = []", define ? "flags = ['-U__has_include', '-D__has_include(x)=0']" :
                                                              "flags = ['-D__has_include(x)=0', '-U__has_include']");
      auto bytes = replace(define ? snapshot : absent, define ? state : "# state __has_include undefined special-builtin",
          define ? "# command-operation #define __has_include(x) 0" : "# state __has_include undefined command-operation");
      bytes = replace(bytes, "# end-header", define ?
          "# flag: -U__has_include\n# flag: -D__has_include(x)=0\n# end-header" :
          "# flag: -D__has_include(x)=0\n# flag: -U__has_include\n# end-header");
      auto op = load(bytes, commandText); CHECK(op.ok());
      if (op.ok()) {
        CHECK_EQ(op.value().initialState("__has_include").state, define ? MacroState::known : MacroState::undefined);
        CHECK_EQ(op.value().initialState("__has_include").provenance, (std::vector{FactOrigin::commandOperation}));
      }
    }
  }
}
TEST(profile_gcc13_cpp23_draft_cplusplus_value) {
  auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  text = replace(text, "mingw-gcc14-cpp23", "mingw-gcc13-cpp23");
  text = replace(text, "version = \"14.2\"", "version = \"13.3.0\"");
  text = replace(text, "build = { package = \"synthetic:fixture=14.2.0-1\" }", "");
  // Synthetic protocol fixture only; never a captured or shipped CSES snapshot.
  const std::string snapshot = R"snapshot(# distill-snapshot: 1
# compiler-path: /synthetic/g++
# compiler-version: synthetic GCC 13.3.0
# gcc-version: 13.3.0
# dumpmachine: x86_64-w64-mingw32
# profile-triple: x86_64-w64-mingw32
# build: none
# reproduced: no
# std: c++23
# builtin-registry: none
# native-model: none
# flag: -DONLINE_JUDGE
# end-header
#define __GNUC__ 13
#define __GNUC_MINOR__ 3
#define __GNUC_PATCHLEVEL__ 0
#define __cplusplus 202100L
#define __STRICT_ANSI__ 1
#define __x86_64__ 1
#define _WIN32 1
#define _WIN64 1
# command-operation #define ONLINE_JUDGE 1
)snapshot";
  auto load = [&](const std::string& contents) {
    return parseProfile(text, "mingw-gcc13-cpp23.toml", [&](const auto&) -> Result<std::string> { return contents; });
  };
  const auto valid = load(snapshot);
  CHECK(valid.ok());
  if (valid.ok()) {
    CHECK(!valid.value().reproduced);
    CHECK_EQ(valid.value().initialState("__cplusplus").definition->replacement, "202100L");
  }
  CHECK(!load(replace(snapshot, "202100L", "202002L")).ok());
  CHECK(!load(replace(snapshot, "202100L", "202302L")).ok());
}
TEST(profile_ubuntu_package_provenance_requires_release_and_revision) {
  for (const auto* key : {"build", "snapshot_compiler"}) {
    const auto base = replace(allowProfile(), "build = { package = \"synthetic:fixture=14.2.0-1\" }", "");
    const auto text = base + "\n" + key + " = { package = 'ubuntu-24.04:g++-13=13.3.0-6ubuntu2~24.04.1' }";
    auto valid = synthetic(text);
    CHECK(valid.ok());
    if (valid.ok()) {
      CHECK(!valid.value().reproduced); // package identity alone never affirms reproduction
      const auto& identity = std::string_view(key) == "build" ? valid.value().build : valid.value().snapshotCompiler;
      CHECK(identity.has_value());
      if (identity) CHECK_EQ(identity->second, "ubuntu-24.04:g++-13=13.3.0-6ubuntu2~24.04.1");
    }
    for (const auto* package : {"ubuntu:g++-13=13.3.0-1", "ubuntu-24:g++-13=13.3.0-1",
                                "ubuntu-24.04:=13.3.0-1", "ubuntu-24.04:g++-13=13.3.0",
                                "ubuntu-24.04:g++-13=13.3.0-", "ubuntu-24.04:g++-13=13.3.0-*"})
      badProfile(base + "\n" + key + " = { package = '" + package + "' }", std::string(key) + ":");
  }
}
TEST(profile_image_provenance_is_digest_pinned_and_snapshot_only) {
  const std::string image = "docker.io/synthetic/compiler@sha256:" + std::string(64, 'a');
  const auto base = replace(allowProfile(), "build = { package = \"synthetic:fixture=14.2.0-1\" }", "");
  const auto declaration = "\nsnapshot_compiler = { image = '" + image + "' }";
  auto valid = synthetic(base + declaration);
  CHECK(valid.ok()); if (!valid.ok()) return;
  CHECK(!valid.value().build); CHECK(!valid.value().reproduced);
  CHECK(valid.value().snapshotCompiler.has_value());
  if (valid.value().snapshotCompiler) CHECK_EQ(*valid.value().snapshotCompiler, (std::pair{std::string("image"), image}));
  badProfile(base + "\nbuild = { image = '" + image + "' }", "build:");
  for (const auto& value : {"synthetic/compiler@sha256:" + std::string(64, 'a'),
                           std::string("docker.io/synthetic/compiler"), std::string("docker.io/synthetic/compiler:latest"),
                           replace(image, "@", ":latest@"), image.substr(0, image.size() - 1), image + "a",
                           replace(image, "sha256:", "sha512:"), replace(image, std::string(64, 'a'), std::string(64, 'A')),
                           replace(image, "/synthetic/", "/Synthetic/"), replace(image, "/synthetic/", "//"),
                           replace(image, "/synthetic/", "/../"), image + " "})
    badProfile(base + "\nsnapshot_compiler = { image = '" + value + "' }", "snapshot_compiler:");
  badProfile(base + "\nsnapshot_compiler = { image = '" + image + "', package = 'gcc=14.2.0' }", "snapshot_compiler:");

  // Synthetic protocol fixture only; image provenance never affirms reproduction.
  const auto original = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  const auto text = replace(original, "build = { package = \"synthetic:fixture=14.2.0-1\" }", "") + declaration;
  auto snapshot = replace(test::read(profileFixture("mingw-predefined.txt")),
      "# build: package=synthetic:fixture=14.2.0-1", "# build: none\n# snapshot-compiler: image=" + image);
  snapshot = replace(snapshot, "# reproduced: yes", "# reproduced: no");
  const auto loaded = synthetic(text, snapshot);
  CHECK(loaded.ok()); if (loaded.ok()) {
    CHECK(!loaded.value().reproduced);
    CHECK_EQ(loaded.value().snapshotMetadata.snapshotCompiler, "image=" + image);
  }
  CHECK(!synthetic(text, replace(snapshot, "# reproduced: no", "# reproduced: yes")).ok());
  CHECK(!synthetic(text, replace(snapshot, image, image.substr(0, image.size() - 1) + "b")).ok());
}
TEST(profile_homebrew_provenance_is_exact_and_snapshot_only) {
  const std::string bottle = "homebrew:gcc=16.2.0@sha256:" + std::string(64, 'a');
  const auto base = replace(allowProfile(), "build = { package = \"synthetic:fixture=14.2.0-1\" }", "");
  auto valid = synthetic(base + "\nsnapshot_compiler = { homebrew = '" + bottle + "' }");
  CHECK(valid.ok());
  if (valid.ok()) {
    CHECK(!valid.value().build); CHECK(!valid.value().reproduced);
    CHECK(valid.value().snapshotCompiler.has_value());
    if (valid.value().snapshotCompiler) CHECK_EQ(*valid.value().snapshotCompiler, (std::pair{std::string("homebrew"), bottle}));
  }
  badProfile(base + "\nbuild = { homebrew = '" + bottle + "' }", "build:");
  for (const auto& value : {replace(bottle, "homebrew:", ""), replace(bottle, "gcc=", "llvm="),
                           replace(bottle, "gcc=", "gcc@16="), replace(bottle, "16.2.0", "16.2"),
                           replace(bottle, "16.2.0", "0.2.0"), replace(bottle, "16.2.0", "16.2.0_1"),
                           replace(bottle, "16.2.0", "*"), std::string("homebrew:gcc=16.2.0"),
                           replace(bottle, "@", ":latest@"), bottle.substr(0, bottle.size() - 1), bottle + "a",
                           replace(bottle, "sha256:", "sha512:"), replace(bottle, std::string(64, 'a'), std::string(64, 'A')),
                           bottle + " "})
    badProfile(base + "\nsnapshot_compiler = { homebrew = '" + value + "' }", "snapshot_compiler:");
  for (const auto* other : {"package", "recipe", "image"})
    badProfile(base + "\nsnapshot_compiler = { homebrew = '" + bottle + "', " + other + " = 'gcc=16.2.0' }", "snapshot_compiler:");
}
TEST(profile_winlibs_provenance_is_digest_pinned_and_snapshot_only) {
  const std::string archive = "winlibs:13.2.0posix-17.0.6-11.0.1-ucrt-r4/compiler.zip@sha256:" + std::string(64, 'a');
  const auto base = replace(allowProfile(), "build = { package = \"synthetic:fixture=14.2.0-1\" }", "");
  const auto declaration = "\nsnapshot_compiler = { winlibs = '" + archive + "' }";
  auto valid = synthetic(base + declaration);
  CHECK(valid.ok());
  if (valid.ok()) {
    CHECK(!valid.value().build); CHECK(!valid.value().reproduced);
    CHECK_EQ(valid.value().snapshotCompiler, (std::optional{std::pair{std::string("winlibs"), archive}}));
  }
  CHECK(synthetic(base + "\nsnapshot_compiler = { winlibs = '" + replace(archive, ".zip", ".7z") + "' }").ok());
  badProfile(base + "\nbuild = { winlibs = '" + archive + "' }", "build:");
  for (const auto& value : {replace(archive, "winlibs:", ""), replace(archive, "winlibs:", "https://github.com/"),
                           replace(archive, "ucrt-r4/", "ucrt-r4/nested/"), replace(archive, "/compiler", "/../compiler"),
                           replace(archive, "winlibs:13", "winlibs:/13"), replace(archive, ".zip", ".tar.gz"),
                           archive.substr(0, archive.find('@')), archive.substr(0, archive.size() - 1), archive + "a",
                           replace(archive, "sha256:", "sha512:"), replace(archive, std::string(64, 'a'), std::string(64, 'A')),
                           archive + " "})
    badProfile(base + "\nsnapshot_compiler = { winlibs = '" + value + "' }", "snapshot_compiler:");
  for (const auto* other : {"package", "recipe", "image", "homebrew"})
    badProfile(base + "\nsnapshot_compiler = { winlibs = '" + archive + "', " + other + " = 'gcc=13.2.0' }", "snapshot_compiler:");
}
TEST(profile_timus_synthetic_native_snapshot_has_no_host_cpu_facts) {
  const std::string file = "timus-gcc13-cpp23.toml";
  CHECK(embeddedProfileFiles().contains(file));
  const auto text = embeddedProfileFiles().at(file);
  const auto doc = parseProfileToml(text, file);
  CHECK(doc.ok()); if (!doc.ok()) return;
  const auto archive = std::get<TomlTable>(doc.value().at("snapshot_compiler").value).at("winlibs");
  const auto builtins = specialBuiltins({CompilerFamily::gcc, 13, 2, 0});
  const auto native = nativeDependencies({CompilerFamily::gcc, 13, 2, 0});
  CHECK_EQ(builtins.size(), 17u); CHECK(!native.empty());
  CHECK(!builtins.contains("__has_embed")); CHECK(!builtins.contains("__has_feature")); CHECK(!builtins.contains("__has_extension"));
  CHECK(specialBuiltins({CompilerFamily::gcc, 13, 3, 0}).empty());
  // In-memory protocol fixture, never a fabricated shipped snapshot.
  std::string snapshot = "# distill-snapshot: 1\n# compiler-path: C:/synthetic/mingw64/bin/g++.exe\n"
      "# compiler-version: synthetic GCC 13.2.0\n# gcc-version: 13.2.0\n"
      "# dumpmachine: x86_64-w64-mingw32\n# profile-triple: x86_64-w64-mingw32\n"
      "# build: none\n# snapshot-compiler: winlibs=" + archive + "\n# reproduced: no\n# std: c++23\n"
      "# builtin-registry: gcc-13.2\n# native-model: gcc-13.2-x86\n"
      "# flag: -O2\n# flag: -fno-strict-aliasing\n# flag: -march=native\n# flag: -DONLINE_JUDGE\n# end-header\n"
      "#define __GNUC__ 13\n#define __GNUC_MINOR__ 2\n#define __GNUC_PATCHLEVEL__ 0\n"
      "#define __cplusplus 202100L\n#define __STRICT_ANSI__ 1\n#define __x86_64__ 1\n#define _WIN32 1\n#define _WIN64 1\n"
      "# command-operation #define ONLINE_JUDGE 1\n";
  for (const auto& n : builtins) snapshot += "# state " + n + " defined-unknown special-builtin\n# probe " + n + " defined\n";
  for (const auto& [n, scope] : native) { (void)scope; snapshot += "# state " + n + " unknown native-model\n"; }
  auto load = [&](const std::string& bytes) {
    return parseProfile(text, file, [&](const auto&) -> Result<std::string> { return bytes; });
  };
  const auto loaded = load(snapshot);
  CHECK(loaded.ok()); if (!loaded.ok()) return;
  const auto& p = loaded.value();
  CHECK_EQ(p.aliases, (std::vector<std::string>{"timus"}));
  CHECK(!p.build); CHECK(!p.reproduced); CHECK(!p.snapshotMetadata.reproduced);
  CHECK_EQ(p.snapshotMetadata.snapshotCompiler, "winlibs=" + archive);
  CHECK_EQ(p.dialect.name, "c++23"); CHECK(!p.dialect.gnu);
  CHECK_EQ(p.initialState("__cplusplus").definition->replacement, "202100L");
  CHECK_EQ(p.initialState("__STRICT_ANSI__").definition->replacement, "1");
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  CHECK_EQ(p.flags, (std::vector<std::string>{"-O2", "-fno-strict-aliasing", "-march=native", "-DONLINE_JUDGE"}));
  CHECK(p.inert.empty());
  CHECK_EQ(p.link, (std::vector<std::string>{"-static", "-Wl,-s,--stack=67108864"}));
  CHECK_EQ(p.libraries, (std::vector<std::string>{"mingw-w64", "libstdc++"}));
  CHECK_EQ(p.probeSourceBytes, 60000u); CHECK_EQ(p.probeOutputBytes, 60000u);
  for (const auto& [n, scope] : native) {
    (void)scope;
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
    CHECK_EQ(p.initialState(n).provenance.front(), FactOrigin::nativeModel);
  }
  for (const auto* n : {"_UCRT", "__OPTIMIZE__", "__MINGW64_VERSION_STR", "__unlisted_reserved"})
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
  CHECK(!load(replace(snapshot, "# native-model: gcc-13.2-x86", "# native-model: none")).ok());
  CHECK(!load(replace(snapshot, "# state __AVX2__ unknown native-model\n", "")).ok());
  CHECK(!load(replace(snapshot, "# builtin-registry: gcc-13.2", "# builtin-registry: none")).ok());
  CHECK(!load(replace(snapshot, "# probe __has_include defined\n", "")).ok());
  CHECK(!load(replace(snapshot, "202100L", "202302L")).ok());
  CHECK(!load(replace(snapshot, "# reproduced: no", "# reproduced: yes")).ok());
  CHECK(!load(replace(snapshot, archive, archive.substr(0, archive.size() - 1) + "a")).ok());
}
TEST(profile_yukicoder_gcc16_synthetic_snapshots_and_dialects) {
  const std::string bottle = "homebrew:gcc=16.2.0@sha256:6504ecae947061ffe79c9dea2f635791bf54b148d1063ec857873eac2a67d922";
  const auto builtins = specialBuiltins({CompilerFamily::gcc, 16, 2, 0});
  CHECK_EQ(builtins.size(), 20u);
  CHECK_EQ(builtins, specialBuiltins({CompilerFamily::gcc, 15, 2, 0}));
  CHECK(nativeDependencies({CompilerFamily::gcc, 16, 2, 0}).empty());
  for (const bool gnu : {false, true}) {
    const std::string name = gnu ? "yukicoder-gcc16-gnupp23" : "yukicoder-gcc16-cpp23";
    const std::string std = gnu ? "gnu++23" : "c++23";
    const auto file = name + ".toml";
    CHECK(embeddedProfileFiles().contains(file));
    const auto text = embeddedProfileFiles().at(file);
    // Protocol-only fixture built in memory, never a captured judge snapshot.
    std::string snapshot = "# distill-snapshot: 1\n# compiler-path: /synthetic/g++-16\n"
        "# compiler-version: synthetic GCC 16.2.0\n# gcc-version: 16.2.0\n"
        "# dumpmachine: x86_64-pc-linux-gnu\n# profile-triple: x86_64-pc-linux-gnu\n"
        "# build: none\n# snapshot-compiler: homebrew=" + bottle + "\n# reproduced: no\n# std: " + std +
        "\n# builtin-registry: gcc-16.2\n# native-model: none\n"
        "# flag: -O2\n# flag: -Wuninitialized\n# flag: -DONLINE_JUDGE\n# end-header\n"
        "#define __GNUC__ 16\n#define __GNUC_MINOR__ 2\n#define __GNUC_PATCHLEVEL__ 0\n"
        "#define __cplusplus 202302L\n#define __x86_64__ 1\n#define __linux__ 1\n"
        "# command-operation #define ONLINE_JUDGE 1\n";
    if (!gnu) snapshot += "#define __STRICT_ANSI__ 1\n";
    for (const auto& n : builtins) snapshot += "# state " + n + " defined-unknown special-builtin\n# probe " + n + " defined\n";
    auto load = [&](const std::string& bytes) {
      return parseProfile(text, file, [&](const auto& path) -> Result<std::string> {
        if (path.filename() == name + "-predefined.txt") return bytes;
        return Error{"no synthetic expected output"};
      });
    };
    const auto loaded = load(snapshot);
    CHECK(loaded.ok()); if (!loaded.ok()) continue;
    const auto& p = loaded.value();
    CHECK_EQ(p.name, name); CHECK_EQ(p.compilerVersion, "16.2.0");
    CHECK_EQ(p.aliases, gnu ? std::vector<std::string>{} : std::vector<std::string>{"yukicoder"});
    CHECK(!p.build); CHECK(!p.reproduced); CHECK(!p.snapshotMetadata.reproduced);
    CHECK_EQ(p.snapshotMetadata.snapshotCompiler, "homebrew=" + bottle);
    CHECK_EQ(p.dialect.name, std); CHECK_EQ(p.dialect.gnu, gnu);
    CHECK_EQ(p.flags, (std::vector<std::string>{"-O2", "-Wuninitialized", "-DONLINE_JUDGE"}));
    CHECK_EQ(p.link, (std::vector<std::string>{"-lm"}));
    CHECK_EQ(p.libraries, (std::vector<std::string>{"libstdc++", "glibc"}));
    CHECK_EQ(p.check, (std::vector<std::string>{"g++-16", "g++"}));
    CHECK_EQ(p.probeSourceBytes, 131072u); CHECK_EQ(p.probeOutputBytes, 60000u);
    CHECK_EQ(p.initialState("__cplusplus").definition->replacement, "202302L");
    CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
    CHECK_EQ(p.initialState("__AVX512F__").state, MacroState::unknown);
    CHECK(!load(replace(snapshot, "# std: " + std, gnu ? "# std: c++23" : "# std: gnu++23")).ok());
    CHECK(!load(replace(snapshot, "202302L", "202100L")).ok());
    CHECK(!load(replace(snapshot, "# builtin-registry: gcc-16.2", "# builtin-registry: none")).ok());
    CHECK(!load(replace(snapshot, "# probe __has_embed defined", "")).ok());
    CHECK(!load(replace(snapshot, "# reproduced: no", "# reproduced: yes")).ok());
    CHECK(!load(replace(snapshot, bottle, bottle.substr(0, bottle.size() - 1) + "a")).ok());
  }
}
TEST(profile_baekjoon_synthetic_observations_do_not_widen_approximate_facts) {
  const std::string file = "baekjoon-gcc14-gnupp23.toml";
  const auto text = embeddedProfileFiles().at(file);
  // In-memory protocol fixture only, as for yukicoder/Timus. No generated
  // Baekjoon file is written; the shipped pair must come from profiles.yml.
  std::string snapshot = "# distill-snapshot: 1\n# compiler-path: /synthetic/g++\n"
      "# compiler-version: synthetic GCC 14.2.0\n# gcc-version: 14.2.0\n"
      "# dumpmachine: x86_64-linux-gnu\n# profile-triple: x86_64-linux-gnu\n"
      "# build: none\n# snapshot-compiler: image=docker.io/library/gcc@sha256:b99b86a28812b1e6453a231a947dc43d76fe192788a12f344a9b568bf9f5d24c\n"
      "# reproduced: no\n# std: gnu++23\n# builtin-registry: gcc-14.2\n# native-model: none\n"
      "# flag: -O2\n# flag: -DONLINE_JUDGE\n# end-header\n"
      "#define __GNUC__ 14\n#define __GNUC_MINOR__ 2\n#define __GNUC_PATCHLEVEL__ 0\n"
      "#define __cplusplus 202302L\n#define __x86_64__ 1\n#define __linux__ 1\n"
      "#define __OPTIMIZE__ 1\n"
      "# command-operation #define ONLINE_JUDGE 1\n";
  for (const auto& n : specialBuiltins({CompilerFamily::gcc, 14, 2, 0}))
    snapshot += "# state " + n + " defined-unknown special-builtin\n# probe " + n + " defined\n";
  const auto loaded = parseProfile(text, file, [&](const auto& path) -> Result<std::string> {
    if (path.filename() == "baekjoon-gcc14-gnupp23-predefined.txt") return snapshot;
    return Error{"no synthetic expected output"};
  });
  CHECK(loaded.ok()); if (!loaded.ok()) return;
  const auto& p = loaded.value();
  CHECK(!p.build); CHECK(!p.reproduced); CHECK(p.dialect.gnu);
  CHECK_EQ(p.initialState("__STRICT_ANSI__").state, MacroState::undefined);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  for (const auto* n : {"_FORTIFY_SOURCE", "__PIE__", "__OPTIMIZE__", "__AVX2__", "__AVX512F__"})
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
  CHECK(!p.snapshotFacts.contains("_FORTIFY_SOURCE"));
  CHECK(!p.snapshotFacts.contains("__PIE__"));
  CHECK_EQ(p.aliases, (std::vector<std::string>{"baekjoon", "boj"}));
}
TEST(profile_spoj_synthetic_observations_do_not_widen_approximate_facts) {
  const std::string file = "spoj-gcc16-gnupp23.toml";
  const auto text = embeddedProfileFiles().at(file);
  // In-memory protocol fixture only, as for yukicoder/Timus. No generated
  // SPOJ file is written; the shipped pair must come from profiles.yml.
  std::string snapshot = "# distill-snapshot: 1\n# compiler-path: /synthetic/g++-16\n"
      "# compiler-version: synthetic GCC 16.2.0\n# gcc-version: 16.2.0\n"
      "# dumpmachine: x86_64-linux-gnu\n# profile-triple: x86_64-linux-gnu\n"
      "# build: none\n# snapshot-compiler: package=ubuntu-26.10:g++-16=16.2.0-3ubuntu1\n"
      "# reproduced: no\n# std: gnu++23\n# builtin-registry: gcc-16.2\n# native-model: none\n"
      "# flag: -O2\n# flag: -DONLINE_JUDGE\n# end-header\n"
      "#define __GNUC__ 16\n#define __GNUC_MINOR__ 2\n#define __GNUC_PATCHLEVEL__ 0\n"
      "#define __cplusplus 202302L\n#define __x86_64__ 1\n#define __linux__ 1\n"
      "#define _FORTIFY_SOURCE 3\n#define __PIE__ 2\n#define __OPTIMIZE__ 1\n"
      "# command-operation #define ONLINE_JUDGE 1\n";
  for (const auto& n : specialBuiltins({CompilerFamily::gcc, 16, 2, 0}))
    snapshot += "# state " + n + " defined-unknown special-builtin\n# probe " + n + " defined\n";
  const auto loaded = parseProfile(text, file, [&](const auto& path) -> Result<std::string> {
    if (path.filename() == "spoj-gcc16-gnupp23-predefined.txt") return snapshot;
    return Error{"no synthetic expected output"};
  });
  CHECK(loaded.ok()); if (!loaded.ok()) return;
  const auto& p = loaded.value();
  CHECK(!p.build); CHECK(!p.reproduced); CHECK(p.dialect.gnu);
  CHECK_EQ(p.initialState("__STRICT_ANSI__").state, MacroState::undefined);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  for (const auto* n : {"_FORTIFY_SOURCE", "__PIE__", "__OPTIMIZE__", "__AVX2__", "__AVX512F__"})
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
  CHECK_EQ(p.snapshotFacts.at("_FORTIFY_SOURCE").definition->replacement, "3");
  CHECK_EQ(p.snapshotFacts.at("__PIE__").definition->replacement, "2");
}
TEST(profile_uoj_synthetic_observations_do_not_widen_approximate_facts) {
  const std::string file = "uoj-gcc10-cpp20.toml";
  const auto text = embeddedProfileFiles().at(file);
  // In-memory protocol fixture only, as for yukicoder/Timus. No generated
  // UOJ file is written; the shipped pair must come from profiles.yml.
  std::string snapshot = "# distill-snapshot: 1\n# compiler-path: /synthetic/g++-10\n"
      "# compiler-version: synthetic GCC 10.3.0\n# gcc-version: 10.3.0\n"
      "# dumpmachine: x86_64-linux-gnu\n# profile-triple: x86_64-linux-gnu\n"
      "# build: none\n# snapshot-compiler: package=ubuntu-20.04:g++-10=10.3.0-1ubuntu1~20.04\n"
      "# reproduced: no\n# std: c++20\n# builtin-registry: gcc-10.3\n# native-model: none\n"
      "# flag: -O2\n# flag: -DONLINE_JUDGE\n# end-header\n"
      "#define __GNUC__ 10\n#define __GNUC_MINOR__ 3\n#define __GNUC_PATCHLEVEL__ 0\n"
      "#define __STRICT_ANSI__ 1\n#define __cplusplus 201709L\n#define __x86_64__ 1\n#define __linux__ 1\n"
      "#define _FORTIFY_SOURCE 2\n#define __PIE__ 2\n#define __OPTIMIZE__ 1\n"
      "# command-operation #define ONLINE_JUDGE 1\n";
  for (const auto& n : specialBuiltins({CompilerFamily::gcc, 10, 3, 0}))
    snapshot += "# state " + n + " defined-unknown special-builtin\n# probe " + n + " defined\n";
  const auto loaded = parseProfile(text, file, [&](const auto& path) -> Result<std::string> {
    if (path.filename() == "uoj-gcc10-cpp20-predefined.txt") return snapshot;
    return Error{"no synthetic expected output"};
  });
  CHECK(loaded.ok()); if (!loaded.ok()) return;
  const auto& p = loaded.value();
  CHECK(!p.build); CHECK(!p.reproduced); CHECK(!p.dialect.gnu);
  CHECK_EQ(p.initialState("__STRICT_ANSI__").state, MacroState::known);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  for (const auto* n : {"_FORTIFY_SOURCE", "__PIE__", "__OPTIMIZE__", "__AVX2__", "__AVX512F__"})
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
  CHECK_EQ(p.snapshotFacts.at("_FORTIFY_SOURCE").definition->replacement, "2");
  CHECK_EQ(p.snapshotFacts.at("__PIE__").definition->replacement, "2");
}
TEST(profile_schema_required_unknown_types_and_values) {
  auto text = allowProfile(); auto doc = parseProfileToml(text, "test").value();
  for (const auto& [key, entry] : doc) {
    if (key == "build") continue;
    auto begin = text.find(key + " ="); auto end = text.find('\n', begin);
    auto missing = text; missing.erase(begin, end - begin); badProfile(missing, "required");
    auto wrong = text; wrong.replace(begin + key.size() + 3, end - (begin + key.size() + 3), "true"); badProfile(wrong, "wrong type");
    (void)entry;
  }
  for (const auto* extra : {"defines=[]", "library='glibc'", "allowed=[]", "typo=true"}) badProfile(text + "\n" + extra, "unknown key");
  for (auto [before, after, error] : {std::tuple{"name = \"mingw-gcc14-cpp23\"", "name = \"Bad_Name\"", "name:"},
       {"triple = \"x86_64-w64-mingw32\"", "triple = \"bad\"", "triple:"},
       {"family = \"gcc\"", "family = \"clang\"", "only gcc"},
       {"version = \"14.2\"", "version = \"14\"", "major.minor"},
       {"version = \"14.2\"", "version = \"999999999999999.2\"", "version"},
       {"std = \"c++23\"", "std = \"gnu++2b\"", "c++NN"},
       {"std = \"c++23\"", "std = \"c++99\"", "unsupported"},
       {"libraries = [\"mingw-w64\", \"libstdc++\"]", "libraries = ['bad']", "libraries:"}}) badProfile(replace(text, before, after), error);
  for (const auto* value : {"{}", "{package='x',recipe='https://x'}", "{typo='x'}", "{recipe='not-url'}"})
    badProfile(replace(text, "{ package = \"synthetic:fixture=14.2.0-1\" }", value), "build:");
  for (const auto* date : {"2026-02-29", "2026-04-31", "2026-13-01", "0000-01-01", "today"}) badProfile(replace(text, "2026-11-15", date), "updated:");
  for (const auto* source : {"[]", "['']", "['file:///x']", "['https://bad host/']"}) badProfile(replace(text, "[\"https://gcc.gnu.org/gcc-14/\"]", source), "sources:");
}
TEST(profile_flags_use_command_classifier_and_inert_cannot_bypass_rejection) {
  const auto base = allowProfile();
  for (const auto* flag : {"-std=gnu++23", "-includeevil", "-imacros", "-Wp,-DNAME", "-Xpreprocessor", "-Wl,x", "-Wa,x", "-Bpath", "--sysroot=x", "-specs=x", "-fplugin=x", "-c", "@response", "-oout", "-Iinc", "-lfoo"}) {
    auto text = replace(base, "flags = [\"-DONLINE_JUDGE\"]", "flags = [\"" + std::string(flag) + "\"]");
    CHECK(!synthetic(text + "\ninert = [\"" + std::string(flag) + "\"]").ok());
  }
  auto flags = replace(base, "flags = [\"-DONLINE_JUDGE\"]", "flags = ['-O2','-Wall','-fmodules','-fopenmp','-pthread','-march=native','-fconstexpr-depth=1024']");
  CHECK(!synthetic(flags).ok()); CHECK(synthetic(flags + "\ninert=['-fconstexpr-depth=1024']").ok());
  for (const auto* flag : {"-fno-strict-aliasing", "-fstrict-aliasing"}) {
    const auto text = replace(base, "flags = [\"-DONLINE_JUDGE\"]", "flags = ['" + std::string(flag) + "']");
    CHECK(synthetic(text).ok());
    CHECK(!synthetic(text + "\ninert=['" + std::string(flag) + "']").ok());
  }
  CHECK(!synthetic(base + "\ninert=['-O2']").ok());
}
TEST(profile_ordered_macro_operations_and_exact_replacements) {
  auto text = replace(allowProfile(), "flags = [\"-DONLINE_JUDGE\"]", "flags = ['-DX=1','-UX','-U','Y','-D','Y=0','-DEMPTY=','-DONE','-DF(x)=x+1']");
  auto r = synthetic(text); CHECK(r.ok()); if (!r.ok()) return;
  const auto& p = r.value(); CHECK_EQ(p.macroOperations.size(), 7u);
  CHECK_EQ(p.initialState("X").state, MacroState::undefined);
  CHECK_EQ(p.initialState("Y").definition->replacement, "0");
  CHECK_EQ(p.initialState("EMPTY").definition->replacement, "");
  CHECK_EQ(p.initialState("ONE").definition->replacement, "1");
  CHECK(p.initialState("F").definition->functionLike);
  CHECK(p.checkA3({"X"}).ok()); CHECK(!p.checkA3({"Y", "EMPTY"}).ok());
  for (const auto* f : {"-D2BAD", "-Ubad(x)", "-D"}) CHECK(!synthetic(replace(allowProfile(), "-DONLINE_JUDGE", f)).ok());
}
TEST(profile_special_builtin_state_follows_probe_and_command_operations) {
  auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml")); auto snapshot = test::read(profileFixture("mingw-predefined.txt"));
  auto p = synthetic(text).value();
  CHECK(p.initialState("__has_include").activeSpecialBuiltin());
  CHECK_EQ(p.initialState("__FILE_NAME__").state, MacroState::definedUnknown);
  auto no = replace(snapshot, "# state __has_include defined-unknown special-builtin", "# state __has_include undefined command-operation");
  no = replace(no, "# probe __has_include defined", "# probe __has_include undefined");
  no = replace(no, "# command-operation #define ONLINE_JUDGE 1", "");
  no = replace(no, "# flag: -DONLINE_JUDGE", "# flag: -U__has_include");
  auto u = synthetic(replace(text, "-DONLINE_JUDGE", "-U__has_include"), no);
  CHECK(u.ok()); if (u.ok()) CHECK_EQ(u.value().initialState("__has_include").state, MacroState::undefined);
  auto yes = replace(snapshot, "# state __has_include defined-unknown special-builtin", "# command-operation #define __has_include(x) 0");
  yes = replace(yes, "# command-operation #define ONLINE_JUDGE 1", "");
  yes = replace(yes, "# flag: -DONLINE_JUDGE", "# flag: -D__has_include(x)=0");
  auto d = synthetic(replace(text, "-DONLINE_JUDGE", "-D__has_include(x)=0"), yes);
  CHECK(d.ok()); if (d.ok()) { CHECK(!d.value().initialState("__has_include").activeSpecialBuiltin()); CHECK_EQ(d.value().initialState("__has_include").definition->replacement, "0"); }
}
TEST(profile_snapshot_format_metadata_provenance_and_validation) {
  const auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml")), snapshot = test::read(profileFixture("mingw-predefined.txt"));
  for (auto [before, after] : {std::pair{"# distill-snapshot: 1", "# distill-snapshot: 2"},
       {"# reproduced: yes", "# reproduced: maybe"}, {"# gcc-version: 14.2.0", "# gcc-version: 15.2.0"},
       {"# builtin-registry: gcc-14.2", "# builtin-registry: none"}, {"# native-model: none", "# native-model: gcc-14.2-x86"},
       {"# flag: -DONLINE_JUDGE", "# flag: -UOTHER"}, {"# end-header", ""},
       {"# probe __has_include defined", ""}, {"# probe __has_include defined", "# probe __has_include undefined"},
       {"#define __GNUC__ 14", "#define __GNUC__ 15"}}) CHECK(!synthetic(text, replace(snapshot, before, after)).ok());
  for (const auto* extra : {"#undef BAD", "# typo whatever", "garbage", "#define __GNUC__ 14", "# state ABC unknown strange", "# state __mystery unknown native-model", "# probe __new_builtin defined"}) CHECK(!synthetic(text, snapshot + extra + "\n").ok());
  auto startup = synthetic(text, snapshot + "# startup-header stdc-predef.h #define __STARTUP_TEST 1\n");
  CHECK(startup.ok()); if (startup.ok()) CHECK_EQ(startup.value().initialState("__STARTUP_TEST").provenance.front(), FactOrigin::startupHeader);
  CHECK(compatibleProfileTriple("x86_64-pc-linux-gnu", "x86_64-linux-gnu"));
  CHECK(compatibleProfileTriple("x86_64-w64-mingw32", "x86_64-pc-mingw32"));
  CHECK(!compatibleProfileTriple("x86_64-linux-gnu", "aarch64-linux-gnu"));
  CHECK(!compatibleProfileTriple("x86_64-linux-gnu", "x86_64-linux-musl"));
}
TEST(profile_snapshot_missing_never_downgrades_and_a3_reports_collisions) {
  auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  auto r = parseProfile(text, "mingw-gcc14-cpp23.toml"); CHECK(!r.ok()); CHECK(r.error().message.find("snapshot missing") != std::string::npos);
  auto builtin = lookupProfile("mingw-gcc14-cpp23", {}, {{"mingw-gcc14-cpp23.toml", text}});
  CHECK(!builtin.ok()); if (!builtin.ok()) CHECK(builtin.error().message.find("snapshot missing") != std::string::npos);
  auto p = synthetic(text).value(); CHECK(p.checkA3({"LOCAL", "GUARD"}).ok());
  auto conflict = p.checkA3({"ONLINE_JUDGE", "WIN32"}); CHECK(!conflict.ok());
  CHECK(conflict.error().message.find("ONLINE_JUDGE") != std::string::npos); CHECK(conflict.error().message.find("WIN32") != std::string::npos);
}
TEST(profile_lookup_user_directory_environment_embedded_and_path_forms) {
  test::TempDirectory temp;
  auto text = allowProfile();
  ProfileFiles files{{"mingw-gcc14-cpp23.toml", replace(text, "Synthetic MinGW fixture", "Embedded fixture")}};
  ProfileLookup lookup; lookup.userDirectory = temp.path;
  auto builtin = lookupProfile("mingw-gcc14-cpp23", lookup, files); CHECK(builtin.ok()); CHECK_EQ(builtin.value().description, "Embedded fixture");
  temp.write("mingw-gcc14-cpp23.toml", text);
  auto user = lookupProfile("mingw-gcc14-cpp23", lookup, files); CHECK(user.ok()); CHECK_EQ(user.value().description, "Synthetic MinGW fixture");
  auto path = lookupProfile(pathToUtf8(temp.path / "mingw-gcc14-cpp23.toml"), {}, files); CHECK(path.ok()); CHECK_EQ(path.value().provenance.file, temp.path / "mingw-gcc14-cpp23.toml");
  temp.write("mingw-gcc14-cpp23.toml", text + "\ntypo = true"); CHECK(!lookupProfile("mingw-gcc14-cpp23", lookup, files).ok());
  CHECK(!lookupProfile("absent", lookup, files).ok()); CHECK(!lookupProfile("BAD", lookup, files).ok());
  CHECK(!lookupProfile("mingw-gcc14-cpp23.toml", lookup, files).ok()); // Path form does not search by name.
  auto snapshotFiles = ProfileFiles{{"mingw-gcc14-cpp23.toml", test::read(profileFixture("mingw-gcc14-cpp23.toml"))}, {"mingw-predefined.txt", test::read(profileFixture("mingw-predefined.txt"))}};
  auto embedded = lookupProfile("mingw-gcc14-cpp23", {}, snapshotFiles); CHECK(embedded.ok()); CHECK(embedded.value().reproduced);
}
TEST(profile_lookup_environment_is_injected_for_posix_and_windows) {
  ProfileLookup lookup; lookup.windows = false;
  CHECK(!profileUserDirectory(lookup));
  lookup.environment = {{"HOME", "/test-home"}, {"XDG_CONFIG_HOME", "/test-xdg"}};
#ifndef _WIN32
  CHECK_EQ(pathToUtf8(*profileUserDirectory(lookup)), "/test-xdg/distill/judges");
  lookup.environment["XDG_CONFIG_HOME"] = "relative";
  CHECK_EQ(pathToUtf8(*profileUserDirectory(lookup)), "/test-home/.config/distill/judges");
#endif
  lookup.environment["XDG_CONFIG_HOME"] = "";
  lookup.environment.clear(); lookup.windows = true;
  CHECK(!profileUserDirectory(lookup));
  lookup.environment["APPDATA"] = "app-data";
  CHECK_EQ(*profileUserDirectory(lookup), pathFromUtf8("app-data") / "distill" / "judges");
  lookup.userDirectory = "explicit"; CHECK_EQ(*profileUserDirectory(lookup), std::filesystem::path("explicit"));
  test::TempDirectory temp;
  auto config = temp.path / "distill" / "judges"; std::filesystem::create_directories(config);
  std::ofstream(config / "mingw-gcc14-cpp23.toml") << allowProfile();
  lookup.userDirectory.reset(); lookup.environment["APPDATA"] = pathToUtf8(temp.path);
  CHECK(lookupProfile("mingw-gcc14-cpp23", lookup, {}).ok());
  lookup.windows = false; lookup.environment["XDG_CONFIG_HOME"] = pathToUtf8(temp.path);
  CHECK(lookupProfile("mingw-gcc14-cpp23", lookup, {}).ok());
}

TEST(profile_file_errors_and_relative_snapshot_lookup) {
  test::TempDirectory temp;
  CHECK(!loadProfile(temp.path / "missing.toml").ok());
  CHECK(!loadProfile(temp.path).ok());
  temp.write("mingw-gcc14-cpp23.toml", test::read(profileFixture("mingw-gcc14-cpp23.toml")));
  auto missing = loadProfile(temp.path / "mingw-gcc14-cpp23.toml"); CHECK(!missing.ok());
  if (!missing.ok()) CHECK(missing.error().message.find("snapshot missing") != std::string::npos);
  temp.write("mingw-predefined.txt", test::read(profileFixture("mingw-predefined.txt")));
  CHECK(loadProfile(temp.path / "mingw-gcc14-cpp23.toml").ok());
  temp.write("mingw-predefined.txt", "# metadata\nnot a macro\n");
  auto malformed = loadProfile(temp.path / "mingw-gcc14-cpp23.toml"); CHECK(!malformed.ok());
  if (!malformed.ok()) CHECK(malformed.error().message.find("snapshot line 1") != std::string::npos);
}
TEST(profile_toml_schema_accepts_escaped_description_and_quoted_schema_keys) {
  auto text = replace(allowProfile(), "description = \"Synthetic MinGW fixture\"", "'description' = \"Line 1\\nLine 2\\t\\u03B1\"");
  auto result = synthetic(text); CHECK(result.ok());
  if (result.ok()) CHECK_EQ(result.value().description, "Line 1\nLine 2\tα");
}

TEST(profile_native_model_states_and_missing_records) {
  auto text = replace(test::read(profileFixture("mingw-gcc14-cpp23.toml")), "flags = [\"-DONLINE_JUDGE\"]", "flags = [\"-DONLINE_JUDGE\", \"-mtune=native\"]");
  auto snapshot = test::read(profileFixture("mingw-predefined.txt"));
  snapshot = replace(snapshot, "# flag: -DONLINE_JUDGE", "# flag: -DONLINE_JUDGE\n# flag: -mtune=native");
  snapshot = replace(snapshot, "# native-model: none", "# native-model: gcc-14.2-x86");
  for (const auto& [name, scope] : nativeDependencies({CompilerFamily::gcc, 14, 2, 0})) if (scope == "tune") snapshot += "# state " + name + " undefined native-model\n";
  snapshot = replace(snapshot, "# state __tune_znver4__ undefined native-model", "# state __tune_znver4__ defined-unknown native-model");
  auto r = synthetic(text, snapshot); CHECK(r.ok()); if (!r.ok()) return;
  CHECK_EQ(r.value().initialState("__tune_znver4__").state, MacroState::definedUnknown);
  CHECK_EQ(r.value().initialState("__tune_znver4__").provenance.front(), FactOrigin::nativeModel);
  CHECK_EQ(r.value().initialState("__x86_64__").state, MacroState::known);
  CHECK(!synthetic(text, replace(snapshot, "# state __tune_znver3__ undefined native-model", "")).ok());
  CHECK(!synthetic(text, snapshot + "# state __NOT_IN_MODEL unknown native-model\n").ok());
  // A new capture records fixed macros as ordinary compiler facts. Legacy
  // unknown native records remain accepted, but cannot supply stronger facts.
  auto fresh = synthetic(text, snapshot + "#define __SSE2__ 1\n#define __GCC_DESTRUCTIVE_SIZE 64\n");
  CHECK(fresh.ok()); if (fresh.ok()) {
    CHECK_EQ(fresh.value().initialState("__SSE2__").state, MacroState::known);
    CHECK_EQ(fresh.value().initialState("__GCC_DESTRUCTIVE_SIZE").definition->replacement, "64");
    CHECK_EQ(fresh.value().initialState("__SSE2__").provenance.front(), FactOrigin::compilerBuiltin);
  }
  CHECK(synthetic(text, snapshot + "# state __SSE2__ unknown native-model\n").ok());
  for (const auto* state : {"undefined", "defined-unknown"})
    CHECK(!synthetic(text, snapshot + "# state __SSE2__ " + state + " native-model\n").ok());
  CHECK(!synthetic(text, snapshot + "# native-model #define __SSE2__ 1\n").ok());
}
TEST(profile_command_snapshot_must_agree_and_only_link_flags_are_accepted) {
  auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml")), snapshot = test::read(profileFixture("mingw-predefined.txt"));
  CHECK(!synthetic(text, replace(snapshot, "# command-operation #define ONLINE_JUDGE 1", "# command-operation #define ONLINE_JUDGE 2")).ok());
  CHECK(!synthetic(text, replace(snapshot, "# command-operation #define ONLINE_JUDGE 1", "#define ONLINE_JUDGE 1")).ok());
  CHECK(!synthetic(text, snapshot + "# command-operation #define UNDECLARED 1\n").ok());
  CHECK(synthetic(text + "\nlink=['-static','-Wl,--stack=268435456','-lstdc++exp']").ok());
  CHECK(!synthetic(text + "\nlink=['-DBAD=1']").ok());
  CHECK(!synthetic(text + "\nlink=['-O2']").ok());
}

TEST(profile_names_and_optional_alias_schema) {
  const auto text = allowProfile();
  for (const auto* name : {"mingw", "Mingw-gcc14-cpp23", "mingw_gcc14_cpp23", "mingw-clang14-cpp23",
                           "mingw-gcc-cpp23", "mingw-gcc14-c++23", "-mingw-gcc14-cpp23", "mingw-gcc14-cpp23-"}) {
    auto changed = replace(text, "mingw-gcc14-cpp23", name);
    auto parsed = parseProfile(changed, std::string(name) + ".toml");
    CHECK(!parsed.ok()); if (!parsed.ok()) CHECK(parsed.error().message.find("name:") != std::string::npos);
  }
  CHECK(parseProfile(replace(text, "mingw-gcc14-cpp23", "mingw-gcc14-cpp23-32bit"), "mingw-gcc14-cpp23-32bit.toml").ok());
  CHECK(!parseProfile(text, "different-gcc14-cpp23.toml").ok());
  for (const auto* alias : {"''", "'Upper'", "'bad_alias'", "'bad/alias'", "'c++23'", "true", "[]",
                           "['judge', 'judge']", "['judge', '']", "['judge', 'Upper']",
                           "['judge', 'bad_alias']", "['judge', 'bad/alias']", "['judge', 'c++23']"})
    badProfile(text + "\nalias = " + alias, "alias:");
  CHECK(synthetic(text).value().aliases.empty());
  for (const auto* alias : {"'mingw'", "['mingw']"}) {
    auto valid = synthetic(text + "\nalias = " + alias);
    CHECK(valid.ok()); if (valid.ok()) CHECK_EQ(valid.value().aliases, (std::vector<std::string>{"mingw"}));
  }
  auto multiple = synthetic(text + "\nalias = ['mingw', 'judge-2']");
  CHECK(multiple.ok()); if (multiple.ok()) CHECK_EQ(multiple.value().aliases, (std::vector<std::string>{"mingw", "judge-2"}));
  badProfile(text + "\nalias = ['judge', 'judge']", "duplicate alias 'judge'");
}
TEST(profile_full_names_aliases_and_selection_line) {
  for (const auto& [alias, name] : {std::pair{"codeforces", "codeforces-gcc14-cpp23"}, {"atcoder", "atcoder-gcc15-gnupp23"},
                                  {"qoj", "qoj-gcc15-cpp23"}, {"ucup", "qoj-gcc15-cpp23"},
                                  {"spoj", "spoj-gcc16-gnupp23"}, {"baekjoon", "baekjoon-gcc14-gnupp23"},
                                  {"boj", "baekjoon-gcc14-gnupp23"}, {"uoj", "uoj-gcc10-cpp20"}}) {
    auto shortName = lookupProfile(alias), fullName = lookupProfile(name);
    CHECK(shortName.ok()); CHECK(fullName.ok()); if (!shortName.ok() || !fullName.ok()) continue;
    CHECK_EQ(shortName.value().name, name);
    CHECK(std::find(fullName.value().aliases.begin(), fullName.value().aliases.end(), alias) != fullName.value().aliases.end());
    CHECK_EQ(shortName.value().provenance.origin, "bundled");
    CHECK_EQ(shortName.value().provenance.selector, alias);
    CHECK_EQ(shortName.value().provenance.contentDigest, fullName.value().provenance.contentDigest);
    CHECK_EQ(profileSelectionLine(shortName.value()), "judge: " + std::string(alias) + " -> " + name + "\n");
    CHECK_EQ(profileSelectionLine(fullName.value()), "judge: " + std::string(name) + " -> " + name + "\n");
    const auto report = renderReport(PipelineResult{}, CompileCommand{}, &shortName.value());
    CHECK(report.find("judge selector: \"" + std::string(alias) + "\"\n") != std::string::npos);
  }
}
TEST(profile_alias_shadowing_and_user_identifier_collisions) {
  test::TempDirectory temp;
  ProfileLookup lookup; lookup.userDirectory = temp.path;
  const auto text = allowProfile();
  const ProfileFiles bundled{{"mingw-gcc14-cpp23.toml", text + "\nalias = ['bundled', 'judge']"}};
  auto userText = replace(text, "mingw-gcc14-cpp23", "custom-gcc14-cpp23") + "\nalias = ['custom', 'judge']";
  temp.write("custom-gcc14-cpp23.toml", userText);
  for (int run = 0; run < 2; ++run) {
    auto p = lookupProfile("judge", lookup, bundled);
    CHECK(p.ok()); if (!p.ok()) continue;
    CHECK_EQ(p.value().name, "custom-gcc14-cpp23"); CHECK_EQ(p.value().provenance.origin, "user");
    CHECK_EQ(p.value().provenance.file, temp.path / "custom-gcc14-cpp23.toml");
    CHECK_EQ(p.value().warnings.size(), 1u);
    CHECK(p.value().warnings.front().find("shadows bundled identifier 'judge'") != std::string::npos);
  }
  auto pinned = lookupProfile("mingw-gcc14-cpp23", lookup, bundled);
  CHECK(pinned.ok()); if (pinned.ok()) CHECK_EQ(pinned.value().provenance.origin, "bundled");
  auto remaining = lookupProfile("bundled", lookup, bundled);
  CHECK(remaining.ok()); if (remaining.ok()) CHECK_EQ(remaining.value().provenance.origin, "bundled");
  // A user filename also shadows a bundled full name.
  temp.write("mingw-gcc14-cpp23.toml", text);
  auto overridden = lookupProfile("mingw-gcc14-cpp23", lookup, bundled);
  CHECK(overridden.ok()); if (overridden.ok()) {
    CHECK_EQ(overridden.value().provenance.origin, "user");
    CHECK_EQ(overridden.value().warnings.size(), 2u);
  }
  // Duplicate aliases, and a user name claimed by another user's alias, fail
  // regardless of which identifier was requested (including list).
  for (const auto* alias : {"judge", "mingw-gcc14-cpp23"}) {
    temp.write("custom-gcc14-cpp23.toml", replace(userText, "alias = ['custom', 'judge']", "alias = ['custom', '" + std::string(alias) + "']"));
    if (std::string_view(alias) == "judge") temp.write("mingw-gcc14-cpp23.toml", text + "\nalias = ['other', 'judge']");
    else temp.write("mingw-gcc14-cpp23.toml", text);
    auto result = lookupProfile("mingw-gcc14-cpp23", lookup, bundled);
    CHECK(!result.ok()); if (!result.ok()) {
      CHECK(result.error().message.find("identifier collision '" + std::string(alias) + "'") != std::string::npos);
      CHECK(result.error().message.find("custom-gcc14-cpp23.toml") != std::string::npos);
      CHECK(result.error().message.find("mingw-gcc14-cpp23.toml") != std::string::npos);
    }
    CHECK(!listProfiles(lookup, bundled).ok());
  }
}
TEST(profile_bundled_second_alias_collisions) {
  const auto text = allowProfile();
  for (const auto* id : {"judge", "mingw-gcc14-cpp23"}) {
    const ProfileFiles bundled{
      {"mingw-gcc14-cpp23.toml", text + "\nalias = 'judge'"},
      {"other-gcc14-cpp23.toml", replace(text, "mingw-gcc14-cpp23", "other-gcc14-cpp23") +
        "\nalias = ['other', '" + id + "']"}};
    auto catalog = listProfiles({}, bundled);
    CHECK(!catalog.ok()); if (!catalog.ok())
      CHECK(catalog.error().message.find("bundled profile identifier collision '" + std::string(id) + "'") != std::string::npos);
    CHECK(!lookupProfile("other", {}, bundled).ok());
  }
}
TEST(profile_list_all_aliases) {
  auto catalog = listProfiles();
  CHECK(catalog.ok()); if (!catalog.ok()) return;
  const auto listing = renderProfileList(catalog.value());
  CHECK(listing.find("qoj-gcc15-cpp23\tqoj,ucup\tbundled\t") != listing.npos);
  CHECK(listing.find("codeforces-gcc14-cpp23\tcodeforces\tbundled\t") != listing.npos);
  CHECK(listing.find("yukicoder-gcc16-gnupp23\t-\tbundled\t") != listing.npos);
  CHECK(listing.find("baekjoon-gcc14-gnupp23\tbaekjoon,boj\tbundled\t") != listing.npos);
  CHECK(listing.find("spoj-gcc16-gnupp23\tspoj\tbundled\t") != listing.npos);
}
TEST(profile_cses_bundled_approximate_snapshot) {
  CHECK(embeddedProfileFiles().contains("cses-gcc13-cpp23.toml"));
  const auto alias = lookupProfile("cses"), full = lookupProfile("cses-gcc13-cpp23");
  CHECK(alias.ok()); CHECK(full.ok()); if (!alias.ok() || !full.ok()) return;
  CHECK_EQ(alias.value().name, "cses-gcc13-cpp23");
  CHECK_EQ(alias.value().provenance.contentDigest, full.value().provenance.contentDigest);
  CHECK(!alias.value().reproduced); CHECK(!alias.value().build);
  CHECK_EQ(alias.value().initialState("ONLINE_JUDGE").state, MacroState::undefined);
}
TEST(profile_qoj_bundled_approximate_snapshot) {
  CHECK(embeddedProfileFiles().contains("qoj-gcc15-cpp23.toml"));
  const auto alias = lookupProfile("qoj"), full = lookupProfile("qoj-gcc15-cpp23");
  CHECK(alias.ok()); CHECK(full.ok()); if (!alias.ok() || !full.ok()) return;
  const auto& p = alias.value();
  CHECK_EQ(p.name, "qoj-gcc15-cpp23");
  CHECK_EQ(p.provenance.contentDigest, full.value().provenance.contentDigest);
  CHECK(!p.reproduced); CHECK(!p.build);
  CHECK(p.snapshotCompiler.has_value());
  if (p.snapshotCompiler) CHECK_EQ(p.snapshotCompiler->second, "ubuntu-26.04:g++-15=15.2.0-16ubuntu1");
  CHECK_EQ(p.dialect.name, "c++23");
  CHECK_EQ(p.flags, (std::vector<std::string>{"-O2", "-DONLINE_JUDGE"}));
  CHECK_EQ(p.link, (std::vector<std::string>{"-lm"}));
  CHECK_EQ(p.initialState("ONLINE_JUDGE").state, MacroState::known);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").definition->replacement, "1");
  CHECK_EQ(p.initialState("__cplusplus").definition->replacement, "202302L");
  CHECK_EQ(p.initialState("__unlisted_reserved").state, MacroState::unknown);
  CHECK_EQ(p.probeSourceBytes, 60000u); CHECK_EQ(p.probeOutputBytes, 60000u);
}
TEST(profile_uoj_bundled_approximate_snapshot) {
  CHECK(embeddedProfileFiles().contains("uoj-gcc10-cpp20.toml"));
  CHECK(embeddedProfileFiles().contains("uoj-gcc10-cpp20-predefined.txt"));
  CHECK(embeddedProfileFiles().contains("uoj-gcc10-cpp20-probe-expected.txt"));
  auto alias = lookupProfile("uoj"), full = lookupProfile("uoj-gcc10-cpp20");
  CHECK(alias.ok()); CHECK(full.ok()); if (!alias.ok() || !full.ok()) return;
  const auto& p = alias.value();
  CHECK_EQ(p.name,"uoj-gcc10-cpp20"); CHECK_EQ(p.aliases,(std::vector<std::string>{"uoj"}));
  CHECK_EQ(p.provenance.contentDigest,full.value().provenance.contentDigest);
  CHECK(!p.reproduced); CHECK(!p.build); CHECK(p.snapshot); CHECK(p.probeExpected.has_value());
  CHECK_EQ(p.compiler.major,10); CHECK_EQ(p.compiler.minor,3); CHECK_EQ(p.compiler.patch,0);
  CHECK_EQ(p.dialect.name,"c++20"); CHECK(!p.dialect.gnu); CHECK_EQ(p.dialect.cplusplus,202002);
  CHECK_EQ(p.initialState("__cplusplus").definition->replacement,"201709L");
  CHECK_EQ(p.initialState("__STRICT_ANSI__").definition->replacement,"1");
  CHECK_EQ(p.flags,(std::vector<std::string>{"-O2","-DONLINE_JUDGE"}));
  CHECK_EQ(p.link,(std::vector<std::string>{"-lm"}));
  CHECK_EQ(p.check,(std::vector<std::string>{"g++-10","g++"}));
  CHECK_EQ(specialBuiltins(p.compiler).size(),15u);
  CHECK(nativeDependencies(p.compiler).empty());
  CHECK_EQ(p.snapshotMetadata.snapshotCompiler,"package=ubuntu-20.04:g++-10=10.3.0-1ubuntu1~20.04");
  CHECK_EQ(p.initialState("ONLINE_JUDGE").definition->replacement,"1");
  CHECK(!p.judgeMacros.contains("NDEBUG"));
  for (const auto* n : {"_FORTIFY_SOURCE","__PIE__","__OPTIMIZE__","__AVX2__","__GLIBCXX__"})
    CHECK_EQ(p.initialState(n).state,MacroState::unknown);
  CHECK_EQ(p.probeSourceBytes,60000u); CHECK_EQ(p.probeOutputBytes,60000u);
}
TEST(profile_baekjoon_bundled_approximate_snapshot) {
  CHECK(embeddedProfileFiles().contains("baekjoon-gcc14-gnupp23.toml"));
  CHECK(embeddedProfileFiles().contains("baekjoon-gcc14-gnupp23-predefined.txt"));
  CHECK(embeddedProfileFiles().contains("baekjoon-gcc14-gnupp23-probe-expected.txt"));
  const auto alias = lookupProfile("baekjoon"), full = lookupProfile("baekjoon-gcc14-gnupp23");
  CHECK(alias.ok()); CHECK(full.ok()); if (!alias.ok() || !full.ok()) return;
  const auto boj = lookupProfile("boj");
  CHECK(boj.ok()); if (!boj.ok()) return;
  CHECK_EQ(boj.value().provenance.contentDigest, full.value().provenance.contentDigest);
  const auto& p = alias.value();
  CHECK_EQ(p.name, "baekjoon-gcc14-gnupp23");
  CHECK_EQ(p.aliases, (std::vector<std::string>{"baekjoon", "boj"}));
  CHECK_EQ(p.provenance.contentDigest, full.value().provenance.contentDigest);
  CHECK(!p.reproduced); CHECK(!p.build); CHECK(p.snapshot); CHECK(p.probeExpected.has_value());
  CHECK(p.snapshotCompiler.has_value());
  if (p.snapshotCompiler) {
    CHECK_EQ(p.snapshotCompiler->first, "image");
    CHECK_EQ(p.snapshotCompiler->second, "docker.io/library/gcc@sha256:b99b86a28812b1e6453a231a947dc43d76fe192788a12f344a9b568bf9f5d24c");
    CHECK_EQ(p.snapshotMetadata.snapshotCompiler, "image=" + p.snapshotCompiler->second);
  }
  CHECK_EQ(p.compiler.major, 14); CHECK_EQ(p.compiler.minor, 2); CHECK_EQ(p.compiler.patch, 0);
  CHECK_EQ(p.triple, "x86_64-linux-gnu");
  CHECK_EQ(p.dialect.name, "gnu++23"); CHECK(p.dialect.gnu);
  CHECK_EQ(p.flags, (std::vector<std::string>{"-O2", "-DONLINE_JUDGE"}));
  CHECK(p.link.empty()); CHECK(p.inert.empty());
  CHECK_EQ(p.libraries, (std::vector<std::string>{"libstdc++", "glibc"}));
  CHECK_EQ(p.initialState("ONLINE_JUDGE").state, MacroState::known);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").definition->replacement, "1");
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  CHECK_EQ(p.initialState("__cplusplus").definition->replacement, "202302L");
  CHECK_EQ(p.initialState("__STRICT_ANSI__").state, MacroState::undefined);
  // Observed hardening, library versions and CPU features stay unknown;
  // the user observation does not widen approximate-snapshot permission.
  for (const auto* n : {"__OPTIMIZE__", "_FORTIFY_SOURCE", "__PIE__", "__GLIBCXX__",
                        "__AVX2__", "__AVX512F__", "__unlisted_reserved"})
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
  CHECK_EQ(p.probeSourceBytes, 60000u); CHECK_EQ(p.probeOutputBytes, 60000u);
  CHECK_EQ(p.provenance.updated, "2026-12-26");
}
TEST(profile_spoj_bundled_approximate_snapshot) {
  CHECK(embeddedProfileFiles().contains("spoj-gcc16-gnupp23.toml"));
  CHECK(embeddedProfileFiles().contains("spoj-gcc16-gnupp23-predefined.txt"));
  CHECK(embeddedProfileFiles().contains("spoj-gcc16-gnupp23-probe-expected.txt"));
  const auto alias = lookupProfile("spoj"), full = lookupProfile("spoj-gcc16-gnupp23");
  CHECK(alias.ok()); CHECK(full.ok()); if (!alias.ok() || !full.ok()) return;
  const auto& p = alias.value();
  CHECK_EQ(p.name, "spoj-gcc16-gnupp23");
  CHECK_EQ(p.aliases, (std::vector<std::string>{"spoj"}));
  CHECK_EQ(p.provenance.contentDigest, full.value().provenance.contentDigest);
  CHECK(!p.reproduced); CHECK(!p.build); CHECK(p.snapshot); CHECK(p.probeExpected.has_value());
  CHECK(p.snapshotCompiler.has_value());
  if (p.snapshotCompiler) {
    CHECK_EQ(p.snapshotCompiler->first, "package");
    CHECK_EQ(p.snapshotCompiler->second, "ubuntu-26.10:g++-16=16.2.0-3ubuntu1");
    CHECK_EQ(p.snapshotMetadata.snapshotCompiler, "package=" + p.snapshotCompiler->second);
  }
  CHECK_EQ(p.compiler.major, 16); CHECK_EQ(p.compiler.minor, 2); CHECK_EQ(p.compiler.patch, 0);
  CHECK_EQ(p.triple, "x86_64-linux-gnu");
  CHECK_EQ(p.dialect.name, "gnu++23"); CHECK(p.dialect.gnu);
  CHECK_EQ(p.flags, (std::vector<std::string>{"-O2", "-DONLINE_JUDGE"}));
  CHECK(p.link.empty()); CHECK(p.inert.empty());
  CHECK_EQ(p.libraries, (std::vector<std::string>{"libstdc++", "glibc"}));
  CHECK_EQ(p.initialState("ONLINE_JUDGE").state, MacroState::known);
  CHECK_EQ(p.initialState("ONLINE_JUDGE").definition->replacement, "1");
  CHECK_EQ(p.initialState("ONLINE_JUDGE").provenance.front(), FactOrigin::commandOperation);
  CHECK_EQ(p.initialState("__cplusplus").definition->replacement, "202302L");
  CHECK_EQ(p.initialState("__STRICT_ANSI__").state, MacroState::undefined);
  // Observed hardening, library versions and CPU features stay unknown;
  // the user observation does not widen approximate-snapshot permission.
  for (const auto* n : {"__OPTIMIZE__", "_FORTIFY_SOURCE", "__PIE__", "__GLIBCXX__",
                        "__AVX2__", "__AVX512F__", "__unlisted_reserved"})
    CHECK_EQ(p.initialState(n).state, MacroState::unknown);
  CHECK_EQ(p.probeSourceBytes, 60000u); CHECK_EQ(p.probeOutputBytes, 60000u);
  CHECK_EQ(p.provenance.updated, "2026-12-26");
}
TEST(profile_kattis_bundled_approximate_snapshot) {
  CHECK(embeddedProfileFiles().contains("kattis-gcc15-gnupp23.toml"));
  const auto alias = lookupProfile("kattis"), full = lookupProfile("kattis-gcc15-gnupp23");
  CHECK(alias.ok()); CHECK(full.ok()); if (!alias.ok() || !full.ok()) return;
  const auto& p = alias.value();
  CHECK_EQ(p.name, "kattis-gcc15-gnupp23");
  CHECK_EQ(p.provenance.contentDigest, full.value().provenance.contentDigest);
  CHECK(!p.reproduced); CHECK(!p.build); CHECK(p.snapshot); CHECK(p.probeExpected.has_value());
  CHECK(p.snapshotCompiler.has_value());
  if (p.snapshotCompiler) {
    CHECK_EQ(p.snapshotCompiler->first, "image");
    CHECK_EQ(p.snapshotCompiler->second, "docker.io/kattis/judge-cpp@sha256:453998e7fefcf47fb86c094be4718f2986c0af3e7a079c7bd5696a60929d514d");
    CHECK_EQ(p.snapshotMetadata.snapshotCompiler, "image=" + p.snapshotCompiler->second);
  }
  CHECK_EQ(p.compiler.major, 15); CHECK_EQ(p.compiler.minor, 2); CHECK_EQ(p.compiler.patch, 0);
  CHECK_EQ(p.triple, "x86_64-linux-gnu");
  CHECK_EQ(p.dialect.name, "gnu++23");
  CHECK_EQ(p.flags, (std::vector<std::string>{"-g", "-O2"})); CHECK(p.inert.empty());
  CHECK_EQ(p.link, (std::vector<std::string>{"-static", "-lrt", "-Wl,-u,_IO_wfile_doallocate",
                                         "-Wl,--whole-archive", "-lpthread", "-Wl,--no-whole-archive"}));
  CHECK_EQ(p.libraries, (std::vector<std::string>{"libstdc++", "glibc"}));
  CHECK(p.macroOperations.empty()); CHECK(p.judgeMacros.empty());
  CHECK_EQ(p.initialState("ONLINE_JUDGE").state, MacroState::undefined);
  CHECK_EQ(p.initialState("__cplusplus").definition->replacement, "202302L");
  CHECK_EQ(p.initialState("__unlisted_reserved").state, MacroState::unknown);
  CHECK_EQ(p.probeSourceBytes, 60000u); CHECK_EQ(p.probeOutputBytes, 60000u);
}
TEST(profile_list_columns_and_order) {
  test::TempDirectory temp;
  ProfileLookup lookup; lookup.userDirectory = temp.path;
  temp.write("mingw-gcc14-cpp23.toml", allowProfile());
  auto catalog = listProfiles(lookup);
  CHECK(catalog.ok()); if (!catalog.ok()) return;
  const auto list = renderProfileList(catalog.value());
  CHECK(list.starts_with("atcoder-gcc15-gnupp23\tatcoder\tbundled\treproduced\t2026-11-15\t\"AtCoder"));
  CHECK(list.find("codeforces-gcc14-cpp23\tcodeforces\tbundled\tapproximate\t2026-11-15\t\"Codeforces") != std::string::npos);
  CHECK(list.find("mingw-gcc14-cpp23\t-\tuser " + quotedPath(temp.path / "mingw-gcc14-cpp23.toml") + "\tapproximate\t2026-11-15\t\"Synthetic MinGW fixture\"\t-\n") != std::string::npos);
  CHECK(list.find("qoj-gcc15-cpp23\tqoj,ucup\tbundled\tapproximate\t2026-11-17\t\"QOJ") != std::string::npos);
  CHECK(list.find("baekjoon-gcc14-gnupp23\tbaekjoon,boj\tbundled\tapproximate\t2026-12-26\t\"Baekjoon") != std::string::npos);
  CHECK(list.find("spoj-gcc16-gnupp23\tspoj\tbundled\tapproximate\t2026-12-26\t\"SPOJ") != std::string::npos);
  CHECK(list.find("kattis-gcc15-gnupp23\tkattis\tbundled\tapproximate\t2026-11-17\t\"Kattis") != std::string::npos);
  CHECK(list.find("library-checker-gcc15-cpp23\tlibrary-checker\tbundled\tapproximate\t2026-11-17\t\"Library Checker") != std::string::npos);
  CHECK(list.find("timus-gcc13-cpp23\ttimus\tbundled\tapproximate\t2026-11-17\t\"Timus") != std::string::npos);
  CHECK(list.find("yukicoder-gcc16-cpp23\tyukicoder\tbundled\tapproximate\t2026-11-17\t\"yukicoder") != std::string::npos);
  CHECK(list.find("yukicoder-gcc16-gnupp23\t-\tbundled\tapproximate\t2026-11-17\t\"yukicoder") != std::string::npos);
  CHECK(list.find("uoj-gcc10-cpp20\tuoj\tbundled\tapproximate\t2026-12-26\t\"UOJ") != std::string::npos);
  const auto count = 13;
  CHECK_EQ(std::count(list.begin(), list.end(), '\n'), count);
  catalog.value().profiles.back().description = "Line 1\nLine 2\tmore";
  const auto escaped = renderProfileList(catalog.value());
  CHECK_EQ(std::count(escaped.begin(), escaped.end(), '\n'), count);
}
TEST(profile_digest_sha256_vectors_and_exact_input_bytes) {
  CHECK_EQ(detail::sha256(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK_EQ(detail::sha256("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK_EQ(detail::sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  // The Codeforces audit is imported from CI independently; cover its complete
  // framing without pinning this test to the temporary audit placeholder.
  const auto& files = embeddedProfileFiles();
  std::string input = "distill-profile-v1\n";
  auto append = [&](const std::string& value) { input += std::to_string(value.size()) + ":" + value; };
  append(files.at("codeforces-gcc14-cpp23.toml"));
  for (const auto* name : {"codeforces-gcc14-cpp23-predefined.txt", "codeforces-gcc14-cpp23-link.txt"}) {
    append(name); append(files.at(name));
  }
  CHECK_EQ(lookupProfile("codeforces").value().provenance.contentDigest,detail::sha256(input));
  CHECK_EQ(lookupProfile("atcoder").value().provenance.contentDigest,
           "c1e51c6cb36aee6cc36681a3d0d6e4d95da0f1fac59a18dd406fbca7e9149d75");
  const auto text = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  const auto snapshot = test::read(profileFixture("mingw-predefined.txt"));
  auto p = synthetic(text); CHECK(p.ok()); if (!p.ok()) return;
  // Independently framed per the documented rule; path and selector are excluded.
  auto frame = [](const std::string& bytes) { return std::to_string(bytes.size()) + ":" + bytes; };
  const auto expected = detail::sha256("distill-profile-v1\n" + frame(text) + frame("mingw-predefined.txt") + frame(snapshot));
  CHECK_EQ(p.value().provenance.contentDigest, expected);
  auto moved = parseProfile(text, "elsewhere/mingw-gcc14-cpp23.toml", [&](const auto&) -> Result<std::string> { return snapshot; });
  CHECK(moved.ok()); if (moved.ok()) CHECK_EQ(moved.value().provenance.contentDigest, expected);
  CHECK(synthetic(text + "\n# byte change\n").value().provenance.contentDigest != expected);
  CHECK(synthetic(text, snapshot + "\n").value().provenance.contentDigest != expected);
  CHECK(synthetic(allowProfile()).value().provenance.contentDigest != expected);
}
TEST(profile_report_selection_origin_path_and_digest) {
  auto p = lookupProfile("codeforces"); CHECK(p.ok()); if (!p.ok()) return;
  const auto bundled = renderReport(PipelineResult{}, CompileCommand{}, &p.value());
  CHECK(bundled.find("judge: codeforces -> codeforces-gcc14-cpp23\n") != std::string::npos);
  CHECK(bundled.find("judge selector: \"codeforces\"\njudge resolved name: codeforces-gcc14-cpp23\njudge origin: bundled\njudge digest: sha256:" + p.value().provenance.contentDigest) != std::string::npos);
  test::TempDirectory temp;
  temp.write("mingw-gcc14-cpp23.toml", allowProfile());
  auto user = lookupProfile(pathToUtf8(temp.path / "mingw-gcc14-cpp23.toml")); CHECK(user.ok()); if (!user.ok()) return;
  const auto report = renderReport(PipelineResult{}, CompileCommand{}, &user.value());
  CHECK(report.find("judge selector: " + quotedPath(temp.path / "mingw-gcc14-cpp23.toml")) != std::string::npos);
  CHECK(report.find("judge resolved name: mingw-gcc14-cpp23\njudge origin: user " + quotedPath(temp.path / "mingw-gcc14-cpp23.toml")) != std::string::npos);
  CHECK(report.find("judge digest: sha256:" + user.value().provenance.contentDigest) != std::string::npos);
}
TEST(profile_probe_budgets_strict_schema_and_expected_excluded_from_digest) {
  const auto base = test::read(profileFixture("mingw-gcc14-cpp23.toml"));
  auto good = synthetic(base + "\nprobe_source_bytes=70000\nprobe_output_bytes=80000\n");
  CHECK(good.ok());
  if (good.ok()) { CHECK_EQ(good.value().probeSourceBytes,70000u); CHECK_EQ(good.value().probeOutputBytes,80000u); }
  for (const auto& value : {"'60000'", "true", "0", "-1", "1023", "16777217", "[]"})
    badProfile(base + "\nprobe_source_bytes=" + value + "\n", "probe_source_bytes");
  badProfile(base + "\nprobe_output_bytes=false\n", "probe_output_bytes");
  auto load = [&](std::string expected) {
    return parseProfile(base,"mingw-gcc14-cpp23.toml", [&](const auto& path) -> Result<std::string> {
      if (path.filename() == "mingw-predefined.txt") return test::read(profileFixture("mingw-predefined.txt"));
      return expected;
    });
  };
  auto a=load("expected A"), b=load("expected B"); CHECK(a.ok()); CHECK(b.ok());
  CHECK_EQ(a.value().provenance.contentDigest,b.value().provenance.contentDigest);
  CHECK_EQ(a.value().probeExpected.value(),"expected A");
}
TEST(profile_list_embeds_observations_for_exact_digest) {
  test::TempDirectory temp;
  ProfileLookup lookup; lookup.userDirectory=temp.path;
  const auto text=allowProfile();
  auto parsed=parseProfile(text,"mingw-gcc14-cpp23.toml"); CHECK(parsed.ok());
  ProfileFiles files{{"mingw-gcc14-cpp23.toml",text}};
  auto record=[&](std::string digest, std::string status) {
    return "distill-observation: 1\nprofile: mingw-gcc14-cpp23\ndigest: "+digest+"\nstatus: "+status+"\n";
  };
  files["observations/mingw-gcc14-cpp23-2026-11-16-2.txt"]=record(parsed.value().provenance.contentDigest,"user-reported match");
  files["observations/mingw-gcc14-cpp23-2026-11-16-10.txt"]=record(parsed.value().provenance.contentDigest,"user-reported failure");
  files["observations/mingw-gcc14-cpp23-2026-11-17-1.txt"]=record("other digest","user-reported match");
  auto catalog=listProfiles(lookup,files); CHECK(catalog.ok());
  CHECK(renderProfileList(catalog.value()).find("-2026-11-16-10.txt: user-reported failure")!=std::string::npos);
}

TEST(profile_staleness_note) {
  Profile profile;
  profile.name = "test-gcc15-cpp23";
  profile.provenance.updated = "2024-02-29";
  const auto reviewed = std::chrono::sys_days{std::chrono::year{2024}/2/29};
  CHECK(profileStalenessNote(profile, reviewed + std::chrono::days{180}).empty());
  CHECK_EQ(profileStalenessNote(profile, reviewed + std::chrono::days{181}),
      "distill: note: judge profile test-gcc15-cpp23 was last reviewed 2024-02-29 (181 days ago); consider --judge-check\n");
  CHECK(profileStalenessNote(profile, reviewed).empty());
  CHECK(profileStalenessNote(profile, reviewed - std::chrono::days{1}).empty());
}

TEST(profile_link_audit_loading_validation_and_digest) {
  const auto text = allowProfile() + "\nlink = [\"-lstdc++exp\"]\nlink_audit = \"judge-link.txt\"\n";
  const auto audit = std::string("# fixture\nlibrary|stdc++exp|libstdc++exp.a|sha256:") + std::string(64, 'a') +
      "\nbind|handle_contract_violation|_Z25handle_contract_violationv\nbind|hook_variable|hook_variable\n";
  auto parsed = synthetic(text, audit);
  CHECK(parsed.ok()); if (!parsed.ok()) return;
  const auto& p = parsed.value();
  CHECK_EQ(p.linkAudit.value(), "judge-link.txt"); CHECK(p.auditedLinkLibraries.contains("stdc++exp"));
  CHECK_EQ(p.linkBinds.size(), 2u); CHECK_EQ(p.linkBinds.front().name, "handle_contract_violation");
  CHECK(p.provenance.contentDigest != synthetic(text, audit + "# changed\n").value().provenance.contentDigest);
  CHECK(!parseProfile(text, "mingw-gcc14-cpp23.toml").ok());
  for (const auto* path : {".", "..", "../judge-link.txt", "sub/judge-link.txt", "sub\\judge-link.txt", "C:judge-link.txt"})
    CHECK(!synthetic(replace(text, "judge-link.txt", path), audit).ok());
  for (const auto& invalid : {
      replace(audit, "library|stdc++exp|", "library|other|"),
      replace(audit, "libstdc++exp.a|", "../libstdc++exp.a|"),
      replace(audit, "libstdc++exp.a|", "libstdc++exp.so|"),
      replace(audit, "libstdc++exp.a|", "libstdc++exp.dll.a|"),
      replace(audit, "libstdc++exp.a|", ".a|"),
      replace(audit, "sha256:", "md5:"),
      replace(audit, "bind|hook_variable|hook_variable", "bind|wrong|hook_variable"),
      audit + "library|stdc++exp|x.a|sha256:" + std::string(64, 'a') + "\n",
      audit + "bind|hook_variable|hook_variable\n",
      std::string("library|stdc++exp|missing-hash\n"),
      std::string("garbage\n")}) {
    auto result = synthetic(text, invalid); CHECK(!result.ok());
    if (!result.ok()) CHECK(result.error().message.find("link_audit") != std::string::npos);
  }
  CHECK(synthetic(text, "bind|hook_variable|hook_variable\n").ok());
  auto placeholder = synthetic(text, "# PLACEHOLDER-NEEDS-FIRST-CI-ARTIFACT\n");
  CHECK(placeholder.ok()); CHECK(placeholder.value().auditedLinkLibraries.empty());
  CHECK(lookupProfile("codeforces").value().linkAudit.has_value());
}

TEST(profile_initial_facts_memo_snapshot_and_context) {
  auto compare = [](const Profile& p) {
    detail::InitialFacts memo(p);
    std::vector<std::string> names{
      "", "user_name", "_lower", "_UPPER", "x__y", "__unlisted_reserved", "__cplusplus",
      "__SSE_MATH__", "__SSE2_MATH__", "__INT8_C", "__UINT64_C", "__UINTMAX_C",
      "__INT999_C", "__clang__", "_MSC_VER", "__CHAR_UNSIGNED__", "ONLINE_JUDGE", "VALUE"};
    for (const auto& [name, fact] : p.snapshotFacts) { (void)fact; names.push_back(name); }
    for (int pass = 0; pass < 2; ++pass) for (const auto& name : names) {
      const auto expected = p.initialState(name);
      const auto& actual = memo.get(name);
      CHECK_EQ(actual.state, expected.state);
      CHECK_EQ(actual.definition, expected.definition);
      CHECK_EQ(actual.provenance, expected.provenance);
      CHECK(&actual == &memo.get(name));
    }
  };
  for (const auto* file : {"mingw-gcc14-cpp23.toml", "linux-gcc15-gnupp23.toml"}) {
    auto loaded = loadProfile(profileFixture(file)); CHECK(loaded.ok()); if (!loaded.ok()) continue;
    auto p = loaded.value(); compare(p);
    p.reproduced = !p.reproduced; compare(p);
    p.triple = "x86_64-linux-gnu"; compare(p);
    p.flags.push_back("-mfpmath=387"); compare(p);
    p.snapshotFacts["VALUE"] = {MacroState::known, Macro{false, {}, false, "99"}, {FactOrigin::commandOperation}};
    compare(p);
    p.compiler.major = 10; compare(p);
    p.snapshotFacts.clear(); p.snapshot.reset();
    p.macroOperations = {{"-D", "VALUE=7"}, {"-U", "VALUE"}, {"-D", "VALUE=9"}};
    p.judgeMacros["VALUE"] = Macro{false, {}, false, "9"}; compare(p);
    p.macroOperations.push_back({"-U", "VALUE"}); compare(p);
  }
}

TEST(profile_name_policy_memo_snapshot_and_context) {
  NameLists lists;
  std::vector<std::string> names{"", "user", "_lower", "_UPPER", "x__y", "__GNUC__", "__clang__",
      "_MSC_VER", "__cpp_lib_ranges", "INT0_MAX", "UINT999_WIDTH", "INT_LEAST000_MIN", "INT_FAST64_C",
      "INTMAX_C", "PRIuFAST099", "SCNdLEAST000", "PRIq64", "INT64_MAX_suffix", "assert", "EOF", "linux"};
  for (const auto* file : {"mingw-gcc14-cpp23.toml", "linux-gcc15-gnupp23.toml"}) {
    const auto loaded = loadProfile(profileFixture(file)); CHECK(loaded.ok()); if (!loaded.ok()) continue;
    for (const auto& [name, fact] : loaded.value().snapshotFacts) { (void)fact; names.push_back(name); }
  }
  auto compare = [&](const std::vector<std::string>& libraries) {
    detail::NamePolicies memo(lists, libraries);
    for (int pass = 0; pass < 2; ++pass) for (const auto& name : names) {
      const auto& actual = memo.get(name);
      CHECK_EQ(actual.standard, isStandardMacroName(name));
      CHECK_EQ(actual.identityName, isIdentityMacroName(name));
      CHECK_EQ(actual.identity, isIdentityMacro(name, libraries));
      CHECK_EQ(actual.protectedUser, lists.protectedUserMacro(name, libraries));
      CHECK(&actual == &memo.get(name));
    }
  };
  compare({}); compare({"glibc", "libstdc++"}); compare({"mingw-w64"}); compare({"macos-libc"});
  compare({"missing"}); compare({"glibc", "missing"});
  lists.extensions["glibc"].insert("user"); compare({"glibc"}); compare({});
  lists.extensions["glibc"].clear(); compare({"glibc"}); compare({});
  lists.extensions.clear(); compare({});
}
