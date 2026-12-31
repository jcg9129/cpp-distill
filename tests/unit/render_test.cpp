// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/render/render.h"
#include <algorithm>

using namespace distill;
namespace {
template<class T> T take(Result<T> r) { if (!r.ok()) throw std::runtime_error(r.error().message); return std::move(r.value()); }
PruningModel source(std::string text, std::size_t first = 1, std::string file = "a.cpp") {
  PruningModel m; m.text = std::move(text); m.dialect = "c++20";
  for (std::size_t i = 0; i < m.text.size(); ++i) if (!i || m.text[i-1] == '\n') m.lineMap.push_back(SourceLocation{file,first++});
  return m;
}
RenderedSource render(PruningModel m, std::vector<EditRange> deletions, bool strip = false) {
  PruningResult r;
  for (auto d : deletions) { PruneFamily f; f.ranges = {d}; m.families.push_back(f); r.families.push_back({}); }
  auto out = take(renderSource(m,&r,strip));
  take(renderingInvariant(m,&r,out.provenance.text));
  take(staticNameInvariant(m,r,out.provenance.text));
  return out;
}
std::string stripped(const PruningModel& m) {
  auto out = take(renderSource(m,nullptr,true));
  take(renderingInvariant(m,nullptr,out.provenance.text));
  return out.provenance.text;
}
}
TEST(render_whole_lines_and_shared_line_exact) {
  CHECK_EQ(render(source("int dead;\nint live;\n"),{{0,9}}).provenance.text,"#line 2 \"a.cpp\"\nint live;\n");
  CHECK_EQ(render(source("int a; int dead; int b;\n"),{{7,16}}).provenance.text,"#line 1 \"a.cpp\"\nint a;   int b;\n");
  CHECK_EQ(render(source("int dead;\n"),{{0,9}}).provenance.text,"");
  CHECK_EQ(render(source("int dead;"),{{0,9}}).provenance.text,"");
  CHECK_EQ(render(source("int a; int dead;"),{{7,16}}).provenance.text,"#line 1 \"a.cpp\"\nint a;  ");
}
TEST(render_comments_only_inside_deletions) {
  CHECK_EQ(render(source("/*keep*/ int dead; //stay\nint b;\n"),{{9,18}}).provenance.text,
           "#line 1 \"a.cpp\"\n/*keep*/   //stay\nint b;\n");
  CHECK_EQ(render(source("int /*gone*/ dead;\n//stay\nint b;\n"),{{0,18}}).provenance.text,
           "#line 2 \"a.cpp\"\n//stay\nint b;\n");
}
TEST(render_separator_exhaustive_pairs) {
  // Every pair is separated by an erased token, including pp-number exponents,
  // comment introducers, digraphs, literal prefixes and multi-character operators.
  const std::vector<std::string> words = {"a","b","1","1e","0x1p",".","+","-","/","*",">","<","=","&","|",":","%","#","u8","R","\"s\"","'c'","_suffix"};
  std::size_t checked = 0;
  for (const auto& a : words) for (const auto& b : words) {
    if (a == "#") continue; // A directive is intentionally undeletable.
    const auto text = a + " erased " + b + '\n';
    const auto out = render(source(text),{{a.size()+1,a.size()+7}});
    CHECK_EQ(out.provenance.text,"#line 1 \"a.cpp\"\n" + a + "   " + b + '\n'); ++checked;
  }
  CHECK_EQ(checked,506u);
}
TEST(render_no_insertion_inside_multiline_tokens) {
  const std::string text = "int dead;\nconst char* p=R\"tag(\n#line 99 \"fake\"\n// not a comment\n)tag\"; /*keep\n#not_a_directive\n*/ int x;\n";
  CHECK_EQ(render(source(text),{{0,9}}).provenance.text,"#line 2 \"a.cpp\"\n" + text.substr(10));
}
TEST(render_generated_marker_inside_removed_function) {
  auto m = source("int gone(){\n#line 40 \"a.cpp\"\nreturn 1;\n}\nint main(){return __LINE__;}\n");
  m.lineMap[1].reset(); m.lineMap[2] = SourceLocation{"a.cpp",40};
  m.lineMap[3] = SourceLocation{"a.cpp",41}; m.lineMap[4] = SourceLocation{"a.cpp",42};
  const auto end = m.text.find("int main");
  CHECK_EQ(render(m,{{0,end}}).provenance.text,"#line 42 \"a.cpp\"\nint main(){return __LINE__;}\n");
}
TEST(render_generated_guards_require_original_presumed_file) {
  auto m = source("#line 1 \"a.h\"\n#ifndef G\n#define G\n#line 1 \"a.h\"\nint live;\n#endif\n");
  for (auto& at : m.lineMap) at.reset();
  m.lineMap[4] = SourceLocation{"a.h",1};
  PruningResult r;
  CHECK_EQ(take(renderSource(m,&r)).provenance.text,
           "#line 1 \"a.h\"\n#ifndef G\n#line 2 \"a.h\"\n#define G\n#line 1\nint live;\n#endif\n");
  // Missing initial provenance must fail instead of introducing flat.cpp.
  m.text.erase(0,m.text.find('\n')+1); m.lineMap.erase(m.lineMap.begin());
  auto invalid = renderSource(m,&r);
  CHECK(!invalid.ok());
  CHECK(invalid.error().message.find("missing source location") != std::string::npos);
}
TEST(render_multiple_files_crlf_and_no_final_newline) {
  auto m = source("int dead;\r\nint b;\r\nint c;",7,"one\\a\".h");
  m.lineMap[2] = SourceLocation{"other.cpp",42};
  CHECK_EQ(render(m,{{0,9}}).provenance.text,
           "#line 8 \"one\\\\a\\\".h\"\nint b;\r\n#line 42 \"other.cpp\"\nint c;");
}
TEST(render_rejects_partial_token_comment_and_directive) {
  for (const auto& pair : std::vector<std::pair<std::string,EditRange>>{{"int dead;\n",{1,8}}, {"a /*keep*/ b\n",{3,6}}, {"#define A 1\n",{0,12}}}) {
    auto m = source(pair.first); PruneFamily f; f.ranges = {pair.second}; m.families = {f};
    PruningResult r; r.families.resize(1);
    auto out = renderSource(m,&r); CHECK(!out.ok());
    if (!out.ok()) CHECK(out.error().message.find(" at ") != std::string::npos);
  }
}
TEST(render_strip_comments_byte_exact) {
  CHECK_EQ(stripped(source("a/**/b; // tail\n/*two\nthree\n*/ c;\n")),
           "#line 1 \"a.cpp\"\na b;  \n\n\n c;\n");
  CHECK_EQ(stripped(source("a/*one\r\ntwo*/b;\r\n")),"#line 1 \"a.cpp\"\na\r\nb;\r\n");
  CHECK_EQ(stripped(source("a /\\\n*comment*\\\n/ b;\n")),"#line 1 \"a.cpp\"\na \n\n b;\n");
  CHECK_EQ(stripped(source("a //one\\\ntwo\nb;")),"#line 1 \"a.cpp\"\na \n\nb;");
}
TEST(render_strip_preserves_literals_headers_and_raw_strings) {
  const std::string text = "#include <a//b>\nconst char*s=\"/*stay*/\";\nauto r=R\"x(//stay\n/*stay*/)x\"; //gone\n";
  CHECK_EQ(stripped(source(text)),"#line 1 \"a.cpp\"\n" + text.substr(0,text.find("//gone")) + " \n");
}
TEST(render_short_markers_not_after_kept_conditionals) {
  // The X branch ends in b.h and the other in a.h: the marker after #endif must
  // name a.h although the textually previous marker names a.h too.
  auto m = source("#line 1 \"a.h\"\nint a;\n#if X\n#line 1 \"b.h\"\nint b;\n#else\nint c;\n#endif\nint d;\nint gone;\nint e;\n");
  m.lineMap = {std::nullopt,SourceLocation{"a.h",1},SourceLocation{"a.h",2},std::nullopt,SourceLocation{"b.h",1},
               SourceLocation{"a.h",4},SourceLocation{"a.h",5},SourceLocation{"a.h",6},SourceLocation{"a.h",7},
               SourceLocation{"a.h",8},SourceLocation{"a.h",9}};
  const auto gone = m.text.find("int gone;\n");
  const auto text = render(m,{{gone,gone+10}}).provenance.text;
  CHECK_EQ(text,"#line 1 \"a.h\"\nint a;\n#if X\n#line 1 \"b.h\"\nint b;\n#line 4 \"a.h\"\n#else\n#line 5 \"a.h\"\nint c;\n"
                "#endif\n#line 7 \"a.h\"\nint d;\n#line 9\nint e;\n");
  // The independent re-lex rejects a short marker whose segment has no marker.
  PruningResult r; PruneFamily f; f.ranges = {{gone,gone+10}}; m.families.push_back(f); r.families.push_back({});
  for (const auto& [from, to] : {std::pair{"#line 7 \"a.h\"", "#line 7"}, {"#line 5 \"a.h\"", "#line 5"}}) {
    auto forged = text; forged.replace(forged.find(from), std::string_view(from).size(), to);
    CHECK(!renderingInvariant(m,&r,forged).ok());
  }
  CHECK(renderingInvariant(m,&r,text).ok());
}
TEST(render_strip_multiline_define_resynchronizes) {
  CHECK_EQ(stripped(source("#define VALUE 1 /* one\ntwo\nthree */ + 2\nint x=VALUE+__LINE__;\n")),
           "#line 1 \"a.cpp\"\n#define VALUE 1   + 2\n#line 4\nint x=VALUE+__LINE__;\n");
  CHECK_EQ(stripped(source("#define VALUE(x) \\\n  (x /*one\ntwo*/ + 2)\nint y=__LINE__;\n")),
           "#line 1 \"a.cpp\"\n#define VALUE(x) \\\n  (x   + 2)\n#line 4\nint y=__LINE__;\n");
}
TEST(render_strip_unsafe_comment_stays) {
  const std::string text = "int x; /*one\ntwo*/ #pragma pack(1)\n";
  CHECK_EQ(stripped(source(text)),"#line 1 \"a.cpp\"\n" + text);
}
TEST(render_strip_conditional_directive_comment_stays_when_resync_can_be_skipped) {
  const std::string text = "#if 0\n#define X /*a\nb*/ 1\n#elif __LINE__ == 4\nint x=__LINE__;\n#endif\nint y=__LINE__;\n";
  CHECK_EQ(stripped(source(text)),"#line 1 \"a.cpp\"\n" + text);
}
TEST(render_maps_all_offset_provenance) {
  auto m = source("// distill: keep\nint keep;\nint gone;\nint last;\n");
  m.keepOffsets = take(captureKeepOffsets(m.text)); m.annotations = {{m.keepOffsets.front(),0}};
  PruneMacroExpansion expansion; expansion.offset = m.text.find("last"); expansion.name = "last";
  m.expansions.push_back(expansion);
  PruneFamily kept, gone; kept.ranges = {{m.text.find("int keep"),m.text.find("int gone")}};
  gone.ranges = {{m.text.find("int gone"),m.text.find("int last")}}; m.families = {kept,gone};
  PruningResult r; r.families.resize(2); r.families[0].kept = true;
  auto out = take(renderSource(m,&r,true));
  take(renderingInvariant(m,&r,out.provenance.text));
  const auto& p = out.provenance;
  CHECK_EQ(p.keepOffsets.front(),p.text.find("int keep"));
  CHECK_EQ(p.annotations.front().offset,p.keepOffsets.front());
  CHECK_EQ(p.expansions.front().offset,p.text.find("last"));
  CHECK_EQ(p.families[0].ranges.front().begin,p.text.find("int keep"));
  CHECK(p.families[1].ranges.empty()); CHECK(!out.mapOffset(m.text.find("int gone")));
  CHECK_EQ(p.lineMap.back()->line,4u);
}
TEST(render_invariant_first_mismatch_and_boundaries) {
  auto m = source("#pragma one\nint x; int y;\n");
  const auto good = take(renderSource(m)).provenance.text;
  for (const auto& corrupt : {std::string("#line 2 \"a.cpp\"\n#pragma one\nint x; int y;\n"),
                             std::string("#line 1 \"wrong\"\n#pragma one\nint x; int y;\n"),
                             std::string("#line 1 \"a.cpp\"\n#pragma one int x; int y;\n"),
                             good + "more"}) {
    auto check = renderingInvariant(m,nullptr,corrupt); CHECK(!check.ok());
    if (!check.ok()) CHECK(check.error().message.find("rendering invariant at token ") != std::string::npos);
  }
  CHECK(renderingInvariant(m,nullptr,good).ok());
}
TEST(render_static_invariant_on_final_text) {
  auto m = source("int dead;\nint main(){}\n");
  PruneFamily f; f.names = {"dead"}; f.ranges = {{0,9}}; m.families = {f};
  PruningResult r; r.families.resize(1);
  CHECK(staticNameInvariant(m,r,take(renderSource(m,&r)).provenance.text).ok());
  auto bad = staticNameInvariant(m,r,"int main(){dead;}\n"); CHECK(!bad.ok());
  CHECK(bad.error().message.find("dead") != std::string::npos);
}
TEST(render_exhaustive_shared_line_deletion_masks) {
  const auto m = source("int a; int b;\nint c; int d;\n");
  for (unsigned mask = 0; mask < 16; ++mask) {
    std::vector<EditRange> erased;
    for (unsigned i = 0; i < 4; ++i) if (mask & (1u<<i)) erased.push_back({7*i,7*i+6});
    std::string expected;
    for (unsigned line = 0; line < 2; ++line) {
      const auto bits = (mask >> (line*2)) & 3;
      if (bits == 3) continue;
      if (expected.empty()) expected = "#line " + std::to_string(line+1) + " \"a.cpp\"\n";
      expected += bits & 1 ? " " : "int " + std::string(1,char('a'+line*2)) + ';';
      expected += ' ';
      expected += bits & 2 ? " " : "int " + std::string(1,char('b'+line*2)) + ';';
      expected += '\n';
    }
    CHECK_EQ(render(m,erased).provenance.text,expected);
  }
}
TEST(render_repeated_presumed_locations_stay_distinct) {
  auto m = source("int first;\nint second;\nint third;\n");
  m.lineMap[1] = m.lineMap[0]; m.lineMap[2] = m.lineMap[0];
  CHECK_EQ(render(m,{{0,10}}).provenance.text,
           "#line 1 \"a.cpp\"\nint second;\n#line 1\nint third;\n");
}
TEST(render_removes_empty_namespace_shell_subtrees) {
  for (const auto& text : {
      "namespace outer { namespace inner { int dead; } }\n",
      "namespace outer { inline namespace version { int dead; } }\n",
      "namespace outer::inner { int dead; }\n",
      "namespace outer::inline inner { int dead; }\n",
      "namespace { namespace { int dead; } }\n"}) {
    auto m = source(text);
    const auto begin = m.text.find("int dead;");
    CHECK_EQ(render(m,{{begin,begin+9}}).provenance.text,"");
    // The flat rendering still owns every original token.
    CHECK(take(renderSource(m)).provenance.text.find("namespace") != std::string::npos);
  }
  CHECK_EQ(render(source("namespace n {}\nnamespace n {}\n"),{}).provenance.text,"");
}
TEST(render_preserves_named_namespace_uses_and_live_contents) {
  for (const auto& use : {"using namespace n;", "namespace alias = n;", "int x = n::x;"}) {
    const auto text = std::string("namespace n { int dead; }\n") + use + '\n';
    const auto begin = text.find("int dead;");
    const auto out = render(source(text),{{begin,begin+9}}).provenance.text;
    CHECK(out.find("namespace n {") != std::string::npos);
    CHECK(out.find(use) != std::string::npos);
    CHECK(out.find("dead") == std::string::npos);
  }
  const auto text = "namespace outer { namespace inner {} }\nusing namespace outer::inner;\n";
  CHECK(render(source(text),{}).provenance.text.find("namespace inner") != std::string::npos);
  CHECK(render(source("namespace { int live; }\n"),{}).provenance.text.find("namespace {") != std::string::npos);
  CHECK(render(source("inline namespace n {}\nusing namespace n;\n"),{}).provenance.text.find("inline namespace n") != std::string::npos);
  const std::string reopened = "namespace n { int x; }\nnamespace n { int dead; }\nint f(){return n::x;}\n";
  const auto begin = reopened.find("int dead;");
  const auto out = render(source(reopened),{{begin,begin+9}}).provenance.text;
  const auto first = out.find("namespace n {");
  CHECK(first != out.npos && out.find("namespace n {",first+1) == out.npos);
}
TEST(render_namespace_names_ignore_deleted_uses_comments_and_literals) {
  const std::string text = "namespace n { int dead; }\nvoid gone(){using namespace n;}\nconst char* s=R\"(n namespace n {})\"; // n\n";
  const auto dead = text.find("int dead;"), gone = text.find("void gone"), end = text.find("const char");
  const auto out = render(source(text),{{dead,dead+9},{gone,end}}).provenance.text;
  const auto identifiers = take(pruningIdentifiers(out));
  CHECK(std::none_of(identifiers.begin(),identifiers.end(),[](const auto& t) { return t.text == "n"; }));
  CHECK(out.find("const char* s=R\"(n namespace n {})\";") != std::string::npos);
  CHECK(out.find("// n") != std::string::npos);
}
TEST(render_namespace_directives_and_provenance) {
  const std::string directive = "namespace n {\n#define X 1\n}\n";
  CHECK(render(source(directive),{}).provenance.text.find(directive) != std::string::npos);
  auto m = source("namespace n {\n#line 40 \"a.cpp\"\nint dead;\n}\nint live=__LINE__;\n");
  m.lineMap[1].reset(); m.lineMap[2] = SourceLocation{"a.cpp",40};
  m.lineMap[3] = SourceLocation{"a.cpp",41}; m.lineMap[4] = SourceLocation{"a.cpp",42};
  const auto begin = m.text.find("int dead;");
  const auto out = render(m,{{begin,begin+9}});
  CHECK_EQ(out.provenance.text,"#line 42 \"a.cpp\"\nint live=__LINE__;\n");
  CHECK_EQ(out.provenance.lineMap.back()->line,42u);
}

