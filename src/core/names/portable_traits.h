// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/result.h"
#include <string>
#include <string_view>
#include <vector>
namespace distill {
struct PortableTrait {
  std::string dialect, name, classifier, clause, facts, verification;
};
struct PortableTraits {
  std::string version, digest;
  std::vector<PortableTrait> entries;
  const PortableTrait* find(std::string_view dialect, std::string_view name, bool targetEqual) const;
};
Result<PortableTraits> parsePortableTraits(std::string_view);
const PortableTraits& embeddedPortableTraits();
} // namespace distill
