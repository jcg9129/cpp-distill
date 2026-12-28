// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/profile/profile.h"

namespace distill {
bool reservedLinkSymbol(std::string_view symbol) {
  // Even a std entity can be a permitted specialization involving user types.
  // Mangled forced symbols therefore require an explicit audit bind.
  if (symbol.starts_with("_Z")) return false;
  return symbol.starts_with("DW.ref.") || symbol.starts_with("__") ||
         (symbol.size() > 1 && symbol[0] == '_' && symbol[1] >= 'A' && symbol[1] <= 'Z');
}
} // namespace distill
