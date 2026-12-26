<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Focal acquisition and separate host tools

The shared entry point is `bash ci/profiles/focal.sh smoke|scan|profile [name]`.
It requires an amd64 Docker host and `out/profile-host-tools.tar.gz`, produced
by `bash ci/profiles/host-tools.sh` or the reusable `profile-host-tools.yml`.
`profile` is reserved for a future matrix-validated bundled profile; it does
not assert a reproduced build. All snapshots, probes and library capture use
`/usr/bin/g++-10`, with no native flags or host compiler on its search path.

Host-tool inputs are pinned in `host-tools.json` and
`host-tools-requirements.txt`. Metadata read on 2026-12-26:

- [Quay tag API](https://quay.io/api/v1/repository/pypa/manylinux_2_28_x86_64/tag/?onlyActiveTags=true&limit=1&specificTag=latest)
  returned x86_64 manifest `sha256:277f0f39fe27975b3e40beaab66f459089f574bd0429b84baa319052a9fada8a`
  (last modified 2026-12-26 05:55:53 UTC). This is a single-platform image,
  used only to build host tools on glibc 2.28.
- [python-build-standalone release API](https://api.github.com/repos/astral-sh/python-build-standalone/releases/tags/20261215)
  reports SHA256 `482ab7e324d42b0701f9ae88a8a86e9591b84a9a89d69e91d760796474609aad`
  for [CPython 3.12.16 install-only stripped, x86_64 Linux](https://github.com/astral-sh/python-build-standalone/releases/download/20261215/cpython-3.12.16%2B20261215-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz).
- [CMake 3.31.6](https://pypi.org/pypi/cmake/3.31.6/json) and
  [Ninja 1.13.0](https://pypi.org/pypi/ninja/1.13.0/json) release APIs supply the
  wheel hashes in the requirements file. Installation requires hashes and wheels.

The modern manylinux GCC toolset builds only the LLVM-free diagnostic with
`-static-libstdc++ -static-libgcc` scoped through that build's linker flags.
The existing binary audit rejects unexpected shared dependencies and glibc
requirements above 2.28. A separate ELF audit checks portable Python and its
extensions for missing bundled dependencies, shared C++ runtimes and glibc
requirements above 2.28. The locked archive was downloaded/hash-checked and
all 73 ELF files inspected during implementation: maximum glibc requirement
2.17. Focal must supply the audited OS libraries, including `libcrypt.so.1`;
the container smoke imports its Python consumer. Both reports travel in the tools archive.

Only this diagnostic and the hashed standalone Python are mounted read-only
at `/opt/distill-host-tools` in focal. CMake, Ninja, the modern compiler and
its development headers stay in the build container. Capture clears compiler,
include, library and Python injection variables. It never sets
`LD_LIBRARY_PATH` to run host tools. Focal supplies all compiler and library
headers. The smoke executes Python module imports, diagnostic CLI tests,
GCC 10.3 identity/draft-value checks and a compiled C++20 program in focal,
and rejects a compiler search mentioning the host prefix.

The image's APT sources bootstrap only CA certificates. Compiler installation
then uses isolated lists/sources for the signed, locked Ubuntu snapshot with
exact six-package revisions; runtime patches remain approximate. See
[package/index/image evidence](ubuntu-snapshots.md#focal-gcc-103-acquisition-infrastructure-2026-12-26).

Before merging, dispatch on the branch:

- `matrix.yml`, no inputs: new amd64 focal acquisition/portable-host-tool smoke
  alongside the existing platform matrix. The harness has explicit unsupported
  C++23/GNU C++23 results for GCC 10.3 and extra C++2a/GNU C++2a alias checks;
  real GCC10 oracle/dialect legs activate with the profile in PR 3.
- `extensions.yml`, no inputs: focal `uoj-gcc10` is A1/A2 only and passes
  `--no-library`. It emits inventories and mandatory identity reports, with no
  `*-library.json`. Other rows retain their existing commands and behavior.
- `library.yml`, no inputs: the required L1c build set and committed baseline
  must remain unchanged. Review artifacts without importing A1/L1c data here.
- Normal `ci.yml`: Python tooling and existing unit/resolver tests.

`profiles.yml` still accepts only existing full profile names (`profiles=all`
is unchanged). Its focal partition and host-tools job remain empty until PR 3.
No UOJ watch exists yet, so UOJ drift reproduction/availability dispatch is
also deferred to activation. Acquisition smoke is available now without a
placeholder profile. Container execution and tool portability must be proven
by branch CI; metadata and fixture tests alone do not establish that result.