TEST(render_namespace_caide_unrelated_inner_names) {
  const std::string text =
      "namespace ns1 { void unused() {} }\n"
      "namespace ns1 { void used() {} }\n"
      "namespace ns2 { void used() {} }\n"
      "namespace outer1 { namespace inner1 { template<class T> struct UsedClass {}; } }\n"
      "namespace outer2 { namespace inner1 { void used() {} } }\n"
      "namespace outer3 { namespace inner1 { void unused() {} } }\n"
      "int main() { ns1::used(); ns2::used(); outer2::inner1::used(); "
      "{ outer1::inner1::UsedClass<int> x; } return 0; }\n";
  std::vector<EditRange> deletions;
  for (auto at = text.find("void unused() {}"); at != text.npos; at = text.find("void unused() {}",at+1))
    deletions.push_back({at,at+16});
  const auto out = render(source(text),deletions).provenance.text;
  CHECK(out.find("outer3") == out.npos);
  CHECK(out.find("namespace outer1") != out.npos);
  CHECK(out.find("namespace outer2") != out.npos);
  const auto first = out.find("namespace ns1");
  CHECK(first != out.npos && out.find("namespace ns1",first+1) == out.npos);
}
TEST(render_namespace_two_and_three_level_name_collisions) {
  for (const auto& body : {
      "namespace inner { int dead; }",
      "namespace middle { namespace inner { int dead; } }"}) {
    const auto text = std::string("namespace other { namespace middle { namespace inner {} } }\n") +
        "namespace outer { " + body + " }\nusing namespace other::middle::inner;\n";
    const auto dead = text.find("int dead;");
    const auto out = render(source(text),{{dead,dead+9}}).provenance.text;
    CHECK(out.find("namespace outer") == out.npos);
    CHECK(out.find("namespace other") != out.npos);
  }
  // The outer has retained contents, but a different qualification cannot
  // reach its inner namespace. Apply this at two and three levels.
  for (const auto& suffix : {std::string("inner"),std::string("middle::inner")}) {
    const auto body = suffix == "inner" ? "namespace inner {}" : "namespace middle { namespace inner {} }";
    const auto text = std::string("namespace outer { ") + body + " int live; }\n" +
        "namespace other { " + body + " }\n" +
        "using namespace other::" + suffix + ";\n";
    const auto out = render(source(text),{}).provenance.text;
    CHECK(out.find("namespace outer") != out.npos);
    CHECK(out.find(std::string("namespace outer { ") + body) == out.npos);
  }
}
TEST(render_namespace_nested_lookup_and_exposure) {
  for (const auto& use : {"using namespace outer3;", "namespace alias = outer3;"}) {
    const auto text = std::string("namespace other { namespace inner1 { int live; } }\n") +
        "namespace outer3 { namespace inner1 { int dead; } }\n" + use +
        "\nint x = other::inner1::live;\n";
    const auto dead = text.find("int dead;");
    const auto out = render(source(text),{{dead,dead+9}}).provenance.text;
    CHECK(out.find("namespace outer3") != out.npos);
    CHECK(out.find("namespace outer3 { namespace inner1") == out.npos);
    CHECK(out.find("namespace other { namespace inner1") != out.npos);
  }
  for (const auto& use : {
      "using namespace outer::middle::inner;",
      "namespace alias = outer::middle::inner;",
      "using namespace outer; using namespace middle::inner;",
      "namespace alias = outer; using namespace alias::middle::inner;"}) {
    const auto text = std::string("namespace outer { namespace middle { namespace inner {} } }\n") + use + '\n';
    const auto out = render(source(text),{}).provenance.text;
    CHECK(out.find("namespace outer") != out.npos);
    CHECK(out.find("namespace middle") != out.npos);
    CHECK(out.find("namespace inner") != out.npos);
  }
  const auto text = "namespace outer { namespace inner {} namespace middle { namespace deep {} } "
      "using namespace inner; using namespace middle::deep; }\n";
  const auto out = render(source(text),{}).provenance.text;
  CHECK(out.find("namespace inner") != out.npos);
  CHECK(out.find("namespace deep") != out.npos);
}
TEST(render_namespace_reopened_blocks_provide_required_names) {
  const auto count = [](const std::string& text,const std::string& needle) {
    std::size_t result = 0;
    for (auto at = text.find(needle); at != text.npos; at = text.find(needle,at+needle.size())) ++result;
    return result;
  };
  for (const auto& text : {
      "namespace n {}\nnamespace n {}\nusing namespace n;\n",
      "namespace n { int live; }\nnamespace n {}\nusing namespace n;\n",
      "namespace n {}\nnamespace n { int live; }\nusing namespace n;\n"}) {
    CHECK_EQ(count(render(source(text),{}).provenance.text,"namespace n {"),1u);
  }
  CHECK_EQ(render(source("namespace n {}\nnamespace n {}\n"),{}).provenance.text,"");
  const auto text = "namespace n { namespace inner {} }\nnamespace n { int live; }\nusing namespace n::inner;\n";
  const auto out = render(source(text),{}).provenance.text;
  CHECK_EQ(count(out,"namespace n {"),2u);
  CHECK(out.find("namespace inner") != out.npos);
  const auto beforeUse = "namespace n {}\nusing namespace n;\nnamespace n { int live; }\n";
  CHECK_EQ(count(render(source(beforeUse),{}).provenance.text,"namespace n {"),2u);
  const auto nested = "namespace n { namespace inner {} }\nnamespace n { namespace inner {} }\n"
      "using namespace n::inner;\n";
  CHECK_EQ(count(render(source(nested),{}).provenance.text,"namespace n {"),1u);
  const auto different = "namespace n { namespace unused {} }\nnamespace n { namespace inner {} }\n"
      "using namespace n::inner;\n";
  CHECK_EQ(count(render(source(different),{}).provenance.text,"namespace n {"),1u);
}
TEST(render_anonymous_inline_and_linkage_shells) {
  for (const auto& text : {
      "namespace { int dead; }\n",
      "inline namespace version { int dead; }\n",
      "extern \"C\" { int dead; }\n",
      "extern \"C++\" { namespace outer { int dead; } }\n",
      "namespace outer { extern \"C\" { namespace inner { int dead; } } }\n"}) {
    auto m = source(text);
    const auto dead = m.text.find("int dead;");
    CHECK_EQ(render(m,{{dead,dead+9}}).provenance.text,"");
  }
  for (const auto& text : {
      "namespace { namespace inner {} }\nusing namespace inner;\n",
      "inline namespace version { namespace inner {} }\nusing namespace inner;\n",
      "extern \"C\" { namespace inner {} }\nusing namespace inner;\n",
      "inline namespace version {}\nnamespace alias = version;\n",
      "extern \"C\" { int live; }\n",
      "namespace outer { extern \"C\" {\n#define X 1\n} }\n"}) {
    const auto out = render(source(text),{}).provenance.text;
    CHECK(out.find("#line 1 \"a.cpp\"\n") == 0);
    CHECK(out.find(text) != out.npos);
  }
}
TEST(render_inline_namespace_reopening_preserves_implicit_lookup) {
  for (const auto& text : {
      "inline namespace version {}\nnamespace version { int live; }\nint x = live;\n",
      "inline namespace version {}\nnamespace version { namespace inner {} }\nusing namespace inner;\n"}) {
    const auto out = render(source(text),{}).provenance.text;
    CHECK(out.find("inline namespace version") != out.npos);
    CHECK(out.find(text) != out.npos);
  }
}
TEST(render_without_line_markers_and_invariant) {
  auto m = source("int dead;\nint a;\nint gone;\n#define X 1\nint b;\n");
  const auto out = render(m,{{0,9},{m.text.find("int gone"),m.text.find("int gone")+9}});
  CHECK_EQ(out.provenance.text,"#line 2 \"a.cpp\"\nint a;\n#line 4\n#define X 1\nint b;\n");
  const auto unmarked = take(withoutLineMarkers(out));
  CHECK_EQ(unmarked,"int a;\n#define X 1\nint b;\n");
  CHECK(unmarkedInvariant(out.provenance.text,unmarked).ok());
  // An independent re-lex rejects glued or lost tokens, lost directive
  // boundaries and any remaining line directive or GNU linemarker.
  for (const auto& corrupt : {std::string("int a;\n#define X 1 int b;\n"), std::string("int a;#define X 1\nint b;\n"),
                              std::string("int a;\n#define X 1\nint\n"), std::string("#line 2\nint a;\n#define X 1\nint b;\n"),
                              std::string("# 2 \"a.cpp\"\nint a;\n#define X 1\nint b;\n"), std::string("inta;\n#define X 1\nint b;\n")}) {
    auto check = unmarkedInvariant(out.provenance.text,corrupt); CHECK(!check.ok());
  }
  auto bad = out; bad.provenance.generatedMarkers.front().end -= 1; // Not a whole line.
  CHECK(!withoutLineMarkers(bad).ok());
  bad = out; bad.provenance.generatedMarkers.front() = {16,22}; // Not a marker.
  CHECK(!withoutLineMarkers(bad).ok());
  // Rendering maps position uses like other offset provenance.
  m.positionUses = {{m.text.find("int b"),"__LINE__ expanded"}};
  const auto mapped = render(m,{{0,9}});
  CHECK_EQ(mapped.provenance.positionUses.front().offset,mapped.provenance.text.find("int b"));
}
TEST(render_line_marker_observations) {
  auto m = source("int a = 1;\n#pragma GCC diagnostic warning \"-Wall\"\nint b = 2;\n",10,"lib/x.hpp");
  CHECK(lineMarkerObservations(m,{"g++","-O2","-Wall","-Wno-error"}).empty());
  m.positionUses = {{m.text.find("2;"),"__LINE__ expanded"},{m.text.find("2;"),"__LINE__ expanded"}};
  CHECK_EQ(lineMarkerObservations(m,{}),(std::vector<std::string>{"__LINE__ expanded at lib/x.hpp:12"}));
  m.positionUses.clear();
  PruneMacroExpansion x; x.offset = m.text.find("1;"); x.name = "__FILE__"; m.expansions = {x};
  CHECK_EQ(lineMarkerObservations(m,{}),(std::vector<std::string>{"__FILE__ expanded at lib/x.hpp:10"}));
  x.name = "__COUNTER__"; m.expansions = {x}; // Not a position.
  CHECK(lineMarkerObservations(m,{}).empty());
  CHECK_EQ(lineMarkerObservations(m,{"g++","-Werror=misleading-indentation"}),
           (std::vector<std::string>{"-Werror=misleading-indentation makes warnings errors"}));
  auto p = source("#pragma GCC diagnostic error \"-Wmisleading-indentation\"\nint a;\n");
  CHECK_EQ(lineMarkerObservations(p,{}),(std::vector<std::string>{"diagnostic error pragma at a.cpp:1"}));
  p.lineMap[0].reset(); // A generated line has no original location.
  CHECK_EQ(lineMarkerObservations(p,{}),(std::vector<std::string>{"diagnostic error pragma at <generated>:1"}));
}
TEST(render_squeeze_blank_runs_and_single_blanks) {
  const std::string input = "  int a; \t\n\n \t\v\f\r\n\n\t int b;  \r\n \t\n  int c;\n\n";
  const auto squeezed = take(squeezeBlankLines(input));
  CHECK_EQ(squeezed,"  int a; \t\n\n\t int b;  \r\n \t\n  int c;\n\n");
  CHECK(unmarkedInvariant(input,squeezed).ok());
  CHECK_EQ(take(squeezeBlankLines(squeezed)),squeezed);
}
TEST(render_squeeze_boundaries_and_final_newline) {
  for (const auto& [input,expected] : std::vector<std::pair<std::string,std::string>>{
      {"",""}, {"\n","\n"}, {" \t"," \t"}, {"\n\n","\n"}, {" \n\t","\n"},
      {"\r\n \t\r\n\v\f\n","\n"},
      {"\n\n  int x;  ","\n  int x;  "},
      {"\n\n  int x;  \n","\n  int x;  \n"},
      {"int x;\n\n\n","int x;\n\n"},
      {"int x;\n \n\t","int x;\n\n"},
      {"int x;\n \t","int x;\n \t"}}) {
    const auto squeezed = take(squeezeBlankLines(input));
    CHECK_EQ(squeezed,expected);
    CHECK_EQ(take(squeezeBlankLines(squeezed)),squeezed);
    CHECK(unmarkedInvariant(input,squeezed).ok());
  }
}
TEST(render_squeeze_literals_comments_and_splices_byte_exact) {
  for (const auto* prefix : {"R", "u8R", "uR", "UR", "LR"}) {
    const std::string literal = std::string(prefix) + "\"x(\n\n \t\n\n)x\"";
    const std::string body = "  auto s = " + literal + ";  \n"
        "  /* comment\n\n \t\n\nend */  \n"
        "  const char* t = \"a\\\n\\\n b\";  \n"
        "  char c = '\\\n ';  \n"
        "  // comment \\ \t\n \n"
        "  #define M \\ \t\n \n"
        "  int n = 1 +\\\r\n \r\n  2;  \n";
    const auto input = "\n\n" + body + "\n\n";
    const auto squeezed = take(squeezeBlankLines(input));
    CHECK_EQ(squeezed,"\n" + body + "\n");
    CHECK(unmarkedInvariant(input,squeezed).ok());
    CHECK_EQ(take(squeezeBlankLines(squeezed)),squeezed);
  }
}

