<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# SPOJ discovery observation, 2026-12-26

Source: facts supplied by the user after running a compilation-error discovery
program on spoj.com. The referenced `./spoj-observed-2026-12-26.txt` was absent
from the supplied worktree; this is a summary of the supplied facts, not a
transcription of the missing log, fetched page content, or a `--judge-check`
protocol record. No SPOJ pages were fetched during this profile addition.

- Option label: `C++23 (gcc 16.2 c++23)`.
- `__VERSION__`: `16.2.0`; `__cplusplus`: `202302L`;
  `__STRICT_ANSI__` undefined, establishing GNU mode despite the label.
- `_GLIBCXX_RELEASE`: `16`; `__GLIBCXX__`: `20260918`; glibc `2.44`.
- x86_64 Linux, LP64, `__int128`.
- `__OPTIMIZE__` and `ONLINE_JUDGE` defined; `NDEBUG` undefined.
- Implicit `_FORTIFY_SOURCE=3` and `__PIE__=2`, consistent with Ubuntu's
  packaged GCC. Ubuntu 26.10 deployment remains **UNVERIFIED**.
- No AVX2/AVX-512 observed; no `-march=native` is modelled.
- Boost present on the default include path; no AC Library.
- Compile command unpublished/not visible. `-O2` is **UNVERIFIED** because
  `-O1` through `-O3` define the same observed optimization macro.
- The user reports HTTP 403 for automated access from this VM. Access from
  GitHub runners is unknown; no page structure or language ID is invented.

The approximate profile uses `-O2 -DONLINE_JUDGE`, libstdc++ and glibc. Boost
is an external system header dependency; the model has no installed-library
inventory field. These notes grant no additional macro facts or digest-bound
"user-reported match" status. A real `--judge-check --record` result must use
the existing versioned observation format after CI snapshots are imported.
