// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/validate/preprocess.h"
#include "core/lex/scan.h"
#include "core/path.h"
#include <charconv>
#include <set>
#include <unordered_set>

namespace distill {
Result<bool> parseLineMarker(std::string_view s, SourceLocation& at, bool* system, bool* named) {
  auto spaces = [&] { while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1); };
  spaces();
  if (!s.starts_with('#')) return false;
  s.remove_prefix(1); spaces();
  if (s.starts_with("line ")) { s.remove_prefix(5); spaces(); }
  if (s.empty() || s.front() < '0' || s.front() > '9') return false;
  std::size_t line = 0;
  auto n = std::from_chars(s.data(), s.data() + s.size(), line);
  if (n.ec != std::errc{}) return Error{"invalid preprocessor line number"};
  s.remove_prefix(n.ptr - s.data()); spaces();
  if (s.empty()) {
    at.line = line;
    if (named) *named = false;
    return true;
  }
  if (!s.starts_with('"')) return Error{"missing preprocessor file name"};
  s.remove_prefix(1); std::string name;
  bool closed = false;
  while (!s.empty()) {
    char c = s.front(); s.remove_prefix(1);
    if (c == '"') { closed = true; break; }
    if (c == '\\') {
      if (s.empty()) return Error{"incomplete file name escape"};
      c = s.front(); s.remove_prefix(1);
      if (c >= '0' && c <= '7') {
        unsigned value = c - '0';
        for (int i = 0; i < 2 && !s.empty() && s.front() >= '0' && s.front() <= '7'; ++i) {
          value = value * 8 + s.front() - '0'; s.remove_prefix(1);
        }
        c = static_cast<char>(value);
      } else if (c != '\\' && c != '"') return Error{"unsupported file name escape"};
    }
    name += c;
  }
  if (!closed) return Error{"unterminated preprocessor file name"};
  spaces();
  bool isSystem = false;
  while (!s.empty()) {
    if (s.front() < '1' || s.front() > '4') return Error{"invalid preprocessor marker flag"};
    isSystem |= s.front() == '3';
    s.remove_prefix(1);
    if (!s.empty() && s.front() != ' ' && s.front() != '\t' && s.front() != '\r') return Error{"invalid marker flag boundary"};
    spaces();
  }
  at = {std::move(name), line};
  if (system) *system = isSystem;
  if (named) *named = true;
  return true;
}
void PresumedFile::directive(std::string_view name) {
  if (name != "define" && name != "undef" && name != "pragma") file.reset();
}
std::string PresumedFile::marker(const SourceLocation& at) {
  auto text = "#line " + std::to_string(at.line);
  if (file != at.file) {
    text += " \"";
    for (char c : at.file) { if (c == '\\' || c == '"') text += '\\'; text += c; }
    text += '"';
    file = at.file;
  }
  return text + '\n';
}
Result<bool> PresumedFile::parse(std::string_view line, SourceLocation& at) {
  bool named = false;
  auto parsed = parseLineMarker(line, at, nullptr, &named);
  if (!parsed.ok() || !parsed.value()) return parsed;
  if (!named) {
    if (!file) return Error{"short line marker without a preceding marker in its segment"};
    at.file = *file;
  }
  file = at.file;
  return true;
}
Result<std::vector<PreprocessedToken>> parsePreprocessed(std::string_view output, FileMapper map) {
  // Scan before interpreting markers: a marker-shaped line in a raw literal is text.
  std::set<std::size_t> directives;
  auto scanned = scanDirectives(output);
  if (!scanned.ok()) return scanned.error();
  for (const auto& l : scanned.value().lines) if (l.directive) directives.insert(l.firstLine);
  // Reuse this scan instead of constructing and scanning a second full buffer.
  // Identifier duplicates are unnecessary for preprocess comparison.
  scanned.value().identifiers.clear();
  std::set<std::size_t> markers;
  std::vector<SourceLocation> locations;
  SourceLocation at{"<initial>", 1};
  bool system = false;
  std::size_t physical = 1;
  for (std::size_t begin = 0; begin < output.size(); ++physical) {
    auto end = output.find('\n', begin);
    if (end == output.npos) end = output.size();
    auto line = output.substr(begin, end - begin);
    bool marker = false;
    if (directives.contains(physical)) {
      auto parsed = parseLineMarker(line, at, &system);
      if (!parsed.ok()) return parsed.error();
      marker = parsed.value();
    }
    if (!marker) locations.push_back({map && !system ? map(at.file) : at.file, at.line++});
    else { locations.push_back({"<marker>", 0}); markers.insert(physical); }
    begin = end + (end < output.size());
  }
  std::vector<PreprocessedToken> result;
  for (auto& l : scanned.value().lines) {
    if (markers.contains(l.firstLine)) continue;
    if (l.directive && l.directive->name != "pragma") return Error{"unexpected directive in -E output: #" + l.directive->name};
    const bool pragma = l.directive.has_value();
    if (pragma) result.push_back({"<pragma-start>", locations.at(l.firstLine - 1), true});
    for (auto& t : l.tokens) result.push_back({std::move(t.text), locations.at(t.line - 1), false});
    if (pragma) result.push_back({"<pragma-end>", locations.at(l.lastLine - 1), true});
  }
  return result;
}
namespace {
struct LocationView {
  std::string_view file;
  std::size_t line;
  bool operator==(const LocationView&) const = default;
};
struct ComparedTokenView {
  std::string_view text;
  LocationView location;
  bool pragmaBoundary;
};
struct ComparisonTokens {
  // unordered_set nodes keep their addresses on rehash and move. All file
  // views remain valid when this result is moved into Result's storage.
  std::unordered_set<std::string> files;
  std::vector<LocationView> locations;
  struct Token { std::string_view text; std::size_t location; bool pragmaBoundary; };
  std::vector<Token> tokens;
  std::optional<std::vector<PreprocessedToken>> owning;
  std::size_t size() const { return owning ? owning->size() : tokens.size(); }
  ComparedTokenView operator[](std::size_t i) const {
    if (owning) {
      const auto& t = (*owning)[i];
      return {t.text, {t.location.file, t.location.line}, t.pragmaBoundary};
    }
    const auto& t = tokens[i];
    return {t.text, locations.at(t.location), t.pragmaBoundary};
  }
  std::string_view intern(std::string name) { return *files.insert(std::move(name)).first; }
};
Result<ComparisonTokens> parseForComparison(std::string_view output, FileMapper map) {
  auto scanned = detail::scanDirectiveViews(output);
  if (!scanned.ok()) {
    // Splices, normalized raw strings and scanner errors keep the owning path.
    // Fall back before invoking map: even stateful mappers run once per line,
    // in the same left-then-right order as parsePreprocessed.
    auto parsed = parsePreprocessed(output, std::move(map));
    if (!parsed.ok()) return parsed.error();
    ComparisonTokens result;
    result.owning = std::move(parsed.value());
    return result;
  }
  ComparisonTokens result;
  const auto& lines = scanned.value().lines;
  const auto lineCount = lines.empty() ? 0 : lines.back().lastLine;
  std::vector<bool> directives(lineCount, false), markers(lineCount, false);
  std::size_t tokenCount = 0;
  for (const auto& l : lines) {
    directives[l.firstLine - 1] = l.directive.has_value();
    tokenCount += l.tokenCount + (l.directive ? 2 : 0);
  }
  result.locations.reserve(lineCount);
  SourceLocation at{"<initial>", 1};
  auto file = result.intern(at.file);
  std::string_view lastMapped;
  bool system = false;
  std::size_t physical = 0;
  // Interpret every physical marker before rejecting ordinary directives, as
  // in the owning parser: marker errors take precedence over directive errors.
  for (std::size_t begin = 0; begin < output.size(); ++physical) {
    auto end = output.find('\n', begin);
    if (end == output.npos) end = output.size();
    bool marker = false;
    if (directives[physical]) {
      auto parsed = parseLineMarker(output.substr(begin, end - begin), at, &system);
      if (!parsed.ok()) return parsed.error();
      marker = parsed.value();
    }
    if (marker) {
      file = result.intern(at.file);
      result.locations.push_back({"<marker>", 0});
      markers[physical] = true;
    } else {
      auto mapped = file;
      if (map && !system) {
        auto name = map(at.file);
        if (name != lastMapped) lastMapped = result.intern(std::move(name));
        mapped = lastMapped;
      }
      result.locations.push_back({mapped, at.line++});
    }
    begin = end + (end < output.size());
  }
  result.tokens.reserve(tokenCount);
  for (const auto& l : lines) {
    if (markers[l.firstLine - 1]) continue;
    if (l.directive && l.directive->name != "pragma")
      return Error{"unexpected directive in -E output: #" + std::string(l.directive->name)};
    const bool pragma = l.directive.has_value();
    if (pragma) result.tokens.push_back({"<pragma-start>", l.firstLine - 1, true});
    for (const auto& t : scanned.value().tokensFor(l)) result.tokens.push_back({t.text, t.line - 1, false});
    if (pragma) result.tokens.push_back({"<pragma-end>", l.lastLine - 1, true});
  }
  return result;
}
bool equalTokens(const ComparedTokenView& a, const ComparedTokenView& b, bool unmarked) {
  return a.text == b.text && a.pragmaBoundary == b.pragmaBoundary &&
      (unmarked ? a.location.file != b.location.file || a.location.line == b.location.line
                : a.location == b.location);
}
Result<bool> compareParsed(const Result<ComparisonTokens>& a, const Result<ComparisonTokens>& b, bool unmarked) {
  if (!a.ok()) return a.error();
  if (!b.ok()) return b.error();
  std::size_t i = 0;
  while (i < a.value().size() && i < b.value().size() && equalTokens(a.value()[i], b.value()[i], unmarked)) ++i;
  if (i == a.value().size() && i == b.value().size()) return true;
  auto show = [i](const auto& ts) {
    if (i == ts.size()) return std::string("<end>");
    const auto& t = ts[i]; return std::string(t.text) + " at " + std::string(t.location.file) + ":" + std::to_string(t.location.line);
  };
  if (unmarked)
    return Error{"unmarked preprocess difference at token " + std::to_string(i) + ": marked " + show(a.value()) + "; unmarked " + show(b.value())};
  return Error{"preprocess difference at token " + std::to_string(i) + ": left " + show(a.value()) + "; right " + show(b.value())};
}
} // namespace
Result<bool> comparePreprocessed(std::string_view left, std::string_view right, FileMapper map) {
  auto a = parseForComparison(left, map), b = parseForComparison(right, map);
  return compareParsed(a, b, false);
}
Result<bool> compareUnmarkedPreprocessed(std::string_view marked, std::string_view unmarked) {
  auto a = parseForComparison(marked, {}), b = parseForComparison(unmarked, {});
  return compareParsed(a, b, true);
}
FileMapper originalFileMapper(const InlineResult& raw) {
  std::map<std::string, std::string, std::less<>> names;
  std::map<FileIdentity, std::string> representatives;
  for (const auto& f : raw.userFiles) {
    const auto id = representatives.try_emplace(f.identity, f.fileName).first->second;
    names[f.fileName] = id;
    names[pathToUtf8(f.path)] = id;
  }
  return [names = std::move(names)](std::string_view name) {
    auto found = names.find(name);
    return found == names.end() ? std::string(name) : found->second;
  };
}
} // namespace distill
