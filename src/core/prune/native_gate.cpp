// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/native_gate.h"
#include "core/validate/preprocess.h"
#include "core/temporary.h"
#include "core/path.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace distill {
namespace {
std::string where(const SourceLocation& at) { return at.file + ':' + std::to_string(at.line); }
bool native(const Arg& a) {
  return (a.option == "-march=" || a.option == "-mtune=" || a.option == "-mcpu=") && a.value == "native";
}
std::string headerPath(std::string_view spelling) {
  const auto path = pathFromUtf8(spelling).lexically_normal().generic_u8string();
  return {path.begin(),path.end()};
}
bool optRandom(std::string_view spelling) {
  const auto path = headerPath(spelling);
  return path == "bits/opt_random.h" || path.ends_with("/bits/opt_random.h");
}
bool randomHeader(std::string_view spelling) { return headerPath(spelling).ends_with("/random"); }
bool excluded(std::string_view spelling) {
  const auto path = headerPath(spelling);
  return path == "experimental/simd" || path.ends_with("/experimental/simd") ||
    ((path.starts_with("experimental/bits/simd") || path.find("/experimental/bits/simd") != path.npos) && path.ends_with(".h"));
}
std::string forbidden(const Token& token, const std::map<std::string,std::string,std::less<>>& model) {
  const auto& t = token.text;
  if (token.kind == TokenKind::identifier) {
    if (model.contains(t)) return "native-model identifier " + t;
    if (t.starts_with("_mm") || t == "__m64" || t.starts_with("__m128") || t.starts_with("__m256") ||
        t.starts_with("__m512") || t.starts_with("__mmask")) return "target intrinsic/type " + t;
    if (t.starts_with("__builtin_ia32_") || t.starts_with("__builtin_cpu_")) return "CPU builtin " + t;
    // Conservatively reject these attribute names even outside attributes. This
    // also covers alternate GNU spellings and attributes supplied by macros.
    for (const auto* name : {"__has_builtin", "target", "__target__", "target_clones", "__target_clones__",
        "optimize", "__optimize__", "asm", "__asm", "__asm__", "vector_size", "__vector_size__",
        // mode(V8SI) makes a vector type; bare aligned means __BIGGEST_ALIGNMENT__;
        // 16-byte lock-freedom may follow CX16. Identifiers, so also user names.
        "mode", "__mode__", "aligned", "__aligned__", "__atomic_always_lock_free", "__atomic_is_lock_free",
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
    auto scan = scanDirectives(m.text);
    if (!scan.ok()) return block("cannot scan flat source: " + scan.error().message);
    auto sourceLocation = [&](std::size_t line) {
      if (line && line <= m.lineMap.size() && m.lineMap[line-1]) return *m.lineMap[line-1];
      return SourceLocation{"flat.cpp",line};
    };
    std::map<std::string,SourceLocation,std::less<>> userNames;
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
    }
    TemporaryDirectory work(".distill-native-",o.temporaryRoot.empty() ? std::optional{c.command.cwd} : std::optional{o.temporaryRoot});
    const auto source = work.path / "flat.cpp";
    { std::ofstream f(source,std::ios::binary); f << m.text; f.close(); if (!f) return block("cannot write flat TU"); }
    std::set<std::string,std::less<>> userFiles;
    for (const auto& at : m.lineMap) if (at) userFiles.insert(at->file);
    std::map<std::string,bool,std::less<>> systemFiles;
    auto systemFile = [&](const std::string& file) {
      if (const auto found = systemFiles.find(file); found != systemFiles.end()) return found->second;
      auto remember = [&](bool trusted) { systemFiles.emplace(file,trusted); return trusted; };
      // Resolve like the roots below: on Windows a rooted path without a drive
      // ("/judge/...") only compares with cwd-joined roots once joined too.
      // Relative paths stay unjoined and therefore untrusted.
      auto raw = pathFromUtf8(file);
      if (raw.has_root_directory() && !raw.has_root_name()) raw = c.command.cwd.root_name() / raw;
      const auto path = raw.lexically_normal();
      auto beneath = [&](const std::filesystem::path& root) {
        const auto relative = path.lexically_relative((c.command.cwd / root).lexically_normal());
        return !relative.empty() && *relative.begin() != ".." && !relative.is_absolute();
      };
      for (const auto& a : c.command.args) if ((a.option == "-I" || a.option == "-iquote" || a.option == "-isystem") && beneath(pathFromUtf8(a.value))) return remember(false);
      if (userFiles.contains(file)) return remember(false);
      for (const auto& d : c.probe.searchLists.directories) if (!d.gccInternal && d.kind != IncludeKind::quote && beneath(d.path)) return remember(true);
      return remember(false);
    };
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
      std::vector<std::string> parents;
      std::map<std::string,std::set<std::string>,std::less<>> dependencies;
      std::map<std::string,std::string,std::less<>> dangerousMacros;
      for (const auto& l : output.value().lines) {
        if (l.directive) {
          auto markerText = std::string_view(l.text);
          while (markerText.ends_with('\n')) markerText.remove_suffix(1);
          auto next = at; auto marked = parseLineMarker(markerText,next,&system);
          if (!marked.ok()) return block("invalid judge line marker: " + marked.error().message);
          if (marked.value()) {
            std::istringstream marker(l.text); char hash; std::size_t line; std::string file; int flag;
            marker >> hash >> line >> std::quoted(file);
            while (marker >> flag) {
              if (flag == 1) parents.push_back(at.file);
              if (flag == 2) { if (parents.empty()) return block("unbalanced judge include trace"); parents.pop_back(); }
            }
            at = next; markerSeen = true;
            if (excluded(at.file)) return block("excluded transitive header " + at.file);
            if (optRandom(at.file) &&
                std::none_of(parents.begin(),parents.end(),[](const auto& p) { return randomHeader(p); }))
              return block("excluded transitive header " + at.file + " outside <random>");
            continue;
          }
        }
        const bool trustedSystem = system && systemFile(at.file);
        if (!trustedSystem && !at.file.starts_with('<')) userSeen = true;
        if (trace && l.directive && (l.directive->name == "define" || l.directive->name == "undef")) {
          const auto& ts = l.directive->tokens;
          // With an undefined operand, -dU can report only the consulted
          // alias's definition. Its replacement tokens must be checked too,
          // even when a system header consumes the alias entirely in #if.
          for (const auto& t : ts) if (t.kind == TokenKind::identifier && model.contains(t.text)) {
            // Inventory revision 2: every positive site except the two SSE3
            // guards is in excluded experimental SIMD. Installed line numbers
            // differ from upstream; constrain the installed file and ancestry.
            const bool randomParent = std::any_of(parents.begin(),parents.end(),[](const auto& p) { return randomHeader(p); });
            const bool inventoriedRandom = inventory->second.find("\n__SSE3__ unsafe - config/cpu/i486/opt/bits/opt_random.h:") != std::string::npos;
            if (!(inventoriedRandom && trustedSystem && t.text == "__SSE3__" && optRandom(at.file) && randomParent))
              return block("CPU consultation " + t.text + " at " + where(at));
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
          }
        } else if (!trace && l.directive && l.directive->name == "undef") {
          // Keep the union of earlier definitions.
        } else if (!trace && !trustedSystem) {
          for (const auto& t : l.tokens) {
            const SourceLocation tokenAt{at.file,at.line + t.line-l.firstLine};
            if (t.kind == TokenKind::identifier) userNames.try_emplace(t.text,tokenAt);
            const auto why = forbidden(t,model);
            if (!why.empty()) return block(why + " after preprocessing at " + where(tokenAt));
          }
        }
        at.line += l.lastLine-l.firstLine+1;
      }
      if (!trace) {
        bool changed;
        do {
          changed = false;
          for (const auto& [name,inputs] : dependencies) if (!dangerousMacros.contains(name))
            for (const auto& input : inputs) if (const auto it = dangerousMacros.find(input); it != dangerousMacros.end()) {
              dangerousMacros.emplace(name,it->second); changed = true; break;
            }
        } while (changed);
        for (const auto& [name,at] : userNames) if (const auto it = dangerousMacros.find(name); it != dangerousMacros.end())
          return block("user macro " + name + " at " + where(at) + " can expand to " + it->second);
      }
      if (!markerSeen || !userSeen) return block("incomplete judge preprocessing attribution");
      if (o.deadline && std::chrono::steady_clock::now() >= *o.deadline) return block("preprocessing analysis deadline exceeded");
    }
    std::erase(m.disabledReasons,"native gate: pending");
    return "native gate: passed (A21; GCC " + std::to_string(id.major) + '.' + std::to_string(id.minor) + " inventory)";
  } catch (const Error& e) { return block(e.message); }
  catch (const std::exception& e) { return block(e.what()); }
}
} // namespace distill
