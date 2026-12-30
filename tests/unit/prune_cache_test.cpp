// SPDX-License-Identifier: GPL-3.0-or-later
#include "support.h"
#include "core/prune/cache.h"
#include "core/prune/extract.h"
#include "core/command/options.h"
#include "core/profile/sha256.h"
#include <cstdlib>
#include <thread>
using namespace distill;
using namespace distill::prune_cache;
namespace {
struct Environment {
  const char* name;
  std::optional<std::string> previous;
  explicit Environment(const char* n) : name(n) { if (const char* v = std::getenv(n)) previous = v; }
  void set(const char* v) {
#ifdef _WIN32
    CHECK_EQ(_putenv_s(name,v ? v : ""),0);
#else
    CHECK_EQ(v ? setenv(name,v,1) : unsetenv(name),0);
#endif
  }
  ~Environment() { set(previous ? previous->c_str() : nullptr); }
};
std::string identity() { return key("executable","input",{}); }
Evaluator values(const std::map<std::string,std::string>& fs) {
  return [&fs](const Observation& o) -> std::optional<std::string> {
    if (o.operation != "read" && o.operation != "status") return {};
    auto i = fs.find(o.path); return i == fs.end() ? "missing" : i->second;
  };
}
}
TEST(prune_cache_key_frames_all_bytes_and_environment_presence) {
  CHECK_EQ(identity(),identity());
  CHECK(identity() != key("executable!","input",{}));
  CHECK(identity() != key("executable","input!",{}));
  CHECK(key("a","bc",{}) != key("ab","c",{}));
  CHECK(key("a","b",{{"X",std::nullopt}}) != key("a","b",{{"X",""}}));
  CHECK(key("a","b",{{"X","1"}}) != key("a","b",{{"X","2"}}));
  CHECK(key("a","b",{{"X","1"},{"Y","2"}}) == key("a","b",{{"Y","2"},{"X","1"}}));
  CHECK(key("a",std::string("b\0c",3),{}) != key("a","b",{}));
}
TEST(prune_cache_entry_roundtrip_integrity_and_foreign_schema) {
  const std::string binary("stdout\0\n",8);
  Entry e{identity(),binary,{{"read","z","", "digest"},{"status","a","","missing"},{"read","z","","digest"}}};
  const auto bytes = encode(e);
  auto decoded = decode(bytes); CHECK(decoded.has_value());
  CHECK_EQ(decoded->output,binary); CHECK_EQ(decoded->key,e.key); CHECK_EQ(decoded->observations.size(),2u);
  CHECK_EQ(encode(*decoded),bytes);
  for (std::size_t n = 0; n < bytes.size(); ++n) CHECK(!decode(std::string_view(bytes).substr(0,n)));
  auto corrupt = bytes; corrupt.back() ^= 1; CHECK(!decode(corrupt));
  auto foreign = pack({"another-schema",e.key,binary});
  CHECK(!decode(detail::sha256(foreign) + '\n' + foreign));
  CHECK(!unpack("9999999999999999999999:x")); CHECK(!unpack("01:a")); CHECK(!unpack("2:a"));
}
TEST(prune_cache_observations_revalidate_missing_shadow_and_read_changes) {
  std::map<std::string,std::string> fs{{"later/header","sha256:A"}};
  const std::vector<Observation> observations{{"read","later/header","","sha256:A"},{"status","early/header","","missing"}};
  CHECK(revalidate(observations,values(fs)));
  fs["later/header"] = "sha256:B"; CHECK(!revalidate(observations,values(fs)));
  fs["later/header"] = "sha256:A"; fs["early/header"] = "regular";
  CHECK(!revalidate(observations,values(fs)));
  CHECK(!revalidate({{"unknown","","",""}},values(fs)));
  CHECK(!revalidate(observations,[](const Observation&) -> std::optional<std::string> { throw 1; }));
  // Repeated inconsistent observations cannot pass an order-independent check.
  CHECK(!revalidate({{"read","later/header","","A"},{"read","later/header","","B"}},values(fs)));
}
TEST(prune_cache_rehashes_files_even_with_restored_mtime_and_size) {
  test::TempDirectory temp; temp.write("header","aaa");
  const auto path = temp.path / "header";
  const auto mtime = std::filesystem::last_write_time(path);
  Evaluator evaluator = [&](const Observation& o) -> std::optional<std::string> {
    if (o.operation != "read") return {};
    auto bytes = readFile(path); return bytes ? std::optional{detail::sha256(*bytes)} : std::nullopt;
  };
  const std::vector<Observation> observations{{"read","header","",detail::sha256("aaa")}};
  CHECK(revalidate(observations,evaluator));
  temp.write("header","bbb"); std::filesystem::last_write_time(path,mtime);
  CHECK(!revalidate(observations,evaluator));
}
TEST(prune_cache_store_multiple_states_corruption_and_concurrent_writers) {
  test::TempDirectory temp;
  std::map<std::string,std::string> fs{{"header","A"}};
  Entry a{identity(),"first",{{"read","header","","A"}}};
  Entry b{identity(),"second",{{"read","header","","B"}}};
  CHECK(store(temp.path,a)); CHECK(store(temp.path,b));
  CHECK_EQ(lookup(temp.path,identity(),values(fs))->output,"first");
  fs["header"] = "B"; CHECK_EQ(lookup(temp.path,identity(),values(fs))->output,"second");
  fs["header"] = "C"; CHECK(!lookup(temp.path,identity(),values(fs)));
  std::atomic<bool> good{true};
  std::vector<std::thread> writers;
  for (int i = 0; i < 8; ++i) writers.emplace_back([&] {
    for (int j = 0; j < 5; ++j) if (!store(temp.path,a)) good = false;
  });
  for (auto& t : writers) t.join();
  CHECK(good);
  fs["header"] = "A"; CHECK(lookup(temp.path,identity(),values(fs)).has_value());
  for (const auto& entry : std::filesystem::recursive_directory_iterator(temp.path)) if (entry.is_regular_file()) {
    std::ofstream f(entry.path(),std::ios::binary); f << "corrupt";
  }
  CHECK(!lookup(temp.path,identity(),values(fs)));
  CHECK(!lookup(temp.path,"../foreign",values(fs)));
  temp.write("not-directory","file"); CHECK(!store(temp.path / "not-directory",a));
  CHECK(!lookup(temp.path / "not-directory",identity(),values(fs)));
}
TEST(prune_cache_cli_environment_flag_and_disable_precedence) {
  Environment env("DISTILL_CACHE_DIR"); env.set(nullptr);
  auto options = [](std::vector<std::string> args) {
    args.push_back("main.cpp"); auto r = parseDistillOptions(args);
    if (!r.ok()) throw std::runtime_error(r.error().message);
    return r.value();
  };
  CHECK(!options({}).cacheDirectory);
  env.set("environment-cache"); CHECK_EQ(options({}).cacheDirectory.value(),"environment-cache");
  CHECK_EQ(options({"--cache-dir","explicit-cache"}).cacheDirectory.value(),"explicit-cache");
  CHECK(!options({"--cache-dir","explicit-cache","--no-cache"}).cacheDirectory);
  CHECK(!options({"--no-cache","--cache-dir","explicit-cache"}).cacheDirectory);
  CHECK(!parseDistillOptions({"--cache-dir"}).ok());
  CHECK(!parseDistillOptions({"--cache-dir","","main.cpp"}).ok());
}

