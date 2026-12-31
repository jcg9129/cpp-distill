// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/cache.h"
#include "core/path.h"
#include "core/profile/sha256.h"
#include "core/temporary.h"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <thread>

namespace distill::prune_cache {
namespace {
constexpr std::string_view schema = "cpp-distill-prune-cache-2";
constexpr std::size_t limit = 512 * 1024 * 1024;
bool digest(std::string_view s) {
  return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}
}
std::string pack(const std::vector<std::string>& fields) {
  std::string out;
  for (const auto& f : fields) out += std::to_string(f.size()) + ':' + f;
  return out;
}
std::optional<std::vector<std::string>> unpack(std::string_view s) {
  std::vector<std::string> out;
  if (s.size() > limit) return {};
  while (!s.empty()) {
    const auto colon = s.find(':');
    if (colon == s.npos || colon == 0 || colon > 10 || (colon > 1 && s.front() == '0')) return {};
    std::size_t n = 0;
    const auto r = std::from_chars(s.data(),s.data()+colon,n);
    if (r.ec != std::errc{} || r.ptr != s.data()+colon || n > s.size()-colon-1 || out.size() >= 1000000) return {};
    s.remove_prefix(colon+1); out.emplace_back(s.substr(0,n)); s.remove_prefix(n);
  }
  return out;
}
std::string key(std::string_view executable, std::string_view input,
                const std::map<std::string,std::optional<std::string>>& environment,
                std::string_view loadedCodeIdentity) {
  std::vector<std::string> fields{std::string(schema),std::string(executable),std::string(input),std::string(loadedCodeIdentity)};
  for (const auto& [name,value] : environment) {
    fields.push_back(name); fields.push_back(value ? "set" : "unset"); fields.push_back(value.value_or(""));
  }
  return detail::sha256(pack(fields));
}
void Recording::add(Observation o) {
  if (observations.size() >= 100000) { refuse("observation limit"); return; }
  observations.push_back(std::move(o));
}
std::string encode(Entry e) {
  std::sort(e.observations.begin(),e.observations.end());
  e.observations.erase(std::unique(e.observations.begin(),e.observations.end()),e.observations.end());
  std::vector<std::string> fields{std::string(schema),e.key,e.output};
  for (const auto& o : e.observations) fields.push_back(pack({o.operation,o.path,o.argument,o.value}));
  const auto body = pack(fields);
  return detail::sha256(body) + '\n' + body;
}
std::optional<Entry> decode(std::string_view bytes) {
  if (bytes.size() < 65 || bytes[64] != '\n' || bytes.substr(0,64) != detail::sha256(bytes.substr(65))) return {};
  auto fields = unpack(bytes.substr(65));
  if (!fields || fields->size() < 3 || (*fields)[0] != schema || !digest((*fields)[1]) || fields->size() > 100003) return {};
  Entry e{(*fields)[1],std::move((*fields)[2]),{}};
  for (std::size_t i = 3; i < fields->size(); ++i) {
    auto f = unpack((*fields)[i]);
    if (!f || f->size() != 4 || (*f)[0].empty()) return {};
    e.observations.push_back({std::move((*f)[0]),std::move((*f)[1]),std::move((*f)[2]),std::move((*f)[3])});
  }
  if (!std::is_sorted(e.observations.begin(),e.observations.end())) return {};
  return e;
}
bool revalidate(const std::vector<Observation>& observations, const Evaluator& evaluate) noexcept {
  try {
    for (const auto& o : observations) {
      const auto now = evaluate(o);
      if (!now || *now != o.value) return false;
    }
    return true;
  } catch (...) { return false; }
}
std::optional<std::string> readFile(const std::filesystem::path& path, std::size_t cap) noexcept {
  try {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path,ec) || ec) return {};
    std::ifstream f(path,std::ios::binary);
    if (!f) return {};
    std::string bytes; char buffer[16384];
    while (f.read(buffer,sizeof(buffer)) || f.gcount()) {
      if (static_cast<std::size_t>(f.gcount()) > cap - bytes.size()) return {};
      bytes.append(buffer,static_cast<std::size_t>(f.gcount()));
    }
    if (!f.eof()) return {};
    return bytes;
  } catch (...) { return {}; }
}
std::optional<Entry> lookup(const std::filesystem::path& root, std::string_view k, const Evaluator& evaluate) noexcept {
  try {
    if (!digest(k)) return {};
    std::error_code ec;
    const auto dir = root / std::string(schema) / std::string(k);
    for (std::filesystem::directory_iterator it(dir,ec), end; !ec && it != end; it.increment(ec)) {
      const auto name = pathToUtf8(it->path().filename());
      if (name.size() != 70 || !name.ends_with(".entry") || !digest(std::string_view(name).substr(0,64))) continue;
      const auto bytes = readFile(it->path());
      if (!bytes || detail::sha256(*bytes) != name.substr(0,64)) continue;
      auto e = decode(*bytes);
      if (e && e->key == k && revalidate(e->observations,evaluate)) return e;
    }
  } catch (...) {}
  return {};
}
bool store(const std::filesystem::path& root, Entry e) noexcept {
  try {
    if (!digest(e.key)) return false;
    const auto bytes = encode(e);
    if (bytes.size() > limit) return false;
    const auto dir = root / std::string(schema) / e.key;
    std::filesystem::create_directories(dir);
    TemporaryDirectory staging(".tmp-",dir);
    const auto tmp = staging.path / "entry";
    std::ofstream f(tmp,std::ios::binary); f << bytes; f.close();
    if (!f) return false;
    const auto destination = dir / (detail::sha256(bytes) + ".entry");
    // The name is the content hash, so any complete file there holds these
    // bytes. On Windows a concurrent identical writer can hold the destination
    // open or be replacing it (sharing violation on rename and read alike):
    // retry briefly, then report "not stored", which only skips caching.
    for (int attempt = 0;; ++attempt) {
      std::error_code ec; std::filesystem::rename(tmp,destination,ec);
      if (!ec || readFile(destination) == std::optional<std::string>{bytes}) return true;
      if (attempt == 20) return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(5 * (attempt + 1)));
    }
  } catch (...) { return false; }
}
} // namespace distill::prune_cache
