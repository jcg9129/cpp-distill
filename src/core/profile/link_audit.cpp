// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/profile/profile.h"
#include <charconv>

namespace distill {
bool reservedLinkSymbol(std::string_view symbol) {
  if (symbol.starts_with("DW.ref.")) return true;
  if (!symbol.starts_with("_Z"))
    return symbol.starts_with("__") || (symbol.size() > 1 && symbol[0] == '_' && symbol[1] >= 'A' && symbol[1] <= 'Z');
  symbol.remove_prefix(2);
  // Special names for entities use the same name encoding after this prefix.
  for (auto prefix : {"TV", "TT", "TI", "TS", "GV", "TC"}) if (symbol.starts_with(prefix)) {
    symbol.remove_prefix(2); break;
  }
  if (symbol.starts_with('N')) {
    symbol.remove_prefix(1);
    while (!symbol.empty() && (symbol.front() == 'K' || symbol.front() == 'V' || symbol.front() == 'r' || symbol.front() == 'R' || symbol.front() == 'O')) symbol.remove_prefix(1);
    // Standard substitutions denote std entities, including streams/strings.
    if (symbol.size() >= 2 && symbol[0] == 'S' && std::string_view("tabsiod").find(symbol[1]) != symbol.npos) return true;
    // Plain namespace components. Stop at templates/substitutions rather than
    // accidentally treating a parameter/template argument as the entity name.
    bool first = true;
    while (!symbol.empty() && symbol.front() >= '0' && symbol.front() <= '9') {
      std::size_t length = 0;
      auto end = symbol.data() + symbol.size();
      auto [next, ec] = std::from_chars(symbol.data(), end, length);
      if (ec != std::errc{} || length == 0 || length > static_cast<std::size_t>(end - next)) return false;
      symbol.remove_prefix(next - symbol.data());
      const auto component = symbol.substr(0, length);
      symbol.remove_prefix(length);
      // A component before another component is a scope, not the final name.
      if (!symbol.empty() && symbol.front() != 'E' &&
          ((first && component == "std") || component.starts_with("__"))) return true;
      first = false;
    }
    return false;
  }
  return symbol.starts_with("St");
}
} // namespace distill
