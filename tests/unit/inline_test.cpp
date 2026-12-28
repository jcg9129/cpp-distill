// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/inline/inline.h"
#include "core/render/render.h"
#include "core/validate/preprocess.h"
#include "evaluate.h"
#include <algorithm>
#include <limits>
using namespace distill;
namespace {
struct Fixture {
  test::TempDirectory temp;
  CompileCommand command;
  IncludeSearch search;
  Fixture(std::vector<std::string> flags = {}) {
    std::vector<std::string> args{"g++"}; args.insert(args.end(), flags.begin(), flags.end()); args.push_back("main.cpp");
    command = parseCompileCommand(args, temp.path).value();
    search = buildIncludeSearch(command, {}).value();
  }
  Result<InlineResult> run(InlineOptions options) { return inlineSources(command, search, options); }
  Result<InlineResult> run() {
    InlineOptions options;
    // These synthetic fixtures model a complete library inventory.
    options.names.extensions = {{"fixture", {"FIXTURE_EXTENSION"}}};
    return run(options);
  }
};
ProcessResult preprocess(const Fixture& f, const std::filesystem::path& compiler, const char* file,
                         std::vector<std::string> extra = {}) {
  ProcessSpec spec; spec.cwd = f.temp.path;
  spec.argv = {pathToUtf8(compiler), "-E", "-isystem", "sys", file};
  spec.argv.insert(spec.argv.end(), extra.begin(), extra.end());
  auto r = runProcess(spec);
  if (!r.ok()) throw std::runtime_error(r.error().message);
  CHECK(!r.value().timedOut && !r.value().stdoutTruncated && !r.value().stderrTruncated);
  return std::move(r.value());
}
}
TEST(inline_search_precedence_spelling_and_duplicates) {
  Fixture f({"-I", "./inc", "-iquote", "q", "-I", "inc/../inc", "-isystem", "sys", "-I", "./sys"});
  for (const auto* d : {"inc", "q", "sys"}) std::filesystem::create_directory(f.temp.path / d);
  for (const auto* p : {"inc/a.h", "q/a.h", "sys/s.h"}) f.temp.write(p, "// header\n");
  const auto search = buildIncludeSearch(f.command, SearchLists{{{"sys", IncludeKind::system, false, true}}});
  CHECK(search.ok()); CHECK_EQ(search.value().quote.size(), 1u); CHECK_EQ(search.value().angle.size(), 2u);
  CHECK_EQ(pathToUtf8(search.value().angle[0].path), "./inc"); CHECK(search.value().angle[1].system);
  auto q = lookupHeader(search.value(), "a.h", false, "main.cpp").value(); CHECK_EQ(q.fileName, "q/a.h");
  auto a = lookupHeader(search.value(), "a.h", true, "main.cpp").value(); CHECK_EQ(a.fileName, "./inc/a.h");
  auto s = lookupHeader(search.value(), "s.h", true, "main.cpp").value(); CHECK(s.system);
  f.temp.write("a.h", "// next to includer\n");
  CHECK_EQ(lookupHeader(search.value(), "a.h", false, "./main.cpp").value().fileName, "./a.h");
}
TEST(inline_absolute_paths_classified_by_system_directory) {
  Fixture f({"-isystem", "sys"}); std::filesystem::create_directory(f.temp.path / "sys");
  f.temp.write("sys/a.h", "// system\n"); f.temp.write("b.h", "// user\n");
  auto a = lookupHeader(f.search, pathToUtf8(f.temp.path / "sys/a.h"), false, "main.cpp").value();
  CHECK(a.found); CHECK(a.system);
  auto b = lookupHeader(f.search, pathToUtf8(f.temp.path / "b.h"), true, "main.cpp").value();
  CHECK(b.found); CHECK(!b.system);
}
TEST(inline_repeated_headers_and_metadata) {
  Fixture f;
  f.temp.write("main.cpp", "#include \"a.h\"\n#include \"a.h\"\nint main(){}\n");
  f.temp.write("a.h", "// untouched\nconst int x=1;\n");
  const auto r = f.run(); CHECK(r.ok());
  CHECK_EQ(r.value().userFiles.size(), 2u); CHECK_EQ(r.value().userFiles[1].times, 2u);
  CHECK_EQ(r.value().userFiles[1].size, 28u);
  CHECK(r.value().text.find("// untouched\nconst int x=1;\n") != std::string::npos);
  CHECK_EQ(r.value().lineMap.size(), static_cast<std::size_t>(std::count(r.value().text.begin(), r.value().text.end(), '\n')));
  bool mapped = false;
  for (const auto& l : r.value().lineMap) if (l && l->file == "a.h" && l->line == 2) mapped = true;
  CHECK(mapped);
}
TEST(inline_once_repeated_header_before_comment_stripping) {
  Fixture f;
  f.temp.write("main.cpp", "#include \"a.h\"\n#include \"a.h\"\n");
  f.temp.write("a.h", "#pragma once\nint value; // comment\n");
  auto r = f.run(); CHECK(r.ok());
  if (!r.ok()) return;
  CHECK_EQ(r.value().userFiles[1].times, 1u);
  PruningModel m; m.text = r.value().text; m.lineMap = r.value().lineMap;
  auto stripped = renderSource(m, nullptr, true); CHECK(stripped.ok());
  if (!stripped.ok()) return;
  const auto& text = stripped.value().provenance.text;
  CHECK(text.find("comment") == std::string::npos);
  auto pos = text.find("int value;"); CHECK(pos != std::string::npos);
  CHECK(text.find("int value;", pos + 1) == std::string::npos);
  CHECK(renderingInvariant(m, nullptr, text).ok());
}
TEST(inline_once_dag_output_is_bounded) {
  Fixture f;
  f.temp.write("main.cpp", "#include \"h13.h\"\n");
  for (unsigned i = 0; i <= 13; ++i) {
    std::string header = "#pragma once\n";
    // Fibonacci DAG: caching only immediate duplicate edges is insufficient.
    if (i) header += "#include \"h" + std::to_string(i - 1) + ".h\"\n";
    if (i > 1) header += "#include \"h" + std::to_string(i - 2) + ".h\"\n";
    header += "int value" + std::to_string(i) + ";\n";
    f.temp.write("h" + std::to_string(i) + ".h", header);
  }
  InlineOptions options; options.maxOutputBytes = 8192;
  options.names.extensions = {{"fixture", {"FIXTURE_EXTENSION"}}};
  const auto r = f.run(options); CHECK(r.ok());
  if (!r.ok()) return;
  CHECK_EQ(r.value().userFiles.size(), 15u);
  for (const auto& file : r.value().userFiles) CHECK_EQ(file.times, 1u);
}
TEST(inline_once_dag_with_found_intrin_is_bounded) {
  Fixture f({"-isystem", "sys"});
  std::filesystem::create_directory(f.temp.path / "sys");
  f.temp.write("sys/intrin.h", "// Found even when the MSVC branch is inactive.\n");
  f.temp.write("main.cpp", "#include \"h6.h\"\n");
  for (unsigned i = 0; i <= 6; ++i) {
    std::string header = "#pragma once\n";
    if (i) header += "#include \"h" + std::to_string(i - 1) + ".h\"\n";
    if (i > 1) header += "#include \"h" + std::to_string(i - 2) + ".h\"\n";
    if (!i) header += "#if defined(_MSC_VER)\n#include <intrin.h>\n#endif\n";
    header += "int value" + std::to_string(i) + ";\n";
    f.temp.write("h" + std::to_string(i) + ".h", header);
  }
  InlineOptions options; options.maxOutputBytes = 4096;
  options.names.extensions = {{"fixture", {"FIXTURE_EXTENSION"}}};
  const auto r = f.run(options); CHECK(r.ok());
  if (!r.ok()) return;
  CHECK_EQ(r.value().userFiles.size(), 8u);
  // Opaque headers invalidate elision only: repeated sites become checked stubs.
  for (const auto& file : r.value().userFiles) CHECK_EQ(file.times, 1u);
  CHECK(r.value().text.find("#error distill: generated pragma-once guard undefined") != std::string::npos);
  CHECK(r.value().text.find("expansion limit exceeded") == std::string::npos);
  if (const auto gcc = testing::testGcc()) {
    f.temp.write("raw.cpp", r.value().text);
    const auto original = preprocess(f, *gcc, "main.cpp"), bounded = preprocess(f, *gcc, "raw.cpp");
    CHECK_EQ(original.exitCode, 0); CHECK_EQ(bounded.exitCode, 0);
    CHECK(comparePreprocessed(original.stdoutText, bounded.stdoutText).ok());
  }
}
TEST(inline_once_stub_after_opaque_header_checks_actual_guard_state) {
  const auto gcc = testing::testGcc();
  if (!gcc) throw test::Skip{"GCC unavailable"};
  Fixture f({"-isystem", "sys"});
  std::filesystem::create_directory(f.temp.path / "sys");
  f.temp.write("main.cpp", "#include \"a.h\"\n#include <vendor.h>\n#include \"./a.h\"\n");
  f.temp.write("a.h", "#pragma once\nint value;\n");
  const auto guard = onceGuardName(fileIdentity(f.temp.path / "a.h").value());
  for (const auto& effects : {std::string("// no effects\n"), "#undef " + guard + "\n"}) {
    f.temp.write("sys/vendor.h", effects);
    const auto r = f.run(); CHECK(r.ok());
    if (!r.ok()) continue;
    // Both spellings share the same expansion budget.
    CHECK_EQ(r.value().userFiles[1].times, 1u);
    CHECK_EQ(r.value().userFiles[2].times, 0u);
    f.temp.write("raw.cpp", r.value().text);
    const auto original = preprocess(f, *gcc, "main.cpp"), bounded = preprocess(f, *gcc, "raw.cpp");
    CHECK_EQ(original.exitCode, 0);
    testing::GccEvaluator evaluator(*gcc, f.temp.path);
    const auto flat = resolveConditions(r.value(), f.command, evaluator);
    CHECK(flat.ok());
    if (!flat.ok()) continue;
    // Unknown system effects must keep the compiler check through resolution.
    CHECK(flat.value().text.find("#error distill: generated pragma-once guard undefined") != std::string::npos);
    f.temp.write("flat.cpp", flat.value().text);
    const auto resolved = preprocess(f, *gcc, "flat.cpp");
    if (effects.starts_with("#undef")) {
      CHECK(bounded.exitCode != 0);
      CHECK(bounded.stderrText.find("generated pragma-once guard undefined") != std::string::npos);
      CHECK(resolved.exitCode != 0);
      CHECK(resolved.stderrText.find("generated pragma-once guard undefined") != std::string::npos);
    } else {
      CHECK_EQ(bounded.exitCode, 0);
      CHECK(comparePreprocessed(original.stdoutText, bounded.stdoutText).ok());
      CHECK_EQ(resolved.exitCode, 0);
      CHECK(comparePreprocessed(original.stdoutText, resolved.stdoutText).ok());
    }
  }
}
TEST(inline_once_copies_in_skipped_branches_need_no_expansion_budget) {
  // atl on MinGW: <intrin.h> is found but only included under _MSC_VER, and
  // the first copies of a shared once header sit in branches GCC skips. With
  // a 16-copy limit per header the reached copy below became a failing #error.
  const auto gcc = testing::testGcc();
  for (const bool opaque : {true, false}) {
    Fixture f({"-isystem", "sys"});
    std::filesystem::create_directory(f.temp.path / "sys");
    f.temp.write("sys/intrin.h", "// Found even when the MSVC branch is inactive.\n");
    f.temp.write("check.h", "#pragma once\ninline int checked(int x) { return x; }\n");
    f.temp.write("user.h", "#pragma once\n#include \"check.h\"\n");
    std::string main = opaque ? "#if defined(_MSC_VER)\n" : "";
    for (unsigned i = 0; i < 24; ++i) {
      const auto name = "h" + std::to_string(i) + ".h";
      // Without an opaque header, each copy sits in its own skipped group.
      if (opaque) main += "#include \"" + name + "\"\n";
      else main += "#ifdef DISTILL_TEST_UNDEFINED\n#include \"" + name + "\"\n#endif\n";
      f.temp.write(name, "#pragma once\n#include \"check.h\"\n#if defined(_MSC_VER)\n#include <intrin.h>\n#endif\n"
                         "int value" + std::to_string(i) + ";\n");
    }
    if (opaque) main += "#endif\n";
    main += "#include \"user.h\"\nint main() { return checked(0); }\n";
    f.temp.write("main.cpp", main);
    const auto r = f.run(); CHECK(r.ok());
    if (!r.ok()) continue;
    std::size_t copies = 0;
    for (const auto& file : r.value().userFiles) if (file.fileName == "check.h") copies += file.times;
    // Copies in skipped branches only defeat elision; the stub needs a reached wrapper.
    CHECK_EQ(copies, opaque ? 2u : 25u);
    CHECK(r.value().text.find("expansion limit exceeded") == std::string::npos);
    if (!gcc) continue;
    f.temp.write("raw.cpp", r.value().text);
    const auto original = preprocess(f, *gcc, "main.cpp"), flattened = preprocess(f, *gcc, "raw.cpp");
    CHECK_EQ(original.exitCode, 0); CHECK_EQ(flattened.exitCode, 0);
    CHECK(comparePreprocessed(original.stdoutText, flattened.stdoutText).ok());
  }
}
TEST(inline_once_repeated_copy_budget_bounds_conditional_dag) {
  Fixture f;
  f.temp.write("main.cpp", "#include \"h19.h\"\n");
  for (unsigned i = 0; i <= 19; ++i) {
    std::string header = "#pragma once\n";
    // Facts do not survive the joins, so the Fibonacci DAG re-expands.
    if (i) header += "#ifdef X\n#include \"h" + std::to_string(i - 1) + ".h\"\n#endif\n";
    if (i > 1) header += "#ifdef X\n#include \"h" + std::to_string(i - 2) + ".h\"\n#endif\n";
    header += "int value" + std::to_string(i) + ";\n";
    f.temp.write("h" + std::to_string(i) + ".h", header);
  }
  InlineOptions options; options.maxOutputBytes = 256 * 1024; options.maxRepeatedOnceBytes = 16 * 1024;
  options.names.extensions = {{"fixture", {"FIXTURE_EXTENSION"}}};
  const auto r = f.run(options); CHECK(r.ok());
  if (!r.ok()) return;
  CHECK(r.value().text.find("#error distill: pragma-once expansion limit exceeded") != std::string::npos);
  CHECK(r.value().text.size() < 64 * 1024);
  options.maxRepeatedOnceBytes = std::numeric_limits<std::size_t>::max();
  const auto unbounded = f.run(options); CHECK(!unbounded.ok());
  if (!unbounded.ok()) CHECK(unbounded.error().message.find("output size limit exceeded") != std::string::npos);
  if (const auto gcc = testing::testGcc()) {
    f.temp.write("raw.cpp", r.value().text);
    for (const auto& defines : {std::vector<std::string>{}, std::vector<std::string>{"-DX"}}) {
      const auto original = preprocess(f, *gcc, "main.cpp", defines), bounded = preprocess(f, *gcc, "raw.cpp", defines);
      CHECK_EQ(original.exitCode, 0); CHECK_EQ(bounded.exitCode, 0);
      CHECK(comparePreprocessed(original.stdoutText, bounded.stdoutText).ok());
    }
  }
}
TEST(inline_system_metadata_and_missing_angle) {
  Fixture f({"-isystem", "sys"}); std::filesystem::create_directory(f.temp.path / "sys"); f.temp.write("sys/vector", "// fixture\n");
  f.temp.write("main.cpp", "/* prefix \\\n*/ #include \"vector\"\n#if 0\n#include <not_here>\n#endif\n");
  auto r = f.run(); CHECK(r.ok()); CHECK_EQ(r.value().systemIncludes.size(), 2u);
  const auto& a = r.value().systemIncludes[0];
  CHECK_EQ(a.location.line, 2u);
  CHECK(a.rewritten); CHECK(!a.angle); CHECK(a.found); CHECK(a.standard); CHECK_EQ(a.directory.value(), "sys");
  CHECK(r.value().text.find("#include <vector>") != std::string::npos);
  CHECK(!r.value().systemIncludes[1].found); CHECK(!r.value().systemIncludes[1].standard);
}
TEST(inline_rejected_inputs_have_file_and_line) {
  for (const auto* source : {"#include \"missing.h\"", "#include MACRO", "#include_next <x>", "#import <x>", "#line 9", "#pragma GCC system_header", "__INCLUDE_LEVEL__", "__BASE_FILE__", "__builtin_COLUMN", "__builtin_source_location", "source_location", "#if 1", "#endif", "#else", "#define X 1\n#pragma once", "#if 0\n#pragma once\n#endif", "%:include <x>"}) {
    Fixture f; f.temp.write("main.cpp", source); const auto r = f.run(); CHECK(!r.ok());
    if (!r.ok()) CHECK(r.error().message.starts_with("main.cpp:"));
  }
}
TEST(inline_has_include_user_operands_rejected_system_allowed) {
  for (const auto* source : {"#if __has_include(\"a.h\")\n#endif\n", "#if __has_include_next(<a.h>)\n#endif\n"}) {
    Fixture f({"-I", "."}); f.temp.write("a.h", "// header\n"); f.temp.write("main.cpp", source);
    CHECK(!f.run().ok());
  }
  Fixture f; f.temp.write("main.cpp", "#if __has_include(<missing>)\n#endif\n"); CHECK(f.run().ok());
}
TEST(inline_flags_outside_comments_and_literals) {
  Fixture f;
  f.temp.write("main.cpp", "__COUNTER__\n#pragma push_macro(\"X\")\n#pragma pop_macro(\"X\")\n_Pragma(\"message hi\")\n");
  auto r = f.run(); CHECK(r.ok()); CHECK(r.value().flags.counter); CHECK(r.value().flags.pushMacro); CHECK(r.value().flags.popMacro); CHECK(r.value().flags.pragmaOperator);
  f.temp.write("main.cpp", "// __COUNTER__\n\"_Pragma __BASE_FILE__\"\n"); r = f.run(); CHECK(r.ok()); CHECK(!r.value().flags.counter); CHECK(!r.value().flags.pragmaOperator);
}
TEST(inline_once_collision_rehash_after_all_files_read) {
  Fixture f;
  f.temp.write("a.h", "// code before first directive is permitted\nint value;\n#pragma once\n");
  const auto id = fileIdentity(f.temp.path / "a.h").value();
  const auto guard = onceGuardName(id);
  f.temp.write("main.cpp", "#include \"a.h\"\nint " + guard + ";\n#include \"a.h\"\n");
  const auto r = f.run(); CHECK(r.ok());
  CHECK(r.value().text.find("#ifndef " + guard + "\n") == std::string::npos);
  CHECK(r.value().text.find("#ifndef " + onceGuardName(id, 1) + "\n") != std::string::npos);
  CHECK(r.value().text.find("#pragma once") == std::string::npos);
}
TEST(inline_once_identity_aliases) {
#ifndef _WIN32
  Fixture f; f.temp.write("a.h", "#pragma once\nint value;\n");
  std::filesystem::create_symlink("a.h", f.temp.path / "alias.h");
  f.temp.write("main.cpp", "#include \"a.h\"\n#include \"alias.h\"\n");
  auto r = f.run(); CHECK(r.ok()); CHECK_EQ(r.value().userFiles.size(), 3u);
  CHECK_EQ(r.value().userFiles[1].identity, r.value().userFiles[2].identity);
  auto guard = onceGuardName(r.value().userFiles[1].identity);
  auto pos = r.value().text.find("#ifndef " + guard); CHECK(pos != std::string::npos);
  CHECK(r.value().text.find("#ifndef " + guard, pos + 1) == std::string::npos);
  CHECK_EQ(r.value().userFiles[1].times, 1u);
  CHECK_EQ(r.value().userFiles[2].times, 0u);
#else
  throw test::Skip{"symlink creation requires Windows privileges"};
#endif
}
TEST(inline_once_conditional_paths_join_only_guaranteed_includes) {
  for (bool complete : {false, true}) {
    Fixture f;
    std::string source = "#if FIRST\n#include \"a.h\"\n#elif SECOND\n#include \"a.h\"\n";
    if (complete) source += "#else\n#include \"a.h\"\n";
    source += "#endif\n#include \"a.h\"\n#include \"a.h\"\n";
    f.temp.write("main.cpp", source);
    f.temp.write("a.h", "#pragma once\nint value;\n");
    const auto r = f.run(); CHECK(r.ok());
    if (r.ok()) CHECK_EQ(r.value().userFiles[1].times, 3u);
  }
}
TEST(inline_once_same_basename_is_not_same_identity) {
  Fixture f;
  std::filesystem::create_directory(f.temp.path / "detail");
  f.temp.write("main.cpp", "#include \"a.h\"\n#include \"detail/a.h\"\n#include \"a.h\"\n");
  f.temp.write("a.h", "#pragma once\n#include \"detail/a.h\"\nint outer;\n");
  f.temp.write("detail/a.h", "#pragma once\nint inner;\n");
  const auto r = f.run(); CHECK(r.ok());
  if (!r.ok()) return;
  CHECK_EQ(r.value().userFiles.size(), 3u);
  CHECK(r.value().userFiles[1].identity != r.value().userFiles[2].identity);
  for (const auto& file : r.value().userFiles) CHECK_EQ(file.times, 1u);
  CHECK(r.value().text.find("int outer;") != std::string::npos);
  CHECK(r.value().text.find("int inner;") != std::string::npos);
}
TEST(inline_once_unknown_system_include_invalidates_facts) {
  Fixture f({"-isystem", "sys"});
  std::filesystem::create_directory(f.temp.path / "sys");
  f.temp.write("sys/vendor.h", "// unknown macro effects\n");
  f.temp.write("main.cpp", "#include \"a.h\"\n#include <vendor.h>\n#include \"a.h\"\n#include \"b.h\"\n");
  f.temp.write("a.h", "#pragma once\n#include \"b.h\"\nint outer;\n");
  f.temp.write("b.h", "#pragma once\nint inner;\n");
  // vendor.h could undef b.h's generated guard while leaving a.h's guard
  // defined, so neither later site may be elided. Both wrappers were reached,
  // so each later site is a checked stub, not another copy: it compiles only
  // when the guard is still defined.
  const auto r = f.run(); CHECK(r.ok());
  if (!r.ok()) return;
  CHECK_EQ(r.value().userFiles[1].times, 1u);
  CHECK_EQ(r.value().userFiles[2].times, 1u);
  const auto& text = r.value().text;
  std::size_t stubs = 0;
  for (auto at = text.find("generated pragma-once guard undefined"); at != std::string::npos;
       at = text.find("generated pragma-once guard undefined", at + 1)) ++stubs;
  CHECK_EQ(stubs, 2u);
}
TEST(inline_once_missing_system_include_does_not_poison_dag) {
  Fixture f;
  f.temp.write("main.cpp", "#include \"a.h\"\n#include \"a.h\"\n");
  f.temp.write("a.h", "#pragma once\n#include \"b.h\"\n#include \"b.h\"\n");
  f.temp.write("b.h", "#pragma once\n#if defined(_MSC_VER)\n#include <intrin.h>\n#endif\nint value;\n");
  const auto r = f.run(); CHECK(r.ok());
  if (!r.ok()) return;
  for (const auto& file : r.value().userFiles) CHECK_EQ(file.times, 1u);
  CHECK_EQ(r.value().systemIncludes.size(), 1u);
  CHECK(!r.value().systemIncludes[0].found);
}
TEST(inline_once_macro_protection_is_required_for_elision) {
  for (const auto* operation : {"", "#pragma push_macro(\"X\")\n", "_Pragma(\"message hi\")\n"}) {
    Fixture f;
    f.temp.write("main.cpp", "#include \"a.h\"\n" + std::string(operation) + "#include \"a.h\"\n");
    f.temp.write("a.h", "#pragma once\nint value;\n");
    auto r = f.run(); CHECK(r.ok());
    if (r.ok()) CHECK_EQ(r.value().userFiles[1].times, std::string_view(operation).empty() ? 1u : 2u);
    InlineOptions options; options.names.extensions.clear();
    r = f.run(options); CHECK(r.ok());
    if (r.ok()) CHECK_EQ(r.value().userFiles[1].times, 2u);
  }
}
TEST(inline_recursion_guard_forms_and_pragma_once) {
  for (const auto* opening : {"#ifndef G", "#if !defined G", "#if !defined(G)", "#pragma once"}) {
    Fixture f; f.temp.write("main.cpp", "#include \"a.h\"\n");
    std::string header = std::string(opening) + "\n";
    if (std::string_view(opening) != "#pragma once") header += "#define G\n";
    header += "#include \"b.h\"\n";
    if (std::string_view(opening) != "#pragma once") header += "#endif\n";
    f.temp.write("a.h", header); f.temp.write("b.h", "#include \"a.h\"\n");
    auto r = f.run(); CHECK(r.ok()); CHECK_EQ(r.value().userFiles.size(), 3u);
  }
}
TEST(inline_recursion_rejects_each_unsafe_condition) {
  for (const auto* header : {
      "#include \"a.h\"\n",
      "int outside;\n#ifndef G\n#define G\n#include \"a.h\"\n#endif\n",
      "#ifndef G\n#include \"a.h\"\n#define G\n#endif\n",
      "#ifndef G\n#define G\n#include \"a.h\"\n#endif\n#undef G\n",
      "#ifndef _G\n#define _G\n#include \"a.h\"\n#endif\n",
      "#ifndef INT_MAX\n#define INT_MAX\n#include \"a.h\"\n#endif\n",
      "#ifndef G\n#define G\n#pragma push_macro(\"X\")\n#include \"a.h\"\n#endif\n",
      "#ifndef G\n#define G\n#include \"a.h\"\n#pragma pop_macro(\"X\")\n#endif\n",
      "#ifndef G\n#define G\n#include \"a.h\"\n_Pragma(\"x\")\n#endif\n",
      "#ifndef G\n#define G\n#include <vendor.h>\n#include \"a.h\"\n#endif\n",
      "#ifndef G\n#define G\n#include \"a.h\"\n#else\nint other;\n#endif\n"}) {
    Fixture f; f.temp.write("main.cpp", "#include \"a.h\"\n"); f.temp.write("a.h", header);
    const auto r = f.run(); CHECK(!r.ok()); if (!r.ok()) CHECK(r.error().message.find("cycle:") != std::string::npos);
  }
}
TEST(inline_recursion_checks_later_global_undef_and_ancestor_paths) {
  Fixture f; f.temp.write("main.cpp", "#include \"a.h\"\n#undef G\n");
  f.temp.write("a.h", "#ifndef G\n#define G\n#include \"b.h\"\n#endif\n");
  f.temp.write("b.h", "#include \"a.h\"\n"); CHECK(!f.run().ok());
  f.temp.write("main.cpp", "#include \"a.h\"\n");
  f.temp.write("b.h", "#include <vendor.h>\n#include \"a.h\"\n"); CHECK(!f.run().ok());
  f.temp.write("b.h", "#include <vector>\n#include \"a.h\"\n"); CHECK(f.run().ok());
  InlineOptions options; options.names.extensions = {{"fixture", {"G"}}, {"other", {"OTHER_EXTENSION"}}}; CHECK(!f.run(options).ok());
  options.libraries = {"other"}; CHECK(f.run(options).ok());
  options.libraries = {"fixture"}; CHECK(!f.run(options).ok());
}
TEST(inline_limits_depth_and_output_include_markers) {
  Fixture f; f.temp.write("main.cpp", "#include \"a.h\"\n"); f.temp.write("a.h", "#include \"b.h\"\n"); f.temp.write("b.h", "int value;\n");
  InlineOptions options; options.maxIncludeDepth = 2; CHECK(!f.run(options).ok());
  options.maxIncludeDepth = 3; CHECK(f.run(options).ok());
  options.maxOutputBytes = 80; auto r = f.run(options); CHECK(!r.ok());
  if (!r.ok()) CHECK(r.error().message.find("size limit") != std::string::npos);
  // A long include directive can shrink below the output cap.
  f.temp.write("main.cpp", "#" + std::string(2048, ' ') + "include \"a.h\"\n");
  f.temp.write("a.h", "int value;\n"); options.maxOutputBytes = 100;
  auto small = f.run(options); CHECK(small.ok());
  if (small.ok()) {
    options.maxOutputBytes = small.value().text.size(); CHECK(f.run(options).ok());
    --options.maxOutputBytes; CHECK(!f.run(options).ok());
  }
}
TEST(inline_marker_filename_escaping_and_unmodified_crlf) {
#ifndef _WIN32
  Fixture f; f.temp.write("main.cpp", "#include \"a\\b.h\"\n"); f.temp.write("a\\b.h", "int x;\r\n#include \"next.h\"\n");
  f.temp.write("next.h", "int y;\n");
  auto r = f.run(); CHECK(r.ok()); CHECK(r.value().text.find("#line 1 \"a\\\\b.h\"") != std::string::npos);
  CHECK(r.value().text.find("int x;\r\n") != std::string::npos);
#endif
}

