// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "preprocess_reference.h"
#include "core/lex/scan.h"
#include <random>
using namespace distill;

namespace {
void sameOutcome(const Result<bool>& actual, const Result<bool>& expected) {
  CHECK_EQ(actual.ok(), expected.ok());
  if (actual.ok() && expected.ok()) CHECK_EQ(actual.value(), expected.value());
  if (!actual.ok() && !expected.ok()) CHECK_EQ(actual.error().message, expected.error().message);
}
void differential(std::string_view a, std::string_view b) {
  sameOutcome(comparePreprocessed(a, b), testing::comparePreprocessedReference(a, b));
  const FileMapper map = [](std::string_view name) {
    return name == "alias" || name == "user" ? std::string("original") : std::string(name);
  };
  sameOutcome(comparePreprocessed(a, b, map), testing::comparePreprocessedReference(a, b, map));
  sameOutcome(compareUnmarkedPreprocessed(a, b), testing::compareUnmarkedPreprocessedReference(a, b));
}
void differentialScan(std::string_view text) {
  const auto views = detail::scanDirectiveViews(text);
  if (!views.ok()) return; // The comparison deliberately falls back for these.
  const auto owning = scanDirectives(text);
  CHECK(owning.ok());
  if (!owning.ok()) return;
  CHECK_EQ(views.value().lines.size(), owning.value().lines.size());
  if (views.value().lines.size() != owning.value().lines.size()) return;
  for (std::size_t i = 0; i < views.value().lines.size(); ++i) {
    const auto& a = views.value().lines[i]; const auto& b = owning.value().lines[i];
    CHECK_EQ(a.begin, b.begin); CHECK_EQ(a.end, b.end);
    CHECK_EQ(a.firstLine, b.firstLine); CHECK_EQ(a.lastLine, b.lastLine);
    CHECK_EQ(a.directive.has_value(), b.directive.has_value());
    if (a.directive && b.directive) CHECK_EQ(a.directive->name, b.directive->name);
    const auto tokens = views.value().tokensFor(a);
    CHECK_EQ(tokens.size(), b.tokens.size());
    if (tokens.size() != b.tokens.size()) continue;
    for (std::size_t j = 0; j < tokens.size(); ++j) {
      CHECK_EQ(tokens[j].text, b.tokens[j].text);
      CHECK_EQ(tokens[j].line, b.tokens[j].line);
    }
  }
}
const std::vector<std::string>& corpus() {
  static const std::vector<std::string> values = {
    "", " \t\r\n", "int x;\n", "int x;", "// # 1 invalid\nint x;\n",
    "/*\n# 1 invalid\n*/ int x;\n", "\xef\xbb\xbfint x;\n",
    "# 1 \"user\"\nint x;\n", "# 1 \"alias\"\nint x;\n",
    "#line 1 \"user\"\nint x;\n", "#line 1\nint x;\n",
    "# 0 \"user\" 1 2 4\r\nint x;\r\n", "# 1 \"user\" 3\nint x;\n",
    "# 1 \"user\" 3\n# 9\nint x;\n", "# 1 \"alias\" 3\n# 9\nint x;\n",
    "# 1 \"user\" 3\n# 9 \"alias\"\nint x;\n", "# 9\nint x;\n",
    "# 18446744073709551615 \"user\"\nx\ny\n", // size_t wraps just as in the owning parser.
    "# 2 \"a\\\\b\\\"c\\141\\000\" 4\nint x;\n",
    "# 1 \"user\"\n#pragma once\nint x;\n", "#pragma\n", "#pragma once",
    "#pragma one /*\n# 2 \"fake\"\n*/ two\n",
    "#pragma R\"tag(\n# 99 \"fake\"\n)tag\"\n",
    "R\"(\n# 99 \"fake\"\n%: invalid\n)\";\nint x;\n",
    "u8R\"tag(\r\n# 99 \"fake\"\r\n)tag\";\r\n",
    "R\"(a\\\nb)\";\n", "R\"(a\\ \r\nb)\";\n",
    "R\"tag(a)ta\\\ng\" b)tag\";\n", "R\"(unterminated\n# 1 broken\n",
    "R\"bad delimiter(\n# 1 broken\n", "\"unterminated\n# 1 \"user\"\nx\n",
    "#pragma one \\\n two\n", "# 1 \\\n\"user\"\nx\n", "#\\\nline 1 \"user\"\nx\n",
    "\\\n", "\\ \r\n", "x\\\ny;\n", "x\\\n", "x\\\r\ny;\r\n",
    "# 1\n", "# 1 \"user\"\n", "#\n", "#define X 1\n", "#include <a//b>\n",
    "#line\t2 \"user\"\nx\n", "/* comment */ # 1 \"user\"\nx\n",
    "\xef\xbb\xbf# 1 \"user\"\nx\n", "# 1 nope\n", "# 1 \"unterminated\n",
    "# 1 \"escape\\", "# 1 \"bad\\q\"\n", "# 1 \"user\" 13\n",
    "# 1 \"user\" 8\n", "# 99999999999999999999999999 \"user\"\n",
    "%: pragma once\n", "#define X 1\n# 1 nope\n", "# 1 nope\n%: error\n",
    "x %: y;\n", "__has_include(<a//b>) <::X> 0x1p+2 1'000 u8\"x\" 'x'\n",
    "#pragma one\n# 1 \"user\"\ntwo\n", "#pragma one two\n",
    std::string("x\0y;\n", 5), "x\r y\v z\f;\n"
  };
  return values;
}
} // namespace

