// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/names/portable_traits.h"
#include <set>
#include <sstream>
#include <stdexcept>
namespace distill {
namespace embedded { extern const std::string_view portableTraits, portableTraitsDigest; }
namespace {
std::string normalize(std::string_view d) {
  if (d.starts_with("gnu++")) return "c++" + std::string(d.substr(5));
  return std::string(d);
}
}
const PortableTrait* PortableTraits::find(std::string_view dialect, std::string_view name, bool targetEqual) const {
  for (const auto& row : entries)
    if (row.dialect == normalize(dialect) && row.name == name && row.verification == "verified" &&
        (row.facts == "strict" || targetEqual)) return &row;
  return nullptr;
}
Result<PortableTraits> parsePortableTraits(std::string_view text) {
  PortableTraits result;
  std::istringstream in{std::string(text)}; std::string line;
  std::set<std::string> keys, dialects;
  while (std::getline(in,line)) {
    if (line.starts_with("# version: ")) result.version = line.substr(11);
    if (line.empty() || line.starts_with('#')) continue;
    PortableTrait row; std::string extra; std::istringstream fields(line);
    if (!(fields >> row.dialect >> row.name >> row.classifier >> row.clause >> row.facts >> row.verification) || (fields >> extra) ||
        (row.dialect != "c++11" && row.dialect != "c++14" && row.dialect != "c++17" && row.dialect != "c++20" && row.dialect != "c++23") ||
        row.clause.size() < 3 || row.clause.front() != '[' || row.clause.back() != ']' ||
        (row.classifier != "category" && row.classifier != "identity" && row.classifier != "base" && row.classifier != "transform" && row.classifier != "opaque" && row.classifier != "integer-limit" && row.classifier != "container" && row.classifier != "element") ||
        (row.facts != "strict" && row.facts != "target-equal") ||
        (row.verification != "verified" && row.verification != "UNVERIFIED") || !keys.insert(row.dialect + ':' + row.name).second)
      return Error{"invalid portable-trait registry row: " + line};
    dialects.insert(row.dialect); result.entries.push_back(std::move(row));
  }
  if (result.version.empty() || dialects.size() != 5) return Error{"incomplete portable-trait registry"};
  return result;
}
const PortableTraits& embeddedPortableTraits() {
  static const auto value = [] {
    auto parsed = parsePortableTraits(embedded::portableTraits);
    if (!parsed.ok()) throw std::runtime_error(parsed.error().message);
    parsed.value().digest = std::string(embedded::portableTraitsDigest);
    return std::move(parsed.value());
  }();
  return value;
}
} // namespace distill
