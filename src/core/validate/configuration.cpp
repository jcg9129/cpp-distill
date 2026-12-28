// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/validate/configuration.h"
#include "core/path.h"
#include <algorithm>
#include <string_view>

namespace distill {
namespace {
bool prefixedWindowsSymbols(const Profile& profile) {
  const std::string_view triple = profile.triple;
  const bool i386 = triple.size() > 4 && triple[0] == 'i' && triple[1] >= '3' && triple[1] <= '6' && triple.substr(2, 3) == "86-";
  const bool windows = triple.find("mingw32") != triple.npos || triple.find("cygwin") != triple.npos || triple.find("windows") != triple.npos;
  // The effective ABI, not the triple alone: a 64-bit Windows driver with
  // -m32/-m16 also emits underscore-prefixed symbols.
  const auto narrow = [](const std::vector<std::string>& options) {
    return std::any_of(options.begin(), options.end(), [](const auto& o) { return o == "-m32" || o == "-m16"; });
  };
  return windows && (i386 || narrow(profile.flags) || narrow(profile.link));
}
bool harmlessProfileLinkOption(std::string_view flag, const Profile& profile) {
  if (!flag.starts_with("-Wl,")) return false;
  flag.remove_prefix(4);
  bool stackValue = false, symbolValue = false;
  for (;;) {
    const auto comma = flag.find(',');
    const auto item = flag.substr(0, comma);
    if (symbolValue) {
      if (prefixedWindowsSymbols(profile) || item.empty() || (!reservedLinkSymbol(item) && (!profile.linkAudit ||
          std::none_of(profile.linkBinds.begin(), profile.linkBinds.end(), [&](const auto& bind) { return bind.symbol == item; }))))
        return false;
      symbolValue = false;
    } else if (stackValue || item.starts_with("--stack=")) {
      const auto number = stackValue ? item : item.substr(8);
      if (number.empty() || !std::all_of(number.begin(), number.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return false;
      stackValue = false;
    } else if (item == "-u") symbolValue = true;
    else if (item == "--stack") stackValue = true;
    else if (item != "-s" && item != "--strip-all" && item != "--as-needed" && item != "--no-as-needed")
      return false;
    if (comma == flag.npos) return !stackValue && !symbolValue;
    flag.remove_prefix(comma + 1);
  }
}
} // namespace
bool hostDependent(const CompileCommand& c) {
  return std::any_of(c.args.begin(), c.args.end(), [](const auto& a) {
    return (a.option == "-march=" || a.option == "-mtune=" || a.option == "-mcpu=") && a.value == "native";
  });
}
Result<Configuration> probeConfiguration(CompileCommand c, std::string kind, const ProbeOptions& options) {
  auto probe = probeCompiler(c.compiler, c, options);
  if (!probe.ok()) return probe.error();
  Configuration result;
  result.kind = std::move(kind); result.command = std::move(c); result.probe = std::move(probe.value());
  auto& p = result.facts;
  p.name = "configuration"; p.compiler = result.probe.identity; p.triple = result.probe.triple;
  p.dialect = result.probe.dialect;
  // A1/A2 library policy for the supported target families, also needed by
  // satisfaction reruns. Unknown targets retain the conservative intersection.
  if (p.triple.find("mingw") != p.triple.npos || p.triple.find("cygwin") != p.triple.npos)
    p.libraries = {"mingw-w64", "libstdc++"};
  else if (p.triple.find("linux") != p.triple.npos)
    p.libraries = {"glibc", "libstdc++"};
  else if (p.triple.find("darwin") != p.triple.npos)
    p.libraries = {"macos-libc", "libstdc++"};  // Homebrew GCC: libstdc++ headers too.
  // Complete registered local GCCs supply exhaustive observations. Unsupported
  // releases remain approximate, just like an incomplete snapshot registry.
  p.reproduced = !specialBuiltins(p.compiler).empty();
  p.snapshot = "observed";
  p.predefined = result.probe.macros;
  p.macroOperations = result.command.localMacros();
  for (const auto& [name, macro] : result.probe.macros)
    p.snapshotFacts[name] = {MacroState::known, macro, {FactOrigin::compilerBuiltin}};
  for (const auto& [name, macro] : result.probe.startupMacros)
    p.snapshotFacts[name] = {MacroState::known, macro, {FactOrigin::startupHeader}};
  for (const auto& [name, defined] : result.probe.special) if (!p.snapshotFacts.contains(name))
    p.snapshotFacts[name] = {defined ? MacroState::definedUnknown : MacroState::undefined, {}, {FactOrigin::specialBuiltin}};
  for (const auto& op : p.macroOperations) {
    const auto name = op.value.substr(0, op.value.find_first_of("(="));
    if (result.probe.startupMacros.contains(name)) continue;
    if (op.option == "-U") p.snapshotFacts[name] = {MacroState::undefined, {}, {FactOrigin::commandOperation}};
    else if (result.probe.macros.contains(name)) {
      p.judgeMacros[name] = result.probe.macros.at(name);
      p.snapshotFacts[name] = {MacroState::known, p.judgeMacros[name], {FactOrigin::commandOperation}};
    }
  }
  result.argv.push_back(pathToUtf8(result.command.compiler));
  for (const auto& a : result.command.args) if (a.classification != Class::input && a.classification != Class::controlled) {
    result.argv.insert(result.argv.end(), a.spelling.begin(), a.spelling.end());
    // Dialect is recorded separately. Preserve every other configuration flag
    // for the same scanned-build coverage check used by judge profiles.
    if (a.option != "-std=") p.flags.insert(p.flags.end(), a.spelling.begin(), a.spelling.end());
  }
  return result;
}
Result<CompileCommand> flatCommand(const CompileCommand& local, const Profile* p,
                                  const std::filesystem::path& compiler, bool check) {
  std::vector<std::string> argv{pathToUtf8(compiler)};
  for (const auto& a : local.args) {
    if (a.classification == Class::input) { argv.push_back(pathToUtf8(local.source)); continue; }
    if (a.classification == Class::controlled || a.option == "-I" || a.option == "-iquote") continue;
    if (p && (a.option == "-D" || a.option == "-U" || a.option == "-std=")) continue;
    if (p && check && (a.classification == Class::libraries || a.option == "-l" || a.option == "-static" || a.option == "-static-libgcc" || a.option == "-static-libstdc++" || a.option == "-s")) continue;
    for (const auto& word : a.spelling) argv.push_back(word);
  }
  const auto profileBegin = argv.size();
  if (p) {
    argv.push_back("-std=" + p->dialect.name);
    argv.insert(argv.end(), p->flags.begin(), p->flags.end());
  }
  auto result = parseCompileCommand(argv, local.cwd);
  if (result.ok() && p) {
    std::size_t word = 1;
    for (auto& a : result.value().args) {
      // Count argv words, not arguments: local paired options must not shift
      // the profile boundary or exempt a same-spelled local occurrence.
      if (word >= profileBegin && a.classification == Class::unmodelled &&
          a.spelling.size() == 1 && std::find(p->inert.begin(), p->inert.end(), a.spelling.front()) != p->inert.end())
        a.profilePreprocessingInert = true;
      word += a.spelling.size();
    }
  }
  // Reuse the command parser's harmless link classifications (e.g. -lm).
  // Only the explicit profile-only -Wl allowlist bypasses that parser's
  // rejection. Opaque options retain the external-library classification.
  if (result.ok() && p && check) for (const auto& flag : p->link) {
    if (harmlessProfileLinkOption(flag, *p) ||
        (flag.starts_with("-l") && !prefixedWindowsSymbols(*p) &&
         std::find(p->link.begin(), p->link.end(), "-static") != p->link.end() &&
         p->auditedLinkLibraries.contains(flag.substr(2)))) {
      result.value().args.push_back({{flag}, Class::harmless, flag, {}});
      continue;
    }
    auto parsed = parseCompileCommand({pathToUtf8(compiler), pathToUtf8(local.source), flag}, local.cwd);
    if (parsed.ok() && parsed.value().args.back().classification == Class::harmless)
      result.value().args.push_back(std::move(parsed.value().args.back()));
    else result.value().args.push_back({{flag}, Class::libraries, flag, {}});
  }
  return result;
}
Result<bool> satisfies(const Configuration& c, const InlineResult& raw, const CompileCommand& command,
                       const ResolveResult& resolution, ConditionEvaluator& evaluator,
                       std::optional<std::chrono::steady_clock::time_point> deadline, ResolveResult* observed,
                       bool assumeLibraryMacroValues) {
  ResolveOptions options; options.profile = &c.facts; options.deadline = deadline;
  options.assumeLibraryMacroValues = assumeLibraryMacroValues;
  options.libraryAgreementOnly = true;
  auto rerun = resolveConditions(raw, command, evaluator, options);
  if (!rerun.ok()) return rerun.error();
  const bool equal = sameDecisions(resolution, rerun.value());
  if (observed) *observed = std::move(rerun.value());
  return equal;
}
bool targetEquivalent(const Configuration& c, const Profile* p, bool hostCommand) {
  if (!p || !p->reproduced || hostCommand || hostDependent(c.command) ||
      c.probe.identity.family != p->compiler.family || c.probe.identity.major != p->compiler.major ||
      c.probe.identity.minor != p->compiler.minor || c.probe.identity.patch != p->compiler.patch ||
      !compatibleProfileTriple(p->triple, c.probe.triple) || c.probe.dialect.name != p->dialect.name) return false;
  // Equality is exhaustive, not just agreement on facts used in conditions.
  if (c.probe.macros != p->predefined) return false;
  for (const auto& name : specialBuiltins(p->compiler)) {
    auto observed = c.probe.special.find(name);
    auto saved = p->snapshotFacts.find(name);
    if (observed == c.probe.special.end() || saved == p->snapshotFacts.end()) return false;
    const bool defined = saved->second.state == MacroState::known || saved->second.state == MacroState::definedUnknown;
    if (observed->second != defined) return false;
  }
  // Caller configurations include full flags. Raw's local command must itself
  // contain them in order; coincidentally equal dumps cannot replace this check.
  std::size_t index = 1;
  for (const auto& flag : p->flags) {
    while (index < c.argv.size() && c.argv[index] != flag) ++index;
    if (index == c.argv.size()) return false;
    ++index;
  }
  return true;
}
} // namespace distill
