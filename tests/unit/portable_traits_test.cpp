// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/names/portable_traits.h"
#include "core/prune/extract.h"
#include "core/report/prune.h"
#include "core/command/options.h"
using namespace distill;
TEST(portable_traits_registry_validation_and_coverage) {
  const auto& r = embeddedPortableTraits();
  CHECK_EQ(r.version,"portable-traits-1"); CHECK(r.digest.starts_with("sha256:"));
  for (const auto* d : {"c++11","gnu++14","c++17","gnu++20","c++23"}) {
    CHECK_EQ(r.find(d,"vector",false)->classifier,"container");
    CHECK_EQ(r.find(d,"value_type",false)->classifier,"element");
    CHECK(r.find(d,"is_same",false)); CHECK(r.find(d,"is_base_of",false));
    CHECK(!r.find(d,"numeric_limits::max",false)); CHECK(r.find(d,"numeric_limits::max",true));
  }
  CHECK(!r.find("c++14","is_same_v",true)); CHECK(r.find("c++17","is_same_v",false));
  CHECK(!r.find("c++17","same_as",true)); CHECK(r.find("c++20","same_as",false));
  CHECK(!r.find("c++17","span",true)); CHECK(r.find("c++20","span",false));
  CHECK_EQ(r.find("c++20","ranges::range_value_t",false)->classifier,"element");
  CHECK(!r.find("c++26","is_same_v",true)); CHECK(!r.find("c++23","sized_range",true));
  std::string data = "# version: fixture\n";
  for (const auto* d : {"c++11","c++14","c++17","c++20","c++23"}) data += std::string(d)+" is_same identity [meta.rel] strict UNVERIFIED\n";
  auto parsed = parsePortableTraits(data); CHECK(parsed.ok()); CHECK(!parsed.value().find("c++20","is_same",true));
  CHECK(!parsePortableTraits(data+"c++20 is_same identity [meta.rel] strict verified\n").ok());
  CHECK(!parsePortableTraits(data+"c++20 bad category missing strict verified\n").ok());
  CHECK(!parsePortableTraits(data+"c++20 bad category [meta] guessed verified\n").ok());
}
TEST(discarded_arms_protocol_roundtrip_and_validation) {
  PruningModel m; m.text = "if constexpr(false) {;}"; m.dialect = "c++20";
  m.discardedArmsGate = "applied"; m.discardedArmsJudge = "GCC 13"; m.discardedArmsChecking = "Clang 22";
  m.discardedArmsTargetEqual = true;
  ConstexprArm a; a.ifOffset = 0; a.condition = {13,18}; a.arm = {20,23}; a.instances = {-1,0,0};
  a.instanceCount = 2; a.wouldRemove = true; a.reason = "discarded in 2 instances";
  a.original = SourceLocation{"input.hpp",10}; m.constexprArms = {a};
  const auto encoded = serializePruningModel(m); CHECK(encoded.ok()); CHECK(encoded.value().starts_with("DISTILL-PRUNE-14 "));
  const auto decoded = parsePruningModel(encoded.value()); CHECK(decoded.ok()); CHECK(decoded.value().constexprArms == m.constexprArms);
  CHECK_EQ(serializePruningModel(decoded.value()).value(),encoded.value());
  auto old = encoded.value(); old.replace(0,16,"DISTILL-PRUNE-13"); CHECK(!parsePruningModel(old).ok());
  m.constexprArms[0].instances.push_back(2); CHECK(!serializePruningModel(m).ok());
  m.constexprArms[0] = a; m.constexprArms[0].arm.end = 999; CHECK(!serializePruningModel(m).ok());
  m.constexprArms[0] = a; m.constexprArms[0].instanceCount = 3; CHECK(!serializePruningModel(m).ok());
  m.constexprArms[0] = a; m.constexprArms[0].instances = {1,1}; CHECK(!serializePruningModel(m).ok());
}
TEST(discarded_arms_option_and_report) {
  auto o = parseDistillOptions({"--no-assume=discarded-arms","a.cpp"}); CHECK(o.ok()); CHECK(!o.value().assumeDiscardedArms);
  CHECK(!parseDistillOptions({"--merge-only","--no-assume=discarded-arms","a.cpp"}).ok());
  CHECK(!parseDistillOptions({"--judge-probe","cses","--no-assume=discarded-arms"}).ok());
  CHECK(distillHelp().find("discarded-arms (A16)") != std::string::npos);
  PruningModel m; PruningResult r;
  auto text = renderPruningReport(m,r); CHECK(text.ok()); CHECK(text.value().find("A16 discarded-arms") != std::string::npos);
  CHECK(text.value().find("discarded-arms: would-remove=0 bytes=0 kept=0") != std::string::npos);
  m.assumeDiscardedArms = false;
  text = renderPruningReport(m,r); CHECK(text.ok()); CHECK(text.value().find("discarded-arms facts:") == std::string::npos);
}
TEST(discarded_arms_judge_and_checking_compiler_gate) {
  Configuration c; c.probe.dialect = {"c++20",false,202002}; c.probe.identity = {CompilerFamily::clang,22,1,8};
  Profile judge; judge.compiler = {CompilerFamily::gcc,13,1,0};
  auto prepare = [&](const Profile* p) { return preparePruning(c,{},ResolveResult{},p).value(); };
  CHECK_EQ(prepare(&judge).discardedArmsGate,"applied");
  CHECK_EQ(prepare(nullptr).discardedArmsGate,"unverified");
  judge.compiler.major = 12; CHECK_EQ(prepare(&judge).discardedArmsGate,"not listed");
  judge.compiler = {CompilerFamily::clang,16,0,0}; CHECK_EQ(prepare(&judge).discardedArmsGate,"not listed");
  judge.compiler.major = 17; CHECK_EQ(prepare(&judge).discardedArmsGate,"applied");
  c.probe.identity = {CompilerFamily::gcc,12,0,0}; CHECK_EQ(prepare(&judge).discardedArmsGate,"not listed");
  c.probe.identity.major = 13; CHECK_EQ(prepare(&judge).discardedArmsGate,"applied");
  judge.compiler = {CompilerFamily::appleClang,99,0,0}; CHECK_EQ(prepare(&judge).discardedArmsGate,"not listed");
  judge.compiler = {}; CHECK_EQ(prepare(&judge).discardedArmsGate,"unverified");
}
TEST(discarded_arms_worker_input_is_immutable) {
  test::TempDirectory temp;
  PruningModel m; m.text = "int main(){}"; m.assumeDiscardedArms = false;
  auto changed = m; changed.assumeDiscardedArms = true;
  PruneWorkerOptions options; options.executable = test::helper; options.temporaryRoot = temp.path;
  options.runner = [&](const ProcessSpec&) -> Result<ProcessResult> {
    ProcessResult result; result.exitCode = 0; result.stdoutText = serializePruningModel(changed).value(); return result;
  };
  CHECK(extractPruning(m,options).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
  changed = m; changed.discardedArmsGate = "applied";
  CHECK(extractPruning(m,options).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
}