TEST(validate_preprocess_differential_adversarial) {
  for (const auto& a : corpus()) {
    differentialScan(a);
    for (const auto& b : corpus()) differential(a, b);
  }
  // Known diagnostics check the oracle itself and the precedence of scanner,
  // marker and unexpected-directive errors.
  CHECK_EQ(comparePreprocessed("#define X 1\n# 1 nope\n", "").error().message,
           "missing preprocessor file name");
  CHECK_EQ(comparePreprocessed("# 1 nope\n%: error\n", "").error().message,
           "2: digraph %: directive introducer is unsupported");
  CHECK_EQ(comparePreprocessed("# 1 \"user\"\nx\n", "# 1 \"user\"\ny\n").error().message,
           "preprocess difference at token 0: left x at user:1; right y at user:1");
}

TEST(validate_preprocess_differential_randomized) {
  std::mt19937 rng(0xdec3026);
  for (unsigned iteration = 0; iteration < 1200; ++iteration) {
    std::string a;
    const auto count = 1 + rng() % 12;
    for (unsigned i = 0; i < count; ++i) a += corpus()[rng() % corpus().size()];
    auto b = a;
    switch (iteration % 6) {
      case 0: break;
      case 1: b.insert(rng() % (b.size() + 1), "extra"); break;
      case 2: b.resize(rng() % (b.size() + 1)); break;
      case 3: b.insert(rng() % (b.size() + 1), corpus()[rng() % corpus().size()]); break;
      case 4: {
        const std::string_view edits = "#\\\n\r\"() /0";
        if (!b.empty()) b[rng() % b.size()] = edits[rng() % edits.size()];
        break;
      }
      case 5: b += "\n# 7 \"other\" 3\n#pragma tail\nx;\n"; break;
    }
    differentialScan(a); differentialScan(b);
    differential(a, b);
  }
  // Keep a separate all-valid generator so errors in an early fragment do not
  // hide changes to tokens and locations near the end of the stream.
  for (unsigned iteration = 0; iteration < 400; ++iteration) {
    std::string a;
    for (unsigned i = 0, count = 1 + rng() % 30; i < count; ++i) {
      a += "# " + std::to_string(rng() % 1000) + " \"" + (rng() % 2 ? "user" : "alias") + "\"";
      a += rng() % 3 ? "\n" : " 3\n";
      if (rng() % 2) a += "#line " + std::to_string(rng() % 1000) + '\n';
      switch (rng() % 4) {
        case 0: a += "template<class T> struct X { T a[2]; };\n"; break;
        case 1: a += "\n#pragma GCC visibility push(default)\n\n"; break;
        case 2: a += "const char* p = R\"tag(\n# 77 \"fake\"\n)tag\";\n"; break;
        case 3: a += "/*\n# 5 invalid\n*/ int n = 0x1p+2;\n"; break;
      }
    }
    CHECK(parsePreprocessed(a).ok());
    auto b = a;
    if (iteration % 3 == 0) b.insert(rng() % (b.size() + 1), "changed");
    else if (iteration % 3 == 1) b.resize(rng() % (b.size() + 1));
    differentialScan(a); differentialScan(b); differential(a, b);
  }
}

TEST(validate_preprocess_differential_header_shaped) {
  // Many file names force interning rehashes; long names and raw literals also
  // exercise non-SSO strings and joined logical/physical locations.
  std::string a;
  for (int i = 0; i < 180; ++i) {
    a += "# 1 \"/usr/include/c++/15/long_header_" + std::to_string(i) + ".h\" 1 3\n";
    a += "\n#pragma GCC visibility push(default)\nnamespace std { template<class T> struct X { T value; }; }\n";
    a += "const char* s = R\"tag(\n# 900 \"fake-marker\"\n)tag\";\n";
    a += "#pragma GCC visibility pop\n# 7 \"user\" 2\nint x;\n";
  }
  CHECK(detail::scanDirectiveViews(a).ok()); // This fixture must exercise the fast scan.
  differentialScan(a);
  differential(a, a + " ");
  for (const auto pos : {std::size_t(0), a.size() / 4, a.size() / 2, a.size() - 1, a.size()}) {
    for (const auto* addition : {" token ", "\n# 99 \"other\"\n", "\n#pragma extra\n", "\n# 1 nope\n"}) {
      auto b = a; b.insert(pos, addition); differential(a, b);
    }
    differential(a, std::string_view(a).substr(0, pos));
  }
}

TEST(validate_preprocess_mapper_call_order_and_exceptions) {
  for (const auto& a : {std::string("# 1 \"user\"\n\nx\n# 3 \"system\" 3\ny\n# 9\nz\n# 1 \"alias\"\nx\n"),
                        std::string("x\\\ny\n"), std::string("R\"(a\r\nb)\";\n"),
                        std::string("#define X 1\n\nx\n"), std::string("x\n# 1 nope\n"), std::string("%: error\n")}) {
    for (const auto& b : corpus()) {
      for (const bool throws : {false, true}) {
        std::vector<std::string> actualCalls, expectedCalls;
        auto run = [&](bool fast, std::vector<std::string>& calls) -> Result<bool> {
          auto map = [&, sequence = 0u](std::string_view name) mutable {
            calls.push_back(std::string(name));
            const auto ordinal = sequence++;
            if (throws && ordinal == 2) throw std::runtime_error("mapper exception");
            return std::string(name) + std::to_string(ordinal);
          };
          try { return fast ? comparePreprocessed(a, b, map) : testing::comparePreprocessedReference(a, b, map); }
          catch (const std::runtime_error& e) { return Error{e.what()}; }
        };
        const auto actual = run(true, actualCalls), expected = run(false, expectedCalls);
        sameOutcome(actual, expected); CHECK_EQ(actualCalls, expectedCalls);
      }
    }
  }
}
