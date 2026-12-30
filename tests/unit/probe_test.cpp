// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/probe/probe.h"
#include "core/process/process.h"
#include "core/profile/profile.h"
#include "core/validate/configuration.h"
#include <algorithm>
#include <cstdlib>
#include <future>
#include <mutex>
#include <sstream>

using namespace distill;
TEST(probe_search_local_gcc_fixture) {
  const auto lists = parseSearchLists(test::fixture("gcc15-search.txt"));
  CHECK(lists.ok());
  CHECK(!lists.value().directories.empty());
  bool internal = false;
  for (const auto& dir : lists.value().directories) internal |= dir.gccInternal;
  CHECK(internal);
  CHECK_EQ(test::fixture("gcc15-triple.txt"), "aarch64-linux-gnu\n");
}
TEST(probe_search_homebrew_frameworks) {
  const auto result = parseSearchLists(test::fixture("homebrew-gcc-search-synthetic.txt"));
  CHECK(result.ok());
  const auto& dirs = result.value().directories;
  CHECK_EQ(dirs.size(), 6u);
  CHECK_EQ(dirs[0].kind, IncludeKind::quote);
  CHECK_EQ(dirs[0].path, "/Users/developer/quote headers");
  CHECK(!dirs[1].gccInternal);
  CHECK(dirs[2].gccInternal); CHECK(dirs[3].gccInternal);
  CHECK(dirs[5].framework);
  CHECK_EQ(dirs[5].path, "/System/Library/Frameworks");
}
TEST(probe_search_mingw_normalization) {
  const auto result = parseSearchLists(test::fixture("mingw-gcc-search-synthetic.txt"));
  CHECK(result.ok());
  const auto& dirs = result.value().directories;
  CHECK_EQ(dirs.size(), 5u);
  CHECK(dirs[1].gccInternal); CHECK(dirs[2].gccInternal);
  CHECK(!dirs[3].gccInternal);
  CHECK_EQ(pathToUtf8(dirs[4].path), "C:/Program Files/SDK/include");
}
TEST(probe_search_apple_clang) {
  const auto result = parseSearchLists(test::fixture("apple-clang-search-synthetic.txt"));
  CHECK(result.ok());
  CHECK_EQ(result.value().directories.size(), 4u);
  CHECK(result.value().directories.back().framework);
  for (const auto& dir : result.value().directories) CHECK(!dir.gccInternal);
}
TEST(probe_search_missing_or_misordered_markers) {
  for (const auto* text : {"", "random output", "#include <...> search starts here:\n/x\nEnd of search list.\n", "#include \"...\" search starts here:\n/x\n", "End of search list.\n", "#include \"...\" search starts here:\nEnd of search list.\n"})
    CHECK(!parseSearchLists(text).ok());
  CHECK(parseSearchLists("#include \"...\" search starts here:\r\n#include <...> search starts here:\r\nEnd of search list.\r\n").ok());
}
TEST(probe_internal_directory_shapes) {
  for (const auto* path : {"/usr/lib/gcc/x86_64-linux-gnu/15/include", "/usr/lib/gcc-cross/aarch64-linux-gnu/15/include-fixed", "/opt/homebrew/lib/gcc/current/gcc/aarch64-apple-darwin24/15/include", "C:\\lib\\gcc\\x86_64-w64-mingw32\\15.2.0\\include"})
    CHECK(isGccInternalIncludeDir(pathFromUtf8(path)));
  for (const auto* path : {"/usr/include/c++/15", "/usr/lib/gcc/x86_64-linux-gnu/15/../../../../x86_64-linux-gnu/include", "C:/lib/gcc/x86_64-w64-mingw32/15/../../../../x86_64-w64-mingw32/include", "/opt/homebrew/include", "/lib/gcc/no_triple/15/include", "/lib/gcc/x86_64-linux-gnu/current/include", "/lib/gcc/x86_64-linux-gnu/15/include/subdir"})
    CHECK(!isGccInternalIncludeDir(pathFromUtf8(path)));
}
TEST(probe_macros_local_gcc_fixture) {
  const auto parsed = parseMacros(test::fixture("gcc15-macros.txt"));
  CHECK(parsed.ok());
  CHECK(parsed.value().size() > 300u);
  CHECK_EQ(parsed.value().at("__GNUC__").replacement, "15");
  const auto identity = identifyCompiler(parsed.value());
  CHECK_EQ(identity.family, CompilerFamily::gcc);
  CHECK_EQ(identity.major, 15);
  CHECK_EQ(identity.minor, 2);
}
TEST(probe_macros_exact_replacements_and_functions) {
  const auto parsed = parseMacros("#define EMPTY\n#define VALUE a  + b \n#define SPACES   x  \n#define FN(x, y) ((x) + (y))\n#define V(fmt, ...) fmt, __VA_ARGS__\n#define N(args...) args\n#define Z()\n#define OBJ (x)\n");
  CHECK(parsed.ok());
  const auto& macros = parsed.value();
  CHECK_EQ(macros.at("EMPTY").replacement, "");
  CHECK_EQ(macros.at("VALUE").replacement, "a  + b ");
  CHECK_EQ(macros.at("SPACES").replacement, "  x  ");
  CHECK_EQ(macros.at("FN").parameters, (std::vector<std::string>{"x", "y"}));
  CHECK(macros.at("FN").functionLike);
  CHECK_EQ(macros.at("FN").replacement, "((x) + (y))");
  CHECK(macros.at("V").variadic);
  CHECK_EQ(macros.at("V").replacement, "fmt, __VA_ARGS__");
  CHECK(macros.at("N").variadic);
  CHECK(macros.at("Z").parameters.empty());
  CHECK(macros.at("Z").replacement.empty());
  CHECK(!macros.at("OBJ").functionLike);
  CHECK_EQ(macros.at("OBJ").replacement, "(x)");
}
TEST(probe_macros_malformed_lines) {
  for (const auto* text : {"#undef X", "#define", "#define ", "#define 9BAD 1", "#defineX 1", "#define F(x", "#define F(x,) body", "#define F(x,x) body", "#define F(..., x) body", "#define F(x)body", "#define F(x+y) body", "#define A 1\n#define A 2\n"})
    CHECK(!parseMacros(text).ok());
  CHECK(parseMacros("\n#define X 1\r\n").ok());
}
TEST(probe_identity_clang_precedes_gcc_and_apple) {
  auto macros = parseMacros(test::fixture("apple-clang-macros-synthetic.txt")).value();
  const auto apple = identifyCompiler(macros);
  CHECK_EQ(apple.family, CompilerFamily::appleClang);
  CHECK_EQ(apple.major, 17);
  CHECK_EQ(apple.minor, 0);
  macros.erase("__apple_build_version__");
  CHECK_EQ(identifyCompiler(macros).family, CompilerFamily::clang);
  CHECK_EQ(identifyCompiler({}).family, CompilerFamily::unknown);
}
TEST(probe_effective_dialects) {
  for (const auto& [number, version] : std::vector<std::pair<std::string, std::string>>{{"199711L", "98"}, {"201103L", "11"}, {"201402L", "14"}, {"201703L", "17"}, {"202002L", "20"}, {"202100L", "23"}, {"202302L", "23"}, {"202400L", "26"}}) {
    auto macros = parseMacros("#define __cplusplus " + number + '\n').value();
    auto dialect = effectiveDialect(std::nullopt, macros);
    CHECK_EQ(dialect.name, "gnu++" + version); CHECK(dialect.gnu);
    macros.emplace("__STRICT_ANSI__", Macro{false, {}, false, "1"});
    dialect = effectiveDialect(std::nullopt, macros);
    CHECK_EQ(dialect.name, "c++" + version); CHECK(!dialect.gnu);
    CHECK_EQ(dialect.cplusplus, std::stol(number));
    CHECK_EQ(effectiveDialect("gnu++2b", macros).name, "gnu++2b");
    CHECK(effectiveDialect("gnu++2b", macros).gnu);
    CHECK(!effectiveDialect("c++23", macros).gnu);
  }
}
TEST(probe_gcc103_draft_dialect_defaults_and_aliases) {
  for (const bool gnu : {false, true}) {
    auto macros = parseMacros("#define __GNUC__ 10\n#define __GNUC_MINOR__ 3\n#define __cplusplus 201709L\n").value();
    if (!gnu) macros["__STRICT_ANSI__"] = Macro{false, {}, false, "1"};
    const std::string mode = gnu ? "gnu++20" : "c++20";
    auto inferred = effectiveDialect(std::nullopt, macros);
    CHECK_EQ(inferred.name, mode); CHECK_EQ(inferred.gnu, gnu); CHECK_EQ(inferred.cplusplus, 201709);
    for (const auto& flag : {mode, std::string(gnu ? "gnu++2a" : "c++2a")}) {
      auto command = parseCompileCommand({"g++", "-std=" + flag, "a.cpp"}, std::filesystem::current_path()).value();
      CHECK_EQ(command.dialect(), std::optional{flag}); // argv is preserved
      auto explicitMode = effectiveDialect(command.dialect(), macros);
      CHECK_EQ(explicitMode.name, mode); CHECK_EQ(explicitMode.gnu, gnu); CHECK_EQ(explicitMode.cplusplus, 201709);
      CHECK_EQ(effectiveDialect("-std=" + flag, macros).name, mode);
    }
    CHECK_EQ(effectiveDialect("gnu++unknown", macros).name, "gnu++unknown");
    CHECK_EQ(effectiveDialect("c++17", macros).name, "c++17"); // explicit flag wins
    macros["__cplusplus"].replacement = "201703L";
    CHECK_EQ(effectiveDialect(std::nullopt, macros).name, gnu ? "gnu++17" : "c++17");
    macros["__cplusplus"].replacement = "201402L";
    CHECK_EQ(effectiveDialect(std::nullopt, macros).name, gnu ? "gnu++14" : "c++14");
  }
  // The new audit is exact to 10.3. Other identities retain existing behavior.
  for (int major : {10, 11, 12, 13, 14, 15, 16}) {
    auto macros = parseMacros("#define __GNUC__ " + std::to_string(major) +
        "\n#define __GNUC_MINOR__ 2\n#define __cplusplus 201709L\n").value();
    CHECK_EQ(effectiveDialect(std::nullopt, macros).name, "gnu++17");
    CHECK_EQ(effectiveDialect("gnu++2a", macros).name, "gnu++2a");
    const Dialect nominal{"c++20", false, 202002};
    CHECK_EQ(expectedCplusplus(identifyCompiler(macros), nominal), 202002);
  }
  CHECK_EQ(effectiveDialect(std::nullopt, parseMacros("#define __cplusplus 201709L\n").value()).name, "gnu++17");
}
TEST(probe_gcc103_special_availability_uses_ifdef_only) {
  test::TempDirectory temp;
  const auto names = specialBuiltins({CompilerFamily::gcc, 10, 3, 0});
  for (const bool gnu : {false, true}) {
    const auto command = parseCompileCommand({"g++", gnu ? "-std=gnu++20" : "-std=c++20", "a.cpp"}, temp.path).value();
    ProbeOptions options; options.temporaryRoot = temp.path;
    int calls = 0;
    options.runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
      ++calls;
      ProcessResult result; result.exitCode = 0;
      const auto has = [&](const char* flag) { return std::find(spec.argv.begin(), spec.argv.end(), flag) != spec.argv.end(); };
      if (has("-dumpmachine")) result.stdoutText = "x86_64-linux-gnu\n";
      else if (has("-v")) result.stderrText = "#include \"...\" search starts here:\n#include <...> search starts here:\nEnd of search list.\n";
      else if (has("-dM")) result.stdoutText = "#define __GNUC__ 10\n#define __GNUC_MINOR__ 3\n#define __cplusplus 201709L\n" +
          std::string(gnu ? "" : "#define __STRICT_ANSI__ 1\n");
      else if (has("-P")) {
        const auto input = std::find(spec.argv.begin(), spec.argv.end(), "-P") + 1;
        const auto source = test::read(pathFromUtf8(*input));
        CHECK(source.find("#ifdef __has_embed\n") != source.npos); // union probe is safe on old GCC
        CHECK(source.find('(') == source.npos); // never invoke newer operators
        std::istringstream lines(source); std::string line, name;
        while (std::getline(lines, line)) {
          if (line.starts_with("#ifdef ")) name = line.substr(7);
          else if (line.starts_with("DISTILL_PRESENT_") && names.contains(name)) result.stdoutText += line + '\n';
        }
      } else CHECK(has("-dD"));
      return result;
    };
    auto result = probeCompiler("/synthetic/g++-10", command, options);
    CHECK(result.ok()); if (!result.ok()) continue;
    CHECK_EQ(calls, 5);
    CHECK_EQ(result.value().dialect.name, gnu ? "gnu++20" : "c++20");
    for (const auto& name : names) CHECK(result.value().special.at(name));
    for (const auto* name : {"__FILE_NAME__", "__has_c_attribute", "__has_embed", "__has_feature", "__has_extension"})
      CHECK(!result.value().special.at(name));
  }
}
TEST(probe_real_local_gpp) {
  const auto compiler = resolveExecutable("g++", std::filesystem::current_path());
  if (!compiler.ok()) throw test::Skip{"g++ is not on PATH"};
  test::TempDirectory temp;
  const auto cmd = parseCompileCommand({"g++", "main.cpp", "-std=c++20", "-DLOCAL=7", "-funsigned-char"}, temp.path).value();
  const auto probe = probeCompiler(compiler.value(), cmd, {true, {"DISTILL_PROBE=42"}, {}});
  if (!probe.ok()) throw std::runtime_error(probe.error().message);
  CHECK(!probe.value().triple.empty());
  CHECK(!probe.value().searchLists.directories.empty());
  CHECK(probe.value().identity.family != CompilerFamily::unknown);
  CHECK_EQ(probe.value().dialect.name, "c++20");
  CHECK_EQ(probe.value().dialect.cplusplus, 202002L);
  CHECK_EQ(probe.value().macros.at("LOCAL").replacement, "7");
  CHECK_EQ(probe.value().macros.at("DISTILL_PROBE").replacement, "42");
  CHECK(probe.value().macros.contains("__CHAR_UNSIGNED__"));
  CHECK(std::filesystem::is_empty(temp.path));
  const auto configured = probeCompiler(compiler.value(), cmd, {false, {"ONLINE_JUDGE"}, {}});
  CHECK(configured.ok());
  CHECK(!configured.value().macros.contains("LOCAL"));
  CHECK(configured.value().macros.contains("ONLINE_JUDGE"));
  CHECK(std::filesystem::is_empty(temp.path));
}
TEST(probe_failure_cleans_temporary_files) {
  test::TempDirectory temp;
  const auto cmd = parseCompileCommand({"g++", "main.cpp"}, temp.path).value();
  CHECK(!probeCompiler("distill-missing-compiler-7723", cmd).ok());
  CHECK(std::filesystem::is_empty(temp.path));
  CHECK(!probeCompiler(test::helper, cmd).ok());
  CHECK(std::filesystem::is_empty(temp.path));
}
TEST(probe_temporary_root_default_and_override) {
  test::TempDirectory temp;
  const auto cmd = parseCompileCommand({"g++", "main.cpp"}, temp.path).value();
  for (const bool overrideRoot : {false, true}) {
    ProbeOptions options;
    if (overrideRoot) options.temporaryRoot = temp.path;
    const auto result = probeCompiler(test::helper, cmd, options);
    CHECK(!result.ok());
    const std::string prefix = "compiler probe failed: ";
    CHECK(result.error().message.starts_with(prefix));
    const auto source = pathFromUtf8(result.error().message.substr(prefix.size()));
    CHECK_EQ(source.filename(), "empty.cpp");
    CHECK(std::filesystem::equivalent(source.parent_path().parent_path(),
        overrideRoot ? temp.path : std::filesystem::temp_directory_path()));
    CHECK(!std::filesystem::exists(source.parent_path()));
    CHECK(std::filesystem::is_empty(temp.path));
  }
}

