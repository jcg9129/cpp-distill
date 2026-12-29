// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/native_gate.h"
#include "core/validate/preprocess.h"
#include "core/temporary.h"
#include "core/path.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace distill {
namespace {
using Names = std::map<std::string,std::string,std::less<>>;
std::string where(const SourceLocation& at) { return at.file + ':' + std::to_string(at.line); }
bool native(const Arg& a) {
  return (a.option == "-march=" || a.option == "-mtune=" || a.option == "-mcpu=") && a.value == "native";
}
std::string headerPath(std::string_view spelling) {
  const auto path = pathFromUtf8(spelling).lexically_normal().generic_u8string();
  return {path.begin(),path.end()};
}
std::string baseName(std::string_view spelling) {
  const auto path = headerPath(spelling);
  const auto slash = path.rfind('/');
  return slash == path.npos ? path : path.substr(slash + 1);
}
bool optRandom(std::string_view spelling) {
  const auto path = headerPath(spelling);
  return path == "bits/opt_random.h" || path.ends_with("/bits/opt_random.h");
}
bool randomHeader(std::string_view spelling) { return headerPath(spelling).ends_with("/random"); }
bool fpFast(std::string_view spelling) { return headerPath(spelling).ends_with("/bits/fp-fast.h"); }
bool excluded(std::string_view spelling) {
  const auto path = headerPath(spelling);
  return path == "experimental/simd" || path.ends_with("/experimental/simd") ||
    ((path.starts_with("experimental/bits/simd") || path.find("/experimental/bits/simd") != path.npos) && path.ends_with(".h"));
}
// glibc bits/fp-fast.h defines these from __FP_FAST_FMA{,F,L}. They are
// CPU-derived names: forbidden in user code, consulted by no system header.
constexpr std::array<std::string_view,3> derivedNames{"FP_FAST_FMA","FP_FAST_FMAF","FP_FAST_FMAL"};
bool targetAttribute(std::string_view t) {
  for (const auto* name : {"target", "__target__", "target_clones", "__target_clones__", "optimize", "__optimize__"})
    if (t == name) return true;
  return false;
}
bool alignedAttribute(std::string_view t) { return t == "aligned" || t == "__aligned__"; }
// Only inside attribute specifiers: mode(V8SI) makes a vector type and bare
// aligned means __BIGGEST_ALIGNMENT__; aligned(N) is CPU-independent.
bool forbiddenAttribute(std::string_view t) {
  return targetAttribute(t) || alignedAttribute(t) || t == "mode" || t == "__mode__" ||
    t == "vector_size" || t == "__vector_size__";
}
std::string forbidden(const Token& token, const Names& names) {
  const auto& t = token.text;
  if (token.kind == TokenKind::identifier) {
    if (std::find(derivedNames.begin(),derivedNames.end(),t) != derivedNames.end()) return "native-derived identifier " + t;
    if (names.contains(t)) return "native-model identifier " + t;
    // Intrinsic headers reached only through the SSE3 <random> branch declare
    // these reserved names (audited for GCC 13.2/15.2 pmmintrin.h, emmintrin.h,
    // xmmintrin.h, mmintrin.h, mwaitintrin.h and mm_malloc.h).
    if (t.starts_with("_mm") || t.starts_with("_m_") || t.starts_with("__mmask") || t.starts_with("_MM_") ||
        t.starts_with("_CMP_") || t.starts_with("__DISABLE_") || t.ends_with("INTRIN_H_INCLUDED") ||
        t == "__x86_double_u" || t == "__x86_float_u" ||
        ((t.starts_with("__m") || t.starts_with("__v")) && t.size() > 3 && std::isdigit(static_cast<unsigned char>(t[3]))))
      return "target intrinsic/type " + t;
    if (t.starts_with("__builtin_ia32_") || t.starts_with("__builtin_cpu_")) return "CPU builtin " + t;
    // 16-byte lock-freedom may follow CX16.
    for (const auto* name : {"__has_builtin", "asm", "__asm", "__asm__", "__atomic_always_lock_free", "__atomic_is_lock_free",
        "_Float16", "__bf16", "__float128", "_Float128", "__fp16", "__float80", "__generate"})
      if (t == name) return "forbidden construct " + t;
  }
  if (token.kind == TokenKind::number) {
    auto s = t;
    std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (s.ends_with("f16") || s.ends_with("bf16") ||
        ((s.ends_with('q') || s.ends_with('w')) &&
         (s.find('.') != s.npos || s.find('p') != s.npos || (!s.starts_with("0x") && s.find('e') != s.npos))))
      return "extended float literal " + t;
  }
  return {};
}
struct Finding { std::size_t index; std::string why; };
std::string_view spelling(const std::vector<Token>& ts, std::size_t i) {
  if (i >= ts.size()) return {};
  const auto& t = ts[i].text;
  return t == "<:" ? "[" : t == ":>" ? "]" : std::string_view(t);
}
// Attribute names count only inside __attribute__((...)), __attribute((...)),
// __declspec(...) and [[...]] (with or without gnu::/__gnu__:: or using gnu:).
std::optional<Finding> attributeViolation(const std::vector<Token>& ts) {
  auto check = [&](std::size_t i) -> std::optional<Finding> {
    if (ts[i].kind != TokenKind::identifier || !forbiddenAttribute(ts[i].text)) return {};
    if (!alignedAttribute(ts[i].text)) return Finding{i,"forbidden attribute " + ts[i].text};
    // aligned() also means __BIGGEST_ALIGNMENT__.
    if (spelling(ts,i + 1) == "(" && spelling(ts,i + 2) != ")") return {};
    return Finding{i,"bare " + ts[i].text + " attribute"};
  };
  for (std::size_t i = 0; i < ts.size(); ++i) {
    const auto t = spelling(ts,i);
    if ((t == "__attribute__" || t == "__attribute" || t == "__declspec") && spelling(ts,i + 1) == "(") {
      // GNU names are attribute-list elements inside both parentheses.
      const int names = t == "__declspec" ? 1 : 2;
      if (names == 2 && spelling(ts,i + 2) != "(") continue;
      int depth = names;
      for (auto j = i + 1 + names; j < ts.size() && depth > 0; ++j) {
        const auto u = spelling(ts,j);
        if (u == "(") ++depth;
        else if (u == ")") --depth;
        else if (depth == names) if (auto found = check(j)) return found;
      }
    } else if (t == "[" && spelling(ts,i + 1) == "[") {
      int depth = 0;
      for (auto j = i + 2; j < ts.size(); ++j) {
        const auto u = spelling(ts,j);
        if (depth == 0 && u == "]") break;
        if (u == "(" || u == "[" || u == "{") ++depth;
        else if (u == ")" || u == "]" || u == "}") --depth;
        else if (depth == 0 && spelling(ts,j + 1) != "::" && spelling(ts,j - 1) != "using")
          if (auto found = check(j)) return found;
      }
    }
  }
  return {};
}
// #pragma GCC target/optimize, also when reached through _Pragma.
std::optional<Finding> pragmaViolation(const std::vector<Token>& ts, bool directive) {
  for (std::size_t i = 0; i < ts.size(); ++i) {
    if (directive && ts[i].kind == TokenKind::identifier && targetAttribute(ts[i].text))
      return Finding{i,"GCC target/optimize pragma"};
    if (!directive && ts[i].text == "_Pragma" && spelling(ts,i + 1) == "(" && i + 2 < ts.size() &&
        (ts[i + 2].text.find("target") != std::string::npos || ts[i + 2].text.find("optimize") != std::string::npos))
      return Finding{i,"GCC target/optimize _Pragma"};
  }
  return {};
}
// Unqualified or ::-qualified abs/div; std::abs and member access are exempt.
std::optional<std::size_t> globalAbsDiv(const std::vector<Token>& ts) {
  for (std::size_t i = 0; i < ts.size(); ++i) {
    if (ts[i].kind != TokenKind::identifier || (ts[i].text != "abs" && ts[i].text != "div")) continue;
    const auto previous = i ? spelling(ts,i - 1) : std::string_view{};
    if (previous == "." || previous == "->") continue;
    if (previous == "::" && i >= 2 && ts[i - 2].text == "std") continue;
    return i;
  }
  return {};
}
bool cpuBuiltin(std::string_view t) { return t.starts_with("__builtin_ia32_") || t.starts_with("__builtin_cpu_"); }
// Could a ## group of this definition (name, parameters, body) spell a
// native-model name or a CPU builtin? Parameter operands are unknown, so
// only literal first/last operands constrain the result.
std::string pasteRisk(const std::vector<Token>& ts, const Names& names) {
  std::set<std::string,std::less<>> parameters{"__VA_ARGS__"};
  std::size_t body = 1;
  if (ts.size() > 1 && ts[1].text == "(" && ts[1].begin == ts[0].end) {
    for (body = 2; body < ts.size() && ts[body].text != ")"; ++body)
      if (ts[body].kind == TokenKind::identifier) parameters.insert(ts[body].text);
    ++body;
  }
  auto paste = [](std::string_view t) { return t == "##" || t == "%:%:"; };
  auto literal = [&](const Token& t) {
    return (t.kind == TokenKind::identifier && parameters.contains(t.text)) || t.text == ")" ? std::string{} : t.text;
  };
  for (auto i = body; i + 2 < ts.size(); ++i) {
    if (!paste(ts[i + 1].text)) continue;
    auto last = i + 2;
    while (last + 2 < ts.size() && paste(ts[last + 1].text)) last += 2;
    const auto prefix = literal(ts[i]), suffix = literal(ts[last]);
    auto spells = [&](std::string_view n) { return n.size() >= prefix.size() + suffix.size() && n.starts_with(prefix) && n.ends_with(suffix); };
    bool possible = std::any_of(names.begin(),names.end(),[&](const auto& n) { return spells(n.first); }) ||
      std::any_of(derivedNames.begin(),derivedNames.end(),spells);
    for (std::string_view builtin : {"__builtin_ia32_", "__builtin_cpu_"})
      possible = possible || builtin.starts_with(prefix) || std::string_view(prefix).starts_with(builtin);
    if (possible) {
      std::string group;
      for (auto j = i; j <= last; ++j) group += (j == i ? "" : " ") + ts[j].text;
      return "paste " + group;
    }
    i = last;
  }
  return {};
}
std::size_t spliceEnd(std::string_view bytes, std::size_t i) {
  if (bytes[i] != '\\') return i;
  auto n = i + 1;
  while (n < bytes.size() && (bytes[n] == ' ' || bytes[n] == '\t' || bytes[n] == '\f' || bytes[n] == '\v')) ++n;
  if (n < bytes.size() && bytes[n] == '\r' && n + 1 < bytes.size() && bytes[n + 1] == '\n') ++n;
  return n < bytes.size() && bytes[n] == '\n' ? n + 1 : i;
}
struct Spelled { std::string name; std::size_t line; };
// Maximal identifier-character runs after line splicing, comments and
// literals included: the lexer-independent layer of the system-header scan.
std::vector<Spelled> rawSpellings(std::string_view bytes, std::size_t firstLine, const Names& names) {
  std::vector<Spelled> out;
  std::string run; std::size_t line = firstLine, runLine = firstLine;
  auto flush = [&] {
    if (!run.empty() && (names.contains(run) || std::find(derivedNames.begin(),derivedNames.end(),run) != derivedNames.end()))
      out.push_back({run,runLine});
    run.clear();
  };
  for (std::size_t i = 0; i < bytes.size();) {
    if (const auto end = spliceEnd(bytes,i); end != i) { i = end; ++line; continue; }
    const auto c = static_cast<unsigned char>(bytes[i++]);
    if (std::isalnum(c) || c == '_' || c == '$' || c >= 128) { if (run.empty()) runLine = line; run += static_cast<char>(c); }
    else flush();
    if (c == '\n') ++line;
  }
  flush();
  return out;
}
std::string normalizedDirective(const Directive& d) {
  auto text = d.name;
  for (const auto& t : d.tokens) text += ' ' + t.text;
  return text;
}
}
std::string applyNativeGate(PruningModel& m, const Configuration& c, const Profile* judge, const PruneWorkerOptions& o) {
  if (std::none_of(c.command.args.begin(),c.command.args.end(),native)) return {};
  auto block = [&](std::string why) {
    const auto status = "native gate: blocked: " + why;
    std::erase(m.disabledReasons,"native gate: pending");
    m.disabledReasons.push_back(status); return status;
  };
  try {
    if (!judge) return block("judge profile unavailable");
    const auto& id = judge->compiler;
    const auto key = "gcc-" + std::to_string(id.major) + '.' + std::to_string(id.minor) + "-x86";
    const auto& files = embeddedProfileFiles();
    const auto model = nativeDependencies(id);
    const auto inventory = files.find("native/" + key + "-headers.txt");
    const bool auditedVersion = (id.major == 13 || id.major == 15) && id.minor == 2 && id.patch == 0;
    if (id.family != CompilerFamily::gcc || !auditedVersion || model.empty() || inventory == files.end())
      return block("compiler has no paired native model/header inventory (" + key + ')');
    if ((id.major == 13 && judge->triple != "x86_64-w64-mingw32") ||
        (id.major == 15 && judge->triple != "x86_64-linux-gnu") || judge->dialect.name != "c++23")
      return block("profile ABI/dialect outside header inventory");
    if (!judge->triple.starts_with("x86_64-") || !c.probe.triple.starts_with("x86_64-") ||
        !compatibleProfileTriple(judge->triple,c.probe.triple) || !c.probe.macros.contains("__x86_64__"))
      return block("TARGET_64BIT x86-64 judge/check target required");
    if (c.kind != "check" || c.probe.identity.family != id.family || c.probe.identity.major != id.major ||
        c.probe.identity.minor != id.minor || c.probe.identity.patch != id.patch || c.probe.dialect.name != judge->dialect.name)
      return block("matching judge check/snapshot compiler unavailable");
    if (c.command.responseFile || standardProvenanceEnvironment()) return block("opaque command or compiler search environment");
    for (const auto& a : c.command.args) {
      if (native(a) && a.option != "-mcpu=") continue;
      if (a.option == "-m64") continue;
      for (const auto& word : a.spelling)
        if (word.starts_with("-m") || word.starts_with("--param")) return block("out-of-scope target option " + word);
    }
    // Inventory revision 2: every positive site except the two SSE3 guards
    // is in excluded experimental SIMD. Installed line numbers differ from
    // upstream; constrain the installed file and ancestry instead.
    const bool inventoriedRandom = inventory->second.find("\n__SSE3__ unsafe - config/cpu/i486/opt/bits/opt_random.h:") != std::string::npos;
    auto scan = scanDirectives(m.text);
    if (!scan.ok()) return block("cannot scan flat source: " + scan.error().message);
    auto sourceLocation = [&](std::size_t line) {
      if (line && line <= m.lineMap.size() && m.lineMap[line-1]) return *m.lineMap[line-1];
      return SourceLocation{"flat.cpp",line};
    };
    std::map<std::string,SourceLocation,std::less<>> userNames;
    std::vector<Token> rawStream;
    for (const auto& l : scan.value().lines) {
      const auto at = sourceLocation(l.firstLine);
      if (l.directive && l.directive->name == "include") for (const auto& t : l.directive->tokens) {
        if (t.kind != TokenKind::header) return block("computed include at " + where(at));
        const auto h = t.text.substr(1,t.text.size()-2);
        if (excluded(h) || optRandom(h)) return block("excluded header " + h + " at " + where(at));
      }
      for (const auto& t : l.tokens) {
        const auto tokenAt = sourceLocation(t.line);
        if (t.kind == TokenKind::identifier) userNames.try_emplace(t.text,tokenAt);
        if (t.text == "##" || t.text == "%:%:") return block("user token-pasting (can hide preprocessing queries) at " + where(tokenAt));
        const auto why = forbidden(t,model);
        if (!why.empty()) return block(why + " at " + where(tokenAt));
      }
      if (l.directive) {
        const auto& ts = l.directive->tokens;
        if (l.directive->name == "pragma") if (const auto found = pragmaViolation(ts,true))
          return block(found->why + " at " + where(sourceLocation(ts[found->index].line)));
        // A definition is its own token sequence; uses are checked again
        // after expansion below.
        if (l.directive->name == "define") {
          if (auto found = attributeViolation(ts); found || (found = pragmaViolation(ts,false)))
            return block(found->why + " at " + where(sourceLocation(ts[found->index].line)));
        }
      } else rawStream.insert(rawStream.end(),l.tokens.begin(),l.tokens.end());
    }
    if (auto found = attributeViolation(rawStream); found || (found = pragmaViolation(rawStream,false)))
      return block(found->why + " at " + where(sourceLocation(rawStream[found->index].line)));
    TemporaryDirectory work(".distill-native-",o.temporaryRoot.empty() ? std::optional{c.command.cwd} : std::optional{o.temporaryRoot});
    const auto source = work.path / "flat.cpp";
    { std::ofstream f(source,std::ios::binary); f << m.text; f.close(); if (!f) return block("cannot write flat TU"); }
    std::set<std::string,std::less<>> userFiles;
    for (const auto& at : m.lineMap) if (at) userFiles.insert(at->file);
    // Resolve like the roots below: on Windows a rooted path without a drive
    // ("/judge/...") only compares with cwd-joined roots once joined too.
    // Relative paths stay unjoined and therefore untrusted.
    auto resolved = [&](const std::string& file) {
      auto raw = pathFromUtf8(file);
      if (raw.has_root_directory() && !raw.has_root_name()) raw = c.command.cwd.root_name() / raw;
      return raw.lexically_normal();
    };
    auto beneath = [&](const std::filesystem::path& path, const std::filesystem::path& root) {
      const auto relative = path.lexically_relative((c.command.cwd / root).lexically_normal());
      return !relative.empty() && *relative.begin() != ".." && !relative.is_absolute();
    };
    std::map<std::string,bool,std::less<>> systemFiles;
    auto systemFile = [&](const std::string& file) {
      if (const auto found = systemFiles.find(file); found != systemFiles.end()) return found->second;
      auto remember = [&](bool trusted) { systemFiles.emplace(file,trusted); return trusted; };
      const auto path = resolved(file);
      for (const auto& a : c.command.args) if ((a.option == "-I" || a.option == "-iquote" || a.option == "-isystem") && beneath(path,pathFromUtf8(a.value))) return remember(false);
      if (userFiles.contains(file)) return remember(false);
      // GCC-internal directories (stddef.h, float.h, intrinsics) are compiler
      // system headers too; intrinsic headers are confined to <random> below.
      for (const auto& d : c.probe.searchLists.directories) if (d.kind != IncludeKind::quote && beneath(path,d.path)) return remember(true);
      return remember(false);
    };
    auto gccInternalFile = [&](const std::string& file) {
      const auto path = resolved(file);
      return systemFile(file) && std::any_of(c.probe.searchLists.directories.begin(),c.probe.searchLists.directories.end(),
          [&](const auto& d) { return d.gccInternal && d.kind != IncludeKind::quote && beneath(path,d.path); });
    };
    // Every system file of either trace is read and scanned raw afterwards.
    std::set<std::string,std::less<>> traceSystemFiles;
    std::vector<std::pair<SourceLocation,std::string>> systemModelDefinitions;
    std::optional<SourceLocation> sse3StdlibWrapper;
    // Macros (with their closure) whose expansion may paste such a name.
    std::map<std::string,std::string,std::less<>> pasteRisks;
    // Macros (with their closure) whose replacement names a CPU builtin.
    std::map<std::string,std::string,std::less<>> builtinAliases;
    // -dU alone misses undefined operands and builtin queries. The raw scan
    // above rejects all model tokens and user paste operators, even in macros
    // and inactive branches; -dD additionally catches expanded user constructs
    // and macro chains whose query tokens disappear before output.
    for (bool trace : {true,false}) {
      ProcessSpec spec; spec.cwd = work.path; spec.argv = {pathToUtf8(c.command.compiler)};
      for (const auto& a : c.command.args) {
        if (a.classification == Class::input || a.classification == Class::controlled || a.classification == Class::libraries ||
            a.option == "-I" || a.option == "-iquote") continue;
        spec.argv.insert(spec.argv.end(),a.spelling.begin(),a.spelling.end());
      }
      spec.argv.insert(spec.argv.end(),{"-E",pathToUtf8(source)});
      spec.argv.push_back(trace ? "-dU" : "-dD");
      spec.timeout = o.timeout; spec.maxOutputBytes = o.maxOutputBytes;
      if (o.deadline) spec.timeout = std::min(spec.timeout,std::chrono::duration_cast<std::chrono::milliseconds>(*o.deadline-std::chrono::steady_clock::now()));
      if (spec.timeout.count() <= 0) return block("preprocessing deadline exceeded");
      auto run = o.runner(spec);
      if (!run.ok()) return block("judge preprocessing unavailable: " + run.error().message);
      const auto& r = run.value();
      if (r.exitCode || r.signal || r.timedOut || r.stdoutTruncated || r.stderrTruncated)
        return block("judge preprocessing failed or reached a limit: " + r.stderrText.substr(0,512));
      auto output = scanDirectives(r.stdoutText);
      if (!output.ok()) return block("invalid judge preprocessing output: " + output.error().message);
      SourceLocation at{"<initial>",1}; bool system = false, markerSeen = false, userSeen = false;
      bool optRandomSeen = false, sse3Observed = false;
      std::vector<std::string> window{at.file}; // Files active since the last text line.
      std::vector<std::string> parents;
      std::set<std::string,std::less<>> entered;
      std::map<std::string,std::set<std::string>,std::less<>> dependencies;
      std::map<std::string,std::string,std::less<>> dangerousMacros;
      std::vector<Token> expanded; std::vector<SourceLocation> expandedAt;
      for (const auto& l : output.value().lines) {
        if (l.directive) {
          auto markerText = std::string_view(l.text);
          while (markerText.ends_with('\n')) markerText.remove_suffix(1);
          auto next = at; auto marked = parseLineMarker(markerText,next,&system);
          if (!marked.ok()) return block("invalid judge line marker: " + marked.error().message);
          if (marked.value()) {
            std::istringstream marker(l.text); char hash; std::size_t line; std::string file; int flag;
            marker >> hash >> line >> std::quoted(file);
            bool entering = false;
            while (marker >> flag) {
              if (flag == 1) { parents.push_back(at.file); entering = true; }
              if (flag == 2) { if (parents.empty()) return block("unbalanced judge include trace"); parents.pop_back(); }
            }
            at = next; markerSeen = true; window.push_back(at.file);
            if (system && !at.file.starts_with('<') && !userFiles.contains(at.file)) traceSystemFiles.insert(at.file);
            if (excluded(at.file)) return block("excluded transitive header " + at.file);
            const auto randomParent = std::find_if(parents.begin(),parents.end(),[](const auto& p) { return randomHeader(p); });
            const bool underOptRandom = std::any_of(parents.begin(),parents.end(),[](const auto& p) { return optRandom(p); });
            if (optRandom(at.file) && randomParent == parents.end())
              return block("excluded transitive header " + at.file + " outside <random>");
            // Non-standard user includes are refused by pruning itself; this
            // also keeps every transitive intrinsic header on the audited path.
            if (baseName(at.file).ends_with("intrin.h") && !(underOptRandom && randomParent != parents.end()))
              return block("intrinsic header " + at.file + " outside the audited <random> SSE3 path");
            if (entering && optRandom(at.file)) optRandomSeen = true;
            if (entering && underOptRandom) {
              // Only the SSE3 branch includes these files: they add no model
              // consultation, only reserved intrinsic names (forbidden above)
              // and, if not included before, the libstdc++ <stdlib.h> wrapper.
              const auto name = baseName(at.file);
              const bool chain = (name == "pmmintrin.h" || name == "emmintrin.h" || name == "xmmintrin.h" ||
                  name == "mmintrin.h" || name == "mwaitintrin.h" || name == "mm_malloc.h") && gccInternalFile(at.file);
              const bool wrapper = randomParent != parents.end() &&
                  resolved(at.file) == (resolved(*randomParent).parent_path() / "stdlib.h").lexically_normal();
              if (name == "pmmintrin.h" && chain) sse3Observed = true;
              if (wrapper && !entered.contains(pathToUtf8(resolved(at.file)))) sse3StdlibWrapper = at;
              else if (!chain && !wrapper) return block("header " + at.file + " included only on the SSE3 <random> path");
            }
            if (entering) entered.insert(pathToUtf8(resolved(at.file)));
            continue;
          }
        }
        const bool trustedSystem = system && systemFile(at.file);
        if (!trustedSystem && !at.file.starts_with('<')) userSeen = true;
        if (!l.directive && !l.tokens.empty()) window.assign(1,at.file);
        if (trace && l.directive && (l.directive->name == "define" || l.directive->name == "undef")) {
          const auto& ts = l.directive->tokens;
          // With an undefined operand, -dU can report only the consulted
          // alias's definition. Its replacement tokens must be checked too,
          // even when a system header consumes the alias entirely in #if.
          for (std::size_t i = 0; i < ts.size(); ++i) if (const auto& t = ts[i]; t.kind == TokenKind::identifier &&
              (model.contains(t.text) || std::find(derivedNames.begin(),derivedNames.end(),t.text) != derivedNames.end())) {
            // GCC queues these records and prints them at the next text line
            // or #define (c-ppoutput.cc do_line_change/before_define), possibly
            // inside a header included next: opt_random.h:33's record lands in
            // pmmintrin.h. Accept the audited name itself (not an alias) when
            // its audited site was active since the last text line. The raw
            // scan below verifies these sites' complete spellings.
            const bool sse3 = i == 0 && inventoriedRandom && t.text == "__SSE3__" &&
              std::any_of(window.begin(),window.end(),[&](const auto& f) { return optRandom(f) && systemFile(f); });
            const bool fma = i == 0 && (t.text == "__FP_FAST_FMA" || t.text == "__FP_FAST_FMAF") &&
              std::any_of(window.begin(),window.end(),[&](const auto& f) { return fpFast(f) && systemFile(f); });
            if (!sse3 && !fma) return block("CPU consultation " + t.text + " at " + where(at));
          }
        } else if (!trace && l.directive && l.directive->name == "define") {
          const auto& ts = l.directive->tokens;
          if (ts.empty()) return block("invalid judge macro definition at " + where(at));
          const auto& name = ts.front().text;
          // Union every definition, including definitions later undefined or
          // redefined. A false positive is safe. Closure follows aliases and
          // function-like wrappers, without attempting macro expansion itself.
          for (std::size_t i = 1; i < ts.size(); ++i) {
            const auto& t = ts[i];
            if (t.kind == TokenKind::identifier) dependencies[name].insert(t.text);
            auto why = forbidden(t,model);
            if (t.text == "##" || t.text == "%:%:") why = "token-pasting";
            if (!why.empty()) dangerousMacros.try_emplace(name,why + " at " + where(at));
            if (trustedSystem && t.kind == TokenKind::identifier && model.contains(t.text))
              systemModelDefinitions.push_back({at,name + " expands to native-model name " + t.text});
          }
          if (auto found = attributeViolation(ts); found || (found = pragmaViolation(ts,false)))
            dangerousMacros.try_emplace(name,found->why + " at " + where(at));
          if (auto risk = pasteRisk(ts,model); !risk.empty()) pasteRisks.try_emplace(name,risk + " at " + where(at));
          for (std::size_t i = 1; i < ts.size(); ++i) if (cpuBuiltin(ts[i].text))
            builtinAliases.try_emplace(name,"names " + ts[i].text + " at " + where(at));
        } else if (!trace && l.directive && l.directive->name == "undef") {
          // Keep the union of earlier definitions.
        } else if (!trace && !trustedSystem) {
          for (const auto& t : l.tokens) {
            const SourceLocation tokenAt{at.file,at.line + t.line-l.firstLine};
            if (t.kind == TokenKind::identifier) userNames.try_emplace(t.text,tokenAt);
            const auto why = forbidden(t,model);
            if (!why.empty()) return block(why + " after preprocessing at " + where(tokenAt));
          }
          if (l.directive && l.directive->name == "pragma") {
            if (const auto found = pragmaViolation(l.directive->tokens,true))
              return block(found->why + " after preprocessing at " + where(at));
          } else if (!l.directive) for (const auto& t : l.tokens) {
            expanded.push_back(t); expandedAt.push_back({at.file,at.line + t.line-l.firstLine});
          }
        }
        at.line += l.lastLine-l.firstLine+1;
      }
      if (optRandomSeen && !sse3Observed)
        return block("analysis host CPU without SSE3: the <random> SSE3 branch cannot be audited from its trace");
      if (!trace) {
        if (const auto found = attributeViolation(expanded))
          return block(found->why + " after preprocessing at " + where(expandedAt[found->index]));
        if (sse3StdlibWrapper) if (const auto found = globalAbsDiv(expanded))
          return block("global " + expanded[*found].text + " at " + where(expandedAt[*found]) +
              ": the SSE3-only <stdlib.h> wrapper at " + where(*sse3StdlibWrapper) + " adds std overloads to the global namespace");
        for (auto* marked : {&dangerousMacros, &pasteRisks, &builtinAliases}) {
          bool changed;
          do {
            changed = false;
            for (const auto& [name,inputs] : dependencies) if (!marked->contains(name))
              for (const auto& input : inputs) if (const auto it = marked->find(input); it != marked->end()) {
                marked->emplace(name,it->second); changed = true; break;
              }
          } while (changed);
        }
        for (const auto& [name,at] : userNames) if (const auto it = dangerousMacros.find(name); it != dangerousMacros.end())
          return block("user macro " + name + " at " + where(at) + " can expand to " + it->second);
      }
      if (!markerSeen || !userSeen) return block("incomplete judge preprocessing attribution");
      if (o.deadline && std::chrono::steady_clock::now() >= *o.deadline) return block("preprocessing analysis deadline exceeded");
    }
    // System-header raw scan (C/CRT, compiler and libstdc++ alike): -dU omits
    // tested undefined names, so read every traced system file and require
    // each native-model spelling, comments and inactive code included, to be
    // an audited site. docs/design.md §4.7 records the evidence per site.
    for (const auto& file : traceSystemFiles) {
      auto path = pathFromUtf8(file);
      if (path.is_relative()) path = work.path / path;
      std::error_code ec;
      if (!std::filesystem::is_regular_file(path,ec)) return block("cannot read system header " + file);
      std::ifstream input(path,std::ios::binary);
      std::string bytes{std::istreambuf_iterator<char>(input),{}};
      if (!input.is_open() || input.bad()) return block("cannot read system header " + file);
      auto parsed = scanDirectives(bytes);
      if (!parsed.ok()) return block("cannot scan system header " + file + ": " + parsed.error().message);
      // Names a system directive could generate without spelling them:
      // CPU builtin queries and ## pastes through macros (closure above).
      for (const auto& l : parsed.value().lines) if (l.directive) {
        const auto& d = *l.directive;
        if (d.name != "if" && d.name != "elif" && d.name != "include" && d.name != "include_next") continue;
        for (std::size_t k = 0; k < d.tokens.size(); ++k) {
          const auto& t = d.tokens[k];
          if (t.kind != TokenKind::identifier) continue;
          if (t.text == "defined") { k += k + 1 < d.tokens.size() && d.tokens[k + 1].text == "(" ? 2 : 1; continue; }
          const auto at = file + ':' + std::to_string(t.line);
          if (cpuBuiltin(t.text)) return block("CPU builtin " + t.text + " in system directive at " + at);
          if (const auto it = pasteRisks.find(t.text); it != pasteRisks.end())
            return block("system directive at " + at + " can generate a native-model name through " + t.text + " (" + it->second + ')');
          if (const auto it = builtinAliases.find(t.text); it != builtinAliases.end())
            return block("system directive at " + at + " can query a CPU builtin through " + t.text + " (" + it->second + ')');
        }
      }
      const auto raw = rawSpellings(bytes,1,model);
      if (raw.empty()) continue;
      enum class Site { none, optRandom, pmmintrin, fpFast, math, gccFloat } site = Site::none;
      const auto name = baseName(file);
      if (optRandom(file) && inventoriedRandom && systemFile(file)) site = Site::optRandom;
      else if (name == "pmmintrin.h" && gccInternalFile(file)) site = Site::pmmintrin;
      else if (fpFast(file) && systemFile(file)) site = Site::fpFast;
      else if (name == "math.h" && systemFile(file)) site = Site::math;
      else if (name == "float.h" && gccInternalFile(file)) site = Site::gccFloat;
      auto unaudited = [&](const Spelled& s) {
        return block("native-model identifier " + s.name + " in system header " + file + ':' + std::to_string(s.line));
      };
      if (site == Site::none) return unaudited(raw.front());
      std::vector<std::string> commentNames, logical;
      std::map<std::string,std::size_t,std::less<>> directives;
      std::size_t tokenSpellings = 0, commentSpellings = 0;
      for (const auto& comment : parsed.value().comments) {
        const auto line = static_cast<std::size_t>(std::count(bytes.begin(),bytes.begin() + static_cast<std::ptrdiff_t>(comment.begin),'\n')) + 1;
        for (const auto& s : rawSpellings(std::string_view(bytes).substr(comment.begin,comment.end-comment.begin),line,model)) {
          ++commentSpellings;
          bool allowed = s.name == "__SSE3__" ? site == Site::optRandom || site == Site::pmmintrin
            : s.name == "__FLT_EVAL_METHOD_TS_18661_3__" ? site == Site::gccFloat
            : s.name.starts_with("FP_FAST_FMA") ? site == Site::fpFast || site == Site::math
            : s.name.starts_with("__FP_FAST_FMA") && site == Site::fpFast;
          if (!allowed) return unaudited(s);
        }
      }
      for (const auto& l : parsed.value().lines) {
        if (!l.tokens.empty()) logical.push_back(l.directive ? '#' + normalizedDirective(*l.directive) : "text");
        for (const auto& t : l.tokens) if (t.kind == TokenKind::identifier &&
            (model.contains(t.text) || std::find(derivedNames.begin(),derivedNames.end(),t.text) != derivedNames.end())) {
          ++tokenSpellings;
          if (!l.directive) return unaudited({t.text,t.line});
          ++directives[normalizedDirective(*l.directive)];
        }
      }
      // Spellings inside literals, header names or pp-numbers stay unclassified.
      if (tokenSpellings + commentSpellings != raw.size())
        return block("unclassified native-model spelling (literal, header name or number) in system header " + file);
      if (site == Site::fpFast) {
        // glibc 2.41 bits/fp-fast.h (the generic file; x86 has no override).
        const std::vector<std::string> expected{
          "#ifndef _MATH_H", "#error \"Never use <bits/fp-fast.h> directly; include <math.h> instead.\"", "#endif",
          "#ifdef __USE_ISOC99", "#ifdef __FP_FAST_FMA", "#define FP_FAST_FMA 1", "#endif",
          "#ifdef __FP_FAST_FMAF", "#define FP_FAST_FMAF 1", "#endif", "#ifdef __FP_FAST_FMAL", "#define FP_FAST_FMAL 1", "#endif", "#endif"};
        if (logical != expected) return block("system header " + file + " is not the audited glibc bits/fp-fast.h");
        continue;
      }
      const std::map<std::string,std::size_t,std::less<>> allowed =
        site == Site::optRandom ? std::map<std::string,std::size_t,std::less<>>{{"ifdef __SSE3__",2}}
        : site == Site::pmmintrin ? std::map<std::string,std::size_t,std::less<>>{{"ifndef __SSE3__",1}}
        : site == Site::gccFloat ? std::map<std::string,std::size_t,std::less<>>{{"define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__",1}}
        : std::map<std::string,std::size_t,std::less<>>{};
      for (const auto& [directive,count] : directives) {
        const auto it = allowed.find(directive);
        if (it == allowed.end() || count > it->second)
          return block("unaudited native-model directive #" + directive + " in system header " + file);
      }
    }
    // An audited definition site (float.h's FLT_EVAL_METHOD under
    // __STDC_WANT_IEC_60559_TYPES_EXT__) must stay inactive.
    if (!systemModelDefinitions.empty())
      return block("system macro " + systemModelDefinitions.front().second + " at " + where(systemModelDefinitions.front().first));
    std::erase(m.disabledReasons,"native gate: pending");
    return "native gate: passed (A21; GCC " + std::to_string(id.major) + '.' + std::to_string(id.minor) + " inventory)";
  } catch (const Error& e) { return block(e.message); }
  catch (const std::exception& e) { return block(e.what()); }
}
} // namespace distill
