// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/result.h"
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>
namespace distill {
// A20 requirement-bounded operations (design §1.3, §4.7 System use): the
// operations a standard entity's specification applies to the user types
// handed to it, beyond the core set K. Unknown entities fail closed.
enum class OperationRole { element, range, iterator, callable };
struct LibraryOperation {
  std::string dialect, entity, kind, clause, verification;
  // kind "algorithm": one role per argument, by call arity; arity "n"
  // (variadicArity) repeats the last role for the remaining arguments.
  std::map<std::size_t,std::vector<OperationRole>> roles;
  static constexpr std::size_t variadicArity = static_cast<std::size_t>(-1);
  // The role of argument index of a call with arity arguments, if any.
  const OperationRole* role(std::size_t arity, std::size_t index) const;
  // kind "container": member templates (or the class name, for its
  // constructors) that forward constructor arguments.
  std::set<std::string,std::less<>> forwarding;
  // Operator spellings beyond K ("==", "<", "()", ...).
  std::set<std::string,std::less<>> operations;
};
struct LibraryOperations {
  std::string version, digest;
  std::vector<LibraryOperation> entries;
  // Verified rows only; the dialect is normalized (gnu++NN = c++NN).
  const LibraryOperation* find(std::string_view dialect, std::string_view entity) const;
  bool supports(std::string_view dialect) const;
};
Result<LibraryOperations> parseLibraryOperations(std::string_view);
const LibraryOperations& embeddedLibraryOperations();
} // namespace distill