TEST(render_compact_line_edges_directives_and_comments) {
  const std::string input = " \t\n  #define X 2  \t\n\n  // distill: keep  \t\n  int kept = X; \t\n\n  /* a\n \t\n b */ \t\n  int main() { \t\n    return kept;  \n  }  ";
  const auto compact = take(compactWhitespace(input));
  CHECK_EQ(compact,"#define X 2\n// distill: keep  \t\nint kept = X;\n/* a\n \t\n b */\nint main() {\nreturn kept;\n}");
  CHECK(unmarkedInvariant(input,compact).ok());
  CHECK(!unmarkedInvariant(input,"#define X 2 int kept = X;\nint main(){return kept;}\n").ok());
  CHECK(!unmarkedInvariant("a + + b\n", "a ++ b\n").ok());
  CHECK(!unmarkedInvariant("int x;\n#define X 2\n", "int x; #define X 2\n").ok());
}
TEST(render_compact_raw_literals_byte_exact) {
  for (const auto* prefix : {"R", "u8R", "uR", "UR", "LR"}) {
    const std::string literal = std::string(prefix) + "\"x(\n  raw text \t \n\n \t\n#line 42\n  // distill: keep\n  continued\n)x\"";
    const std::string input = "\n  auto text = " + literal + "; \t\n\n";
    const auto compact = take(compactWhitespace(input));
    CHECK_EQ(compact,"auto text = " + literal + ";\n");
    CHECK(unmarkedInvariant(input,compact).ok());
  }
  CHECK_EQ(take(compactWhitespace("  auto s = R\"(\n\n  \n)\"; \n")),"auto s = R\"(\n\n  \n)\";\n");
}
TEST(render_compact_raw_splice_byte_exact) {
  const std::string input = "  auto s = u8R\"x(\n  \\ \t\n\n  raw\n)x\";  \n";
  CHECK_EQ(take(compactWhitespace(input)),input);
}
TEST(render_compact_continuations_byte_exact) {
  for (const auto* newline : {"\n", "\r\n"}) {
    const std::string n = newline;
    // All bytes in a spliced logical line survive, including the leading
    // spaces of a continued line and spaces after a backslash accepted by GCC.
    const std::string joined = "  #define S(x) #x \\" + n + "    /* c */ \\ \t" + n + "    x  " + n;
    const std::string tokens = "  int value = 1 +\\" + n + "    +2;  " + n;
    const auto input = " \t" + n + joined + tokens + "  int other;  " + n;
    const auto compact = take(compactWhitespace(input));
    CHECK_EQ(compact,joined + tokens + "int other;\n");
    CHECK(unmarkedInvariant(input,compact).ok());
  }
}

