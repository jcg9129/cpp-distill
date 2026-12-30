// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace distill::prune_cache {
// Values are opaque to the persistence layer. The worker supplies the evaluator;
// an unknown operation, failed evaluation or exception always invalidates a hit.
struct Observation {
  std::string operation, path, argument, value;
  auto operator<=>(const Observation&) const = default;
};
using Evaluator = std::function<std::optional<std::string>(const Observation&)>;
struct Recording {
  std::vector<Observation> observations;
  std::string refusal;
  void refuse(std::string reason) { if (refusal.empty()) refusal = std::move(reason); }
  void add(Observation);
};
struct Entry {
  std::string key, output;
  std::vector<Observation> observations;
};
// Length framing is also used by the LLVM observation adapter.
std::string pack(const std::vector<std::string>&);
std::optional<std::vector<std::string>> unpack(std::string_view);
std::string key(std::string_view executableDigest, std::string_view input,
                const std::map<std::string,std::optional<std::string>>& environment,
                std::string_view loadedCodeIdentity);
std::string encode(Entry);
std::optional<Entry> decode(std::string_view);
bool revalidate(const std::vector<Observation>&, const Evaluator&) noexcept;
std::optional<Entry> lookup(const std::filesystem::path&, std::string_view key, const Evaluator&) noexcept;
bool store(const std::filesystem::path&, Entry) noexcept;
std::optional<std::string> readFile(const std::filesystem::path&, std::size_t limit = 512 * 1024 * 1024) noexcept;
} // namespace distill::prune_cache
