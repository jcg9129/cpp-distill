// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/profile/profile.h"
#include "core/names/names.h"
#include <unordered_map>

namespace distill::detail {
// One resolver invocation's read-only profile. Never shared between reruns or
// retained on Profile, whose public fields can change between invocations.
class InitialFacts {
  const Profile& profile;
  std::unordered_map<std::string, MacroFact> facts;
public:
  explicit InitialFacts(const Profile& p) : profile(p) {}
  const MacroFact& get(const std::string& name) {
    const auto found = facts.find(name);
    if (found != facts.end()) return found->second;
    return facts.emplace(name, profile.initialState(name)).first->second;
  }
};
struct NamePolicy {
  bool standard = false, identityName = false, identity = false, protectedUser = false;
};
// Classification depends only on the name and this invocation's extension and
// library policy, never on a path's evolving macro state.
class NamePolicies {
  const NameLists& lists;
  const std::vector<std::string> libraries;
  std::unordered_map<std::string, NamePolicy> policies;
public:
  NamePolicies(const NameLists& n, std::vector<std::string> libs)
      : lists(n), libraries(std::move(libs)) {}
  const NamePolicy& get(const std::string& name) {
    const auto found = policies.find(name);
    if (found != policies.end()) return found->second;
    return policies.emplace(name, NamePolicy{isStandardMacroName(name), isIdentityMacroName(name),
        isIdentityMacro(name, libraries), lists.protectedUserMacro(name, libraries)}).first->second;
  }
};
} // namespace distill::detail
