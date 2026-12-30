// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/extract.h"
#include "core/path.h"
#include "core/temporary.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <cstdlib>
#include <sstream>
namespace distill {
namespace {
bool supportedPragma(const Directive& d) {
  const auto& t = d.tokens;
  if (t.empty()) return false;
  // Match complete pragma names, never arbitrary vendor prefixes. All source
  // directives survive and a family crossing one is pinned by the core.
  if (t[0].text == "once") return t.size() == 1; // Normally rewritten by D2.
  if (t[0].text == "pack" || t[0].text == "message" || t[0].text == "warning") return true;
  if (t.size() < 2 || (t[0].text != "GCC" && t[0].text != "clang")) return false;
  if (t[1].text == "diagnostic") return true;
  if (t[0].text != "GCC") return false;
  if (t[1].text == "optimize" || t[1].text == "target") return true;
  return t.size() == 2 && (t[1].text == "push_options" || t[1].text == "pop_options" || t[1].text == "reset_options");
}
} // namespace
namespace {
bool reservedMacro(std::string_view definition) {
  const auto name = definition.substr(0,definition.find('='));
  return name.empty() || name.find("__") != name.npos || (name.size() > 1 && name[0] == '_' && name[1] >= 'A' && name[1] <= 'Z');
}
// Options known to affect neither header search nor predefined integer types.
bool provenanceFlag(std::string_view w) {
  if (w.starts_with("-D") || w.starts_with("-U")) return w.size() > 2 && !reservedMacro(w.substr(2));
  if (w.starts_with("-std=") && w.size() > 5) return true;
  for (std::string_view x : {"-O", "-O0", "-O1", "-O2", "-O3", "-Os", "-Og", "-Oz", "-g", "-g0", "-g1", "-g2", "-g3",
                             "-w", "-pedantic", "-pedantic-errors", "-pipe", "-fno-exceptions", "-fno-rtti",
                             "-static", "-static-libstdc++", "-static-libgcc", "-s", "-lm", "-lpthread", "-lstdc++"})
    if (w == x) return true;
  if (w.starts_with("-fdiagnostics-color=") || w.starts_with("-fmax-errors=")) return true;
  if (w.size() > 2 && w.starts_with("-W") && w.find(',') == w.npos) {
    const char c = w[2];
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
  }
  return false;
}
} // namespace
bool standardProvenanceCommand(const CompileCommand& command, const std::vector<std::string>& profileFlags) {
  if (command.responseFile) return false;
  for (const auto& a : command.args) {
    if (a.classification == Class::input || a.classification == Class::controlled) continue;
    if (a.option == "-D" || a.option == "-U") { if (a.value.empty() || reservedMacro(a.value)) return false; continue; }
    // Command include roots with literal paths: the worker trusts a header
    // only through a compiler search entry and rejects these roots.
    if (a.option == "-I" || a.option == "-iquote" || a.option == "-isystem") {
      if (a.value.empty() || a.value.starts_with("=") || a.value.starts_with("$")) return false;
      continue;
    }
    if (a.spelling.size() != 1 || !provenanceFlag(a.spelling.front())) return false;
  }
  for (const auto& flag : profileFlags) if (!provenanceFlag(flag)) return false;
  return true;
}
bool standardProvenanceEnvironment() {
  // GCC reads these when the probe runs; any of them can add or move
  // include directories or the compiler's own installation.
  for (const char* name : {"CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH", "OBJCPLUS_INCLUDE_PATH",
                           "GCC_EXEC_PREFIX", "COMPILER_PATH", "SDKROOT", "GCC_ROOT"})
    if (const char* value = std::getenv(name); value && *value) return true;
  return false;
}
bool discardedArmsTargetEqual(const PruningModel& model, std::string_view predefines) {
  if (!model.judgeProfile) return false;
  std::istringstream lines(std::string{predefines});
  std::string line, definitions;
  while (std::getline(lines,line)) if (line.starts_with("#define ")) definitions += line + '\n';
  const auto parse = parseMacros(definitions);
  if (!parse.ok()) return false;
  std::set<std::string,std::less<>> names = {
    "__SIZEOF_SHORT__", "__SIZEOF_INT__", "__SIZEOF_LONG__", "__SIZEOF_LONG_LONG__", "__SIZEOF_POINTER__",
    "__SIZEOF_SIZE_T__", "__SIZEOF_WCHAR_T__", "__SIZEOF_FLOAT__", "__SIZEOF_DOUBLE__", "__SIZEOF_LONG_DOUBLE__",
    "__CHAR_BIT__", "__SIZE_TYPE__", "__PTRDIFF_TYPE__", "__INTMAX_TYPE__", "__INT64_TYPE__", "__UINT64_TYPE__",
    "__INT32_TYPE__", "__UINT32_TYPE__", "__INT16_TYPE__", "__UINT16_TYPE__", "__INT8_TYPE__", "__UINT8_TYPE__", "__WCHAR_TYPE__", "__CHAR16_TYPE__", "__CHAR32_TYPE__", "__CHAR_UNSIGNED__", "__SIZEOF_INT128__", "__BYTE_ORDER__"
  };
  // Compare the format's dimensions and supported values, not decimal
  // renderings of floating constants or vendor-only conformance macros.
  // GCC prints more decimal digits than Clang for the same long-double format.
  for (const auto* suffix : {"MANT_DIG", "DIG", "DECIMAL_DIG", "MIN_EXP", "MAX_EXP", "MIN_10_EXP", "MAX_10_EXP",
                             "HAS_DENORM", "HAS_INFINITY", "HAS_QUIET_NAN"})
    names.insert(std::string("__LDBL_") + suffix + "__");
  auto tokens = [](std::string_view s, bool type) {
    auto scan = scanDirectives(s); std::vector<std::string> result;
    if (!scan.ok()) return result;
    for (const auto& line : scan.value().lines) for (const auto& t : line.tokens) result.push_back(t.text);
    if (type) {
      // GCC includes redundant `int` and orders the specifiers differently.
      // Plain char is a separate type, while signed int is simply int.
      const bool character = std::find(result.begin(),result.end(),"char") != result.end();
      if (!character) {
        std::erase(result,"signed");
        if (result.size() > 1) std::erase(result,"int");
        if (result.empty()) result.push_back("int");
      }
      std::sort(result.begin(),result.end());
    }
    return result;
  };
  for (const auto& arg : model.parseArgv) if (arg.starts_with("-D") || arg.starts_with("-U")) {
    const auto name = arg.substr(2,arg.find('=') == arg.npos ? arg.npos : arg.find('=')-2);
    if (names.contains(name)) return false;
  }
  for (const auto& name : names) {
    const auto p = parse.value().find(name);
    const auto j = model.judgeInitial.find(name);
    if (j == model.judgeInitial.end()) return false;
    auto fact = j->second;
    if (std::find(fact.provenance.begin(),fact.provenance.end(),FactOrigin::commandOperation) != fact.provenance.end()) return false;
    if (fact.state == MacroState::unknown && model.discardedArmsCharacterTypes &&
        (name == "__CHAR16_TYPE__" || name == "__CHAR32_TYPE__")) {
      const auto& spelling = name == "__CHAR16_TYPE__" ? model.discardedArmsCharacterTypes->first : model.discardedArmsCharacterTypes->second;
      fact = {MacroState::known,Macro{false,{},false,spelling},{FactOrigin::compilerBuiltin}};
    }
    if (p == parse.value().end()) { if (fact.state != MacroState::undefined) return false; }
    else if (fact.state != MacroState::known || !fact.definition || p->second.functionLike || fact.definition->functionLike ||
             tokens(p->second.replacement,name.ends_with("_TYPE__")) != tokens(fact.definition->replacement,name.ends_with("_TYPE__"))) return false;
  }
  return true;
}
Result<PruningModel> preparePruning(const Configuration& c, const InlineResult&, const ResolveResult& flat,
                                   const Profile* judge, const std::vector<std::string>& keep) {
  PruningModel m;
  m.text = flat.text; m.lineMap = flat.lineMap; m.dialect = c.probe.dialect.name;
  m.disabledReasons = flat.disabledReasons; m.unknownInUserCode = flat.unknownInUserCode;
  if (flat.unknownInUserCode) for (const auto& d : flat.decisions) {
    if (d.decision != Decision::unknown || d.directive == "else" || d.directive == "endif") continue;
    const auto location = d.original ? d.original->file + ':' + std::to_string(d.original->line)
                                     : "raw.cpp:" + std::to_string(d.rawLine);
    m.disabledReasons.push_back("unknown conditional in user code at " + location + " (#" + d.directive + ")");
    break;
  }
  m.keepNames.insert(keep.begin(),keep.end());
  auto annotations = captureKeepOffsets(m.text); if (!annotations.ok()) return annotations.error();
  m.keepOffsets = flat.keepOffsets;
  m.keepOffsets.insert(m.keepOffsets.end(),annotations.value().begin(),annotations.value().end());
  std::sort(m.keepOffsets.begin(),m.keepOffsets.end());
  m.keepOffsets.erase(std::unique(m.keepOffsets.begin(),m.keepOffsets.end()),m.keepOffsets.end());
  for (const auto& why : c.command.pruningAllowed().reasons) m.disabledReasons.push_back(why);
  auto compilerGate = [](const CompilerIdentity& id) {
    const auto name = id.family == CompilerFamily::gcc ? "GCC" : id.family == CompilerFamily::clang ? "Clang" : "unknown";
    const bool applied = (id.family == CompilerFamily::gcc && id.major >= 13) ||
                         (id.family == CompilerFamily::clang && id.major >= 17);
    return std::pair{std::string(name) + " " + std::to_string(id.major) + "." + std::to_string(id.minor) + "." + std::to_string(id.patch), applied};
  };
  const auto gcc10 = [](const CompilerIdentity& id) { return id.family == CompilerFamily::gcc && id.major == 10; };
  if (gcc10(c.probe.identity) || (judge && gcc10(judge->compiler))) m.constrainedOutGate = "GCC 10 unverified";
  auto checking = compilerGate(c.probe.identity);
  m.discardedArmsChecking = checking.first;
  if (judge) {
    auto target = compilerGate(judge->compiler);
    m.discardedArmsJudge = target.first;
    m.discardedArmsGate = target.second && checking.second ? "applied" :
        (judge->compiler.major && c.probe.identity.major ? "not listed" : "unverified");
  }
  m.uninstantiatedBodiesJudgeCplusplus = judge ? judge->dialect.cplusplus : 0;
  // P2582 inherited deduction guides, by compiler major and dialect (the
  // __cpp_deduction_guides value is not reliable in the profiles). Measured
  // 2026-12-04: GCC 13.5 forms none; GCC 14.4, 15.3 and 16.2 form them in
  // C++23 only; Clang 22.1.8 forms none. Unknown compilers count as forming
  // them, which only withholds provenance.
  const auto inheritedGuides = [](const CompilerIdentity& id, long cplusplus) -> std::optional<bool> {
    if (!id.major) return {};
    if (id.family == CompilerFamily::gcc) return id.major >= 14 && cplusplus >= 202302;
    if (id.family == CompilerFamily::clang && id.major <= 22) return false;
    return {};
  };
  if (judge && inheritedGuides(judge->compiler,judge->dialect.cplusplus) == std::optional<bool>{false}) m.inheritedCtadGate = "absent on judge";
  else if (inheritedGuides(c.probe.identity,c.probe.dialect.cplusplus) == std::optional<bool>{true}) m.inheritedCtadGate = "formed by checking compiler";
  m.judgeProfile = judge != nullptr; m.judgeComplete = judge && judge->reproduced;
  if (judge) {
    m.judgeLinkBinds = judge->linkBinds;
    for (const auto* name : {"__CHAR_UNSIGNED__","__SIZEOF_INT128__"}) m.judgeInitial[name] = judge->initialState(name);
    for (const auto& [name,fact] : judge->snapshotFacts) { (void)fact; m.judgeInitial[name] = judge->initialState(name); }
    for (const auto& [name,macro] : judge->judgeMacros) { (void)macro; m.judgeInitial[name] = judge->initialState(name); }
    // These underlying integer types are target facts for A16, but are not on
    // the resolver's approximate allowlist. Keep this certificate separate so
    // analyzing discarded arms cannot change preprocessor or retention output.
    auto characterType = [&](const char* name) -> std::optional<std::string> {
      const auto it = judge->snapshotFacts.find(name);
      if (judge->compiler.family != CompilerFamily::gcc || judge->compiler.major < 13 || judge->compiler.major > 16 ||
          it == judge->snapshotFacts.end()) return {};
      const auto& f = it->second;
      if (f.state != MacroState::known || !f.definition || f.definition->functionLike ||
          f.provenance != std::vector{FactOrigin::compilerBuiltin}) return {};
      return f.definition->replacement;
    };
    const auto char16 = characterType("__CHAR16_TYPE__"), char32 = characterType("__CHAR32_TYPE__");
    if (char16 && char32) m.discardedArmsCharacterTypes = std::pair{*char16,*char32};
  }
  if (!judge && c.probe.dialect.cplusplus)
    m.judgeInitial["__cplusplus"] = {MacroState::known,Macro{false,{},false,std::to_string(c.probe.dialect.cplusplus)+"L"},{FactOrigin::commandOperation}};
  auto triple = c.probe.triple;
  for (const auto& a : c.command.args) if (a.option == "-m32" || a.option == "-m64") {
    const auto separator = triple.find('-'); const auto arch = triple.substr(0,separator);
    if (separator == triple.npos || !(arch == "x86_64" || arch == "i386" || arch == "i486" || arch == "i586" || arch == "i686"))
      m.disabledReasons.push_back("unsupported ABI translation: " + a.option);
    else triple = std::string(a.option == "-m32" ? "i386" : "x86_64") + triple.substr(separator);
  }
  // CreateFromArgs takes cc1 options, not driver flags. Reproduce the parsing
  // defaults explicitly where cc1 differs; see the audit in core/README.md.
  // RTTI is already enabled by cc1's C++ language default.
  m.parseArgv = {"-x", "c++", "-std=" + m.dialect, "-triple", triple, "-fsyntax-only",
                 "-fgnuc-version=4.2.1", "-fmath-errno", "-fdeprecated-macro",
                 "-nostdinc++", "-nostdsysteminc", "-nobuiltininc", "-resource-dir", std::string(pruningResourceDirectory)};
  auto add = [&](std::string flag, std::string value) { m.parseArgv.push_back(std::move(flag)); m.parseArgv.push_back(std::move(value)); };
  bool resource = false;
  // Standard-library provenance inputs (§4.7 target-equal facts and identity
  // operands): the probe's default system directories exactly as spelled in
  // parseArgv plus the Clang resource directory standing in for GCC's
  // internal one. Only when the user command and the profile flags are on
  // the positive allowlist (standardProvenanceCommand) and no environment
  // variable can change GCC's search; otherwise the shortcut is refused and
  // no directory is recorded (Codex review of ee2ea78).
  m.compilerSystemDirectories.clear(); m.commandIncludeRoots.clear();
  m.standardProvenanceRefused = !standardProvenanceCommand(c.command,judge ? judge->flags : std::vector<std::string>{}) ||
                                standardProvenanceEnvironment();
  // Command -I/-iquote/-isystem roots are never compiler directories: the
  // worker rejects files beneath them and disables the shortcut when one
  // overlaps a compiler directory.
  for (const auto& a : c.command.args) if (a.option == "-I" || a.option == "-iquote" || a.option == "-isystem")
    m.commandIncludeRoots.push_back(pathToUtf8(c.command.cwd / pathFromUtf8(a.value)));
  const auto commandRoot = [&](const std::filesystem::path& dir) {
    for (const auto& root : m.commandIncludeRoots) {
      std::error_code ec;
      const auto a = c.command.cwd / dir, b = pathFromUtf8(root);
      if ((std::filesystem::equivalent(a,b,ec) && !ec) || a.lexically_normal() == b.lexically_normal()) return true;
    }
    return false;
  };
  for (const auto& d : c.probe.searchLists.directories) {
    if (d.gccInternal) {
      if (!resource) {
        add("-isystem",std::string(pruningResourceDirectory) + "/include");
        m.compilerSystemDirectories.push_back(std::string(pruningResourceDirectory) + "/include");
      }
      resource = true; continue;
    }
    add(d.framework ? "-iframework" : d.kind == IncludeKind::quote ? "-iquote" : "-isystem", pathToUtf8(c.command.cwd / d.path));
    if (d.kind != IncludeKind::quote && !d.framework && !commandRoot(d.path))
      m.compilerSystemDirectories.push_back(pathToUtf8(c.command.cwd / d.path));
  }
  if (!resource) {
    add("-isystem",std::string(pruningResourceDirectory) + "/include");
    m.compilerSystemDirectories.push_back(std::string(pruningResourceDirectory) + "/include");
  }
  if (m.standardProvenanceRefused) m.compilerSystemDirectories.clear();
  // LLVM 23 cc1's CharIsSigned default is true even on unsigned-char
  // targets. Its driver supplies -fno-signed-char for those target defaults;
  // explicit signed char needs no option. Use the selected probe for defaults
  // and the last explicit flag for overrides; never leave a stale negative.
  bool unsignedChar = c.probe.macros.contains("__CHAR_UNSIGNED__");
  for (const auto& a : c.command.args) {
    if (a.option == "-D" || a.option == "-U") { m.parseArgv.push_back(a.option + a.value); continue; }
    if (a.option == "-std=" || a.classification == Class::input || a.classification == Class::controlled ||
        a.option == "-I" || a.option == "-iquote" || a.option == "-isystem" || a.option == "-m32" || a.option == "-m64") continue;
    if (a.option == "-funsigned-char") unsignedChar = true;
    else if (a.option == "-fsigned-char") unsignedChar = false;
    else if (a.option == "-fshort-wchar") {
      m.parseArgv.push_back("-fwchar-type=short"); m.parseArgv.push_back("-fno-signed-wchar");
    }
    // -pthread really is a cc1 option in LLVM 23 (LangOpts.POSIXThreads);
    // it supplies the target's thread predefines before ordered -D/-U ops.
    else if (a.option == "-fno-rtti" || a.option == "-pthread" ||
             a.option == "-O0" || a.option == "-O1" || a.option == "-O2" || a.option == "-O3" || a.option == "-Os" || a.option == "-Og")
      m.parseArgv.push_back(a.option);
    else if (a.option == "-fno-exceptions") { /* Leave both cc1 exception flags off; set defaults below. */ }
    else {
      std::string spelling; for (const auto& word : a.spelling) { if (!spelling.empty()) spelling += ' '; spelling += word; }
      m.untranslatedOptions.push_back(spelling);
      // cc1 accepts -Ofast as an optimization level, but it does not supply
      // the driver's implied fast-math language options. Fail closed.
      const bool inert = a.classification == Class::harmless && a.option != "-Ofast";
      if (!inert) {
        if ((a.option == "-march=" || a.option == "-mtune=" || a.option == "-mcpu=") && a.value == "native")
          m.disabledReasons.push_back("native gate: pending");
        else m.disabledReasons.push_back("untranslated semantic option: " + spelling);
      }
    }
  }
  if (unsignedChar) m.parseArgv.push_back("-fno-signed-char");
  if (std::none_of(c.command.args.begin(),c.command.args.end(),[](const auto& a) { return a.option == "-fno-exceptions"; })) {
    m.parseArgv.push_back("-fcxx-exceptions"); m.parseArgv.push_back("-fexceptions");
  }
  m.parseArgv.push_back("flat.cpp");
  auto s = scanDirectives(m.text); if (!s.ok()) return s.error();
  for (const auto& l : s.value().lines) if (l.directive) {
    const auto& d = *l.directive;
    if (d.name == "line" && l.firstLine <= m.lineMap.size() && !m.lineMap[l.firstLine-1]) m.generatedMarkers.push_back({l.begin,l.end});
    else m.sourceDirectives.push_back({l.begin,l.end});
    if (d.name == "pragma" && !supportedPragma(d)) m.disabledReasons.push_back("unsupported user pragma at line " + std::to_string(l.firstLine) + ": " + l.text);
    if (d.name == "include" && !d.tokens.empty()) {
      const auto& token = d.tokens.front();
      if (token.kind != TokenKind::header) m.disabledReasons.push_back("computed system include at line " + std::to_string(l.firstLine) + ": " + token.text);
      else m.includes.push_back(token.text.substr(1,token.text.size()-2));
    }
  }
  return m;
}
Result<PruningModel> extractPruning(const PruningModel& in, const PruneWorkerOptions& o) {
  if (o.cacheStatus) o.cacheStatus(o.cacheDirectory ? "miss" : "disabled");
  auto disabled = [&](std::string reason) -> Result<PruningModel> {
    auto m = in; m.disabledReasons.push_back(std::move(reason)); return m;
  };
  if (o.timeout.count() <= 0 || (o.deadline && *o.deadline <= std::chrono::steady_clock::now())) return disabled("pruning worker deadline exceeded");
  auto encoded = serializePruningModel(in); if (!encoded.ok()) return encoded.error();
  try {
    TemporaryDirectory work(".distill-prune-",o.temporaryRoot.empty() ? std::nullopt : std::optional{o.temporaryRoot});
    const auto input = work.path / "input";
    { std::ofstream f(input,std::ios::binary); f << encoded.value(); f.close(); if (!f) return Error{"cannot write pruning worker input"}; }
    ProcessSpec spec; spec.cwd = work.path; spec.timeout = o.timeout; spec.maxOutputBytes = o.maxOutputBytes;
    spec.argv = {pathToUtf8(o.executable),"--internal-prune",pathToUtf8(input)};
    if (o.cacheDirectory) {
      spec.argv.push_back("--cache-dir");
      spec.argv.push_back(pathToUtf8(std::filesystem::absolute(*o.cacheDirectory)));
    }
    if (o.timings) {
      spec.argv.push_back("--timings");
      spec.argv.push_back(pathToUtf8(input) + ".timings");
    }
    if (o.deadline) spec.timeout = std::min(spec.timeout,std::chrono::duration_cast<std::chrono::milliseconds>(*o.deadline-std::chrono::steady_clock::now()));
    if (spec.timeout.count() <= 0) return disabled("pruning worker deadline exceeded");
    auto context = [&](const ProcessResult* r) {
      std::ostringstream out;
      out << "; exit_code=";
      if (r) out << r->exitCode; else out << "unavailable";
      out << "; signal=";
      if (r && r->signal) out << *r->signal; else out << (r ? "none" : "unavailable");
      out << "; timed_out=" << (r ? (r->timedOut ? "true" : "false") : "unavailable")
          << "; stdout_truncated=" << (r ? (r->stdoutTruncated ? "true" : "false") : "unavailable")
          << "; stderr_truncated=" << (r ? (r->stderrTruncated ? "true" : "false") : "unavailable")
          << "; timeout_ms=" << spec.timeout.count() << "; max_output_bytes=" << spec.maxOutputBytes
          << "; cwd=" << std::quoted(pathToUtf8(spec.cwd)) << "; argv=[";
      for (std::size_t i = 0; i < spec.argv.size(); ++i) out << (i ? ", " : "") << std::quoted(spec.argv[i]);
      out << "]; stderr (first 2048 bytes):\n";
      if (r) {
        out << r->stderrText.substr(0,2048);
        if (r->stderrText.size() > 2048) out << "\n[stderr excerpt truncated]";
      } else out << "[unavailable]";
      return out.str();
    };
    // Do not impose a small address-space cap on full AST parsing:
    // libstdc++ headers and embedded Clang resources need substantially more AS.
    auto run = o.runner(spec);
    if (!run.ok()) return disabled("pruning worker: " + run.error().message + context(nullptr));
    const auto& r = run.value();
    if (r.timedOut || r.exitCode || r.signal || r.stdoutTruncated || r.stderrTruncated)
      return disabled("pruning worker failed or reached a limit" + context(&r));
    if (o.cacheDirectory && o.cacheStatus) {
      auto statusFile = input; statusFile += ".cache-status";
      std::ifstream statusInput(statusFile,std::ios::binary);
      std::string status;
      std::getline(statusInput,status);
      if (status == "hit" || status == "miss" || status == "stored" ||
          (status.starts_with("not stored: ") && status.size() <= 1024)) o.cacheStatus(status);
    }
    auto model = parsePruningModel(r.stdoutText);
    if (!model.ok()) return disabled("invalid pruning worker result: " + model.error().message + context(&r));
    if (model.value().text != in.text || model.value().parseArgv != in.parseArgv || model.value().compilerSystemDirectories != in.compilerSystemDirectories ||
        model.value().commandIncludeRoots != in.commandIncludeRoots || model.value().standardProvenanceRefused != in.standardProvenanceRefused || model.value().lineMap != in.lineMap || model.value().generatedMarkers != in.generatedMarkers ||
        model.value().sourceDirectives != in.sourceDirectives || model.value().includes != in.includes ||
        model.value().judgeLinkBinds != in.judgeLinkBinds ||
        model.value().keepNames != in.keepNames || model.value().keepOffsets != in.keepOffsets || model.value().dialect != in.dialect ||
        model.value().unknownInUserCode != in.unknownInUserCode ||
        model.value().shortenNames != in.shortenNames ||
        model.value().assumeLibrarySpelledNames != in.assumeLibrarySpelledNames ||
        model.value().assumeInstantiationEffects != in.assumeInstantiationEffects ||
        model.value().assumeLibrarySpelledMembers != in.assumeLibrarySpelledMembers ||
        model.value().assumeUnspelledFunctions != in.assumeUnspelledFunctions ||
        model.value().assumeUninstantiatedBodies != in.assumeUninstantiatedBodies ||
        model.value().uninstantiatedBodiesJudgeCplusplus != in.uninstantiatedBodiesJudgeCplusplus ||
        model.value().assumeConstrainedOutMembers != in.assumeConstrainedOutMembers ||
        model.value().constrainedOutGate != in.constrainedOutGate ||
        model.value().assumeArityDeadGuides != in.assumeArityDeadGuides ||
        model.value().assumeDiscardedArms != in.assumeDiscardedArms ||
        model.value().discardedArmsGate != in.discardedArmsGate ||
        model.value().discardedArmsJudge != in.discardedArmsJudge ||
        model.value().discardedArmsChecking != in.discardedArmsChecking ||
        model.value().inheritedCtadGate != in.inheritedCtadGate ||
        model.value().discardedArmsCharacterTypes != in.discardedArmsCharacterTypes ||
        model.value().assumeIdempotentStandardHeaders != in.assumeIdempotentStandardHeaders ||
        model.value().assumeUnobservedGuardMacros != in.assumeUnobservedGuardMacros ||
        !std::all_of(in.disabledReasons.begin(),in.disabledReasons.end(),[&](const auto& reason) {
          return std::find(model.value().disabledReasons.begin(),model.value().disabledReasons.end(),reason) != model.value().disabledReasons.end();
        }))
      return disabled("pruning worker changed immutable input" + context(&r));
    // Clang can return a valid, disabled model after a parse/configuration
    // error. Keep its diagnostics just as for an unsuccessful worker exit.
    for (auto& reason : model.value().disabledReasons)
      if (reason == "Clang parse error" || reason == "invalid Clang parse configuration" || reason == "unsupported Clang target")
        reason += context(&r);
    return model;
  } catch (const Error& e) { return e; }
  catch (const std::exception& e) { return Error{std::string("pruning worker: ")+e.what()}; }
}
} // namespace distill