TEST(render_pp_include_scope_spelling_and_trivia) {
  const std::string text =
      "#include <vector> // first\n#include <vector> // drop\n"
      "#include <cassert>\n#define NDEBUG\n#include <cassert>\n"
      "#include <cstdio>\n#include <stdio.h>\n"
      "#include <bits/stdc++.h>\n#include <bits/stdc++.h>\n"
      "#include <intrin.h>\n#include <intrin.h>\n"
      "#include \"user.h\"\n#include \"user.h\"\n"
      "extern \"C++\" {\n#include <vector>\n}\n"
      "namespace N {\n#include <vector>\n}\n"
      "int v =\n#include <vector>\n0;\n"
      "#if UNKNOWN\n#include <vector>\n#endif\n";
  auto m = source(text); PruningResult r;
  const auto out = take(renderSource(m,&r));
  take(renderingInvariant(m,&r,out.provenance.text));
  CHECK_EQ(out.trimming.includeLines,1u);
  CHECK_EQ(out.trimming.includeBytes,std::string("#include <vector> // drop\n").size());
  CHECK(out.provenance.text.find("// first") != std::string::npos);
  CHECK(out.provenance.text.find("// drop") == std::string::npos);
  m.assumeIdempotentStandardHeaders = false;
  const auto opted = take(renderSource(m,&r));
  CHECK_EQ(opted.trimming.includeLines,0u);
  CHECK(opted.provenance.text.find("// drop") != std::string::npos);
  CHECK_EQ(take(renderSource(m)).trimming.includeLines,0u);
}
TEST(render_pp_first_eligible_include_stays) {
  auto m = source("extern \"C++\" {\n#include <vector>\n}\nint boundary;\n#include <vector> // first global\n#include <vector> // later global\n");
  PruneFamily f; const auto begin = m.text.find("int boundary;");
  f.ranges = {{begin,begin+13}}; m.families.push_back(f);
  PruningResult r; r.families.resize(1); r.families[0].kept = true;
  const auto out = take(renderSource(m,&r));
  take(renderingInvariant(m,&r,out.provenance.text));
  CHECK_EQ(out.trimming.includeLines,1u);
  CHECK(out.provenance.text.find("// first global") != std::string::npos);
  CHECK(out.provenance.text.find("// later global") == std::string::npos);
}
TEST(render_pp_include_macro_scope_uncertainty) {
  auto m = source("#include <vector>\nOPEN;\n#include <vector>\n");
  PruneMacroExpansion e; e.offset = m.text.find("OPEN"); e.name = "OPEN";
  m.expansions.push_back(e);
  PruningResult r; CHECK_EQ(take(renderSource(m,&r)).trimming.includeLines,0u);
}
TEST(render_pp_namespace_and_linkage_boundaries) {
  for (const std::string block : {
      "namespace a { int live; }", "namespace { int live; }",
      "inline namespace a { int live; }", "namespace a::b { int live; }",
      "namespace a::inline b { int live; }", "namespace a { namespace b { int live; } }",
      "extern \"C\" { int live; }", "extern \"C++\" { int live; }",
      "namespace a <% int live; %>", "extern \"C++\" <% int live; %>",
      "namespace a::b {}", "extern \"C++\" {}"}) {
    auto m = source("#include <vector>\n" + block + "\n#include <vector> // drop\n");
    PruningResult r;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,1u);
    CHECK(out.provenance.text.find("// drop") == std::string::npos);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
  // Family-owned openings and initializer closes cannot certify a shell.
  for (const std::string block : {
      "alignas(8) int x{}", "auto x = [] { struct S { int live; }; }",
      "extern \"C++\" { int live; }"}) {
    auto m = source("#include <vector>\n" + block + "\n#include <vector>\n;\n");
    const auto opening = m.text.find('{');
    PruneFamily f; f.ranges = {{opening,opening+1}}; m.families = {f};
    PruningResult r; r.families.resize(1); r.families[0].kept = true;
    CHECK_EQ(take(renderSource(m,&r)).trimming.includeLines,0u);
  }
}
TEST(render_pp_balanced_macro_expansions_preserve_scope) {
  for (const std::string replacement : {"do { (void)(x); } while (0)", "(<% int a<:1:>; %>)",
                                        "# x", "%: x", "x ## x", "x %:%: x", "\"{)]\"", "", "{", ")", "<%", ":>", "([)]"}) {
    const bool balanced = replacement != "{" && replacement != ")" && replacement != "<%" &&
                          replacement != ":>" && replacement != "([)]" && replacement != "# x" &&
                          replacement != "%: x" && replacement != "x ## x" && replacement != "x %:%: x";
    for (int provenance = 0; provenance < 6; ++provenance) {
      auto m = source("#include <vector>\n" +
          (provenance == 2 ? "#define CHECK(x) " + replacement + "\n" :
           provenance == 5 ? "#define CHECK " + replacement + "\n" : std::string{}) +
          "int live(){ CHECK(1); return 0; }\n#include <vector>\n");
      PruneFamily f; const auto start = m.text.find("int live");
      f.ranges = {{start,m.text.find("\n#include",start)}}; m.families = {f};
      PruneMacroExpansion e; e.offset = m.text.find("CHECK(1)"); e.name = "CHECK";
      Macro macro; macro.functionLike = true; macro.parameters = {"x"}; macro.replacement = replacement;
      MacroFact fact{MacroState::known,macro,{}};
      if (provenance == 0) e.parse = fact;
      if (provenance == 1) e.judge = fact;
      if (provenance == 3) m.judgeInitial["CHECK"] = fact;
      if (provenance == 4) { e.parse = fact; e.judge = fact; }
      m.expansions = {e};
      PruningResult r; r.families.resize(1); r.families[0].kept = true;
      const auto out = take(renderSource(m,&r));
      CHECK_EQ(out.trimming.includeLines,balanced && provenance != 0 && provenance != 1 ? 1u : 0u);
      take(renderingInvariant(m,&r,out.provenance.text));
    }
  }
}
TEST(render_pp_macro_substitution_review_examples_stay) {
  // These are scope-certification regressions, independent of library include
  // guards or whether a particular library accepts inclusion inside a namespace.
  struct Example { std::string definition, name, invocation, tail, replacement; bool variadic = false; };
  for (const Example example : {
      Example{"#define TAKE(a,b) a\n", "TAKE", "TAKE(namespace outer {, })\n", "}\n", "a"},
      Example{"#define TAKE\\\n(a,b) a\n", "TAKE", "TAKE(namespace outer {, })\n", "}\n", "a"},
      Example{"#define DISCARD(...)\n", "DISCARD", "namespace outer {\nDISCARD(})\n", "}\n", "", true},
      Example{"#define CAT(a,b) a ## b\n", "CAT", "namespace outer CAT(<, %)\n", "CAT(%, >)\n", "a ## b"},
      Example{"#define CAT(a,b) a %:%: b\n", "CAT", "namespace outer CAT(<, %)\n", "CAT(%, >)\n", "a %:%: b"}}) {
    for (bool firstInside : {false,true}) for (bool outputDefinition : {false,true}) {
      auto m = source(example.definition + (firstInside ? "" : "#include <vector>\n") + example.invocation +
          "namespace marker { int keep = 0; }\n#include <vector> // inside outer\n" + example.tail +
          "namespace after { int keep = 0; }\n#include <vector> // after outer\n"
          "int main() { return outer::marker::keep; }\n");
      PruneMacroExpansion e; e.name = example.name;
      e.offset = m.text.find(example.name + "(",example.definition.size());
      if (!outputDefinition) {
        Macro macro; macro.functionLike = true; macro.variadic = example.variadic;
        macro.parameters = example.variadic ? std::vector<std::string>{} : std::vector<std::string>{"a","b"};
        macro.replacement = example.replacement;
        e.parse = e.judge = {MacroState::known,macro,{FactOrigin::source}};
      }
      m.expansions = {e};
      if (example.name == "CAT") { e.offset = m.text.find("CAT(%, >)"); m.expansions.push_back(e); }
      PruningResult r;
      const auto out = take(renderSource(m,&r));
      CHECK_EQ(out.trimming.includeLines,0u);
      CHECK(out.provenance.text.find("// inside outer") != std::string::npos);
      CHECK(out.provenance.text.find("// after outer") != std::string::npos);
      take(renderingInvariant(m,&r,out.provenance.text));
    }
  }
}
TEST(render_pp_function_macro_source_arguments_and_extent) {
  for (const std::string invocation : {
      "CHECK((1,2), <% int x<:1:>; %>)", "CHECK\n(\n(1,2),\n<% int x<:1:>; %>\n)", "CHECK()",
      "CHECK({,})", "CHECK(<%,%>)", "CHECK([,])", "CHECK((], [))", "CHECK(}", "CHECK", "ALIAS(1,2)",
      "CHECK(\n#define VALUE 1\n1,2)"}) {
    const bool safe = invocation.starts_with("CHECK((1,2)") || invocation.starts_with("CHECK\n") || invocation == "CHECK()";
    auto m = source("#include <vector>\n" + invocation +
        "\nnamespace marker { int keep; }\n#include <vector> // candidate\n");
    PruneMacroExpansion e; e.name = "CHECK"; e.offset = m.text.find(invocation);
    Macro macro; macro.functionLike = true; macro.variadic = true; macro.replacement = "";
    e.parse = e.judge = {MacroState::known,macro,{}}; m.expansions = {e};
    PruningResult r;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,safe ? 1u : 0u);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
}
TEST(render_pp_nested_expansions_all_need_scope_proof) {
  for (int barrier = 0; barrier < 4; ++barrier) for (bool nestedFirst : {false,true}) {
    auto m = source("#include <vector>\nOUTER(1)\nnamespace marker { int keep; }\n#include <vector>\n");
    PruneMacroExpansion outer; outer.name = "OUTER"; outer.offset = m.text.find("OUTER");
    Macro macro; macro.functionLike = true; macro.parameters = {"x"}; macro.replacement = "x";
    outer.parse = outer.judge = {MacroState::known,macro,{}};
    auto nested = outer; nested.name = "INNER";
    if (barrier == 0) nested.parse.definition->replacement = "# x";
    if (barrier == 1) nested.parse.definition->replacement = "x ## x";
    if (barrier == 2) nested.judge = {};
    // barrier 3 has a balanced function-like replacement but no provable
    // INNER source invocation at OUTER's offset.
    m.expansions = nestedFirst ? std::vector{nested,outer} : std::vector{outer,nested};
    PruningResult r;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,0u);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
}
TEST(render_pp_unknown_environment_cannot_use_known_side_or_fallback) {
  for (bool unknownJudge : {false,true}) for (auto state : {MacroState::unknown,MacroState::definedUnknown,MacroState::undefined}) {
    auto m = source("#define OPEN\n#include <vector>\nOPEN\n"
        "namespace marker { int keep; }\n#include <vector>\n");
    Macro macro; macro.replacement = "";
    const MacroFact known{MacroState::known,macro,{FactOrigin::source}};
    PruneMacroExpansion e; e.name = "OPEN"; e.offset = m.text.find("\nOPEN\n")+1;
    e.parse = e.judge = known;
    (unknownJudge ? e.judge : e.parse) = {state,{}, {}};
    m.judgeInitial["OPEN"] = known; m.expansions = {e};
    PruningResult r;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,0u);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
}
TEST(render_pp_ineligible_first_include_does_not_seed_seen) {
  for (const std::string prefix : {"namespace outer {\n#include <vector> // ineligible\n}\n",
                                  "int partial =\n#include <vector> // ineligible\n0;\n"}) {
    auto m = source(prefix + "int boundary;\n#include <vector> // first eligible\n#include <vector> // drop\n");
    PruneFamily f; const auto begin = m.text.find("int boundary;");
    f.ranges = {{begin,begin+13}}; m.families = {f};
    PruningResult r; r.families.resize(1); r.families[0].kept = true;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,1u);
    CHECK(out.provenance.text.find("// ineligible") != std::string::npos);
    CHECK(out.provenance.text.find("// first eligible") != std::string::npos);
    CHECK(out.provenance.text.find("// drop") == std::string::npos);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
}
TEST(render_pp_macro_unknown_nested_and_conditional_barriers) {
  for (int barrier = 0; barrier < 5; ++barrier) {
    auto m = source("#include <vector>\nint live(){ CHECK(1); return 0; }\n" +
        std::string(barrier == 4 ? "#if 1\n#endif\n" : "") + "#include <vector>\n");
    PruneFamily f; const auto start = m.text.find("int live");
    f.ranges = {{start,m.text.find("\n",start)}}; m.families = {f};
    PruneMacroExpansion e; e.offset = m.text.find("CHECK(1)"); e.name = "CHECK";
    Macro macro; macro.replacement = "(1)";
    e.parse = e.judge = {MacroState::known,macro,{}};
    m.expansions = {e};
    if (barrier == 0) m.expansions[0].parse = {}; // Unknown definition.
    if (barrier == 1) { // Nested expansion at the same invocation offset.
      e.name = "OPEN"; e.parse.definition->replacement = "{"; m.expansions.push_back(e);
    }
    if (barrier == 2) { e.judge = e.parse; e.judge.definition->replacement = ")"; m.expansions = {e}; }
    if (barrier == 3) { // An object-like definition in the judge profile is sufficient.
      m.expansions[0].parse = {};
      m.expansions[0].judge = {};
      m.judgeInitial["CHECK"] = {MacroState::known,macro,{}};
      m.judgeInitial["CHECK"].definition->functionLike = false;
    }
    PruningResult r; r.families.resize(1); r.families[0].kept = true;
    CHECK_EQ(take(renderSource(m,&r)).trimming.includeLines,barrier == 3 ? 1u : 0u);
  }
}
TEST(render_pp_guard_provenance_and_observers) {
  const std::string name = "DISTILL_ONCE_0123456789abcdef";
  for (const std::string& use : std::vector<std::string>{"", "#ifdef " + name + "\n#endif\n", "#if defined(" + name + ")\n#endif\n",
                               "#undef " + name + "\n", "#define OTHER " + name + "\n", "int " + name + ";\n"}) {
    auto m = source("#line 2 \"a.cpp\"\n#define " + name + "\n#line 4 \"a.cpp\"\n" + use + "int main(){}\n");
    m.lineMap[0].reset(); m.lineMap[1].reset(); m.lineMap[2].reset();
    PruningResult r;
    const auto out = take(renderSource(m,&r));
    take(renderingInvariant(m,&r,out.provenance.text));
    CHECK_EQ(out.trimming.guardLines,use.empty() ? 1u : 0u);
    CHECK_EQ(out.trimming.guardBytes,use.empty() ? 38u : 0u);
    m.assumeUnobservedGuardMacros = false;
    CHECK_EQ(take(renderSource(m,&r)).trimming.guardLines,0u);
    m.assumeUnobservedGuardMacros = true; m.lineMap[1] = SourceLocation{"a.cpp",2};
    CHECK_EQ(take(renderSource(m,&r)).trimming.guardLines,0u);
    CHECK_EQ(take(renderSource(m)).trimming.guardLines,0u);
  }
}
TEST(render_pp_guard_observer_removed_with_family) {
  const std::string name = "DISTILL_ONCE_0123456789abcdef";
  auto m = source("#line 2 \"a.cpp\"\n#define " + name + "\n#line 4 \"a.cpp\"\nint dead(){return " + name + ";}\nint main(){}\n");
  m.lineMap[0].reset(); m.lineMap[1].reset(); m.lineMap[2].reset();
  const auto start = m.text.find("int dead");
  const auto out = render(m,{{start,m.text.find("int main")}});
  CHECK_EQ(out.trimming.guardLines,1u);
}

