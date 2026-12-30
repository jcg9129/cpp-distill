// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/validate/preprocess.h"

// Owning parser and comparison from before the fast comparison path. Keep this
// independent of the comparison implementation: it is the differential oracle.
namespace distill::testing {
inline Result<bool> comparePreprocessedReference(std::string_view left, std::string_view right, FileMapper map = {}) {
  auto a = parsePreprocessed(left, map), b = parsePreprocessed(right, map);
  if (!a.ok()) return a.error();
  if (!b.ok()) return b.error();
  std::size_t i = 0;
  while (i < a.value().size() && i < b.value().size() && a.value()[i] == b.value()[i]) ++i;
  if (i == a.value().size() && i == b.value().size()) return true;
  auto show = [i](const auto& ts) {
    if (i == ts.size()) return std::string("<end>");
    const auto& t = ts[i]; return t.text + " at " + t.location.file + ":" + std::to_string(t.location.line);
  };
  return Error{"preprocess difference at token " + std::to_string(i) + ": left " + show(a.value()) + "; right " + show(b.value())};
}
inline Result<bool> compareUnmarkedPreprocessedReference(std::string_view marked, std::string_view unmarked) {
  auto a = parsePreprocessed(marked), b = parsePreprocessed(unmarked);
  if (!a.ok()) return a.error();
  if (!b.ok()) return b.error();
  const auto& x = a.value(); const auto& y = b.value();
  for (std::size_t i = 0; i < x.size() || i < y.size(); ++i) {
    auto show = [i](const auto& ts) {
      if (i == ts.size()) return std::string("<end>");
      const auto& t = ts[i]; return t.text + " at " + t.location.file + ":" + std::to_string(t.location.line);
    };
    if (i == x.size() || i == y.size() || x[i].text != y[i].text || x[i].pragmaBoundary != y[i].pragmaBoundary ||
        (x[i].location.file == y[i].location.file && x[i].location.line != y[i].location.line))
      return Error{"unmarked preprocess difference at token " + std::to_string(i) + ": marked " + show(x) + "; unmarked " + show(y)};
  }
  return true;
}
} // namespace distill::testing
