// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/names/library_operations.h"
#include <algorithm>
#include <sstream>
#include <stdexcept>
namespace distill {
namespace embedded { extern const std::string_view libraryOperations, libraryOperationsDigest; }
namespace {
std::string normalize(std::string_view d) {
  if (d.starts_with("gnu++")) return "c++" + std::string(d.substr(5));
  return std::string(d);
}
std::vector<std::string> split(std::string_view s, char separator) {
  std::vector<std::string> result;
  for (std::size_t begin = 0;;) {
    const auto end = s.find(separator,begin);
    result.emplace_back(s.substr(begin,end == s.npos ? s.npos : end-begin));
    if (end == s.npos) return result;
    begin = end+1;
  }
}
bool operatorSpelling(std::string_view s) {
  static const std::set<std::string,std::less<>> known{
    "==","!=","<",">","<=",">=","<=>","()","+","-","*","/","%","++","--","<<",">>","!","&&","||","[]","->","~","^","|"};
  return known.contains(s);
}
}
const OperationRole* LibraryOperation::role(std::size_t arity, std::size_t index) const {
  if (const auto exact = roles.find(arity); exact != roles.end()) return index < exact->second.size() ? &exact->second[index] : nullptr;
  if (const auto variadic = roles.find(variadicArity); variadic != roles.end() && !variadic->second.empty())
    return &variadic->second[std::min(index,variadic->second.size()-1)];
  return nullptr;
}
const LibraryOperation* LibraryOperations::find(std::string_view dialect, std::string_view entity) const {
  const auto d = normalize(dialect);
  for (const auto& row : entries)
    if (row.dialect == d && row.entity == entity && row.verification == "verified") return &row;
  return nullptr;
}
bool LibraryOperations::supports(std::string_view dialect) const {
  const auto d = normalize(dialect);
  for (const auto& row : entries) if (row.dialect == d) return true;
  return false;
}
Result<LibraryOperations> parseLibraryOperations(std::string_view text) {
  LibraryOperations result;
  std::istringstream in{std::string(text)}; std::string line;
  std::set<std::string> keys;
  while (std::getline(in,line)) {
    if (line.starts_with("# version: ")) result.version = line.substr(11);
    if (line.empty() || line.starts_with('#')) continue;
    LibraryOperation row; std::string roles, operations, extra; std::istringstream fields(line);
    const Error bad{"invalid library-operation registry row: " + line};
    if (!(fields >> row.dialect >> row.entity >> row.kind >> roles >> operations >> row.clause >> row.verification) || (fields >> extra) ||
        (row.dialect != "c++20" && row.dialect != "c++23") ||
        row.clause.size() < 3 || row.clause.front() != '[' || row.clause.back() != ']' ||
        (row.verification != "verified" && row.verification != "UNVERIFIED") || !keys.insert(row.dialect + ':' + row.entity).second)
      return bad;
    if (row.kind == "algorithm") {
      if (roles == "-") return bad;
      for (const auto& group : split(roles,';')) {
        const auto equals = group.find('=');
        if (equals == group.npos || equals == 0) return bad;
        std::size_t arity = 0;
        if (group.substr(0,equals) == "n") arity = LibraryOperation::variadicArity;
        else for (char c : group.substr(0,equals)) { if (c < '0' || c > '9') return bad; arity = arity*10 + (c-'0'); }
        std::vector<OperationRole> list;
        // "0=" is a call without arguments (declval<T>()).
        if (group.size() > equals+1) for (const auto& role : split(std::string_view(group).substr(equals+1),',')) {
          if (role == "element") list.push_back(OperationRole::element);
          else if (role == "range") list.push_back(OperationRole::range);
          else if (role == "iterator") list.push_back(OperationRole::iterator);
          else if (role == "callable") list.push_back(OperationRole::callable);
          else return bad;
        }
        if ((arity != LibraryOperation::variadicArity && list.size() != arity) || !row.roles.emplace(arity,std::move(list)).second) return bad;
      }
    } else if (row.kind == "container") {
      if (roles != "-") for (const auto& name : split(roles,',')) if (name.empty() || !row.forwarding.insert(name).second) return bad;
    } else if (row.kind == "iterator" || row.kind == "test") {
      if (roles != "-") return bad;
    } else return bad;
    if (operations != "-") for (const auto& op : split(operations,','))
      if (!operatorSpelling(op) || !row.operations.insert(op).second) return bad;
    result.entries.push_back(std::move(row));
  }
  if (result.version.empty() || !result.supports("c++20") || !result.supports("c++23"))
    return Error{"incomplete library-operation registry"};
  return result;
}
const LibraryOperations& embeddedLibraryOperations() {
  static const auto value = [] {
    auto parsed = parseLibraryOperations(embedded::libraryOperations);
    if (!parsed.ok()) throw std::runtime_error(parsed.error().message);
    parsed.value().digest = std::string(embedded::libraryOperationsDigest);
    return std::move(parsed.value());
  }();
  return value;
}
} // namespace distill
