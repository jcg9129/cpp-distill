// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <thread>
#include "core/result.h"
#include <optional>
#include <string>
#include <vector>

namespace distill {
struct CliOptions {
  bool help = false, version = false, strict = false, verbose = false, compilerExplicit = true;
  std::optional<std::string> output, judge, report, cacheDirectory, timings;
  bool noCache = false;
  std::optional<std::string> judgeProbe, judgeCheck, part, record;
  std::vector<std::string> judgeOutputs;
  bool noPrune = false, mergeOnly = false, stripComments = false, noLineMarkers = false, compactWhitespace = false, squeezeBlankLines = false;
  bool assumeUninstantiatedBodies = true;
  bool assumeArityDeadGuides = true;
  bool assumeConstrainedOutMembers = true;
  bool assumeDiscardedArms = true;
  bool assumeLibrarySpelledNames = true;
  bool shortenNames = false;
  unsigned jobs = std::clamp(std::thread::hardware_concurrency(),2u,4u);
  bool verifyFinal = false;
  bool assumeInstantiationEffects = true, assumeLibrarySpelledMembers = true, assumeLibraryMacroValues = true, assumeUnspelledFunctions = true;
  bool assumeIdempotentStandardHeaders = true, assumeUnobservedGuardMacros = true;
  std::vector<std::string> compile, keep, verifyRun;
};
Result<CliOptions> parseDistillOptions(const std::vector<std::string>&);
std::string distillHelp();
std::string distillVersion();
} // namespace distill
