// SPDX-License-Identifier: GPL-3.0-or-later
#include "clang/cache_worker.h"
#include "core/path.h"
#include <exception>
#include <iostream>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
namespace {
int fail(const std::string& message) {
  std::cerr << "pruning worker: " << message << '\n';
  return 1;
}
int run(const std::vector<std::string>& args) try {
  if (args.size() < 3 || args[1] != "--internal-prune") return fail("expected --internal-prune <input> [--cache-dir <dir>] [--timings <file>]");
  std::optional<std::filesystem::path> directory, timings;
  std::size_t next = 3;
  if (next + 1 < args.size() && args[next] == "--cache-dir") { directory = distill::pathFromUtf8(args[next+1]); next += 2; }
  if (next + 1 < args.size() && args[next] == "--timings") { timings = distill::pathFromUtf8(args[next+1]); next += 2; }
  if (next != args.size()) return fail("invalid worker arguments");
  auto result = distill::runPruningWorker(distill::pathFromUtf8(args[2]),directory,true,timings);
  return result.ok() ? 0 : fail(result.error().message);
} catch (const distill::Error& e) { return fail(e.message); }
catch (const std::exception& e) { return fail(e.what()); }
catch (...) { return fail("unknown exception"); }
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  _setmode(_fileno(stdout),_O_BINARY); _setmode(_fileno(stderr),_O_BINARY);
  std::vector<std::string> args;
  for (int i = 0; i < argc; ++i) args.push_back(distill::pathToUtf8(std::filesystem::path(argv[i])));
  return run(args);
}
#else
int main(int argc, char** argv) { return run({argv,argv+argc}); }
#endif
