// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "evaluate.h"
#include "core/names/portable_traits.h"
#include "core/names/library_operations.h"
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
    CHECK_EQ(r.find(d,"enable_if",false)->classifier,"opaque");
    CHECK_EQ(r.find(d,"conditional",false)->classifier,"opaque");
    CHECK(!r.find(d,"numeric_limits::max",false)); CHECK(r.find(d,"numeric_limits::max",true));
  }
  CHECK(!r.find("c++14","is_same_v",true)); CHECK(r.find("c++17","is_same_v",false));
  CHECK(!r.find("c++17","same_as",true)); CHECK(r.find("c++20","same_as",false));
  CHECK(!r.find("c++11","enable_if_t",true)); CHECK(r.find("c++14","enable_if_t",false));
  CHECK(!r.find("c++17","type_identity",true)); CHECK(r.find("c++20","type_identity_t",false));
  CHECK(!r.find("c++23","is_invocable_v",true)); CHECK(!r.find("c++23","constructible_from",true));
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
  m.discardedArmsCharacterTypes = std::pair{"short unsigned int","unsigned int"};
  ConstexprArm a; a.ifOffset = 0; a.condition = {13,18}; a.arm = {20,23}; a.instances = {-1,0,0};
  a.instanceCount = 2; a.wouldRemove = true; a.reason = "discarded in 2 instances";
  a.original = SourceLocation{"input.hpp",10}; m.constexprArms = {a};
  const auto encoded = serializePruningModel(m); CHECK(encoded.ok()); CHECK(encoded.value().starts_with("DISTILL-PRUNE-22 "));
  const auto decoded = parsePruningModel(encoded.value()); CHECK(decoded.ok()); CHECK(decoded.value().constexprArms == m.constexprArms);
  CHECK_EQ(serializePruningModel(decoded.value()).value(),encoded.value());
  auto old = encoded.value(); old.replace(0,16,"DISTILL-PRUNE-14"); CHECK(!parsePruningModel(old).ok());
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
  CHECK(text.value().find("discarded-arms: replaced=0 bytes=0 tripwire-bytes=0 restored=0 kept=0") != std::string::npos);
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
TEST(inherited_ctad_gate_by_compiler_major_and_dialect) {
  // P2582 inherited guides (measured 2026-12-04): GCC 13 never forms them,
  // GCC >= 14 only in C++23; Clang <= 22 never. __cpp_deduction_guides is not
  // used: the shipped GCC 14.2/15.2 profiles record 201907L.
  Configuration c; c.probe.dialect = {"c++23",false,202302}; c.probe.identity = {CompilerFamily::clang,22,1,8};
  auto gate = [&](const Profile* p) { return preparePruning(c,{},ResolveResult{},p).value().inheritedCtadGate; };
  for (const auto* name : {"cses-gcc13-cpp23","timus-gcc13-cpp23"}) {
    const auto profile = lookupProfile(name); CHECK(profile.ok());
    if (profile.ok()) CHECK_EQ(gate(&profile.value()),"absent on judge");
  }
  for (const auto* name : {"codeforces-gcc14-cpp23","atcoder-gcc15-gnupp23","library-checker-gcc15-cpp23","yukicoder-gcc16-cpp23"}) {
    const auto profile = lookupProfile(name); CHECK(profile.ok());
    if (profile.ok()) CHECK_EQ(gate(&profile.value()),"possible");
  }
  CHECK_EQ(gate(nullptr),"possible");
  Profile judge; judge.compiler = {CompilerFamily::gcc,15,2,0}; judge.dialect = {"c++20",false,202002};
  CHECK_EQ(gate(&judge),"absent on judge");
  judge.dialect = {"gnu++23",true,202302}; CHECK_EQ(gate(&judge),"possible");
  judge.compiler = {CompilerFamily::clang,22,1,8}; CHECK_EQ(gate(&judge),"absent on judge");
  judge.compiler = {CompilerFamily::clang,23,1,0}; CHECK_EQ(gate(&judge),"possible");
  judge.compiler = {}; CHECK_EQ(gate(&judge),"possible");
  judge.compiler = {CompilerFamily::gcc,16,2,0};
  c.probe.identity = {CompilerFamily::gcc,15,2,0}; CHECK_EQ(gate(&judge),"formed by checking compiler");
  c.probe.identity = {CompilerFamily::gcc,13,3,0}; c.probe.dialect = {"c++23",false,202100}; CHECK_EQ(gate(&judge),"possible");
  c.probe.identity = {CompilerFamily::gcc,15,2,0}; c.probe.dialect = {"c++20",false,202002}; CHECK_EQ(gate(&judge),"possible");
  PruningModel m; m.inheritedCtadGate = "unknown";
  CHECK(!validatePruningModel(m).ok());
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
  changed = m; changed.discardedArmsCharacterTypes = std::pair{"int","int"};
  CHECK(extractPruning(m,options).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
  changed = m; changed.inheritedCtadGate = "absent on judge";
  CHECK(extractPruning(m,options).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
}

TEST(discarded_arms_cses_target_facts_and_type_specifiers) {
  const auto profile = lookupProfile("cses-gcc13-cpp23"); CHECK(profile.ok());
  if (!profile.ok()) return;
  Configuration c; c.probe.dialect = {"c++23",false,202302};
  auto prepared = preparePruning(c,{},ResolveResult{},&profile.value()); CHECK(prepared.ok());
  if (!prepared.ok()) return;
  auto model = prepared.value();
  CHECK_EQ(model.judgeInitial.at("__CHAR16_TYPE__").state,MacroState::unknown);
  CHECK_EQ(model.judgeInitial.at("__CHAR32_TYPE__").state,MacroState::unknown);
  CHECK(model.discardedArmsCharacterTypes.has_value());
  test::TempDirectory temp; temp.write("empty.cpp","");
  const auto clang = testing::testClang();
  if (!clang) throw test::Skip{"clang++ unavailable for cross-target predefines"};
  auto predefines = [&](const char* triple) {
    ProcessSpec spec; spec.cwd = temp.path; spec.timeout = std::chrono::seconds(20);
    spec.argv = {pathToUtf8(*clang),"--target="+std::string(triple),"-std=c++23","-dM","-E","empty.cpp"};
    auto result = runProcess(spec);
    if (!result.ok() || result.value().exitCode || result.value().timedOut || result.value().signal)
      throw std::runtime_error("Clang target predefines unavailable");
    return result.value().stdoutText;
  };
  const auto x86 = predefines("x86_64-linux-gnu");
  CHECK(discardedArmsTargetEqual(model,x86));
  CHECK(!discardedArmsTargetEqual(model,predefines("x86_64-pc-windows-msvc")));
  CHECK(!discardedArmsTargetEqual(model,predefines("aarch64-linux-gnu")));
  auto type = [&](const std::string& parse, const std::string& judge, bool equal) {
    auto m = model;
    m.judgeInitial["__SIZE_TYPE__"].definition->replacement = judge;
    auto definitions = x86;
    const auto begin = definitions.find("#define __SIZE_TYPE__ ");
    definitions.replace(begin,definitions.find('\n',begin)-begin,"#define __SIZE_TYPE__ "+parse);
    CHECK_EQ(discardedArmsTargetEqual(m,definitions),equal);
  };
  type("long","long int",true); type("unsigned short","short unsigned int",true);
  type("unsigned long","long unsigned int",true); type("int","signed int",true);
  type("int","unsigned int",false); type("long long","long",false); type("char","signed char",false);
  type("char","unsigned char",false); type("signed char","unsigned char",false);
  auto numeric = model; numeric.judgeInitial["__SIZEOF_INT__"].definition->replacement = "04";
  CHECK(!discardedArmsTargetEqual(numeric,x86));
  auto overridden = model; overridden.parseArgv.push_back("-D__SIZE_TYPE__=long");
  CHECK(!discardedArmsTargetEqual(overridden,x86));
  overridden = model; overridden.judgeInitial["__SIZE_TYPE__"].provenance.push_back(FactOrigin::commandOperation);
  CHECK(!discardedArmsTargetEqual(overridden,x86));
}

TEST(constrained_out_protocol_options_and_validation) {
  PruningModel m; m.text = "template<bool B> struct X { X(int) requires(B); };";
  m.dialect = "c++20";
  ConstrainedConstructor c;
  c.classDefinition = {0,m.text.size()}; c.declarations = {{27,46}};
  c.deadConjunct = EditRange{42,43}; c.deadText = m.text.substr(42,1);
  c.className = "X"; c.specializationCount = 2; c.wouldRemove = true;
  c.reason = "dead conjunct"; c.original = SourceLocation{"input.hpp",10};
  m.constrainedConstructors = {c};
  auto encoded = serializePruningModel(m); CHECK(encoded.ok());
  auto decoded = parsePruningModel(encoded.value()); CHECK(decoded.ok());
  CHECK(decoded.value().assumeConstrainedOutMembers);
  CHECK(decoded.value().constrainedConstructors == m.constrainedConstructors);
  auto prior = encoded.value(); prior.replace(0,16,"DISTILL-PRUNE-17"); CHECK(!parsePruningModel(prior).ok());
  auto bad = m; bad.constrainedConstructors[0].deadText = "wrong"; CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.constrainedConstructors[0].declarations.clear(); CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.constrainedConstructors[0].specializationCount = 0; CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.constrainedConstructors[0].deadConjunct.reset(); CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.assumeConstrainedOutMembers = false; CHECK(!serializePruningModel(bad).ok());
  bad.constrainedConstructors.clear(); CHECK(serializePruningModel(bad).ok());
  auto options = parseDistillOptions({"--no-assume=constrained-out-members,discarded-arms","a.cpp"});
  CHECK(options.ok()); CHECK(!options.value().assumeConstrainedOutMembers); CHECK(!options.value().assumeDiscardedArms);
  CHECK(!parseDistillOptions({"--merge-only","--no-assume=constrained-out-members","a.cpp"}).ok());
  CHECK(!parseDistillOptions({"--judge-probe","cses","--no-assume=constrained-out-members"}).ok());
  CHECK_EQ(assumptionLabel("A18"),"A18 constrained-out-members");
  PruningResult r; r.removedConstructors = {0};
  auto report = renderPruningReport(m,r).value();
  CHECK(report.find("constrained-out: removed=1 bytes=19 tripwires=1 tripwire-bytes=43 restored=0 kept=0") != report.npos);
  CHECK(report.find("ctor input.hpp:10 X: removed (dead ") != report.npos);
  CHECK(renderPruningReport(bad,r).value().find("pruning assumption disabled: A18 constrained-out-members") != std::string::npos);
  test::TempDirectory temp;
  PruneWorkerOptions worker; worker.executable = test::helper; worker.temporaryRoot = temp.path;
  worker.runner = [&](const ProcessSpec&) -> Result<ProcessResult> {
    auto changed = bad; changed.assumeConstrainedOutMembers = true;
    ProcessResult process; process.exitCode = 0; process.stdoutText = serializePruningModel(changed).value(); return process;
  };
  CHECK(extractPruning(bad,worker).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
}

TEST(uninstantiated_bodies_protocol_options_and_validation) {
  PruningModel m; m.text = "template<class T>int body(){int value=123;value+=456;return value;}";
  m.dialect = "c++23"; m.discardedArmsGate = "applied";
  m.uninstantiatedBodiesJudgeCplusplus = 202302;
  UninstantiatedBody b; b.entityName = "body"; b.reason = "never instantiated";
  b.bodies = {{27,m.text.size()}}; b.byteCount = m.text.size()-27; b.wouldStub = true;
  b.original = SourceLocation{"bodies.hpp",1}; m.uninstantiatedBodies = {b};
  const auto encoded = serializePruningModel(m); CHECK(encoded.ok());
  const auto decoded = parsePruningModel(encoded.value()); CHECK(decoded.ok());
  CHECK(decoded.value().uninstantiatedBodies == m.uninstantiatedBodies);
  CHECK_EQ(decoded.value().uninstantiatedBodiesJudgeCplusplus,202302L);
  auto prior = encoded.value(); prior.replace(0,16,"DISTILL-PRUNE-18"); CHECK(!parsePruningModel(prior).ok());
  auto bad = m; bad.uninstantiatedBodies[0].byteCount++; CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.uninstantiatedBodies[0].bodies.clear(); CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.uninstantiatedBodies[0].bodies[0].end++; CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.uninstantiatedBodies[0].bodies.push_back(b.bodies[0]); CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.uninstantiatedBodies.push_back(b); CHECK(!serializePruningModel(bad).ok());
  bad = m; auto overlapping = b; overlapping.bodies[0].begin++; overlapping.byteCount--;
  bad.uninstantiatedBodies.push_back(overlapping); CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.uninstantiatedBodies.push_back(b);
  for (auto& body : bad.uninstantiatedBodies) { body.wouldStub = false; body.reason = "macro or source directive"; }
  CHECK(serializePruningModel(bad).ok()); // One macro invocation may define multiple kept bodies.
  bad = m; bad.discardedArmsGate = "unverified"; CHECK(!serializePruningModel(bad).ok());
  bad = m; bad.assumeUninstantiatedBodies = false; CHECK(!serializePruningModel(bad).ok());
  bad.uninstantiatedBodies.clear(); CHECK(serializePruningModel(bad).ok());
  const auto options = parseDistillOptions({"--no-assume=uninstantiated-bodies,discarded-arms","a.cpp"});
  CHECK(options.ok()); CHECK(!options.value().assumeUninstantiatedBodies); CHECK(!options.value().assumeDiscardedArms);
  CHECK(!parseDistillOptions({"--merge-only","--no-assume=uninstantiated-bodies","a.cpp"}).ok());
  CHECK(!parseDistillOptions({"--judge-probe","cses","--no-assume=uninstantiated-bodies"}).ok());
  CHECK_EQ(assumptionLabel("A19"),"A19 uninstantiated-bodies");
  // D3j: policy switch, model validation and report lines.
  const auto guideOptions = parseDistillOptions({"--no-assume=arity-dead-guides","a.cpp"});
  CHECK(guideOptions.ok()); CHECK(!guideOptions.value().assumeArityDeadGuides); CHECK(guideOptions.value().assumeUninstantiatedBodies);
  CHECK(!parseDistillOptions({"--merge-only","--no-assume=arity-dead-guides","a.cpp"}).ok());
  CHECK_EQ(assumptionLabel("D3j"),"D3j arity-dead-guides");
  {
    auto g = m; g.uninstantiatedBodies.clear();
    ArityDeadGuide guide; guide.declarations = {{0,1}}; guide.className = "C"; guide.reason = "arity-dead"; guide.wouldRemove = true;
    g.arityDeadGuides.push_back(guide);
    const auto encoded = serializePruningModel(g); CHECK(encoded.ok());
    CHECK(parsePruningModel(encoded.value()).value().arityDeadGuides == g.arityDeadGuides);
    auto invalid = g; invalid.arityDeadGuides[0].declarations.clear(); CHECK(!serializePruningModel(invalid).ok());
    invalid = g; invalid.arityDeadGuides.push_back(guide); CHECK(!serializePruningModel(invalid).ok()); // duplicate
    invalid = g; invalid.assumeArityDeadGuides = false; CHECK(!serializePruningModel(invalid).ok());
    PruningResult gr; gr.removedGuides = {0};
    const auto guideReport = renderPruningReport(g,gr).value();
    CHECK(guideReport.find("arity-dead-guides: removed=1 bytes=1 kept=0") != guideReport.npos);
    CHECK(guideReport.find("guide flat.cpp:0 C: removed (arity-dead)") != guideReport.npos);
    g.assumeArityDeadGuides = false; g.arityDeadGuides.clear();
    CHECK(renderPruningReport(g,PruningResult{}).value().find("pruning policy disabled: D3j arity-dead-guides (--no-assume=arity-dead-guides)") != std::string::npos);
  }
  PruningResult r; r.stubbedBodies = {0};
  const auto report = renderPruningReport(m,r).value();
  CHECK(report.find("stubbed-bodies: stubbed=1 bytes=" + std::to_string(b.byteCount) + " stub-bytes=29 restored=0 kept=0") != report.npos);
  CHECK(report.find("body bodies.hpp:1 body: stubbed (never instantiated)") != report.npos);
  test::TempDirectory temp;
  PruneWorkerOptions worker; worker.executable = test::helper; worker.temporaryRoot = temp.path;
  auto changed = bad;
  worker.runner = [&](const ProcessSpec&) -> Result<ProcessResult> {
    ProcessResult process; process.exitCode = 0; process.stdoutText = serializePruningModel(changed).value(); return process;
  };
  changed.assumeUninstantiatedBodies = true;
  CHECK(extractPruning(bad,worker).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
  changed = bad; changed.uninstantiatedBodiesJudgeCplusplus = 202002;
  CHECK(extractPruning(bad,worker).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
  auto profile = lookupProfile("cses-gcc13-cpp23"); CHECK(profile.ok());
  Configuration c; c.probe.dialect = {"c++20",false,202002};
  const auto prepared = preparePruning(c,{},ResolveResult{},&profile.value()); CHECK(prepared.ok());
  CHECK_EQ(prepared.value().uninstantiatedBodiesJudgeCplusplus,202302L);
  CHECK_EQ(preparePruning(c,{},ResolveResult{}).value().uninstantiatedBodiesJudgeCplusplus,0L);
}
TEST(requirement_bounded_registry_options_protocol_and_report) {
  // A20 registry: verified rows only, per dialect, roles by arity.
  const auto& r = embeddedLibraryOperations();
  CHECK(r.version.starts_with("A20-")); CHECK(r.digest.starts_with("sha256:"));
  for (const auto* d : {"c++20","gnu++20","c++23","gnu++23"}) {
    CHECK(r.supports(d));
    CHECK_EQ(r.find(d,"vector")->kind,"container"); CHECK(r.find(d,"vector")->forwarding.contains("emplace_back"));
    CHECK(r.find(d,"regular")->operations.contains("==")); CHECK(r.find(d,"regular")->operations.contains("!="));
    CHECK(r.find(d,"constructible_from")->operations.empty());
    const auto* copy = r.find(d,"ranges::copy"); CHECK(copy); CHECK_EQ(copy->kind,"algorithm");
    CHECK(*copy->role(2,0) == OperationRole::range); CHECK(*copy->role(2,1) == OperationRole::iterator); CHECK(!copy->role(4,0));
    const auto* invoke = r.find(d,"invoke"); CHECK(invoke);
    CHECK(*invoke->role(3,0) == OperationRole::callable); CHECK(*invoke->role(3,2) == OperationRole::element);
    CHECK(invoke->operations.contains("()")); CHECK(invoke->operations.contains("*"));
    CHECK(!r.find(d,"sort")); CHECK(!r.find(d,"accumulate")); CHECK(!r.find(d,"deque")); CHECK(!r.find(d,"hash"));
  }
  for (const auto* d : {"c++11","c++14","c++17","gnu++17"}) { CHECK(!r.supports(d)); CHECK(!r.find(d,"vector")); }
  std::string data = "# version: fixture\nc++20 vector container - - [vector.overview] verified\nc++23 vector container - - [vector.overview] UNVERIFIED\n";
  auto parsed = parseLibraryOperations(data); CHECK(parsed.ok());
  CHECK(parsed.value().find("c++20","vector")); CHECK(!parsed.value().find("c++23","vector"));
  CHECK(!parseLibraryOperations(data+"c++20 vector container - - [vector.overview] verified\n").ok()); // duplicate
  CHECK(!parseLibraryOperations(data+"c++20 f algorithm 2=element - [x] verified\n").ok());            // arity mismatch
  CHECK(!parseLibraryOperations(data+"c++20 f algorithm 1=value - [x] verified\n").ok());              // unknown role
  CHECK(!parseLibraryOperations(data+"c++20 f test - ==,?? [x] verified\n").ok());                   // unknown operator
  CHECK(!parseLibraryOperations(data+"c++20 f widget - - [x] verified\n").ok());                     // unknown kind
  CHECK(!parseLibraryOperations(data+"c++17 f test - - [x] verified\n").ok());                       // dialect
  CHECK(!parseLibraryOperations(data+"c++20 f test - - x verified\n").ok());                         // clause
  CHECK(parseLibraryOperations(data+"c++20 f algorithm 0=;n=callable,element - [x] verified\n").ok());
  CHECK(!parseLibraryOperations("# version: fixture\nc++20 vector container - - [vector.overview] verified\n").ok()); // c++23 missing
  // Switch, labels, protocol, validation and report lines.
  const auto options = parseDistillOptions({"--no-assume=requirement-bounded-operations","a.cpp"});
  CHECK(options.ok()); CHECK(!options.value().assumeRequirementBoundedOperations);
  CHECK(options.value().assumeUninstantiatedBodies); CHECK(options.value().assumeDiscardedArms);
  CHECK(parseDistillOptions({"a.cpp"}).value().assumeRequirementBoundedOperations);
  CHECK(!parseDistillOptions({"--merge-only","--no-assume=requirement-bounded-operations","a.cpp"}).ok());
  CHECK(!parseDistillOptions({"--judge-probe","cses","--no-assume=requirement-bounded-operations"}).ok());
  CHECK(distillHelp().find("requirement-bounded-operations (A20)") != std::string::npos);
  CHECK_EQ(assumptionLabel("A20"),"A20 requirement-bounded-operations");
  PruningModel m; m.text = "template<class T>int body(){int value=123;value+=456;return value;}";
  m.dialect = "c++23"; m.discardedArmsGate = "applied";
  UninstantiatedBody b; b.entityName = "body"; b.reason = "never instantiated";
  b.bodies = {{27,m.text.size()}}; b.byteCount = m.text.size()-27; b.wouldStub = true; b.requirementBounded = true;
  m.uninstantiatedBodies = {b};
  m.requirementBoundedClasses = {"requirement-bounded: classes=1 narrowed=1 full=0 (closure types 0) withheld-seeds=1",
                                 "requirement-bounded class C bounded.hpp:1: narrowed (K ==; roots vector)"};
  const auto encoded = serializePruningModel(m); CHECK(encoded.ok()); CHECK(encoded.value().starts_with("DISTILL-PRUNE-22 "));
  const auto decoded = parsePruningModel(encoded.value()).value();
  CHECK(decoded.uninstantiatedBodies == m.uninstantiatedBodies); CHECK(decoded.requirementBoundedClasses == m.requirementBoundedClasses);
  auto bad = m; bad.assumeRequirementBoundedOperations = false; CHECK(!serializePruningModel(bad).ok());
  bad.requirementBoundedClasses.clear(); CHECK(!serializePruningModel(bad).ok()); // a flagged decision
  bad.uninstantiatedBodies[0].requirementBounded = false; CHECK(serializePruningModel(bad).ok());
  PruningResult stubbed; stubbed.stubbedBodies = {0};
  const auto report = renderPruningReport(m,stubbed).value();
  CHECK(report.find("pruning assumption: A20 requirement-bounded-operations (registry A20-") != report.npos);
  CHECK(report.find("requirement-bounded: arms=0 bodies=1") != report.npos);
  CHECK(report.find("body flat.cpp:0 body: stubbed (never instantiated; A20)") != report.npos);
  CHECK(report.find("requirement-bounded class C bounded.hpp:1: narrowed (K ==; roots vector)") != report.npos);
  CHECK(renderPruningReport(bad,PruningResult{}).value().find(
    "pruning assumption disabled: A20 requirement-bounded-operations (--no-assume=requirement-bounded-operations)") != std::string::npos);
  // The worker identity covers the switch.
  test::TempDirectory temp;
  PruneWorkerOptions worker; worker.executable = test::helper; worker.temporaryRoot = temp.path;
  auto changed = bad; changed.assumeRequirementBoundedOperations = true;
  worker.runner = [&](const ProcessSpec&) -> Result<ProcessResult> {
    ProcessResult process; process.exitCode = 0; process.stdoutText = serializePruningModel(changed).value(); return process;
  };
  CHECK(extractPruning(bad,worker).value().disabledReasons.back().starts_with("pruning worker changed immutable input"));
}