TEST(prune_cache_parent_argv_status_sidecar_and_protocol_are_separate) {
  test::TempDirectory temp;
  PruningModel input; input.text = "int main(){}\n";
  input.lineMap.push_back(SourceLocation{"original.cpp",1});
  const auto encoded = serializePruningModel(input); CHECK(encoded.ok());
  PruneWorkerOptions options; options.executable = test::helper; options.temporaryRoot = temp.path;
  options.cacheDirectory = temp.path / "cache with spaces";
  std::string status; options.cacheStatus = [&](std::string s) { status = std::move(s); };
  options.runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
    CHECK_EQ(spec.argv.size(),5u); CHECK_EQ(spec.argv[3],"--cache-dir");
    CHECK_EQ(spec.argv[4],pathToUtf8(*options.cacheDirectory));
    CHECK_EQ(test::read(pathFromUtf8(spec.argv[2])),encoded.value());
    std::ofstream sidecar(pathFromUtf8(spec.argv[2] + ".cache-status")); sidecar << "hit"; sidecar.close();
    ProcessResult r; r.exitCode = 0; r.stdoutText = encoded.value(); return r;
  };
  auto result = extractPruning(input,options);
  CHECK(result.ok()); CHECK_EQ(status,"hit"); CHECK(result.value().disabledReasons.empty());
  options.cacheDirectory.reset();
  options.runner = [&](const ProcessSpec& spec) -> Result<ProcessResult> {
    CHECK_EQ(spec.argv.size(),3u);
    ProcessResult r; r.exitCode = 0; r.stdoutText = encoded.value(); return r;
  };
  CHECK(extractPruning(input,options).ok()); CHECK_EQ(status,"disabled");
}
