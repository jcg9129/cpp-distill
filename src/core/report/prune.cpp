// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/report/prune.h"
#include "core/names/adl.h"
#include "core/names/library_operations.h"
#include "core/library/library.h"
#include <algorithm>
#include <iomanip>
#include <numeric>
#include <sstream>
namespace distill {
Result<std::string> renderPruningReport(const PruningModel& m, const PruningResult& r) {
  if (m.families.size() != r.families.size()) return Error{"pruning report model/result mismatch"};
  std::ostringstream out;
  out << "pruning analysis (does not certify an artifact)\npolicy: " << r.policy
      << "\nADL registry: " << r.registryVersion << ' ' << r.registryDigest << "\ndialect coverage: " << r.dialect << "\nparse configuration:";
  for (const auto& a : m.parseArgv) out << ' ' << std::quoted(a);
  out << '\n';
  if (m.assumeDiscardedArms) {
    if (!r.assumptions.contains("A16")) out << "pruning assumption: A16 discarded-arms\n";
    out << "discarded-arms facts: " << (m.discardedArmsTargetEqual ? "target-equal" : "strict") << '\n';
    out << "discarded-arms gate: " << m.discardedArmsJudge << " CWG2518 " << m.discardedArmsGate
        << "; checking " << m.discardedArmsChecking << '\n';
    out << "inherited-CTAD gate: " << m.inheritedCtadGate << '\n';
    std::size_t count = 0, bytes = 0, tripwireBytes = 0, kept = 0;
    auto replaced = [&](std::size_t i) { return std::find(r.replacedArms.begin(),r.replacedArms.end(),i) != r.replacedArms.end(); };
    for (std::size_t i = 0; i < m.constexprArms.size(); ++i) {
      const auto& a = m.constexprArms[i];
      if (replaced(i)) { ++count; bytes += a.arm.end-a.arm.begin; tripwireBytes += armTripwire(m,a).size(); } else ++kept;
    }
    out << "discarded-arms: replaced=" << count << " bytes=" << bytes << " tripwire-bytes=" << tripwireBytes
        << " restored=" << r.restoredArms << " kept=" << kept << '\n';
    for (std::size_t i = 0; i < m.constexprArms.size(); ++i) {
      const auto& a = m.constexprArms[i];
      out << "arm " << (a.original ? a.original->file : "flat.cpp") << ':' << (a.original ? a.original->line : 0)
          << (a.thenArm ? " then: " : " else: ") << (replaced(i) ? "replaced" : "kept")
          << " (" << (a.wouldRemove && !replaced(i) ?
              (!r.disabledReasons.empty() ? "pruning disabled" :
               r.restoredArms && armTripwire(m,a).size() >= a.arm.end-a.arm.begin ? "restored (no gain)" : "enclosing declaration removed") : a.reason)
          << (replaced(i) && a.requirementBounded ? "; A20" : "") << ")\n";
    }
    if (!m.discardedArmsTrace.empty()) {
      out << "D3g system-use trace (first discovery; R ids are local to this report):\n";
      for (const auto& line : m.discardedArmsTrace) out << "  " << line << '\n';
      out << "end D3g system-use trace\n";
    }
  } else out << "pruning assumption disabled: A16 discarded-arms (--no-assume=discarded-arms)\n";
  if (m.assumeConstrainedOutMembers) {
    out << "pruning assumption: A18 constrained-out-members\n";
    std::size_t count = 0, bytes = 0, kept = 0, tripwireBytes = 0;
    std::set<std::pair<std::size_t,std::string>> tripwires;
    auto removed = [&](auto i) { return std::find(r.removedConstructors.begin(),r.removedConstructors.end(),i) != r.removedConstructors.end(); };
    for (std::size_t i = 0; i < m.constrainedConstructors.size(); ++i) {
      const auto& c = m.constrainedConstructors[i];
      if (removed(i)) {
        ++count;
        for (auto range : c.declarations) bytes += range.end-range.begin;
        if (tripwires.emplace(c.classDefinition.begin,c.deadText).second) tripwireBytes += constructorTripwire(c).size();
      } else ++kept;
    }
    out << "constrained-out: removed=" << count << " bytes=" << bytes << " tripwires=" << tripwires.size()
        << " tripwire-bytes=" << tripwireBytes << " restored=" << r.restoredConstructors.size() << " kept=" << kept << '\n';
    for (std::size_t i = 0; i < m.constrainedConstructors.size(); ++i) {
      const auto& c = m.constrainedConstructors[i];
      out << "ctor " << (c.original ? c.original->file : "flat.cpp") << ':' << (c.original ? c.original->line : 0)
          << ' ' << c.className << ": ";
      if (removed(i)) {
        out << "removed (dead " << c.deadText << " in " << c.specializationCount << " specializations";
        if (c.reason.starts_with("tried:")) out << "; " << c.reason;
        out << ")\n";
      } else {
        out << "kept (";
        if (c.wouldRemove) out << (!r.disabledReasons.empty() ? "pruning disabled" :
            std::find(r.restoredConstructors.begin(),r.restoredConstructors.end(),i) != r.restoredConstructors.end() ?
            "restored (no gain)" : "enclosing declaration removed") << "; ";
        out << c.reason << ")\n";
      }
    }
  } else out << "pruning assumption disabled: A18 constrained-out-members (--no-assume=constrained-out-members)\n";
  if (m.assumeUninstantiatedBodies) {
    out << "pruning assumption: A19 uninstantiated-bodies\n";
    std::size_t bytes = 0;
    for (auto i : r.stubbedBodies) bytes += m.uninstantiatedBodies[i].byteCount;
    out << "stubbed-bodies: stubbed=" << r.stubbedBodies.size() << " bytes=" << bytes
        << " stub-bytes=" << r.stubbedBodies.size()*uninstantiatedBodyStub.size()
        << " restored=" << r.restoredBodies.size() << " kept=" << m.uninstantiatedBodies.size()-r.stubbedBodies.size() << '\n';
    for (std::size_t i = 0; i < m.uninstantiatedBodies.size(); ++i) {
      const auto& b = m.uninstantiatedBodies[i];
      const bool stubbed = std::find(r.stubbedBodies.begin(),r.stubbedBodies.end(),i) != r.stubbedBodies.end();
      out << "body " << (b.original ? b.original->file : "flat.cpp") << ':' << (b.original ? b.original->line : 0)
          << ' ' << b.entityName << ": " << (stubbed ? "stubbed" : "kept") << " (";
      if (!stubbed && b.wouldStub) out << (!r.disabledReasons.empty() ? "pruning disabled" :
          std::find(r.restoredBodies.begin(),r.restoredBodies.end(),i) != r.restoredBodies.end() ?
          "restored (no gain)" : "enclosing declaration removed") << "; ";
      out << b.reason << (stubbed && b.requirementBounded ? "; A20" : "") << ")\n";
    }
  } else out << "pruning assumption disabled: A19 uninstantiated-bodies (--no-assume=uninstantiated-bodies)\n";
  if (m.assumeRequirementBoundedOperations) {
    // A20 narrows the D3g/D3i system-use body seeds (design §4.7); "; A20"
    // marks a decision that exists only because of that narrowing.
    std::size_t arms = 0, bodies = 0;
    for (auto i : r.replacedArms) arms += m.constexprArms[i].requirementBounded;
    for (auto i : r.stubbedBodies) bodies += m.uninstantiatedBodies[i].requirementBounded;
    out << "pruning assumption: A20 requirement-bounded-operations (registry " << embeddedLibraryOperations().version << ")\n";
    out << "requirement-bounded: arms=" << arms << " bodies=" << bodies << '\n';
    for (const auto& line : m.requirementBoundedClasses) out << line << '\n';
  } else out << "pruning assumption disabled: A20 requirement-bounded-operations (--no-assume=requirement-bounded-operations)\n";
  if (m.assumeArityDeadGuides) {
    // Policy D3j: no new assumption; removals rely on widened A6 (§1.3).
    std::size_t bytes = 0;
    for (auto i : r.removedGuides) for (auto range : m.arityDeadGuides[i].declarations) bytes += range.end-range.begin;
    out << "arity-dead-guides: removed=" << r.removedGuides.size() << " bytes=" << bytes
        << " kept=" << m.arityDeadGuides.size()-r.removedGuides.size() << '\n';
    for (std::size_t i = 0; i < m.arityDeadGuides.size(); ++i) {
      const auto& g = m.arityDeadGuides[i];
      const bool removed = std::find(r.removedGuides.begin(),r.removedGuides.end(),i) != r.removedGuides.end();
      out << "guide " << (g.original ? g.original->file : "flat.cpp") << ':' << (g.original ? g.original->line : 0)
          << ' ' << g.className << ": ";
      if (removed) out << "removed (" << g.reason << ")\n";
      else if (g.wouldRemove) out << (!r.disabledReasons.empty() ? "kept (pruning disabled)\n" : "removed with its family\n");
      else out << "kept (" << g.reason << ")\n";
    }
  } else out << "pruning policy disabled: D3j arity-dead-guides (--no-assume=arity-dead-guides)\n";
  out << "member pruning: " << (r.memberDisabledReasons.empty() && r.disabledReasons.empty() ? "enabled" : "disabled") << '\n';
  out << "library-spelled identifier names: " << m.libraryMemberNames.size() << '\n';
  out << "library member inventory: " << embeddedLibraryData().memberInventoryProvenance << '\n';
  for (const auto& why : r.memberDisabledReasons) out << "member pruning disabled: " << why << '\n';
  for (const auto& a : m.untranslatedOptions) out << "untranslated parse option: " << a << '\n';
  for (const auto& why : r.disabledReasons) out << "pruning disabled: " << why << '\n';
  if (!m.assumeInstantiationEffects)
    out << "pruning assumption disabled: A11 instantiation-effects (--no-assume=instantiation-effects)\n";
  if (!m.assumeLibrarySpelledMembers)
    out << "pruning assumption disabled: A12 library-spelled-members (--no-assume=library-spelled-members)\n";
  if (!m.assumeUnspelledFunctions)
    out << "pruning assumption disabled: D3f unspelled-functions (--no-assume=unspelled-functions)\n";
  if (m.assumeUnspelledFunctions && r.disabledReasons.empty())
    out << "rule3-unkept: declarations=" << r.rule3UnkeptDeclarations << " bytes=" << r.rule3UnkeptBytes << '\n';
  out << "pruning policy" << (m.assumeIdempotentStandardHeaders ? ": " : " disabled: ")
      << "idempotent-standard-headers" << (m.assumeIdempotentStandardHeaders ? "" : " (--no-assume=idempotent-standard-headers)") << '\n';
  if (!m.assumeUnobservedGuardMacros)
    out << "pruning assumption disabled: A14 unobserved-guard-macros (--no-assume=unobserved-guard-macros)\n";
  out << "idempotent-includes-removed: lines=" << r.trimming.includeLines << " bytes=" << r.trimming.includeBytes << '\n';
  out << "guard-defines-removed: lines=" << r.trimming.guardLines << " bytes=" << r.trimming.guardBytes << '\n';
  for (const auto& a : r.assumptions) out << "pruning assumption: " << assumptionLabel(a) << '\n';
  out << "extension coverage:\n" << embeddedExtensionCoverage();
  for (FamilyId id = 0; id < m.families.size(); ++id) {
    const auto& f = m.families[id]; const auto& kept = r.families[id];
    out << "family " << id << ' ' << std::quoted(f.label) << ": " << kept.reason;
    if (kept.cause != noFamily) out << "; cause=" << kept.cause;
    if (kept.initialCause != noFamily) out << "; initial=" << kept.initialCause;
    if (f.original) out << "; " << f.original->file << ':' << f.original->line;
    out << '\n';
  }
  // Same-name overloads, redeclarations and specializations are a single unit.
  // Ordinary family lines above retain the per-declaration provenance.
  std::vector<FamilyId> parent(m.families.size()); std::iota(parent.begin(),parent.end(),0);
  auto find = [&](FamilyId id) { while (parent[id] != id) { parent[id] = parent[parent[id]]; id = parent[id]; } return id; };
  for (auto [a,b] : m.unions) { a = find(a); b = find(b); if (a != b) parent[b] = a; }
  std::map<std::pair<FamilyId,std::string>,std::vector<FamilyId>> units;
  for (FamilyId id = 0; id < m.families.size(); ++id) if (m.families[id].memberOf != noFamily)
    units[{find(id),m.families[id].memberName}].push_back(id);
  std::size_t keptUnits = 0, removedUnits = 0;
  for (const auto& [key,ids] : units) {
    (void)key;
    const auto id = ids.front(); const auto& f = m.families[id]; const auto& kept = r.families[id];
    if (kept.kept) ++keptUnits; else ++removedUnits;
    auto cause = id;
    for (std::size_t steps = 0; steps < m.families.size() && r.families[cause].reason == "family aggregation" && r.families[cause].cause != noFamily; ++steps)
      cause = r.families[cause].cause;
    auto reason = r.families[cause].reason;
    if (!kept.kept && reason.starts_with("removed: ")) reason.erase(0,9);
    if (kept.kept && reason.starts_with("name:")) reason = "D3e rule 5: " + reason;
    else if (kept.kept && (reason.starts_with("AST:") || reason.starts_with("dependent name:"))) reason = "D3e rule 6: " + reason;
    std::size_t bytes = 0;
    for (auto part : ids) for (auto range : m.families[part].ranges) bytes += range.end-range.begin;
    out << "member unit " << id << ' ' << std::quoted(f.label) << ' ' << std::quoted(f.memberName)
        << ": " << (kept.kept ? "blocked: " : "removed: ") << reason << "; bytes=" << bytes << '\n';
  }
  out << "member units kept=" << keptUnits << " removed=" << removedUnits << '\n';
  out << "unique family bytes kept=" << r.keptBytes << " removed=" << r.removedBytes << '\n';
  const auto structural = m.text.size() - r.keptBytes - r.removedBytes;
  out << "structural source bytes " << structural << " (shells, directives, trivia and provenance markers; separate from family ownership)\n";
  out << "primary structural bytes " << structural << " structural retention\n";
  out << "transitive structural bytes " << structural << " structural retention\n";
  for (const auto& [reason,bytes] : r.primaryBytes) out << "primary bytes " << std::quoted(reason) << ' ' << bytes << '\n';
  for (const auto& [reason,bytes] : r.transitiveBytes) out << "transitive bytes " << std::quoted(reason) << ' ' << bytes << '\n';
  return out.str();
}
}
