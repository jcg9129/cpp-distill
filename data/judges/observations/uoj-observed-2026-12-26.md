<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# UOJ C++ 20 observation, 2026-12-26

User-observed on uoj.ac, option **C++ 20**, custom test (自定义测试).
These are discovery snippets, not digest-bound DPROBE output:

```text
discover-run.cpp (output truncated by UOJ at ~100 chars):
__VERSION__=10.3.0
__GNUC__.__GNUC_MINOR__.__GNUC_PATCHLEVEL__=10.3.0
__cplusplus=201709L
uoj-part2.cpp: S=1 R=10 X=20210408 C=2.31 a=x86_64 o=linux
uoj-part3.cpp: L=8 P=8 i128 O OJ F=2 PIE=2
uoj-part4.cpp: rg=201911L end
```

Reading supplied by the user: strict `-std=c++20` (`__STRICT_ANSI__=1`),
GCC 10.3.0 with its genuine draft `__cplusplus=201709L`, libstdc++ 10,
`__GLIBCXX__=20210408`, glibc 2.31, x86_64 Linux, LP64, `__int128`,
optimized, `ONLINE_JUDGE` defined, `NDEBUG` absent, `_FORTIFY_SOURCE=2`,
`__PIE__=2`. No AVX2/AVX-512 observed, `__cpp_lib_ranges=201911L`,
no `<format>`, AC Library, Boost or testlib reported. No native flags modelled.
The library date matches the GCC release date; it does not prove a distro
revision or an unmodified source tree. Ubuntu-packaged g++-10 is a plausible
acquisition, not an established judge build. Fortify's original source and
exact target tuning remain unverified; no extra definitions are reconstructed.

The official [FAQ](https://uoj.ac/faq), independently fetched with HTTP 200
at **2026-12-26T23:47:05.858336+00:00**, publishes:
“测评环境是 Linux，Ubuntu 20.04，64位系统。” and
“C++的编译器是 g++ 10.3.0”, command
`g++ code.cpp -o code -lm -O2 -DONLINE_JUDGE`, and appending `-std=c++11`
for C++11 with “C++14 / C++17 / C++20 同理”. Thus `-O2` is published,
not inferred from `__OPTIMIZE__`. The profile uses strict `c++20`,
flags `-O2 -DONLINE_JUDGE`, link `-lm`.

Exact page bytes (9026 bytes, SHA256
`d50420a681a80b9ec31a0f15e90bd2d4466611ef1fb667ab23d901bb3bdc8483`)
are archived in `ci/drift/fixtures/uoj/current.html`; fetch metadata is alongside
it. The deployment watch parses only the published environment section; user
observations are not injected into its expected page facts.

The custom-test route truncates output at about 100 characters. A full DPROBE
header alone exceeds that, and the schema minimum is 1024 bytes. More parts do
not solve it. Shipping without full judge-side DPROBE is accepted; the default
60000-byte limits describe CI/protocol budgets, not this endpoint. Never accept
truncation or label these snippets a successful `--judge-check`. Source limits
and an alternative runtime route remain unverified.

GCC 10 L1c coverage will be a singleton, `profile-uoj-gcc10-cpp20`; the A1-only
`uoj-gcc10` scan must not count as another build. The existing independent
lexical audit and exact dialect/target/input gates still apply. A16/A19 remain
closed; A18 conservatively retains constructors for GCC 10 pending exact
compiler evidence. See the dispatch/import checklist in `data/judges/README.md`.
