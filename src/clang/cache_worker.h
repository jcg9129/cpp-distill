// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/result.h"
#include <filesystem>
#include <optional>
namespace distill {
// Both executable entry points use this. Cache selection is explicit on argv;
// only the outer CLI consults DISTILL_CACHE_DIR. Status uses an input sibling,
// never stdout/stderr (which remain the worker protocol).
Result<bool> runPruningWorker(const std::filesystem::path& input,
                              const std::optional<std::filesystem::path>& cacheDirectory,
                              bool standaloneDiagnostics = false,
                              const std::optional<std::filesystem::path>& timings = std::nullopt);
} // namespace distill