namespace {
struct MemoProbeFixture {
  test::TempDirectory temp;
  ProbeCache cache;
  ProbeOptions options;
  std::vector<std::string> executed, consumed;
  std::vector<ProcessSpec> reused;
  std::string failing, failure;
  static std::string phase(const ProcessSpec& spec) {
    for (const auto* flag : {"-v", "-dumpmachine", "-dM", "-P", "-dD"})
      if (std::find(spec.argv.begin(),spec.argv.end(),flag) != spec.argv.end()) return flag;
    throw std::runtime_error("unexpected probe argv");
  }
  MemoProbeFixture() {
    options.temporaryRoot = temp.path; options.cache = &cache;
    options.runner = [this](const ProcessSpec& spec) -> Result<ProcessResult> {
      const auto name = phase(spec); executed.push_back(name);
      if (name != "-dumpmachine") {
        const auto text = test::read(pathFromUtf8(spec.argv[4]));
        if (name == "-P") CHECK(text.starts_with("#ifdef "));
        else CHECK(text.empty());
      }
      ProcessResult result; result.exitCode = 0;
      if (name == "-v") result.stderrText = test::fixture("gcc15-search.txt");
      if (name == "-dumpmachine") result.stdoutText = "x86_64-linux-gnu\n";
      if (name == "-dM") result.stdoutText = test::fixture("gcc15-macros.txt");
      if (name == "-dD") result.stdoutText = "# 1 \"/usr/include/stdc-predef.h\" 1 3 4\n#define STARTUP 1\n";
      if (name == failing) {
        if (failure == "runner") return Error{"synthetic runner failure"};
        if (failure == "exit") result.exitCode = 1;
        if (failure == "timeout") result.timedOut = true;
        if (failure == "signal") result.signal = 9;
        if (failure == "cap") result.stdoutTruncated = true;
        if (failure == "parse") {
          if (name == "-v") result.stderrText.clear();
          if (name == "-dumpmachine") result.stdoutText = "invalid triple\n";
          if (name == "-dM") result.stdoutText = "#define BAD(\n";
          if (name == "-P") result.stdoutText = "%:define INVALID 1\n";
          if (name == "-dD") result.stdoutText = "# 1 \"unexpected.h\" 1\n#define BAD 1\n";
        }
      }
      return result;
    };
    options.reused = [this](const ProcessSpec& spec) -> Result<bool> { reused.push_back(spec); return true; };
  }
  CompileCommand command(std::vector<std::string> flags = {}) {
    flags.insert(flags.begin(),"g++"); flags.push_back("main.cpp");
    return parseCompileCommand(flags,temp.path).value();
  }
  void batch() {
    options.batchRunner = [this](const std::vector<ProcessSpec>& specs) {
      CHECK_EQ(specs.size(),4u);
      CHECK_EQ(phase(specs.back()),"-dD");
      std::vector<Result<ProcessResult>> results;
      for (const auto& spec : specs) results.push_back(options.runner(spec));
      return results;
    };
    options.batchConsumed = [this](const ProcessSpec& spec) {
      const auto name = phase(spec);
      if (name == "-dD") CHECK_EQ(executed.back(),"-P");
      consumed.push_back(name);
    };
  }
};
}
TEST(probe_memo_identical_configurations_reuse_only_successful_outcome) {
  MemoProbeFixture f;
  auto command = f.command({"-std=c++23", "-O2"});
  const auto first = probeConfiguration(command,"local",f.options); CHECK(first.ok());
  CHECK_EQ(f.executed.size(),5u); CHECK(f.reused.empty());
  // Timeout is a budget, not part of the observed compiler configuration.
  f.options.timeout = std::chrono::milliseconds(99);
  std::filesystem::create_directory(f.temp.path/"other-root");
  f.options.temporaryRoot = f.temp.path/"other-root";
  const auto second = probeConfiguration(command,"check",f.options); CHECK(second.ok());
  CHECK_EQ(f.executed.size(),5u); CHECK_EQ(f.reused.size(),5u);
  CHECK_EQ(second.value().kind,"check");
  CHECK_EQ(first.value().probe.macros,second.value().probe.macros);
  CHECK_EQ(first.value().probe.startupMacros,second.value().probe.startupMacros);
  CHECK_EQ(first.value().probe.special,second.value().probe.special);
  CHECK_EQ(first.value().probe.triple,second.value().probe.triple);
  std::vector<std::string> phases;
  for (const auto& spec : f.reused) {
    phases.push_back(MemoProbeFixture::phase(spec));
    CHECK_EQ(spec.timeout,f.options.timeout);
    if (phases.back() != "-dumpmachine")
      CHECK_EQ(pathFromUtf8(spec.argv[4]).parent_path().parent_path(),*f.options.temporaryRoot);
  }
  CHECK_EQ(phases,(std::vector<std::string>{"-v","-dumpmachine","-dM","-P","-dD"}));
}
TEST(probe_memo_effective_flags_cwd_compiler_and_limits_are_distinct) {
  MemoProbeFixture f;
  const auto base = f.command({"-O2"});
  CHECK(probeConfiguration(base,"local",f.options).ok());
  std::vector<CompileCommand> variants{f.command({"-O3"}),f.command({"-O2","-DVALUE=1"}),
      f.command({"-O2","-Irelative"}),f.command({"-O2","-m32"})};
  auto cwd = base; cwd.cwd /= "other"; variants.push_back(cwd);
  auto compiler = base; compiler.compiler = "/other/g++"; variants.push_back(compiler);
  for (const auto& variant : variants) {
    const auto before = f.executed.size();
    CHECK(probeConfiguration(variant,"local",f.options).ok());
    CHECK_EQ(f.executed.size(),before + 5);
  }
  auto before = f.executed.size();
  f.options.maxOutputBytes /= 2;
  CHECK(probeConfiguration(base,"local",f.options).ok());
  CHECK_EQ(f.executed.size(),before + 5);
  before = f.executed.size(); f.options.defines = {"EXTRA=1"};
  CHECK(probeConfiguration(base,"local",f.options).ok());
  CHECK_EQ(f.executed.size(),before + 5);
  CHECK(f.reused.empty());
}
TEST(probe_memo_environment_changes_reprobe) {
  // Mutate only this test's own variable; restore it on every exit path.
  struct Environment {
    const char* name = "DISTILL_UNIT_PROBE_MEMO_ENV";
    std::optional<std::string> previous;
    Environment() { if (const auto* value = std::getenv(name)) previous = value; }
    void set(const char* value) {
#ifdef _WIN32
      CHECK_EQ(_putenv_s(name,value ? value : ""),0);
#else
      CHECK_EQ(value ? setenv(name,value,1) : unsetenv(name),0);
#endif
    }
    ~Environment() { set(previous ? previous->c_str() : nullptr); }
  } environment;
  MemoProbeFixture f; const auto command = f.command();
  environment.set("first"); CHECK(probeConfiguration(command,"local",f.options).ok());
  environment.set("second"); CHECK(probeConfiguration(command,"local",f.options).ok());
  CHECK_EQ(f.executed.size(),10u); CHECK(f.reused.empty());
  CHECK(probeConfiguration(command,"local",f.options).ok());
  CHECK_EQ(f.executed.size(),10u); CHECK_EQ(f.reused.size(),5u);
}
TEST(probe_memo_failures_and_timeouts_are_never_reused) {
  for (const bool batch : {false,true})
    for (const auto* phase : {"-v","-dumpmachine","-dM","-P","-dD"})
      for (const auto* failure : {"runner","exit","timeout","signal","cap","parse"}) {
        MemoProbeFixture f; if (batch) f.batch();
        f.failing = phase; f.failure = failure;
        const auto command = f.command();
        CHECK(!probeConfiguration(command,"local",f.options).ok());
        const auto before = f.executed.size();
        CHECK(!probeConfiguration(command,"local",f.options).ok());
        CHECK_EQ(f.executed.size(),before * 2); CHECK(f.reused.empty());
        CHECK(f.cache.successful.empty());
        f.failing.clear(); CHECK(probeConfiguration(command,"local",f.options).ok());
        CHECK_EQ(f.executed.size(),before * 2 + 5);
        CHECK(probeConfiguration(command,"local",f.options).ok());
        CHECK_EQ(f.executed.size(),before * 2 + 5); CHECK_EQ(f.reused.size(),5u);
      }
}
TEST(probe_startup_is_batched_but_consumed_after_special) {
  const std::vector<std::string> serial{"-v","-dumpmachine","-dM","-P","-dD"};
  for (const bool batch : {false,true}) {
    MemoProbeFixture f; if (batch) f.batch();
    CHECK(probeConfiguration(f.command(),"local",f.options).ok());
    CHECK_EQ(f.executed,batch ? (std::vector<std::string>{"-v","-dumpmachine","-dM","-dD","-P"}) : serial);
    if (batch) CHECK_EQ(f.consumed,(std::vector<std::string>{"-v","-dumpmachine","-dM","-dD"}));
  }
}
TEST(probe_startup_can_overlap_macro_table_with_two_jobs) {
  MemoProbeFixture f;
  std::promise<void> macrosStarted, startupStarted;
  auto macros = macrosStarted.get_future().share(), startup = startupStarted.get_future().share();
  std::mutex mutex;
  const auto serialRunner = f.options.runner;
  f.options.runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
    const auto phase = MemoProbeFixture::phase(spec);
    if (phase == "-dM") {
      macrosStarted.set_value();
      CHECK(startup.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    }
    if (phase == "-dD") {
      startupStarted.set_value();
      CHECK(macros.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    }
    std::lock_guard lock(mutex);
    return serialRunner(spec);
  };
  f.options.batchRunner = [&](const std::vector<ProcessSpec>& specs) {
    CHECK_EQ(specs.size(),4u);
    return runProcessBatch(specs,2,f.options.runner);
  };
  CHECK(probeConfiguration(f.command(),"local",f.options).ok());
  CHECK_EQ(f.executed.size(),5u);
}