TEST(render_pp_requires_authoritative_family_boundary) {
  for (const std::string declaration : {"alignas(8) int x{};", "template<class T> void f() {}",
                                       "auto lambda = []() {};", "[[deprecated(\"x\")]] int x{};",
                                       "template<class T> constexpr bool value = requires(T t) { t(); };"}) {
    auto m = source("#include <cstddef>\n" + declaration + "\n#include <cstddef>\n");
    PruningResult r;
    CHECK_EQ(take(renderSource(m,&r)).trimming.includeLines,0u);
    PruneFamily f; const auto begin = m.text.find(declaration);
    f.ranges = {{begin,begin+declaration.size()}}; m.families.push_back(f);
    r.families.resize(1); r.families[0].kept = true;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,1u);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
}
TEST(render_pp_artifact_wide_macro_barriers) {
  for (const auto* barrier : {"#define __request\n", "#undef _Request\n", "#define request__detail\n",
                            "#pragma push_macro(\"request\")\n", "#pragma pop_macro(\"request\")\n",
                            "#define SAVE _Pragma(\"pack(1)\")\n"}) {
    auto m = source(std::string("#include <cstddef>\n#include <cstddef>\n") + barrier);
    PruningResult r;
    CHECK_EQ(take(renderSource(m,&r)).trimming.includeLines,0u);
  }
  // A removed ordinary use of _Pragma does not disable the surviving artifact.
  auto m = source("#include <cstddef>\n#include <cstddef>\nvoid dead(){_Pragma(\"pack(1)\")}\n");
  CHECK_EQ(render(m,{{m.text.find("void dead"),m.text.size()}}).trimming.includeLines,1u);
}
TEST(render_pp_guard_conditional_and_pragma_barriers) {
  for (const auto* barrier : {"#if OTHER\n#endif\n", "#ifdef OTHER\n#endif\n", "#ifndef OTHER\n#endif\n",
                            "#if 0\n#elif OTHER\n#endif\n", "#if 0\n#elifdef OTHER\n#endif\n",
                            "#if 0\n#elifndef OTHER\n#endif\n", "#pragma push_macro(\"DISTILL_ONCE_0123456789abcdef\")\n",
                            "#pragma pop_macro(\"DISTILL_ONCE_0123456789abcdef\")\n", "#define SAVE _Pragma(\"pack(1)\")\n"}) {
    auto m = source(std::string("#line 1 \"a.cpp\"\n#define DISTILL_ONCE_0123456789abcdef\n") + barrier);
    m.lineMap[0].reset(); m.lineMap[1].reset();
    PruningResult r;
    CHECK_EQ(take(renderSource(m,&r)).trimming.guardLines,0u);
  }
}
TEST(render_pp_trimming_cannot_exempt_invalid_prior_directive_deletion) {
  auto m = source("#line 1 \"a.cpp\"\n#define DISTILL_ONCE_0123456789abcdef\nint main(){}\n");
  m.lineMap[0].reset(); m.lineMap[1].reset();
  const auto begin = m.text.find("#define"), end = m.text.find("int main");
  for (const auto range : {EditRange{begin,end}, EditRange{begin,begin+1}, EditRange{end-1,end}}) {
    PruneFamily f; f.ranges = {range}; m.families = {f};
    PruningResult r; r.families.resize(1);
    const auto out = renderSource(m,&r);
    CHECK(!out.ok());
    if (!out.ok()) CHECK(out.error().message.find("deletion touches source directive #define") != std::string::npos);
  }
}
TEST(render_pp_partial_header_review_examples_stay) {
  for (const std::string text : {
      "#define __need_size_t\n#include <stddef.h>\n#include <stddef.h>\n"
      "int main(){ptrdiff_t n = 0; return n;}\n",
      "#define __need_size_t\n#pragma push_macro(\"__need_size_t\")\n#include <stddef.h>\n"
      "#pragma pop_macro(\"__need_size_t\")\n#include <stddef.h>\n"
      "#ifdef __need_size_t\nint main(){return 1;}\n#else\nint main(){return 0;}\n#endif\n"}) {
    auto m = source(text); PruningResult r;
    const auto out = take(renderSource(m,&r));
    CHECK_EQ(out.trimming.includeLines,0u);
    const auto first = out.provenance.text.find("#include <stddef.h>");
    CHECK(first != std::string::npos);
    CHECK(out.provenance.text.find("#include <stddef.h>",first+1) != std::string::npos);
    take(renderingInvariant(m,&r,out.provenance.text));
  }
}
