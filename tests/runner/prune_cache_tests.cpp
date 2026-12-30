// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/prune/extract.h"
#include "core/prune/cache.h"
#include "core/profile/sha256.h"
#include "core/temporary.h"
#include "core/path.h"
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace {
using namespace distill;
template<class T> T take(Result<T> r) { if (!r.ok()) throw Error{r.error().message}; return std::move(r.value()); }
void require(bool b, const std::string& message) { if (!b) throw Error{message}; }
void write(const std::filesystem::path& path, const std::string& bytes) {
  std::ofstream f(path,std::ios::binary); f << bytes; f.close(); require(bool(f),"write fixture");
}
struct Environment {
  const char* name;
  std::optional<std::string> previous;
  explicit Environment(const char* n) : name(n) { if (const char* v = std::getenv(n)) previous = v; }
  void set(const char* v) {
#ifdef _WIN32
    require(_putenv_s(name,v ? v : "") == 0,"set environment");
#else
    require((v ? setenv(name,v,1) : unsetenv(name)) == 0,"set environment");
#endif
  }
  ~Environment() { set(previous ? previous->c_str() : nullptr); }
};
PruningModel model(const std::string& text) {
  Configuration c; c.probe.triple = "x86_64-unknown-linux-gnu"; c.probe.dialect = {"c++20",false,202002};
  ResolveResult flat; flat.text = text;
  for (std::size_t i = 0, line = 1; i < text.size(); ++i)
    if (i == 0 || text[i-1] == '\n') flat.lineMap.push_back(SourceLocation{"original.cpp",line++});
  return take(preparePruning(c,{},flat));
}
}
int main(int argc, char** argv) try {
  using namespace distill;
  if (argc != 3) return 1;
  TemporaryDirectory temp(".prune-cache-tests-",std::filesystem::current_path());
  Environment verify("DISTILL_CACHE_VERIFY"), defaultCache("DISTILL_CACHE_DIR"), trace("DISTILL_D3G_TRACE");
  verify.set(nullptr); defaultCache.set(nullptr); trace.set(nullptr);
  const auto cache = temp.path / "cache", early = temp.path / "early", later = temp.path / "later";
  std::filesystem::create_directory(early); std::filesystem::create_directory(later);
  write(later / "pick.hpp","inline int picked() { return 1; }\n");
  auto in = model("#include <pick.hpp>\nint main(){return picked();}\n");
  // The earlier -I exists but initially has no pick.hpp. This negative lookup
  // must be retained, including when the later search entry is -isystem.
  in.parseArgv.insert(in.parseArgv.end()-1,{"-I",pathToUtf8(early),"-isystem",pathToUtf8(later)});
  const auto input = temp.path / "input";
  write(input,take(serializePruningModel(in)));
  auto run = [&](bool cached = true) {
    ProcessSpec spec; spec.cwd = temp.path; spec.argv = {pathToUtf8(std::filesystem::absolute(argv[1])),"--internal-prune",pathToUtf8(input)};
    if (cached) spec.argv.insert(spec.argv.end(),{"--cache-dir",pathToUtf8(cache)});
    auto r = take(runProcess(spec));
    require(!r.timedOut && !r.signal && !r.stdoutTruncated && !r.stderrTruncated,"worker limits");
    return r;
  };
  auto status = [&] { auto p = input; p += ".cache-status"; return prune_cache::readFile(p).value_or("missing status"); };
  const auto uncached = run(false); require(uncached.exitCode == 0,"uncached failed: " + uncached.stderrText);
  const auto first = run(); require(first.exitCode == 0,"first failed: " + first.stderrText);
  require(first.stdoutText == uncached.stdoutText && first.stderrText == uncached.stderrText,"cache miss changed protocol");
  // Developer/SDK builds can use a shared C++ runtime even though release
  // workers link it statically. Those builds must exercise the refusal path.
  const auto refusal = status();
  if (refusal.starts_with("not stored: non-system loaded code object: ")) {
    const auto repeated = run();
    require(repeated.exitCode == 0 && status() == refusal,"dynamic dependency refusal changed");
    require(repeated.stdoutText == uncached.stdoutText && repeated.stderrText == uncached.stderrText,
            "dynamic dependency refusal changed protocol");
    verify.set("1"); const auto checked = run(); verify.set(nullptr);
    require(checked.exitCode == 0 && status() == refusal,"VERIFY bypassed dynamic dependency refusal");
    require(checked.stdoutText == uncached.stdoutText && checked.stderrText == uncached.stderrText,
            "VERIFY with dynamic dependencies changed protocol");
    require(!std::filesystem::exists(cache),"refused dynamic dependency wrote a cache entry");
    std::cout << "Checked uncached protocol and repeated/VERIFY refusal: " << refusal << '\n';
    return 0;
  }
  require(status() == "stored","first not stored: " + status());
  const auto second = run(); require(second.exitCode == 0 && status() == "hit","second did not hit: " + status());
  require(first.stdoutText == second.stdoutText && first.stderrText == second.stderrText,"hit changed protocol");
  verify.set("1"); const auto checked = run();
  require(checked.exitCode == 0 && status() == "hit","verified hit failed: " + checked.stderrText);
  require(checked.stdoutText == first.stdoutText,"verified stdout differs"); verify.set(nullptr);
  // Deliberately produce a structurally valid but wrong cached stdout, to
  // demonstrate that VERIFY fails before writing protocol output.
  std::optional<prune_cache::Entry> original;
  std::vector<std::filesystem::path> entries;
  for (const auto& file : std::filesystem::recursive_directory_iterator(cache)) if (file.is_regular_file()) {
    entries.push_back(file.path());
    auto e = prune_cache::decode(*prune_cache::readFile(file.path()));
    if (e && e->output == first.stdoutText) original = std::move(e);
  }
  require(original.has_value(),"missing entry to cross-check");
  for (const auto& file : entries) std::filesystem::remove(file);
  auto wrong = *original; wrong.output += "wrong";
  require(prune_cache::store(cache,wrong),"store cross-check fixture");
  verify.set("1"); const auto mismatch = run(); verify.set(nullptr);
  require(mismatch.exitCode != 0 && mismatch.stdoutText.empty() &&
          mismatch.stderrText.find("VERIFY MISMATCH") != std::string::npos,"cross-check failed to detect wrong stdout");
  entries.clear();
  for (const auto& file : std::filesystem::recursive_directory_iterator(cache)) if (file.is_regular_file()) entries.push_back(file.path());
  for (const auto& file : entries) std::filesystem::remove(file);
  require(prune_cache::store(cache,*original),"restore original entry");
  const auto mtime = std::filesystem::last_write_time(later / "pick.hpp");
  write(later / "pick.hpp","inline int picked() { return 2; }\n");
  std::filesystem::last_write_time(later / "pick.hpp",mtime);
  auto changed = run(); require(changed.exitCode == 0 && status() == "stored","header change did not miss/store: " + status());
  require(run().exitCode == 0 && status() == "hit","changed state did not hit");
  write(early / "pick.hpp","inline int picked() { return 3; }\n");
  require(run().exitCode == 0 && status() == "stored","shadowing header did not miss: " + status());
  require(run().exitCode == 0 && status() == "hit","shadowed state did not hit");
  // Reverting both states can select the original retained entry.
  std::filesystem::remove(early / "pick.hpp");
  write(later / "pick.hpp","inline int picked() { return 1; }\n");
  std::filesystem::last_write_time(later / "pick.hpp",mtime);
  require(run().exitCode == 0,"reverted worker");
  // Each on-disk entry must be independently disposable/corruptible.
  for (const auto& file : std::filesystem::recursive_directory_iterator(cache))
    if (file.is_regular_file()) write(file.path(),"corrupt");
  require(run().exitCode == 0 && status() == "stored","corruption did not miss: " + status());
  // Time macros hidden in a system header also refuse storage.
  for (const auto* macro : {"__DATE__","__TIME__","__TIMESTAMP__"}) {
    write(later / "pick.hpp",std::string("inline const char* picked() { return ") + macro + "; }\n");
    auto dated = in; dated.text = "#include <pick.hpp>\nint main(){return picked()[0];}\n";
    // Re-prepare coordinate-bearing protocol fields for the changed source.
    dated = model(dated.text);
    dated.parseArgv.insert(dated.parseArgv.end()-1,{"-I",pathToUtf8(early),"-isystem",pathToUtf8(later)});
    write(input,take(serializePruningModel(dated)));
    const auto r = run(); require(r.exitCode == 0,"time macro worker failed: " + r.stderrText);
    require(status().starts_with("not stored: time-dependent macro:"),"time macro stored: " + status());
  }
  // Repeat the shadowing case with two -isystem directories, so a failed
  // earlier system-directory candidate is independently covered.
  write(later / "pick.hpp","inline int picked() { return 1; }\n");
  auto systemInput = model("#include <pick.hpp>\nint main(){return picked();}\n");
  systemInput.parseArgv.insert(systemInput.parseArgv.end()-1,{"-isystem",pathToUtf8(early),"-isystem",pathToUtf8(later)});
  write(input,take(serializePruningModel(systemInput)));
  require(run().exitCode == 0 && status() == "stored","system search initial miss");
  require(run().exitCode == 0 && status() == "hit","system search hit");
  write(early / "pick.hpp","inline int picked() { return 3; }\n");
  require(run().exitCode == 0 && status() == "stored","earlier -isystem shadow did not miss");
  std::filesystem::remove(early / "pick.hpp");
  // Parent integration gives every request a different temporary worker cwd.
  // Absolute search paths must still reuse the cached result.
  PruneWorkerOptions options; options.executable = std::filesystem::absolute(argv[1]);
  options.temporaryRoot = temp.path; options.cacheDirectory = temp.path / "parent-cache";
  std::string parentStatus; options.cacheStatus = [&](std::string s) { parentStatus = std::move(s); };
  const auto simple = systemInput;
  const auto a = take(extractPruning(simple,options)); require(parentStatus == "stored","parent first: " + parentStatus);
  const auto b = take(extractPruning(simple,options)); require(parentStatus == "hit","parent second: " + parentStatus);
  require(take(serializePruningModel(a)) == take(serializePruningModel(b)),"parent model differs");
  // Exercise the real CLI, including an environment default that --no-cache
  // overrides regardless of the explicit flag's position.
  const auto cliCache = temp.path / "cli-cache";
  defaultCache.set(pathToUtf8(cliCache).c_str());
  write(temp.path / "main.cpp","int main(){return 0;}\n");
  ProcessSpec cli; cli.cwd = temp.path; cli.timeout = std::chrono::seconds(90);
  cli.argv = {pathToUtf8(std::filesystem::absolute(argv[2])),"--no-cache","--cache-dir",pathToUtf8(cliCache),
              "--report",pathToUtf8(temp.path / "report"),"-o",pathToUtf8(temp.path / "out.cpp"),pathToUtf8(temp.path / "main.cpp")};
  const auto cliResult = take(runProcess(cli));
  require(cliResult.exitCode == 0,"CLI no-cache failed: " + cliResult.stderrText);
  require(prune_cache::readFile(temp.path / "report")->find("pruning analysis cache: disabled\n") != std::string::npos,"CLI disabled report missing");
  require(!std::filesystem::exists(cliCache),"--no-cache created cache");
  // The actual CLI's internal worker must share the same opt-in behavior.
  cli.argv.erase(cli.argv.begin()+1); // Remove --no-cache, keep --cache-dir.
  require(take(runProcess(cli)).exitCode == 0,"CLI cache miss failed");
  require(prune_cache::readFile(temp.path / "report")->find("pruning analysis cache: stored\n") != std::string::npos,"CLI cache miss not stored");
  const auto artifact = prune_cache::readFile(temp.path / "out.cpp");
  require(take(runProcess(cli)).exitCode == 0,"CLI cache hit failed");
  require(prune_cache::readFile(temp.path / "report")->find("pruning analysis cache: hit\n") != std::string::npos,"CLI cache hit missing");
  require(prune_cache::readFile(temp.path / "out.cpp") == artifact,"CLI cache changed artifact");
  std::cout << "pruning cache checks passed\n"; return 0;
} catch (const distill::Error& e) { std::cerr << e.message << '\n'; return 1; }
catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
