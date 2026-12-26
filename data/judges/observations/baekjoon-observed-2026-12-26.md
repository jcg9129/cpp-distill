<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Baekjoon discovery observation, 2026-12-26

Source: facts supplied by the user after submitting `discover-compile-error.cpp`
to Baekjoon (acmicpc.net), problem 1000, on 2026-12-26. This is a summary of
the supplied compile-error notes, not fetched page content or a `--judge-check`
protocol record. No acmicpc.net pages were fetched during this profile addition;
automated clients receive HTTP 403.

- Option label: `C++23`.
- `__VERSION__`: `14.2.0`; `__cplusplus`: `202302L`;
  `__STRICT_ANSI__` undefined, establishing `gnu++23`.
- `_GLIBCXX_RELEASE`: `14`; `__GLIBCXX__`: `20240801` (GCC 14.2.0 release date);
  glibc `2.39`; x86_64 Linux, LP64, `__int128`.
- `__OPTIMIZE__` and `ONLINE_JUDGE` defined; `NDEBUG` undefined.
- No `_FORTIFY_SOURCE` or `__PIE__`: unpatched upstream GCC 14.2.0,
  without distribution hardening defaults.
- No AVX2/AVX-512 observed; no `-march=native` is modelled.
- `__cpp_lib_ranges=202211L`, `__cpp_lib_format=202110L`,
  `__cpp_lib_print=202211L`; Boost present; no AC Library.
- Compile command not visible. `-O2` is **UNVERIFIED** because
  `-O1` through `-O3` define the same observed optimization macro.

The same day's `C++26` option used GCC `14.2.0`, `__cplusplus=202400L`
(GCC 14's C++26 draft value), GNU mode, and the same library, platform,
optimization, hardening and CPU observations. It is deferred because distill's
audited A6 ADL registry ends at C++23, as for QOJ's deferred C++26 option.

Earlier output came from the `C++17` option: `__VERSION__=11.1.0`,
`__GNUC__` version `11.1.0`, `__cplusplus=201703L`, `__STRICT_ANSI__` undefined
(`gnu++17`), `_GLIBCXX_RELEASE=11`, `__GLIBCXX__=20210427` (GCC 11.1.0 release
date), glibc `2.39`, x86_64 Linux, LP64, `__int128`, `__OPTIMIZE__` and
`ONLINE_JUDGE` defined, `NDEBUG` undefined, no `_FORTIFY_SOURCE` or `__PIE__`,
no AVX2/AVX-512 or `-march=native`, no AC Library, Boost present. No ranges,
format or print feature notes were emitted in C++17. This suggests upstream
GCC 11.1.0 built from source on a glibc 2.39 system such as Ubuntu 24.04,
whose packaged gcc-11 is 11.4.0; the deployment OS remains **UNVERIFIED**.
This older option is not used by the profile.

The approximate profile uses `-O2 -DONLINE_JUDGE`, libstdc++ and glibc, with
official docker-library `gcc:14.2.0` pinned to the exact digest already in
`.github/workflows/extensions.yml`. The Debian image's glibc differs from the
judge's `2.39`; it does not identify the judge build. Boost is an external
system-header dependency, as for SPOJ; the model has no installed-library
inventory field. These notes grant no additional macro facts or digest-bound
"user-reported match" status. A real `--judge-check --record` result must use
the existing versioned observation format after CI snapshots are imported.
