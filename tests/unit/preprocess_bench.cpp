// SPDX-License-Identifier: GPL-3.0-or-later
// Optional timing tool, deliberately not registered with CTest.
#include "preprocess_reference.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

int main(int argc, char** argv) {
  if (argc != 2) { std::cerr << "usage: distill_preprocess_bench output.E\n"; return 1; }
  std::ifstream input(argv[1], std::ios::binary);
  if (!input) { std::cerr << "cannot open input\n"; return 1; }
  const std::string text{std::istreambuf_iterator<char>(input), {}};
  auto different = text;
  // Distinct buffers and a harmless whitespace change avoid measuring a
  // pointer/byte-equality shortcut. -E output ends in a newline.
  different += ' ';
  const distill::FileMapper map = [](std::string_view name) { return std::string(name); };
  std::cout << text.size() << " bytes, " << std::count(text.begin(), text.end(), '\n') << " lines\n";
  auto measure = [&](const char* name, auto compare) {
    std::vector<double> samples;
    for (int i = 0; i < 6; ++i) {
      const auto start = std::chrono::steady_clock::now();
      const auto result = compare();
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      if (!result.ok() || !result.value()) throw std::runtime_error(result.ok() ? "comparison returned false" : result.error().message);
      if (i) samples.push_back(ms); // One warmup, median of five.
    }
    std::sort(samples.begin(), samples.end());
    std::cout << name << ": " << samples[samples.size() / 2] << " ms\n";
  };
  measure("owning marked", [&] { return distill::testing::comparePreprocessedReference(text, different, map); });
  measure("marked", [&] { return distill::comparePreprocessed(text, different, map); });
  measure("owning unmarked", [&] { return distill::testing::compareUnmarkedPreprocessedReference(text, different); });
  measure("unmarked", [&] { return distill::compareUnmarkedPreprocessed(text, different); });
}
