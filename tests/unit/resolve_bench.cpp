// SPDX-License-Identifier: GPL-3.0-or-later
// Optional LLVM-free benchmark. GCC records answers before the timed replays.
#include "evaluate.h"
#include "core/path.h"
#include "core/validate/configuration.h"
#include "core/report/report.h"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#endif

using namespace distill;
namespace {
template<class T> T take(Result<T> r) {
  if (!r.ok()) throw std::runtime_error(r.error().message);
  return std::move(r.value());
}
void requirements(std::ostream& out, const EvaluationRequirements& r) {
  out << std::quoted(r.dialect.value_or("")) << ' ' << bool(r.integers) << ' ';
  if (r.integers) {
    const auto& m = *r.integers;
    out << unsigned(m.charBits) << ' ' << unsigned(m.intBits) << ' ' << unsigned(m.longBits) << ' '
        << unsigned(m.longLongBits) << ' ' << unsigned(m.wcharBits) << ' ' << unsigned(m.intmaxBits)
        << ' ' << m.charSigned << ' ' << m.wcharSigned << ' ';
  }
}
void input(std::ostream& out, const ConditionInput& in) {
  out << std::quoted(in.source) << ' ' << std::quoted(in.trueToken) << ' ' << std::quoted(in.falseToken) << ' ';
  requirements(out, in.requirements);
  if (in.deadline) throw std::runtime_error("benchmark requires no deadline");
}
struct Replay final : ConditionEvaluator {
  ConditionEvaluator& oracle;
  struct Entry { ConditionInput in; Result<bool> answer; };
  std::vector<Entry> entries;
  bool recording = true;
  std::size_t next = 0;
  explicit Replay(ConditionEvaluator& e) : oracle(e) {}
  Result<bool> evaluate(const ConditionInput& in) override {
    if (recording) {
      auto answer = oracle.evaluate(in);
      entries.push_back({in, answer});
      return answer;
    }
    if (next == entries.size()) throw std::runtime_error("extra evaluator call");
    const auto& entry = entries[next++];
    if (in.source != entry.in.source || in.requirements != entry.in.requirements ||
        in.trueToken != entry.in.trueToken || in.falseToken != entry.in.falseToken || in.deadline != entry.in.deadline)
      throw std::runtime_error("evaluator input/order changed");
    return entry.answer;
  }
  void reset() { recording = false; next = 0; }
};
void resolution(std::ostream& out, const ResolveResult& r, const CompileCommand& command, const Profile& p) {
  PipelineResult pipeline; pipeline.resolution = r;
  out << renderReport(pipeline, command, &p) << '\n' << std::quoted(r.text) << '\n';
  for (auto offset : r.keepOffsets) out << offset << ' ';
  out << '\n';
  auto location = [&](const auto& loc) {
    out << bool(loc) << ' ';
    if (loc) out << std::quoted(loc->file) << ' ' << loc->line << ' ';
  };
  for (const auto& loc : r.lineMap) location(loc);
  out << '\n';
  for (const auto& d : r.decisions) {
    out << d.rawLine << ' '; location(d.original);
    out << std::quoted(d.directive) << ' ' << int(d.decision) << ' ' << std::quoted(d.reason) << ' ';
    requirements(out, d.requirements);
    for (const auto& u : d.external) {
      out << std::quoted(u.name) << ' ' << u.definitionUsed << ' ' << int(u.fact.state) << ' ' << bool(u.fact.definition) << ' ';
      if (u.fact.definition) {
        const auto& m = *u.fact.definition;
        out << m.functionLike << ' ' << m.variadic << ' ' << std::quoted(m.replacement) << ' ';
        for (const auto& param : m.parameters) out << std::quoted(param) << ' ';
      }
      out << "origins "; for (auto o : u.fact.provenance) out << int(o) << ' ';
      out << '\n';
    }
    out << "end decision\n";
  }
  for (const auto& why : r.disabledReasons) out << std::quoted(why) << ' ';
  out << r.unknownInUserCode << ' ' << r.libraryMacroValuesUsed << ' ' << std::quoted(r.libraryDisabledReason) << '\n';
  for (const auto& provenance : r.libraryProvenance) out << std::quoted(provenance) << ' ';
  for (const auto& [name, count] : r.counts) out << std::quoted(name) << ' ' << count << ' ';
  out << '\n';
}
}
// Stable callgrind collection boundaries; oracle, inlining, probes and reporting
// are outside these functions. One iteration collects one resolution + selection.
extern "C"
#if defined(__GNUC__)
__attribute__((noinline))
#endif
ResolveResult benchmarkResolve(const InlineResult& raw, const CompileCommand& command, ConditionEvaluator& replay, const ResolveOptions& options) {
  return take(resolveConditions(raw, command, replay, options));
}
extern "C"
#if defined(__GNUC__)
__attribute__((noinline))
#endif
ResolveResult benchmarkSelect(const Configuration& c, const InlineResult& raw, const CompileCommand& command,
                              const ResolveResult& judge, ConditionEvaluator& replay, bool& selected) {
  ResolveResult observed;
  selected = take(satisfies(c, raw, command, judge, replay, {}, &observed));
  return observed;
}
int main(int argc, char** argv) try {
  if (argc != 6 && argc != 7) {
    std::cerr << "usage: distill_resolve_bench atl-root profile.toml temporary-root output-prefix compiler [iterations]\n";
    return 1;
  }
  const auto atl = std::filesystem::absolute(argv[1]);
  const auto root = std::filesystem::absolute(argv[3]);
  std::filesystem::create_directories(root);
  const auto compiler = take(resolveExecutable(argv[5], std::filesystem::current_path()));
  auto command = take(parseCompileCommand({pathToUtf8(compiler), pathToUtf8(atl / "docs/examples/delaunay/quick.cpp"),
                                          "-std=c++23", "-O2", "-I" + pathToUtf8(atl / "include")}, std::filesystem::current_path()));
  const auto profile = take(loadProfile(std::filesystem::absolute(argv[2])));
  const auto probe = take(probeCompiler(compiler, command, {true, {}, root}));
  const auto search = take(buildIncludeSearch(command, probe.searchLists));
  InlineOptions io; io.libraries = profile.libraries;
  const auto raw = take(inlineSources(command, search, io));
  const auto configuration = take(probeConfiguration(take(flatCommand(command, &profile, compiler, false)), "local", {true, {}, root}));
  testing::GccEvaluator oracle(compiler, root);
  Replay judgeReplay(oracle), selectionReplay(oracle);
  ResolveOptions options; options.profile = &profile;
  const auto judge = take(resolveConditions(raw, command, judgeReplay, options));
  ResolveResult observed;
  const auto selected = take(satisfies(configuration, raw, command, judge, selectionReplay, {}, &observed));
  std::ofstream behavior(std::string(argv[4]) + ".behavior", std::ios::binary);
  resolution(behavior, judge, command, profile); resolution(behavior, observed, command, configuration.facts);
  behavior << "selected " << selected << '\n';
  for (const auto* replay : {&judgeReplay, &selectionReplay}) {
    behavior << "calls " << replay->entries.size() << '\n';
    for (const auto& entry : replay->entries) {
      input(behavior, entry.in); behavior << entry.answer.ok() << ' ';
      if (entry.answer.ok()) behavior << entry.answer.value();
      else behavior << std::quoted(entry.answer.error().message);
      behavior << '\n';
    }
  }
  if (!behavior) throw std::runtime_error("cannot write behavior artifact");
  std::cout << raw.text.size() << " bytes; evaluator calls " << judgeReplay.entries.size() << " + "
            << selectionReplay.entries.size() << "; selected=" << selected << '\n';
  const int iterations = argc == 7 ? std::stoi(argv[6]) : 7;
  if (iterations < 1) throw std::runtime_error("iterations must be positive");
  std::vector<double> resolveMs, selectMs;
#if __has_include(<valgrind/callgrind.h>)
  CALLGRIND_START_INSTRUMENTATION;
#endif
  for (int i = 0; i < iterations; ++i) {
    judgeReplay.reset(); selectionReplay.reset(); bool replaySelected = false;
#if __has_include(<valgrind/callgrind.h>)
    CALLGRIND_ZERO_STATS;
    CALLGRIND_TOGGLE_COLLECT;
#endif
    auto start = std::chrono::steady_clock::now();
    auto a = benchmarkResolve(raw, command, judgeReplay, options);
    auto middle = std::chrono::steady_clock::now();
#if __has_include(<valgrind/callgrind.h>)
    CALLGRIND_TOGGLE_COLLECT;
    CALLGRIND_DUMP_STATS_AT("resolve");
    CALLGRIND_ZERO_STATS;
    CALLGRIND_TOGGLE_COLLECT;
#endif
    auto selectionStart = std::chrono::steady_clock::now();
    auto b = benchmarkSelect(configuration, raw, command, a, selectionReplay, replaySelected);
    auto end = std::chrono::steady_clock::now();
#if __has_include(<valgrind/callgrind.h>)
    CALLGRIND_TOGGLE_COLLECT;
    CALLGRIND_DUMP_STATS_AT("selection");
#endif
    if (replaySelected != selected || judgeReplay.next != judgeReplay.entries.size() || selectionReplay.next != selectionReplay.entries.size())
      throw std::runtime_error("replayed behavior changed");
    resolveMs.push_back(std::chrono::duration<double, std::milli>(middle - start).count());
    selectMs.push_back(std::chrono::duration<double, std::milli>(end - selectionStart).count());
  }
  std::sort(resolveMs.begin(), resolveMs.end()); std::sort(selectMs.begin(), selectMs.end());
  std::cout << "resolve median " << resolveMs[resolveMs.size()/2] << " ms; selection median " << selectMs[selectMs.size()/2] << " ms\n";
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