TEST(inline_marker_escapes_quote_in_search_directory) {
#ifndef _WIN32
  Fixture f({"-I", "quoted\"dir"});
  std::filesystem::create_directory(f.temp.path / "quoted\"dir");
  f.temp.write("main.cpp", "#include <a.h>\n"); f.temp.write("quoted\"dir/a.h", "int x;\n");
  auto r = f.run(); CHECK(r.ok());
  CHECK(r.value().text.find("#line 1 \"quoted\\\"dir/a.h\"") != std::string::npos);
#else
  throw test::Skip{"Windows filenames cannot contain quotes"};
#endif
}
TEST(inline_computed_has_include_operands_rejected) {
  for (const auto* builtin : {"__has_include", "__has_include_next"}) {
    for (const auto* operand : {"HEADER", "WRAP(HEADER)", "", "123"}) {
      Fixture f;
      f.temp.write("main.cpp", "#define HEADER \"a.h\"\n#if " + std::string(builtin) + "(" + operand + ")\n#endif\n");
      const auto r = f.run(); CHECK(!r.ok());
      if (!r.ok()) CHECK(r.error().message.find("main.cpp:2: computed or malformed " + std::string(builtin) + " operand") != std::string::npos);
    }
  }
}
TEST(inline_comment_extent_drops_ignored_tokens_and_maps_following_code) {
  Fixture f;
  f.temp.write("main.cpp", "#include \"a.h\" /* tail\n*/ int ignored;\nint live;\n");
  f.temp.write("a.h", "int header;\n");
  const auto r = f.run(); CHECK(r.ok());
  CHECK(r.value().text.find("ignored") == std::string::npos);
  CHECK(r.value().text.find("#line 3 \"main.cpp\"\nint live;") != std::string::npos);
  const auto pos = r.value().text.find("int live;");
  const auto outputLine = std::count(r.value().text.begin(), r.value().text.begin() + pos, '\n');
  CHECK(r.value().lineMap.at(outputLine).has_value());
  CHECK_EQ(r.value().lineMap.at(outputLine)->line, 3u);
  CHECK_EQ(r.value().lineMap.at(outputLine)->file, "main.cpp");
}

TEST(inline_missing_extension_inventory_disables_guard_recursion) {
  Fixture f; f.temp.write("main.cpp", "#include \"a.h\"\n");
  f.temp.write("a.h", "#ifndef DISTILL_TEST_GUARD_712\n#define DISTILL_TEST_GUARD_712\n#include \"a.h\"\n#endif\n");
  InlineOptions options;
  options.names.extensions = {{"libstdc++", {"FIXTURE_EXTENSION"}}, {"mingw-w64", {}}, {"macos-libc", {}}};
  options.libraries = {"mingw-w64"}; CHECK(!f.run(options).ok());
  options.libraries = {"macos-libc"}; CHECK(!f.run(options).ok());
  options.libraries = {"missing"}; CHECK(!f.run(options).ok());
  options.libraries.clear(); CHECK(!f.run(options).ok());
  options.libraries = {"libstdc++"}; CHECK(f.run(options).ok());
}
