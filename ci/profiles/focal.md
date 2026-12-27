<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Focal acquisition and separate host tools

The shared entry point is `bash ci/profiles/focal.sh smoke|scan|profile|matrix [name]`.
It requires an amd64 Docker host and `out/profile-host-tools.tar.gz`, produced
by `bash ci/profiles/host-tools.sh` or the reusable `profile-host-tools.yml`.
`profile` captures the matrix-validated `uoj-gcc10-cpp20` profile without
asserting a reproduced build. `matrix` tests the exact GCC 10.3 acquisition
with modern-built oracle/CLI binaries, and records applicable dialects and
explicit C++23 refusals. All snapshots, probes and library capture use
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
the exact compiler dependency closure below. Other image/bootstrap packages
remain recorded separately. See also the original
[compiler/image evidence](ubuntu-snapshots.md#focal-gcc-103-acquisition-infrastructure-2026-12-26).

## Focal dependency closure repair (PR #174)

The failing acquisition already enabled `focal`, `focal-updates` and
`focal-security`, with main/universe, isolated sources/lists and
`--allow-downgrades`. It requested only six GCC compiler/development revisions.
The later image retains GCC 10.5 runtimes whose `Depends: gcc-10-base (= ... )`
conflicts with the requested 10.3 base. Allowing downgrades does not select them;
the exact runtime versions must also be requested. Separately, snapshot
`libc6-dev=2.31-0ubuntu9.9` requires exactly `libc6=2.31-0ubuntu9.9` and
`libc-dev-bin=2.31-0ubuntu9.9`. The failing image has libc 2.31-0ubuntu9.17.
Keeping that newer libc makes the snapshot headers uninstallable even after
fixing the GCC runtimes. The many “not going to be installed” diagnostics are
consequences of these version conflicts, not missing release/security pockets.

`focal-packages.json` records all **36** exact versions: the original six,
11 co-versioned GCC runtime packages, and 19 base/compiler dependencies.
`ubuntu.package_versions()` supplies this one plan to installation and drift
availability. Non-focal plans retain their original nine versions. Focal APT
uses empty isolated preferences as well as isolated sources/lists, requests
all 36 versions explicitly with `--allow-downgrades --no-remove`, and verifies
each installed revision with `dpkg-query`. It also requires
`g++-10 -dumpfullversion` to equal `10.3.0`. The acquisition JSON independently
checks the entire locked set (including `:amd64` package names), records it as
`locked_packages` alongside the snapshot timestamp, and retains all installed
image/bootstrap packages in `packages`. No runtime or judge build equivalence
is asserted.

Metadata fetched on 2026-12-26, without Docker or installing any compiler.
Every compressed index below was checked against its pocket's Release SHA256
and byte count. All URLs use the fixed snapshot root
`https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/`.
The Release files are available as
[focal/Release](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal/Release),
[focal-updates/Release](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-updates/Release),
and [focal-security/Release](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-security/Release).

| Packages index (amd64) | Compressed bytes | SHA256 |
| --- | ---: | --- |
| [focal/main/binary-amd64/Packages.xz](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal/main/binary-amd64/Packages.xz) | 970,408 | `7757921ff8feed9c3934a0c9936d441ba4a238bee3ea6c8c1df5cbcd43fc9861` |
| [focal/universe/binary-amd64/Packages.xz](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal/universe/binary-amd64/Packages.xz) | 8,627,544 | `46a746dac789bd9537aca54db1680b9dff51c248153111350382199d7d96b9d1` |
| [focal-updates/main/binary-amd64/Packages.xz](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-updates/main/binary-amd64/Packages.xz) | 2,385,980 | `435cf23db79b803a89047d33bae3c30aa968eeffecad3ff85756cb8124e3296c` |
| [focal-updates/universe/binary-amd64/Packages.xz](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-updates/universe/binary-amd64/Packages.xz) | 1,030,892 | `08f22656b8428b9566ac9a63ef8b3a96f50bac6b3bca3e08c11f73e952dbc86c` |
| [focal-security/main/binary-amd64/Packages.xz](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-security/main/binary-amd64/Packages.xz) | 2,007,176 | `b639ab0b60748864494daaee522a1a4427d7ef73dd93bdebfec0d4a015364a5f` |
| [focal-security/universe/binary-amd64/Packages.xz](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-security/universe/binary-amd64/Packages.xz) | 805,024 | `ea1ade45ba2f669564e6c543d4b7798a75d2bbee242561412c5ce4af234fe4bd` |

Every selected record's version, filename, size, SHA256 and dependency fields
are preserved in the JSON lock and checked by offline tests. In the table,
`M` means `focal-updates/main/binary-amd64/Packages.xz`, `U` means
`focal-updates/universe/binary-amd64/Packages.xz`, and `R` means
`focal/main/binary-amd64/Packages.xz`. The full `.deb` filenames are relative
to `https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/`. These are Packages
record hashes; the `.deb` payloads were not downloaded during this repair.
APT authenticates signed Release/index metadata and verifies payloads on CI.

| Package | Exact version | Index | Filename | Bytes | Package SHA256 |
| --- | --- | --- | --- | ---: | --- |
| `g++-10` | `10.3.0-1ubuntu1~20.04` | U | `pool/universe/g/gcc-10/g++-10_10.3.0-1ubuntu1~20.04_amd64.deb` | 9,802,528 | `2c0b696353669d30284883527e03e71d7e3690fc6296e0706cde89e273eb84cf` |
| `gcc-10` | `10.3.0-1ubuntu1~20.04` | U | `pool/universe/g/gcc-10/gcc-10_10.3.0-1ubuntu1~20.04_amd64.deb` | 17,498,996 | `45592dc9eb5857b3c611989ee6d92635e72568c8ef7b3e0b1413a554bb8908d7` |
| `cpp-10` | `10.3.0-1ubuntu1~20.04` | U | `pool/universe/g/gcc-10/cpp-10_10.3.0-1ubuntu1~20.04_amd64.deb` | 8,609,576 | `19120dcc1e7c236cdf83b4b742191f1887ed9442aced85afdaf403448fdaf624` |
| `gcc-10-base` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/gcc-10-base_10.3.0-1ubuntu1~20.04_amd64.deb` | 20,172 | `df1d6ae46ff916976d6def5e131ede33419e7131e54b6953aa7e3ddce74ce2f2` |
| `libstdc++-10-dev` | `10.3.0-1ubuntu1~20.04` | U | `pool/universe/g/gcc-10/libstdc++-10-dev_10.3.0-1ubuntu1~20.04_amd64.deb` | 1,759,452 | `755fa92e6390fa4bca74796b52ad738676d2e38a0e497f595d670491d424b69d` |
| `libgcc-10-dev` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libgcc-10-dev_10.3.0-1ubuntu1~20.04_amd64.deb` | 2,341,528 | `57bf54ddd2ad2aa93e826b5f4f1f60d0ac25ec6f4346676fb1ed5087618920b6` |
| `libgcc-s1` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libgcc-s1_10.3.0-1ubuntu1~20.04_amd64.deb` | 41,800 | `32627db91332d367137a5af725fe677c2e44d3bd0b03159948e3782fa20afaa4` |
| `libstdc++6` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libstdc++6_10.3.0-1ubuntu1~20.04_amd64.deb` | 501,172 | `376ade22283228e3bfe8b2571976bda192575a66d0d4bc55190ebe6758d1a5c2` |
| `libgomp1` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libgomp1_10.3.0-1ubuntu1~20.04_amd64.deb` | 101,584 | `126c97f6e43cedf656fccc096f45dfb236ad1ce6ef41b8e0c57df8229b97c8f0` |
| `libitm1` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libitm1_10.3.0-1ubuntu1~20.04_amd64.deb` | 26,196 | `56c32f95e93f058f3b5be132f4c964da3b9024274393124411278ffc9b8a90d6` |
| `libatomic1` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libatomic1_10.3.0-1ubuntu1~20.04_amd64.deb` | 9,284 | `0bb3322122648d45f40d11e7f2d875d39062a18d837bf1b728e4e257b4ed4950` |
| `libasan6` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libasan6_10.3.0-1ubuntu1~20.04_amd64.deb` | 2,062,152 | `b110edd47c1a5167ede68c3465b754fd86a26a9179b838e9aea50e9c350d8dd4` |
| `liblsan0` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/liblsan0_10.3.0-1ubuntu1~20.04_amd64.deb` | 834,692 | `aceb9e647fa6b5b5fdcad131ebe6285f8989e7710a172d6422abcb25b775d489` |
| `libtsan0` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libtsan0_10.3.0-1ubuntu1~20.04_amd64.deb` | 2,008,872 | `725df4093e718fadaacc31987fa5b0b0d9cf28d2de93ab21142f2c01bc28e549` |
| `libubsan1` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libubsan1_10.3.0-1ubuntu1~20.04_amd64.deb` | 784,116 | `77ab8305beff5961319041a254ac37ede49fd79852313d9af77d51136e668c63` |
| `libquadmath0` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libquadmath0_10.3.0-1ubuntu1~20.04_amd64.deb` | 146,072 | `4030dfa92a85d31e958b77365543bc28218a484135942c3c1b2f0ebdd4d97a16` |
| `libcc1-0` | `10.3.0-1ubuntu1~20.04` | M | `pool/main/g/gcc-10/libcc1-0_10.3.0-1ubuntu1~20.04_amd64.deb` | 48,788 | `2ad2a5076a87117c251ab7d76cc3e87169d23c318469245696cdec29d5ec8a03` |
| `libc6` | `2.31-0ubuntu9.9` | M | `pool/main/g/glibc/libc6_2.31-0ubuntu9.9_amd64.deb` | 2,722,476 | `28c00212f617931dec8f7091708319cd448263dfd65b3dd5a647a988c0602fcd` |
| `libc-bin` | `2.31-0ubuntu9.9` | M | `pool/main/g/glibc/libc-bin_2.31-0ubuntu9.9_amd64.deb` | 633,428 | `b7751e6c7797c1254665208423b9acfa9916e6cad0281d8e1fe4f02cfdd25511` |
| `libc6-dev` | `2.31-0ubuntu9.9` | M | `pool/main/g/glibc/libc6-dev_2.31-0ubuntu9.9_amd64.deb` | 2,518,768 | `d895c91e91786ea1f301547cb17a687763b409cdfc29bdc4a57388142b14345c` |
| `libc-dev-bin` | `2.31-0ubuntu9.9` | M | `pool/main/g/glibc/libc-dev-bin_2.31-0ubuntu9.9_amd64.deb` | 71,824 | `3ef71b40f6bbddddc5f4b69c125281a23958923a4b3b642f68d8fa437e948fbd` |
| `linux-libc-dev` | `5.4.0-139.156` | M | `pool/main/l/linux/linux-libc-dev_5.4.0-139.156_amd64.deb` | 1,129,364 | `8aa1674242d10b1c999154482dbda07148fac962329ffcd74bd5aa7b3b1e4f5b` |
| `libcrypt1` | `1:4.4.10-10ubuntu4` | R | `pool/main/libx/libxcrypt/libcrypt1_4.4.10-10ubuntu4_amd64.deb` | 78,204 | `231b4dbbe5865775f118cfa61394f1e16fa7102b6953a327e672499a20876d73` |
| `libcrypt-dev` | `1:4.4.10-10ubuntu4` | R | `pool/main/libx/libxcrypt/libcrypt-dev_4.4.10-10ubuntu4_amd64.deb` | 104,104 | `f0a41d8e8cf379dbbdfc43169f34851ed452b3581e72c6654f2e290caf4e1b20` |
| `libgmp10` | `2:6.2.0+dfsg-4ubuntu0.1` | M | `pool/main/g/gmp/libgmp10_6.2.0+dfsg-4ubuntu0.1_amd64.deb` | 240,684 | `541dc5050b0cecdecbfe155641588ba08da645b61b11fc4bcb045f2f4773da43` |
| `libmpfr6` | `4.0.2-1` | R | `pool/main/m/mpfr4/libmpfr6_4.0.2-1_amd64.deb` | 240,292 | `d098b67c3e1492a1c21a6a0d9befc88344e59a0d0eb6109384f85d8524a608cb` |
| `libisl22` | `0.22.1-1` | R | `pool/main/i/isl/libisl22_0.22.1-1_amd64.deb` | 591,960 | `67cadab06a50a29cde11c1c1d02847afbae6f0465686481c9106577777b88a44` |
| `libmpc3` | `1.1.0-1` | R | `pool/main/m/mpclib3/libmpc3_1.1.0-1_amd64.deb` | 40,784 | `3c3c45aa50ce1ff753107766c6fea35a82c52ad11afcab0abfd0cd0c76730f87` |
| `zlib1g` | `1:1.2.11.dfsg-2ubuntu1.5` | M | `pool/main/z/zlib/zlib1g_1.2.11.dfsg-2ubuntu1.5_amd64.deb` | 54,164 | `bf67018f5303466eb468680b637a5d3f3bb17b9d44decf3d82d40b35babcd3e0` |
| `libzstd1` | `1.4.4+dfsg-3ubuntu0.1` | M | `pool/main/libz/libzstd/libzstd1_1.4.4+dfsg-3ubuntu0.1_amd64.deb` | 236,912 | `7a4422dadb90510dc90765c308d65e61a3e244ceb3886394335e48cff7559e69` |
| `binutils` | `2.34-6ubuntu1.4` | M | `pool/main/b/binutils/binutils_2.34-6ubuntu1.4_amd64.deb` | 3,380 | `f218f1bd3099d430f865c33262f7cfcdad96fb73fa0c6c21a553f7de97d2166c` |
| `binutils-common` | `2.34-6ubuntu1.4` | M | `pool/main/b/binutils/binutils-common_2.34-6ubuntu1.4_amd64.deb` | 206,856 | `cfa0073c100035206eb645d2945f10355805ffaa29556ab03c758e413e41819d` |
| `binutils-x86-64-linux-gnu` | `2.34-6ubuntu1.4` | M | `pool/main/b/binutils/binutils-x86-64-linux-gnu_2.34-6ubuntu1.4_amd64.deb` | 1,613,032 | `9a4c00190c598484a1a7e12de07425e034922cf953e61f1828e92d5b39b79a45` |
| `libbinutils` | `2.34-6ubuntu1.4` | M | `pool/main/b/binutils/libbinutils_2.34-6ubuntu1.4_amd64.deb` | 473,956 | `b6a93716af9af853d42c36497fd2201283b2a13fcbfacf6ac5761f5bc7f7596d` |
| `libctf0` | `2.34-6ubuntu1.4` | M | `pool/main/b/binutils/libctf0_2.34-6ubuntu1.4_amd64.deb` | 46,620 | `393ec5dc1d2cf6b6ff533324dcbe4ffcd895f481d39ebcf70e66a5c9330a9d8e` |
| `libctf-nobfd0` | `2.34-6ubuntu1.4` | M | `pool/main/b/binutils/libctf-nobfd0_2.34-6ubuntu1.4_amd64.deb` | 47,172 | `68c46ad92c5a85653e85ec4c6c7bdc30f4b89deb112606944d1a5aa9da5b3f3e` |

The offline regression invokes the real APT solver with these snapshot control
records and a synthetic installed GCC 10.5 / libc 2.31-0ubuntu9.17 state. Both
the old six-package plan and the 17-package GCC-only plan fail; the full plan
selects the exact snapshot versions with zero removals. A separate local
simulation against all six complete downloaded indexes produced the same
result. Neither simulation installs packages or establishes container execution
or host-tool portability; the two branch workflow dispatches below must prove
those. The missing scan uploads were downstream of acquisition failure.

PR #174's validation boundary was acquisition/portable-host-tool smoke in
`matrix.yml`, the A1/A2-only scan in `extensions.yml`, the then-unchanged
complete L1c matrix in `library.yml`, and normal `ci.yml` tooling/unit checks.
Profile capture and UOJ watches were deliberately deferred to activation.

## UOJ activation (PR 3)

UOJ now activates the focal profile partition and its watch. `matrix.yml` builds the
inline/resolver/pipeline oracle executables with the modern manylinux toolset,
static C++ runtimes and binary audits before isolation. Focal supplies only
the tested `/usr/bin/g++-10`, its own headers/runtime and the separate portable
Python. Nonzero token/location/runtime comparisons, differential resolver
checks, applicable pipeline cases, and a shipped-UOJ capability smoke are
required; a compiler-unavailable skip cannot pass. A18 conservatively retains
GCC 10 constructors, independently of the closed A16/A19 gates. Full import
order and artifact paths are in `data/judges/README.md`; no generated baseline
belongs in acquisition code. The old A1-only `uoj-gcc10` row remains excluded
from L1c and contributes only reviewed union/identity evidence.
