// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/timings.h"
#include "core/path.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <thread>

namespace distill {
namespace {
std::string threadId() { std::ostringstream s; s << std::this_thread::get_id(); return s.str(); }
std::string json(std::string_view text) {
  constexpr char hex[] = "0123456789abcdef";
  std::string out = "\"";
  for (unsigned char c : text) {
    if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
    else if (c < 32) { out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
    else out += char(c);
  }
  return out + '"';
}
std::string role(const ProcessSpec& spec, std::string_view step) {
  if (std::find(spec.argv.begin(),spec.argv.end(),"--internal-prune") != spec.argv.end() ||
      std::find(spec.argv.begin(),spec.argv.end(),"--internal-condition") != spec.argv.end()) return "worker";
  if (pathToUtf8(spec.cwd.filename()).starts_with(".distill-native-")) return "native";
  if (spec.stdinFile || spec.argv.size() == 1) return "sample";
  for (const auto* flag : {"-v","-dumpmachine","-dM","-P","-dD"})
    if (std::find(spec.argv.begin(),spec.argv.end(),flag) != spec.argv.end()) return "probe";
  if (std::find(spec.argv.begin(),spec.argv.end(),"-E") != spec.argv.end()) {
    for (const auto& a : spec.argv) {
      const auto name = pathToUtf8(pathFromUtf8(a).filename());
      if (name == "raw.cpp") return "raw preprocess";
      if (name == "flat.cpp") return "flat preprocess";
    }
    return step == "raw checks" ? "raw preprocess" : "preprocess";
  }
  const auto output = std::find(spec.argv.begin(),spec.argv.end(),"-o");
  if (output != spec.argv.end() && output + 1 != spec.argv.end())
    return pathToUtf8(pathFromUtf8(*(output+1)).stem()) + " build";
  return "probe";
}
}
double Timings::now() const { return std::chrono::duration<double,std::milli>(Clock::now()-origin_).count(); }
Timings::Id Timings::begin(std::string_view kind, std::string_view name) noexcept {
  try {
    Event e; e.start = now(); e.kind = kind; e.name = name; e.thread = threadId();
    std::lock_guard lock(mutex_); events_.push_back(std::move(e)); return events_.size();
  } catch (...) { return 0; }
}
Timings::Id Timings::process(const ProcessSpec& spec, std::string_view step, bool speculative) noexcept {
  try {
    Event e; e.start = now(); e.kind = "process"; e.step = step; e.role = role(spec,step);
    if (!spec.argv.empty()) e.argv0 = spec.argv.front();
    e.speculative = speculative;
    for (std::size_t i = 1; i + 1 < spec.argv.size(); ++i)
      if (spec.argv[i] == "--timings") e.sidecar = pathFromUtf8(spec.argv[i+1]);
    std::lock_guard lock(mutex_); events_.push_back(std::move(e)); return events_.size();
  } catch (...) { return 0; }
}
void Timings::end(Id id, const ProcessResult* result) noexcept {
  if (!id) return;
  try {
    const auto ended = now();
    std::filesystem::path sidecar; double origin = 0;
    {
      std::lock_guard lock(mutex_);
      auto& e = events_.at(id-1); e.end = ended;
      if (result) { e.exit = result->exitCode; e.timedOut = result->timedOut; }
      sidecar = std::move(e.sidecar); origin = e.start;
    }
    if (!sidecar.empty()) mergeWorker(sidecar,origin);
  } catch (...) {}
}
void Timings::retain(Id id) noexcept {
  if (id) try { std::lock_guard lock(mutex_); events_.at(id-1).discarded = false; } catch (...) {}
}
void Timings::changeStep(std::string_view name) noexcept {
  closeStep(); step_ = begin("step",name);
}
void Timings::closeStep() noexcept { if (auto id = step_.exchange(0)) end(id); }
std::string Timings::currentStep() const {
  const auto id = step_.load();
  std::lock_guard lock(mutex_); return id ? events_.at(id-1).name : std::string{};
}
void Timings::mergeWorker(const std::filesystem::path& path, double origin) noexcept {
  try {
    std::ifstream input(path,std::ios::binary); input.imbue(std::locale::classic());
    std::string line;
    // Ignore absent, interrupted or malformed sidecars without affecting a run.
    for (unsigned count = 0; count < 10000 && std::getline(input,line); ++count) {
      if (line.size() > 4096) break;
      Event e; e.kind = "worker-phase";
      std::istringstream row(line); row.imbue(std::locale::classic());
      if (!(row >> std::quoted(e.name) >> e.start >> e.end >> std::quoted(e.thread)) ||
          !std::isfinite(e.start) || !std::isfinite(e.end) || e.start < 0 || e.end < e.start) continue;
      e.start += origin; e.end += origin;
      std::lock_guard lock(mutex_); events_.push_back(std::move(e));
    }
  } catch (...) {}
}
bool Timings::writeWorker(const std::filesystem::path& path) noexcept {
  try {
    std::lock_guard lock(mutex_);
    std::ofstream out(path,std::ios::binary); out.imbue(std::locale::classic()); out << std::setprecision(17);
    for (const auto& e : events_) out << std::quoted(e.name) << ' ' << e.start << ' ' << e.end << ' ' << std::quoted(e.thread) << '\n';
    out.close(); return bool(out);
  } catch (...) { return false; }
}
bool Timings::write(const std::filesystem::path& path) noexcept {
  try {
    closeStep();
    std::lock_guard lock(mutex_);
    auto ordered = events_;
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b) { return a.start < b.start; });
    std::ofstream out(path,std::ios::binary); out.imbue(std::locale::classic()); out << std::setprecision(17) << std::boolalpha;
    for (const auto& e : ordered) {
      out << "{\"kind\":" << json(e.kind);
      if (e.kind == "process")
        out << ",\"step\":" << json(e.step) << ",\"role\":" << json(e.role) << ",\"argv0\":" << json(e.argv0)
            << ",\"exit\":" << e.exit << ",\"timedOut\":" << e.timedOut
            << ",\"speculative\":" << e.speculative << ",\"discarded\":" << e.discarded;
      else {
        out << ",\"name\":" << json(e.name);
        if (e.kind != "step") out << ",\"thread\":" << json(e.thread);
      }
      out << ",\"start\":" << e.start << ",\"end\":" << e.end << "}\n";
    }
    out.close(); return bool(out);
  } catch (...) { return false; }
}
} // namespace distill
