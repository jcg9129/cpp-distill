// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/lex/scan.h"
#include <algorithm>
#include <array>
#include <string_view>
#include <type_traits>

namespace distill {
namespace {
// ASCII classes. distill never calls setlocale, so these equal the C-locale
// <cctype> functions they replace, without a library call per byte.
constexpr bool asciiDigit(unsigned char c) { return c >= '0' && c <= '9'; }
constexpr bool asciiAlpha(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
constexpr bool asciiSpace(unsigned char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool idStart(unsigned char c) { return asciiAlpha(c) || c == '_' || c >= 128; }
bool idRest(unsigned char c) { return idStart(c) || asciiDigit(c); }
// Longest first where prefixes overlap; built once instead of per punctuator.
using namespace std::string_view_literals;
constexpr std::array punctuators{"%:%:"sv, "<=>"sv, ">>="sv, "<<="sv, "->*"sv, "..."sv, "##"sv, "::"sv, ".*"sv, "->"sv,
  "++"sv, "--"sv, "<<"sv, ">>"sv, "<="sv, ">="sv, "=="sv, "!="sv, "&&"sv, "||"sv, "*="sv, "/="sv, "%="sv, "+="sv,
  "-="sv, "&="sv, "^="sv, "|="sv, "<:"sv, ":>"sv, "<%"sv, "%>"sv, "%:"sv};
std::size_t spliceEnd(std::string_view bytes, std::size_t i) {
  if (bytes[i] != '\\') return i;
  auto n = i + 1;
  while (n < bytes.size() && (bytes[n] == ' ' || bytes[n] == '\t' || bytes[n] == '\f' || bytes[n] == '\v')) ++n;
  if (n < bytes.size() && bytes[n] == '\r' && n + 1 < bytes.size() && bytes[n + 1] == '\n') ++n;
  return n < bytes.size() && bytes[n] == '\n' ? n + 1 : i;
}
template <bool Views>
using Scanned = std::conditional_t<Views, detail::ScanViews, ScanResult>;
// Vector-like access to a line's slice of the flat view-token buffer. Tokens
// arrive in source order; joining comments/raw literals only covers unscanned
// lines, so each logical line's tokens remain contiguous.
struct ViewTokens {
  std::vector<detail::TokenView>& all;
  detail::LogicalLineView& line;
  std::size_t size() const { return line.tokenCount; }
  const detail::TokenView& operator[](std::size_t i) const { return all[line.firstToken + i]; }
  const detail::TokenView& back() const { return (*this)[size() - 1]; }
  void push_back(detail::TokenView token) {
    if (!line.tokenCount) line.firstToken = all.size();
    all.push_back(token);
    ++line.tokenCount;
  }
};
template <bool Views>
Result<Scanned<Views>> scan(std::string_view bytes) {
  std::conditional_t<Views, std::string_view, std::string> s;
  std::vector<std::size_t> offsets, physical, owners;
  Scanned<Views> result;
  if constexpr (Views) {
    // The usual -E output needs no splicing. Keep its bytes in place and use
    // line intervals instead of three per-byte size_t arrays.
    for (auto i = bytes.find('\\'); i != bytes.npos; i = bytes.find('\\', i + 1))
      if (spliceEnd(bytes, i) != i) return Error{"view scan needs splicing"};
    s = bytes;
    std::size_t start = 0, line = 1;
    while (start < bytes.size()) {
      auto end = bytes.find('\n', start);
      end = end == bytes.npos ? bytes.size() : end + 1;
      result.lines.push_back({start, end, line, line, 0, 0, {}});
      start = end; ++line;
    }
  } else {
    std::size_t line = 1, start = 0, first = 1;
    for (std::size_t i = 0; i < bytes.size();) {
      const auto end = spliceEnd(bytes, i);
      if (end != i) { i = end; ++line; continue; }
      offsets.push_back(i); physical.push_back(line); owners.push_back(result.lines.size());
      s += bytes[i++];
      if (s.back() == '\n') {
        result.lines.push_back({start, i, first, line, {}, {}, {}});
        start = i; first = ++line;
      }
    }
    if (start < bytes.size()) result.lines.push_back({start, bytes.size(), first, bytes.back() == '\n' ? line - 1 : line, {}, {}, {}});
    // A file consisting only of a final splice still has a logical line.
    for (std::size_t i = 0; i < s.size(); ++i) result.lines[owners[i]].text += s[i];
  }
  std::size_t lineHint = 0;
  auto ownerAt = [&](std::size_t i) {
    if constexpr (Views) {
      // Queries follow the lexer cursor, except for joining multiline tokens.
      while (i >= result.lines[lineHint].end) ++lineHint;
      while (i < result.lines[lineHint].begin) --lineHint;
      return lineHint;
    } else return owners[i];
  };
  auto offsetAt = [&](std::size_t i) {
    if constexpr (Views) return i;
    else return offsets[i];
  };
  auto physicalAt = [&](std::size_t i) {
    if constexpr (Views) return ownerAt(i) + 1;
    else return physical[i];
  };
  auto tokensFor = [&](auto& l) -> decltype(auto) {
    if constexpr (Views) return ViewTokens{result.tokens, l};
    else return (l.tokens);
  };
  // Each phase-2 line initially owns itself. Comments and raw tokens join
  // covered lines before any following token is classified.
  std::vector<std::size_t> joined(result.lines.size());
  for (std::size_t i = 0; i < joined.size(); ++i) joined[i] = i;
  auto join = [&](std::size_t a, std::size_t b) {
    const auto owner = joined[ownerAt(a)];
    for (auto n = ownerAt(a) + 1; n <= ownerAt(b - 1); ++n) joined[n] = owner;
  };
  std::vector<bool> occupied(result.lines.size(), false), directiveStart(result.lines.size(), false);
  auto emit = [&](TokenKind kind, std::size_t a, std::size_t b, std::optional<std::string> spelling = {}) {
    const auto owner = joined[ownerAt(a)];
    auto&& tokens = tokensFor(result.lines[owner]);
    const auto text = std::string_view(s).substr(a, b - a);
    if (!occupied[owner] && text == "#") directiveStart[owner] = true;
    if constexpr (Views) {
      tokens.push_back({text, physicalAt(a)});
    } else {
      Token token{kind, spelling ? std::move(*spelling) : std::string(text), offsetAt(a), offsetAt(b - 1) + 1, physicalAt(a)};
      tokens.push_back(token);
      if (kind == TokenKind::identifier) result.identifiers.push_back(token);
    }
    occupied[owner] = true;
  };
  for (std::size_t i = 0; i < s.size();) {
    if (i == 0 && s.starts_with("\xef\xbb\xbf"sv)) { i += 3; continue; }
    if (asciiSpace(static_cast<unsigned char>(s[i]))) { ++i; continue; }
    if (s.compare(i, 2, "//"sv) == 0) {
      const auto a = i;
      const auto end = s.find('\n', i + 2); i = end == s.npos ? s.size() : end;
      if constexpr (!Views) result.comments.push_back({offsetAt(a), i < offsets.size() ? offsetAt(i) : bytes.size()});
      continue;
    }
    if (s.compare(i, 2, "/*"sv) == 0) {
      const auto a = i;
      const auto end = s.find("*/", i + 2); i = end == s.npos ? s.size() : end + 2;
      if constexpr (!Views) result.comments.push_back({offsetAt(a), offsetAt(i - 1) + 1});
      join(a, i); continue;
    }
    const auto a = i;
    const auto owner = joined[ownerAt(i)];
    auto&& tokens = tokensFor(result.lines[owner]);
    if (!occupied[owner] && s.compare(i, 2, "%:"sv) == 0)
      return Error{std::to_string(physicalAt(i)) + ": digraph %: directive introducer is unsupported"};
    // Header names are single pp-tokens: comment/escape syntax has no meaning inside.
    const bool includeOperand = tokens.size() == 2 && tokens[0].text == "#" && tokens[1].text == "include";
    const bool hasOperand = tokens.size() >= 2 && tokens.back().text == "(" &&
        (tokens[tokens.size() - 2].text == "__has_include" || tokens[tokens.size() - 2].text == "__has_include_next");
    if ((includeOperand || hasOperand) && (s[i] == '<' || s[i] == '"')) {
      const char end = s[i] == '<' ? '>' : '"';
      ++i;
      while (i < s.size() && s[i] != '\n' && s[i] != end) ++i;
      if (i < s.size() && s[i] == end) { emit(TokenKind::header, a, ++i); continue; }
      i = a; // Malformed operand: tokenize leniently; the inliner will reject it.
    }
    std::size_t prefix = 0;
    bool raw = false, literal = false;
    for (std::string_view p : {"u8R\"", "LR\"", "uR\"", "UR\"", "R\"", "u8\"", "u8'", "L\"", "L'", "u\"", "u'", "U\"", "U'", "\"", "'"}) {
      if (s[i] == p.front() && s.compare(i, p.size(), p) == 0) { prefix = p.size(); raw = p.find('R') != p.npos; literal = true; break; }
    }
    if (literal) {
      std::optional<std::string> spelling;
      if (raw) {
        const auto open = s.find('(', i + prefix);
        if (open != s.npos && open - i - prefix <= 16 &&
            s.substr(i + prefix, open - i - prefix).find_first_of(" \t\r\n\\)") == s.npos) {
          const auto close = ")" + std::string(s.substr(i + prefix, open - i - prefix)) + "\"";
          // Raw-string contents revert phase-2 splicing. A close delimiter
          // synthesized by a splice inside the body must not terminate it.
          const auto end = bytes.find(close, offsetAt(open) + 1);
          const auto rawEnd = end == bytes.npos ? bytes.size() : end + close.size();
          if constexpr (Views) {
            // With no splices, raw spelling is already a view unless phase 1
            // would normalize CRLF inside its body.
            if (bytes.substr(offsetAt(open) + 1, rawEnd - offsetAt(open) - 1).find("\r\n") != bytes.npos)
              return Error{"view scan needs raw newline normalization"};
            i = rawEnd;
          } else {
            i = static_cast<std::size_t>(std::lower_bound(offsets.begin(), offsets.end(), rawEnd) - offsets.begin());
            spelling = s.substr(a, open + 1 - a);
            for (auto pos = offsetAt(open) + 1; pos < rawEnd;) {
              const auto end = spliceEnd(bytes, pos);
              if (end != pos) {
                // GCC restores whitespace splices in raw contents as a backslash,
                // one space, and a newline, regardless of whitespace kind.
                *spelling += '\\';
                const auto newline = end >= 2 && bytes[end - 2] == '\r' ? end - 2 : end - 1;
                if (newline != pos + 1) *spelling += ' ';
                *spelling += '\n';
                pos = end;
              } else {
                // Phase 1 newline normalization is not reverted by raw strings.
                if (bytes[pos] == '\r' && pos + 1 < rawEnd && bytes[pos + 1] == '\n') ++pos;
                *spelling += bytes[pos++];
              }
            }
          }
        } else { i += prefix; while (i < s.size() && s[i] != '\n') ++i; }
      } else {
        const char quote = s[i + prefix - 1]; i += prefix;
        while (i < s.size() && s[i] != '\n') {
          if (s[i] == quote) { ++i; break; }
          if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] != '\n') i += 2;
          else ++i;
        }
      }
      join(a, i);
      emit(TokenKind::literal, a, i, std::move(spelling)); continue;
    }
    if (idStart(static_cast<unsigned char>(s[i]))) {
      while (++i < s.size() && idRest(static_cast<unsigned char>(s[i]))) {}
      emit(TokenKind::identifier, a, i); continue;
    }
    if (asciiDigit(static_cast<unsigned char>(s[i])) || (s[i] == '.' && i + 1 < s.size() && asciiDigit(static_cast<unsigned char>(s[i + 1])))) {
      ++i;
      while (i < s.size()) {
        if (idRest(static_cast<unsigned char>(s[i])) || s[i] == '.') { ++i; continue; }
        if (s[i] == '\'' && i + 1 < s.size() && idRest(static_cast<unsigned char>(s[i + 1]))) { i += 2; continue; }
        if ((s[i] == '+' || s[i] == '-') && (s[i - 1] == 'e' || s[i - 1] == 'E' || s[i - 1] == 'p' || s[i - 1] == 'P')) { ++i; continue; }
        break;
      }
      emit(TokenKind::number, a, i); continue;
    }
    std::size_t width = 1;
    for (const std::string_view p : punctuators) {
      if (s[i] == p.front() && s.compare(i, p.size(), p) == 0) { width = p.size(); break; }
    }
    // [lex.pptoken]'s <:: exception (e.g. vector<::X>).
    if (s.compare(i, 3, "<::"sv) == 0 && (i + 3 == s.size() || (s[i + 3] != ':' && s[i + 3] != '>'))) width = 1;
    i += width;
    emit(TokenKind::punctuation, a, i);
  }
  // Phase 3 replaces a whole block comment with a space. Its newlines,
  // like those inside a raw token, cannot terminate a directive.
  auto lines = std::move(result.lines);
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const auto owner = i;
    const bool directive = directiveStart[i];
    auto l = std::move(lines[i]);
    while (i + 1 < lines.size() && joined[i + 1] == owner) {
      auto& next = lines[++i];
      l.end = next.end; l.lastLine = next.lastLine;
      if constexpr (!Views) l.text += next.text;
    }
    if (directive) {
      auto&& t = tokensFor(l);
      if constexpr (Views) l.directive = detail::DirectiveView{t.size() > 1 ? t[1].text : ""};
      else {
        l.directive = Directive{t.size() > 1 ? t[1].text : "", {}, t[0].begin, l.end};
        if (t.size() > 2) l.directive->tokens.assign(t.begin() + 2, t.end());
      }
    }
    result.lines.push_back(std::move(l));
  }
  return result;
}
} // namespace
Result<ScanResult> scanDirectives(std::string_view bytes) {
  try { return scan<false>(bytes); }
  catch (const std::exception& e) { return Error{std::string("scanner: ") + e.what()}; }
}
Result<detail::ScanViews> detail::scanDirectiveViews(std::string_view bytes) {
  try { return scan<true>(bytes); }
  catch (const std::exception& e) { return Error{std::string("scanner: ") + e.what()}; }
}
} // namespace distill
