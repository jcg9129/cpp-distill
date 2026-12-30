// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/process/process.h"
#include <atomic>
#include <mutex>
#include <string_view>

namespace distill {
// Timing data never enters the report or worker model. All operations are best
// effort; callers guard the optional pointer before constructing any event data.
class Timings {
public:
  using Clock = std::chrono::steady_clock;
  using Id = std::size_t;
  explicit Timings(Clock::time_point origin = Clock::now()) : origin_(origin) {}
  Id begin(std::string_view kind, std::string_view name) noexcept;
  Id process(const ProcessSpec&, std::string_view step, bool speculative) noexcept;
  void end(Id, const ProcessResult* = nullptr) noexcept;
  void retain(Id) noexcept;
  void changeStep(std::string_view) noexcept;
  void closeStep() noexcept;
  std::string currentStep() const;
  // Private worker sidecar: quoted name, start/end offsets, quoted thread id.
  bool writeWorker(const std::filesystem::path&) noexcept;
  bool write(const std::filesystem::path&) noexcept;
private:
  struct Event {
    std::string kind, name, thread, step, role, argv0;
    double start = 0, end = 0;
    int exit = -1;
    bool timedOut = false, speculative = false, discarded = true;
    std::filesystem::path sidecar;
  };
  double now() const;
  void mergeWorker(const std::filesystem::path&, double origin) noexcept;
  Clock::time_point origin_;
  mutable std::mutex mutex_;
  std::vector<Event> events_;
  std::atomic<Id> step_{0};
};
class TimingPhase {
  Timings* trace_;
  Timings::Id id_ = 0;
public:
  TimingPhase(Timings* trace, std::string_view name, std::string_view kind = "phase") noexcept : trace_(trace) {
    if (trace_) id_ = trace_->begin(kind,name);
  }
  ~TimingPhase() { stop(); }
  void stop() noexcept { if (trace_) { trace_->end(id_); trace_ = nullptr; } }
};
class TimingProcess {
  Timings* trace_;
  Timings::Id id_ = 0;
public:
  TimingProcess(Timings* trace, const ProcessSpec& spec, std::string_view step, bool speculative) noexcept : trace_(trace) {
    if (trace_) id_ = trace_->process(spec,step,speculative);
  }
  ~TimingProcess() { if (trace_) trace_->end(id_); }
  Timings::Id id() const { return id_; }
  void finish(const Result<ProcessResult>& result) noexcept {
    if (trace_) { trace_->end(id_,result.ok() ? &result.value() : nullptr); trace_ = nullptr; }
  }
};
// A condition evaluator can execute a child without a report ProcessRecord.
// Route its timing id into the same result snapshot as its caller, so gate
// rollback also discards these otherwise unreported executions.
inline thread_local std::vector<Timings::Id>* conditionTimingRecords = nullptr;
inline thread_local bool conditionTimingSpeculative = false;
class TimingEvaluationScope {
  std::vector<Timings::Id>* before_ = conditionTimingRecords;
  bool speculative_ = conditionTimingSpeculative;
public:
  TimingEvaluationScope(std::vector<Timings::Id>& records, bool speculative) {
    conditionTimingRecords = &records; conditionTimingSpeculative = speculative;
  }
  ~TimingEvaluationScope() { conditionTimingRecords = before_; conditionTimingSpeculative = speculative_; }
};
// Workers are single-threaded. This scope keeps instrumentation out of model
// inputs and cache identities. The parent always owns its tracer explicitly.
inline thread_local Timings* workerTimings = nullptr;
class WorkerTimingScope {
  Timings* before_ = workerTimings;
public:
  explicit WorkerTimingScope(Timings* trace) { workerTimings = trace; }
  ~WorkerTimingScope() { workerTimings = before_; }
};
} // namespace distill
