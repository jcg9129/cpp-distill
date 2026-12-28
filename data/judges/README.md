<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Judge profiles

`<name>.toml` uses the strict flat TOML subset in `src/core/README.md`. `name`
uses `[a-z0-9-]`, has shape `<judge>-gcc<major>-<cppNN|gnuppNN>[-<variant>]`,
and matches its filename. Judge and variant segments are nonempty lowercase
letters/digits separated by hyphens; the major is positive. `c++23` becomes
`cpp23`, and `gnu++23` becomes `gnupp23`. A variant suffix distinguishes options
that would otherwise collide. Full names pin a compiler option and never change
meaning. The shipped names are `codeforces-gcc14-cpp23` and
`atcoder-gcc15-gnupp23`, with optional `alias = "codeforces"` and
`alias = "atcoder"`, respectively. The optional `alias` key accepts either a
single string or a nonempty string array, for example `alias = ["qoj", "ucup"]`.
Every alias must match `[a-z0-9-]+`; duplicates within a profile are rejected.
Omit the key for no aliases. Arrays preserve declaration order, and all aliases
individually follow the namespace, collision and shadowing rules below. An alias
equal to its own profile name is allowed and claims that identifier once.
Aliases track the newest supported GCC option. D6c adds `cses-gcc13-cpp23` (alias `cses`),
`qoj-gcc15-cpp23` (aliases `qoj`, `ucup`), `kattis-gcc15-gnupp23` (alias `kattis`),
`yukicoder-gcc16-cpp23` (alias `yukicoder`), `yukicoder-gcc16-gnupp23`
(no alias), `library-checker-gcc15-cpp23` (alias `library-checker`),
`timus-gcc13-cpp23` (alias `timus`), `spoj-gcc16-gnupp23` (alias `spoj`) and
`baekjoon-gcc14-gnupp23` (aliases `baekjoon`, `boj`) and
`uoj-gcc10-cpp20` (alias `uoj`).
Universal Cup (https://contest.ucup.ac/) runs QOJ 4.5.52 (footer checked
2026-12-26). Its operator's [QOJ environment post](https://contest.ucup.ac/blog/221)
redirects to `/blog/qingyu/blog/221` and matches https://qoj.ac/blog/221:
GCC 15.2.0 with the same C++ standard options and compile flags. Thus `ucup`
selects the same approximate QOJ profile; the existing snapshot caveats apply.
The evidence watch reuses the QOJ extractor for this identical article format.

QOJ's published C++26 option is deferred:
the audited A6 ADL name registry ends at C++23 and disables pruning for C++26.
The profile schema, dialect model and standard header/macro inventories accept
C++26; GCC 15.2's `__cplusplus = 202400L` already matches the dialect model.
Future alias moves belong in release notes. Required fields are
`name`, `description`, `compiler = { family = "gcc", version = "major.minor[.patch]" }`,
`triple`, `std`, `flags`, `libraries`, `check`, `updated` and nonempty HTTP(S)
`sources`. Optional fields are `link`, `inert`, `build`, `snapshot_compiler`,
`predefined`, `link_audit`, `alias`, `probe_source_bytes`, `probe_output_bytes`.
`defines`, `library` and `allowed` are obsolete and rejected.

Selectors without a separator or `.toml` suffix resolve a full name or alias
across bundled and user profiles. The user directory follows `XDG_CONFIG_HOME`
(absolute paths only), `HOME/.config` or Windows `APPDATA`, under `distill/judges`.
All user TOML files are validated in sorted filename order. Invalid files and
colliding user identifiers are errors, including for `--judge list`. Two user
aliases cannot coincide, nor can a user's name equal another user's alias.
A user name (the TOML filename stem) or alias overrides the identical bundled
identifier and emits a warning on every catalog-based run. Shadowing is per
identifier: overriding an alias leaves the bundled full name available unless
that identifier is also overridden. The list includes each bundled and user
profile, including shadowed entries, distinguished by origin. `--judge list`
shows all aliases comma-separated in declaration order in its alias column
(`-` if absent). Explicit TOML
paths load directly, without consulting the catalog.

Every profile selection prints `judge: <selector> -> <resolved name>` to stderr.
The report includes that line plus `judge selector`, `judge resolved name`,
`judge origin` (`bundled` or `user` with absolute TOML path), and `judge digest`.
The digest is lowercase SHA-256 of this byte sequence, in order:

1. The ASCII bytes `distill-profile-v1` followed by LF.
2. A frame containing the original TOML bytes.
3. If `predefined` is present, a frame containing its UTF-8 filename, then a
   frame containing the original snapshot bytes.
4. If `link_audit` is present, a frame containing its UTF-8 filename, then a
   frame containing its original audit bytes.

A frame is the ASCII decimal byte length (no leading zeroes), a colon, then
exactly those bytes; no separator or terminator follows a frame. Preserve BOM,
comments, whitespace and line endings. Hash the same bytes that were parsed,
without rereading files. The TOML's location and selector are excluded, so
moving a profile or selecting its alias preserves the digest. `predefined` and `link_audit` are
the schema's explicit data-file references. Embedded compiler registries, native
models, allow-lists and extension inventories belong to the distill version,
not this profile content digest. No snapshot is regenerated to obtain a digest.
The renamed shipped snapshots have no profile-name header; their contents are
unchanged from the CI artifacts cited below.

`flags` is an ordered argv, including `-D` and `-U` in place. It shares the
§4.1 command classifier and rejected options; response files, forced includes,
specs, plugins and forwarded preprocessor/linker/assembler options are forbidden.
`-std=` belongs only in `std`. Unmodelled options must be explicitly documented
in `inert`; this never excuses a rejected option. `link` contains linker-only
options, excluded from snapshots. `libraries` selects separate A1 sets: a macro
is protected only when absent from every selected set. A missing/empty selected
inventory grants no protection. Without a selection, the union of all sets applies.

`link_audit = "<profile>-link.txt"` optionally certifies profile `-l` libraries
for pruning. Generate it only with the acquired judge compiler:

```sh
python3 ci/profiles/link_audit.py data/judges/<profile>.toml --cxx /path/to/judge/g++
```

The deterministic LF file lists library basenames and SHA-256 hashes, followed
by sorted non-reserved undefined/weak symbol binds. Every library line must
match a `-l<name>` in `link`; other libraries still block pruning. Binds retain
qualified function overload families or unmangled global variables, and protect
their names from shortening. See design §4.1 for the reservation rules and
soundness assumptions. The per-profile MSYS2 job uploads the Codeforces audit
with its snapshots; reproduction drift compares audit bytes where shipped.
`codeforces-gcc14-cpp23-link.txt` was imported on 2026-12-28 from the
`library-snapshot-codeforces-gcc14-cpp23` artifact of L1c run 52287215030
(MSYS2 GCC 14.2 `libstdc++exp.a`, sha256 `fdcbf9a1…`), together with the
refreshed probe expectations whose profile digest includes the audit. Its binds
are 25 C library functions, `handle_contract_violation` and global
`operator new`/`operator delete`; reviewed, no data or std-specialization binds.
Codeforces still has an approximate MSYS2 compiler identity; auditing its
snapshot compiler does not establish an exact judge package revision.

`build` has exactly one key: `package` (exact package and revision) or `recipe`
(the published source/configure recipe URL). Reproduction relies on amended A4,
not version/triple similarity. `snapshot_compiler` accepts those one-key forms
and snapshot-only `image`, `homebrew` and `winlibs` forms, and names the compiler used for an approximate
snapshot when the judge build is unknown or differs. Package values require `name=version` (including the
exact distribution revision and a distribution prefix where applicable); recipe values require an HTTP(S) URL.
Ubuntu packages use `ubuntu-YY.MM:name=version-revision`, for example
`ubuntu-24.04:g++-13=13.3.0-6ubuntu2~24.04.1`. The release, package name, upstream
version and nonempty Debian revision are required; an optional numeric epoch
precedes the upstream version. Both the C++ schema and `ci/profiles/provenance.py`
reject missing revisions, malformed releases, whitespace and wildcard versions.
Image values must match
`docker\.io/[a-z0-9]+([._-][a-z0-9]+)*(/[a-z0-9]+([._-][a-z0-9]+)*)+@sha256:[0-9a-f]{64}`
in full: explicit Docker Hub registry, at least namespace/repository, no tag,
and a lowercase 64-hex manifest or index digest. Both schema implementations
reject mutable tags, abbreviated/uppercase digests, whitespace and mixed keys.
`image` is forbidden in `build`: an image chosen for snapshot acquisition does
not establish the judge's build identity. For Kattis, for example:

```toml
snapshot_compiler = { image = "docker.io/kattis/judge-cpp@sha256:453998e7fefcf47fb86c094be4718f2986c0af3e7a079c7bd5696a60929d514d" }
```

For Codeforces, omit `build` and use:

```toml
# Judge publishes only "GNU G++23 14.2 (64 bit, msys2)"; package revision unknown.
snapshot_compiler = { package = "msys2:mingw-w64-x86_64-gcc=14.2.0-3" }
```

Homebrew values must match
`homebrew:gcc=[1-9][0-9]*\.[0-9]+\.[0-9]+@sha256:[0-9a-f]{64}` in full.
Only the core `gcc` formula, a three-component release (positive major), and a
lowercase 64-hex **bottle blob** digest are accepted; tags, formula revisions in
the version, whitespace and mixed keys are rejected by both validators. The blob
pins the formula revision, bottle rebuild and architecture; the research notes
record those separately. `homebrew` is forbidden in `build`, like `image`, and
its snapshots record `reproduced: no`. For yukicoder:

```toml
snapshot_compiler = { homebrew = "homebrew:gcc=16.2.0@sha256:6504ecae947061ffe79c9dea2f635791bf54b148d1063ec857873eac2a67d922" }
```

WinLibs values must fully match
`winlibs:[A-Za-z0-9][A-Za-z0-9._+-]*/[A-Za-z0-9][A-Za-z0-9._+-]*\.(zip|7z)@sha256:[0-9a-f]{64}`.
The two components are a release tag and asset basename in the fixed official
`brechtsanders/winlibs_mingw` GitHub repository; the digest pins the archive
**blob**. This scoped form avoids arbitrary URLs and ambiguous repository
identities while permitting either published archive format. Both validators
reject missing/uppercase/short digests, paths, whitespace and mixed keys.
`winlibs` is forbidden in `build` and its snapshots record `reproduced: no`:
the archive is snapshot provenance only. The installer supports only the
audited Timus zip below and fails on any other identity, without substitution.

A profile is approximate if it has no build,
its snapshot is not from that build, or the compiler release lacks a complete
special-builtin registry. Approximate snapshots contribute only the commented
regex allow-list in `approximate-allowlist.txt`; other reserved facts remain
unknown. Explicit command operations remain established facts. Absent non-reserved
names are undefined under A5. Only reproduced profiles have A4's exhaustive
negative facts. Startup-header facts never acquire compiler-builtin provenance.
The allow-list includes `__has_include`: a positive special-builtin probe makes
it defined with an unknown definition; invoking it remains unknown.

`Profile::initialState(name)` returns undefined, known definition (including
function signature/replacement), defined with unknown definition, or unknown,
with provenance. `activeSpecialBuiltin()` identifies an active binding, so
`defined(__has_include)` can resolve while an invocation remains blocked.
`-U__has_include` removes it; `-D__has_include(x)=0` supplies an ordinary macro.
A3 checks the effective states, so a final `-U` cancels a prior definition.

GCC 10.3 has an upstream [15-name special-builtin audit](../builtins/README.md),
independent of judge profiles. For `std = "c++20"` or `"gnu++20"`, its snapshot
must contain the actual `__cplusplus = 201709L`, while the profile's nominal
edition stays C++20. `202002L` and `201703L` are rejected for that mode; strict
and GNU modes must also agree with `__STRICT_ANSI__`. The UOJ profile selects
this mode; its snapshot/expectation pair must come from CI (see the activation
checklist below). Other GCC 10 minors and GCC 11/12 remain unregistered, and
the GCC 13–16 approximate identity/integer-constant audits remain unchanged.

## Snapshot format version 1

UTF-8, LF (CRLF accepted), one record per line. No arbitrary comment/directive
lines are accepted. The optional SPDX line is exactly the one below. Header
keys are required exactly once, except `snapshot-compiler`, required only when
the profile declares `snapshot_compiler`, and `flag`, repeated once per ordered argv
argument (zero repetitions for empty flags). Header values are nonempty strings;
`compiler-version` is the complete `--version` output with newlines spelled
`\n`. `gcc-version` is `-dumpfullversion -dumpversion`, `dumpmachine` the actual
`-dumpmachine`. The profile and compiler triples may differ only in the vendor
field (including omitted GNU Linux vendors); both spellings are recorded.

```text
# SPDX-License-Identifier: GPL-3.0-or-later
# distill-snapshot: 1
# compiler-path: /workspace/gcc/bin/g++
# compiler-version: g++ (GCC) 15.2.0\nCopyright ...
# gcc-version: 15.2.0
# dumpmachine: x86_64-pc-linux-gnu
# profile-triple: x86_64-linux-gnu
# build: recipe=https://example.org/install.toml
# reproduced: yes
# std: gnu++23
# builtin-registry: gcc-15.2
# native-model: none
# flag: -O2
# flag: -DONLINE_JUDGE
# end-header
#define __GNUC__ 15
# startup-header stdc-predef.h #define __STDC_IEC_559__ 1
# command-operation #define ONLINE_JUDGE 1
# state __has_include defined-unknown special-builtin
# probe __has_include defined
```

The fragment illustrates record syntax, not a complete valid snapshot. All
registered names need probes and corresponding facts. `build` is
`package=<value>`, `recipe=<url>` or `none`. When present, `snapshot-compiler`
must exactly match the profile's `snapshot_compiler` identity as `package=<value>`,
`recipe=<url>`, `image=<digest-pinned-reference>`, `homebrew=<bottle-identity>`
or `winlibs=<archive-identity>`.
An approximate Codeforces snapshot has these header lines:

```text
# build: none
# snapshot-compiler: package=msys2:mingw-w64-x86_64-gcc=14.2.0-3
# reproduced: no
```

`reproduced` is `yes` or `no`; `yes` without profile `build` is an error, as is
`yes` with a different `snapshot_compiler`. An existing profile `build` alone
never affirms reproduction; only the CI job using that package/recipe may pass
`--reproduced-build`.

`builtin-registry` is the compiler's `gcc-M.m` key or `none` if unsupported.
`native-model` is `gcc-M.m-x86` when a supported host-dependent option is present,
otherwise `none`. The loader cross-checks the exact profile std/flags/version,
triple compatibility, registry, native coverage, command operations and probe
results. Missing, duplicate, contradictory or unknown records are errors.

Ordinary `#define NAME...` records have compiler-builtin provenance. Known
startup, command and native definitions use respectively
`# startup-header stdc-predef.h #define ...`,
`# command-operation #define ...`, and `# native-model #define ...`.
Definitions preserve function parameters, variadics and replacement text.
Other states use `# state NAME STATE ORIGIN`, where STATE is `undefined`,
`defined-unknown` or `unknown`. ORIGIN is `special-builtin`, `command-operation`
or `native-model` (command operations can only record undefined in this form).
`# probe NAME defined|undefined` records every registry probe. A known ordinary
definition takes precedence over a positive special probe. Negative probes
require an undefined fact. There is exactly one fact per name; probes are separate.
No host-dependent option means no native records or join.

Generate with Python 3.11+:

```sh
python3 ci/profiles/snapshot.py data/judges/atcoder-gcc15-gnupp23.toml --compiler /path/to/g++
# In the CI job that actually built the recipe, additionally affirm its identity:
python3 ci/profiles/snapshot.py data/judges/atcoder-gcc15-gnupp23.toml --compiler /workspace/gcc/bin/g++ \
  --reproduced-build 'recipe=https://img.atcoder.jp/file/language-update/2025-10/017-23_gcc_14-2-0.toml'
```

The exact effective command is `-x c++ -std=<std> <flags>`. A separate `-dD -E`
run detects startup headers from line markers (not `-H`); only `stdc-predef.h`
is accepted. Its definitions are marked as header facts. All special registry
names are probed with `#ifdef` under that same argv. The x86 native model cites
GCC's target, common frontend and native-driver source for each audited release.
Names audited as depending only on ABI options or nothing, listed in the model
file header, are outside the model and keep their ordinary snapshot state.
Audit revision 2 (2026-12-28) also excludes facts proved fixed under A21's
x86-64 baseline assumption, including scalar atomics, SSE/SSE2, extended-float
availability and the two 64-byte interference constants. The model headers
record per-version source lines; the complete disposition is in
[`native-baseline-audit.md`](../../docs/reviews/2026-12-28-native-baseline-audit.md).
Older authentic snapshots retain unknown native records for retired names
until exact-toolchain CI recapture. The loader accepts only these unknown
records from the audited compatibility inventory; it reconstructs no definitions
and rejects stronger out-of-model native records. The row/wire formats and
profile digests do not change; native audit data belongs to the distill release.
For native flags, the compiler's option diagnostic supplies every CPU spelling;
each ABI-compatible `-march`/`-mtune` combination replaces native **in place**,
retaining later options and macro operations. Any variation outside the model
fails with the names. The sweep never supplies a state: every model name is
recorded as unknown, because `-march=native` takes ISA bits (`-mshstk`, `-mrtm`,
…) and cache parameters from CPUID, beyond any named preset. Only a model name
fixed by a command `-D`/`-U` is joined (absent everywhere → undefined; identical
definition → known; always present but differing → defined-unknown; otherwise →
unknown). With only `-mtune=native`, only `tune` names may vary.
The source audit bounds the dependency inventory; named-CPU sweeps are regression
checks, not a claim that named CPU presets exhaust physical feature masks.
The initial implementation supports the shipped x86_64 ABI for native profiles;
other host-dependent targets are rejected rather than sampled on this host.

## Research and CI

The previous ten bundled profiles ship a snapshot and
`<name>-probe-expected.txt`. Codeforces, CSES, QOJ, Kattis, both yukicoder
dialects, Library Checker, SPOJ and Timus are approximate; AtCoder has a reproduced
build. The per-judge provenance and caveats below are the maintainer record
for the user README's profile table. A snapshot compiler's package, container,
bottle or archive identity does not by itself identify the deployed judge build.
The initial branch-capture status is historical; adding or replacing artifacts
still requires the branch CI review described under **Adding a profile** below.

Baekjoon (`baekjoon-gcc14-gnupp23`, aliases `baekjoon`, `boj`, reviewed
2026-12-26) adds an eleventh profile, **approximate**, with its first CI capture
pending. The user submitted `discover-compile-error.cpp` to problem 1000 with
the **C++23** option: GCC 14.2.0, `__cplusplus=202302L`, GNU mode,
libstdc++ 14 (`__GLIBCXX__=20240801`), glibc 2.39, x86_64 Linux, LP64,
`__int128`, `__OPTIMIZE__` and `ONLINE_JUDGE` defined, `NDEBUG` undefined.
No `_FORTIFY_SOURCE` or `__PIE__` was present: the observed compiler is
unpatched upstream GCC, without distribution hardening defaults. No AVX2 or
AVX-512 was observed; no `-march=native` is modelled. Ranges, format and print
feature values were 202211L, 202110L and 202211L. These observations grant no
additional reserved macro facts. The command is not visible; the profile uses
`-O2 -DONLINE_JUDGE`, with **-O2 UNVERIFIED**, since `-O1` through `-O3` expose
the same optimization macro. No unobserved flags are added.

Snapshot acquisition reuses Library Checker's/Kattis's existing image path
with official docker-library **gcc:14.2.0**, using exactly the index digest
already pinned for `gcc-14` in
[extensions.yml](../../.github/workflows/extensions.yml):
`sha256:b99b86a28812b1e6453a231a947dc43d76fe192788a12f344a9b568bf9f5d24c`.
The TOML records `docker.io/library/gcc@sha256:...` as snapshot provenance,
with **no build identity claim**. The Debian image's glibc differs from the
judge's 2.39. Boost is present on the judge but remains an external system-header
dependency, as for SPOJ; no Boost inventory is invented. AC Library is absent.
Only `libstdc++` and `glibc` are selected. Probe source/output budgets retain
the unverified 60000-byte defaults.

The **C++26** option was also observed with GCC 14.2.0, GNU mode and
`__cplusplus=202400L`. It is deferred, as for QOJ: distill's audited A6 ADL
registry ends at C++23. Full discovery notes are retained in
[observations/baekjoon-observed-2026-12-26.md](observations/baekjoon-observed-2026-12-26.md).
These research notes are not a digest-bound runtime `--judge-check` match.
acmicpc.net returns HTTP 403 to automated clients; no page was fetched. The
`manual_observation` watch makes **no request** and always reports **evidence
unavailable**, retaining the four-week unavailable window and 14-day manual-review
deadline. The excerpt is attributed to the user, and `compile_arguments = []`
records an unseen command, not a judge command without flags. No HTML fixture,
numeric language ID or successful extraction is invented.

Before release, dispatch **profiles.yml** with
`profiles = baekjoon-gcc14-gnupp23`. Review artifact
`snapshot-baekjoon-gcc14-gnupp23` and import
`baekjoon-gcc14-gnupp23-predefined.txt` and
`baekjoon-gcc14-gnupp23-probe-expected.txt` byte for byte into this directory.
The run also emits `baekjoon-gcc14-gnupp23-library.json` (capture evidence,
not a committed baseline) and a regeneration marker. Finalize the TOML before
capture: comments bind the probe digest. No generated files or placeholders
are created locally. Until import, bundled catalog/lookups and their unit/CLI
tests fail on the missing snapshot; the all-profile drift reproduction test
cannot read the shipped pair.

The affected CTest entries are `unit`, `library_macros`,
`library_macros_clang`, `library_macros_differential`, `resolver_clang`,
`resolver_differential` and `cli_options`. The affected Python test is
`ci/drift/test_reproduction.py::ReproductionTests::test_all_shipped_outputs_are_compared_including_timus`.
Keep these checks enabled; import the CI artifacts to satisfy them.

Then dispatch **library.yml** with no inputs. It already calls `profiles: all`
and requires `profile-baekjoon-gcc14-gnupp23` through the derived matrix.
Review `library-generated/library.json` and `library-evidence.json`, and import
only `library.json` byte for byte to `data/library/library.json`. The generation
job's `--check` reports a diff until that complete baseline is imported.
Generated snapshots, probe expectations and the library baseline come only
from CI; none are edited or generated locally.

SPOJ (`spoj-gcc16-gnupp23`, alias `spoj`, reviewed 2026-12-26) adds a tenth
profile, **approximate**, with its CI capture now imported. The user observed
the label **C++23 (gcc 16.2 c++23)** through a compile-error discovery program:
`__VERSION__=16.2.0`, `__cplusplus=202302L`, `__STRICT_ANSI__` undefined.
Thus the profile uses **gnu++23** despite the label. Observed libstdc++ 16
(`__GLIBCXX__=20260918`), glibc 2.44, x86_64 Linux, LP64 and `__int128`;
`ONLINE_JUDGE` and `__OPTIMIZE__` defined, `NDEBUG` undefined; implicit
`_FORTIFY_SOURCE=3` and `__PIE__=2`; no AVX2/AVX-512 observed. These observations
do not grant extra reserved macro facts. The unpublished/not visible compile
command is approximated by `-O2 -DONLINE_JUDGE`: **-O2 is UNVERIFIED**, since
`-O1` through `-O3` expose the same optimization macro. No native flags or
unobserved link flags are added.

Official Ubuntu metadata checked 2026-12-26 establishes
[Stonking Stingray as Ubuntu 26.10](https://api.launchpad.net/1.0/ubuntu/stonking)
([Questing is 25.10](https://api.launchpad.net/1.0/ubuntu/questing)),
[g++-16 16.2.0-3ubuntu1](https://packages.ubuntu.com/stonking/g++-16), and
[libc6 2.44-1ubuntu2](https://packages.ubuntu.com/stonking/libc6).
The [Launchpad published-source API](https://api.launchpad.net/1.0/ubuntu/+archive/primary?ws.op=getPublishedSources&source_name=gcc-16&exact_match=true&status=Published)
agrees. The snapshot compiler is
`ubuntu-26.10:g++-16=16.2.0-3ubuntu1`, installed in the digest-pinned official
26.10 container by the existing QOJ package mechanism. All nine GCC packages
were found at `20261226T000000Z`; see
[recorded index evidence](../../ci/profiles/ubuntu-snapshots.md).
**UNVERIFIED**: the judge actually uses Ubuntu 26.10 or this package build;
matching glibc/compiler versions and hardening macros do not establish identity.
No `build` is claimed. The exact judge build and Boost version are unknown.

Boost is on SPOJ's default include path; AC Library is absent. `libraries`
selects A1 extension inventories, not installed packages or include paths.
As with AtCoder/yukicoder and Library Checker's external AC Library, Boost
remains an external system-header dependency; no schema field or invented
Boost inventory is added. Only `libstdc++` and `glibc` are selected. Probe
budgets retain the 60000-byte defaults because limits/custom-test protocol
availability are unverified. A compile-error discovery log is not a runtime
`--judge-check` match.

The supplied observation summary is retained in
[observations/spoj-observed-2026-12-26.md](observations/spoj-observed-2026-12-26.md).
The referenced original `.txt` was absent from the supplied worktree, so it
could not be copied. Research notes use Markdown, outside the embedded
digest-bound `.txt` observation protocol described below; no match is fabricated.
SPOJ pages reportedly return 403 here; none were fetched for this addition.
Whether GitHub runners can reach a language page is unknown. The watch uses
`manual_observation`, which performs no fetch and always reports **evidence
unavailable**. No official page HTML, full command, numeric language ID or
successful extraction is invented. This extends the evidence runner's existing
unavailable result path for observation-only sources, retaining its four-week
manual-review window and 14-day deadline. Replace it with a real extractor
only after obtaining authentic page evidence and fixtures.

Before release, dispatch **profiles.yml** with
`profiles = spoj-gcc16-gnupp23`. Review artifact
`snapshot-spoj-gcc16-gnupp23` and import
`spoj-gcc16-gnupp23-predefined.txt` and `spoj-gcc16-gnupp23-probe-expected.txt`
byte for byte into this directory. The same run produces
`spoj-gcc16-gnupp23-library.json` (capture evidence, not a committed baseline)
and a regeneration marker. No generated files or placeholders are created
locally. Until import, bundled catalog/lookups and their unit/CLI tests fail
with the missing snapshot, and the all-profile drift reproduction test cannot
read the shipped pair. Finalize the TOML before capture: its comments bind the
probe digest too.

L1c automatically requires `profile-spoj-gcc16-gnupp23` through the profiles
matrix; `.github/workflows/library.yml` already calls `profiles: all` and the
merger requires every profile build. Dispatch **library.yml** with no inputs,
review `library-generated/library.json` and `library-evidence.json`, and import
only `library.json` byte for byte to `data/library/library.json`. Do not edit
that baseline locally. The generation job's `--check` should report a diff
until the new complete baseline is imported.

Codeforces publishes its [command and compiler label](https://codeforces.com/blog/entry/133046?mobile=false),
"GNU G++23 14.2 (64 bit, msys2)", but no MSYS2 package revision. PBOX's
bundle revision and a matching MSYS2 source tree do not establish the judge's
package identity. The profile therefore omits `build` and is **approximate**.
Its `snapshot_compiler` is the available GCC `14.2.0-3` MSYS2 package.
The shipped `codeforces-gcc14-cpp23-predefined.txt` comes byte for byte from
[`profiles.yml` run 43771140647](https://github.com/jcg9129/cpp-distill/actions/runs/43771140647).

`ci/profiles/matrix.py` selects `build` when present, otherwise
`snapshot_compiler`. The Windows installer derives the exact GCC filename from
that identity. `ci/profiles/mingw-packages.txt` pins the available 16-package
runtime dependency closure, not a claimed judge manifest. On 2026-11-15 all
listed files were downloaded from the [MSYS2 repository](https://repo.msys2.org/mingw/mingw64/)
and their `.PKGINFO` records inspected. This includes GCC and gcc-libs
`14.2.0-3`; `14.2.0-1` is unavailable. Some historical dependencies have also
been removed, so the lock uses available revisions satisfying the package's
requirements. This is another reason these artifacts cannot establish the
judge's build.

`ci/profiles/mingw.py` checks every exact filename against the live listing,
downloads it, verifies `.PKGINFO` name/version, and resolves all transitive
`depend` records against the locked packages and their `provides` aliases.
Version constraints include package revisions when specified; version bounds
use MSYS2's `vercmp`. Missing files, missing or ambiguous dependencies, version
mismatches and unused lock entries fail clearly before installation. Update the
lock by inspecting the compiler's `.PKGINFO` and recursively selecting available
files for its dependencies; never substitute a missing revision silently.
CI installs the validated closure in one `pacman -U` transaction, with no
rolling-package fallback, and verifies every installed revision. The Codeforces
snapshot records `snapshot-compiler` and `reproduced: no`; only an actual `build`
identity is passed as `--reproduced-build`.

AtCoder's [published install script](https://img.atcoder.jp/file/language-update/2025-10/017-23_gcc_14-2-0.toml)
now uses GCC **15.2.0**, despite its older URL name. Source URL:
`http://ftp.tsukuba.wide.ad.jp/software/gcc/releases/gcc-15.2.0/gcc-15.2.0.tar.gz`.
The compiler stanza is reproduced in `ci/profiles/atcoder-recipe.sh`, using
`../configure CC=gcc CXX=g++ --prefix=<workspace>/out/atcoder-gcc
--enable-languages=c++ --disable-bootstrap --disable-multilib
--disable-libsanitizer --disable-checking --disable-nls --disable-gcov
--disable-libada --disable-libgm2`. CI uses ubuntu-24.04, `make -j$(nproc)`,
a 240-minute limit, and a SHA-pinned actions/cache keyed by recipe hashes. A
hash check rejects upstream recipe drift. The reproduced build printed
`x86_64-pc-linux-gnu` for `-dumpmachine` in
[`profiles.yml` run 43768705680](https://github.com/jcg9129/cpp-distill/actions/runs/43768705680);
its `atcoder-gcc15-gnupp23-predefined.txt` is shipped byte for byte. This confirms the
reproduced compiler's triple; the profile retains its other UNVERIFIED notes.
The profile keeps the published preprocessing options in order, including modules,
OpenMP, pthread, optimization and native tuning. AtCoder's `-I<install>/include`
exposes ACL, Boost, etc. as judge system headers outside the standard-header list.

CSES's [official how-to](https://cses.fi/howto), reread 2026-11-17, lists
`g++ 13.3.0`, C++23 with `-std=c++23 -O2 -Wall`, and a source limit of 128 kB.
It publishes no full command, link options, macros, output limit, OS or package
revision. The profile therefore has **no `build`** and remains **approximate**.
UNVERIFIED: Ubuntu 24.04, x86_64, `x86_64-linux-gnu`, libstdc++ and glibc on the
judge are inferred from its language versions. Its submission-form label and
custom-test availability have not been confirmed. Plan to run the probe as an
ordinary submission; obtaining the output from that UI is also UNVERIFIED.
The source budget is conservatively 128000 bytes (the page's kB conversion is
UNVERIFIED); the unpublished output limit uses the documented 60000-byte default.

The CSES snapshot compiler is the exact Ubuntu package
`ubuntu-24.04:g++-13=13.3.0-6ubuntu2~24.04.1`. On 2026-11-17 the official
[noble-updates package page](https://packages.ubuntu.com/noble-updates/g++-13)
and [amd64 compiler download listing](https://packages.ubuntu.com/noble-updates/amd64/g++-13-x86-64-linux-gnu/download)
confirmed that revision, also present in the [live archive listing](https://archive.ubuntu.com/ubuntu/pool/main/g/gcc-13/). `install-ubuntu.sh` checks the runner release and amd64
architecture, checks every pinned compiler/development package revision with
`apt-cache madison`, installs with exact `package=revision` arguments, and
verifies installed versions. Missing archive revisions fail explicitly without
fallback. Other runtime packages follow the runner; this is not a judge manifest.
We use the existing **ubuntu-24.04 runner**, rather than a container, to retain
its normal CMake/Ninja compiler for diagnostic distill and the shared Windows/Linux
job structure. Only the snapshot and probe use `/usr/bin/g++-13`. CI records its
actual `-dumpmachine`; both triple comparators permit vendor-only differences.
GCC 13.3's [release source](https://github.com/gcc-mirror/gcc/blob/releases/gcc-13.3.0/libcpp/init.cc)
sets `__cplusplus` to `202100L` for C++23. The loader checks that draft value for
GCC 13 while retaining the nominal C++23 dialect. There is currently no audited
GCC 13 special-builtin registry; snapshots record `builtin-registry: none`, so
they cannot establish exhaustive builtin facts.

QOJ's [environment blog](https://qoj.ac/blog/221) and the research
[pjudge mirror](https://pjudge.ac/blog/221) describe GCC 15.2.0, Ubuntu 26.04.1
LTS, an Intel Xeon Platinum 8573C CPU, and C++ standards through C++26.
On 2026-11-17 direct fetches of both sites returned HTTP 403; the web reader
could read the official blog at its redirected `/blog/qingyu/blog/221` path,
agreeing with the supplied mirror research. The TOML records both URLs and
the access limitation. The command selects C++ explicitly, optimizes at O2,
defines `ONLINE_JUDGE`, selects the requested ISO C++ dialect and links libm.
The drivers supply `-x c++`, `std` holds the standard, the ordered flags are
`-O2`, `-DONLINE_JUDGE`, and `link` holds `-lm`. Moving the independent standard
selection ahead of these flags preserves the command's preprocessing effects.
UNVERIFIED: the judge triple `x86_64-linux-gnu`, library identities, exact
submission label, custom-test behavior and platform-wide source/output limits.
Both probe budgets use the documented 60000-byte defaults.

QOJ does not publish a compiler package or build recipe; the profile omits
`build` and stays **approximate**. Its snapshot compiler is
`ubuntu-26.04:g++-15=15.2.0-16ubuntu1`, confirmed 2026-11-17 by the official
[resolute package page](https://packages.ubuntu.com/resolute/g++-15) and the
[Launchpad published-source API](https://api.launchpad.net/1.0/ubuntu/+archive/primary?ws.op=getPublishedSources&source_name=gcc-15&distro_series=https://api.launchpad.net/1.0/ubuntu/resolute&exact_match=true&status=Published)
(resolute Release, published 2026-03-31). UNVERIFIED: that package is the one
QOJ installed. No judge package provenance follows from a matching version.
[GCC 15.2 release source](https://github.com/gcc-mirror/gcc/blob/releases/gcc-15.2.0/libcpp/init.cc)
confirms `202302L` for C++23 and `202400L` for C++26; no loader exception is
needed for GCC 15.2. The missing C++26 ADL audit, rather than that macro value,
is why `qoj` currently selects C++23.

QOJ uses a separate `snapshot-container` job on ubuntu-24.04 with
`ubuntu:26.04@sha256:d66b366dac61b575bee2aef07e9c26e8070096fbe84a3d4d3eb0da069b5d76db`.
The official [Docker Hub tag API](https://hub.docker.com/v2/repositories/library/ubuntu/tags/26.04)
returned that multi-platform index digest on 2026-11-17 (amd64 is present).
The job installs git, CA certificates, Python, CMake, Ninja and a normal C++
toolchain as root, then the exact compiler package family using the generalized
Ubuntu installer. It never needs sudo in the container. The installer checks
the identity's release and amd64 architecture and fails if any pinned revision
is unavailable. Runtime packages follow the archive; this is not a judge
manifest. The existing CSES, AtCoder and Codeforces rows stay in the runner job
with their original acquisition steps. `job_matrices()` partitions dispatch
rows; job-level conditions skip empty partitions before matrix expansion.
Thus runner jobs have no `container` key, avoiding an invalid empty container.
The QOJ snapshot and expected output were pending branch CI capture at initial
research; both are now shipped as `qoj-gcc15-cpp23-predefined.txt` and
`qoj-gcc15-cpp23-probe-expected.txt`.

Kattis's [C++ language page](https://open.kattis.com/languages/cpp) returned
HTTP 403 to both the web reader and direct fetcher on 2026-11-17. UNVERIFIED:
the supplied 2026-11-16 transcription lists option `C++` (`cpp`), GCC 15.2.0,
GNU C++23, compile flags `-g -O2`, and the ordered link options recorded in the
TOML. It has no `-D` (including `ONLINE_JUDGE`), `-march` or include paths.
The command model already accepts `-g`, so no `inert` entry is required.
UNVERIFIED: judge OS, libc, x86_64 triple and libraries; the selected
libstdc++/glibc inventories describe an inferred GNU/Linux environment.
Source/output limits are unconfirmed, so both probe budgets use the documented
60000-byte defaults. No custom-test or output-retrieval channel is known.

Kattis's public [Docker Hub latest-tag API](https://hub.docker.com/v2/repositories/kattis/judge-cpp/tags/latest),
fetched directly on 2026-11-17, reports OCI index digest
`sha256:453998e7fefcf47fb86c094be4718f2986c0af3e7a079c7bd5696a60929d514d`,
last pushed 2026-11-02, with a linux/amd64 manifest
`sha256:22da737c95a5510f0ee58d039f070e9405856c72bb3c1202d04855addac880b9`.
Use the index pin as `snapshot_compiler.image`, never `build`; UNVERIFIED:
Kattis does not document that this image is used for grading. Docker was not
run locally; its compiler and shell/package-manager compatibility remain
UNVERIFIED until CI. No confirmed incompatibility warrants the Ubuntu package
fallback at this stage.

The Kattis row joins `snapshot-container` on ubuntu-24.04. It runs as root,
bootstraps with `sh`, and requires `g++-15 -dumpfullversion` to print exactly
`15.2.0` before setup and again before snapshot capture. Existing installed
packages are held while adding diagnostic tools, preserving the image compiler,
headers and runtimes; required upgrades fail for review. The diagnostic CLI uses
`g++-15`; snapshot/probe drivers use that same image compiler. Version or triple
mismatches fail, with no compiler substitution or reproduction claim. Existing
QOJ package installation and all runner acquisition steps remain unchanged.
The Kattis snapshot and expected output were pending branch CI capture at initial
research; both are now shipped as `kattis-gcc15-gnupp23-predefined.txt` and
`kattis-gcc15-gnupp23-probe-expected.txt`. Judge adoption of the image and the
transcribed command remain UNVERIFIED.

yukicoder's [environment page](https://yukicoder.me/help/environments), fetched
2026-11-17, dates its environment listings 2026-11-14 11:08:09. It lists
Ubuntu 25.04, x86_64, language IDs `cpp23_gcc16` (C++23 (gcc16)) and
`cpp23_gnu_gcc16` (GNU extensions), and the banner
`g++-16 (Homebrew GCC 16.2.0) 16.2.0`. The strict command is:

```text
g++-16 -O2 -fplugin=/usr/lib/yukicoder/noavx512-gcc16.so -lm -std=c++23 -Wuninitialized -DONLINE_JUDGE -o a.out _filename_
```

The GNU variant changes only `-std=gnu++23`. Both profiles retain the published
flag order `-O2`, `-Wuninitialized`, `-DONLINE_JUDGE`; `link` contains `-lm`.
ACL under `/usr/include` and Boost 1.92 under `/usr/local/include` remain judge
system headers outside the profile, as with AtCoder.

The same page displays `judge/lang/gcc_plugin/noavx512.cc`. Its startup callback
replaces GCC's target-pragma parser and target-attribute validator hooks. It
maps AVX-512/AVX10 requests to AVX2 and listed AVX-512 `arch=` CPUs to `znver3`,
preserves `no-` requests and option order, and warns on replacements. It skips
system-header pragmas but filters attributes. **UNVERIFIED:** the deployed
plugin binary matches this source. The plugin cannot be loaded/reproduced in
CI, so `-fplugin=/usr/lib/yukicoder/noavx512-gcc16.so` is deliberately omitted
from `flags`. Both profiles are **approximate**, with **no `build`**; the
judge's precise bottle rebuild is also unknown. There is no `-march=native`
and no GCC 16 native model; the resolver already treats reserved names as
target-pragma dependent without a model.

On 2026-11-17 the [Homebrew GCC API](https://formulae.brew.sh/api/formula/gcc.json)
confirmed formula GCC 16.2.0, revision 0, bottle rebuild 1, `x86_64_linux`, blob
`sha256:6504ecae947061ffe79c9dea2f635791bf54b148d1063ec857873eac2a67d922`.
This identifies only the snapshot compiler. **UNVERIFIED:** the judge's exact
`x86_64-pc-linux-gnu` triple (inferred from Homebrew's config.guess), compiler
build identity, library versions and default include paths. `ci/profiles/homebrew.py`
fetches an anonymous GHCR pull token and the blob by digest, verifies SHA-256
before installation, and uses `brew install --force-bottle <local bottle>` for
relocation. Missing Linuxbrew at `/home/linuxbrew/.linuxbrew`, an existing GCC
keg, failed installation, changed version/receipt/compiler path or banner all
fail without substituting another compiler or building GCC from source.
Runtime dependencies follow Homebrew; they are not a judge manifest.

CI uses **ubuntu-24.04**, since Ubuntu 25.04 images are EOL. The runner supplies
glibc headers and `stdc-predef.h`; their equivalence to the judge is
**UNVERIFIED**. CI checks the exact banner and `-dumpfullversion`, logs `-v`,
`-dumpmachine`, `-print-search-dirs` and `-E -v -x c++ /dev/null`, and invokes
the compiler by absolute path. Acquisition diagnostics and snapshot/probe runs
clear `CPATH`, `CPLUS_INCLUDE_PATH`, `C_INCLUDE_PATH`, `GCC_EXEC_PREFIX`,
`COMPILER_PATH` and `LIBRARY_PATH`. Both dialects have independent matrix rows,
snapshots and expected probe outputs; GNU facts are never derived from ISO facts.
The [GCC 16.2 release source](https://github.com/gcc-mirror/gcc/blob/releases/gcc-16.2.0/libcpp/init.cc)
was audited on 2026-11-17: `builtin_array` has the same 20 names as GCC 15.2,
now in `data/builtins/gcc-16.2.txt`; both C++23 modes define `__cplusplus` as
`202302L`. Registry lookup, probes and snapshot metadata use the version key.

The [help page](https://yukicoder.me/help), fetched 2026-11-17, gives a source
limit of 128KB (131,072 bytes), so `probe_source_bytes = 131072`. It gives an
output limit of 20MB (slightly less in practice), including stderr. Keep the
conservative documented 60000-byte default output budget. The
[custom-test page](https://yukicoder.me/run) confirms login is required.
**UNVERIFIED:** an actual judge probe match. Each dialect required its own
branch CI capture before entering the bundled catalog; both now ship independent
`yukicoder-gcc16-cpp23` and `yukicoder-gcc16-gnupp23` snapshots and expected outputs.

Library Checker's sources were re-fetched on **2026-11-17**, including the
immutable [language entry](https://github.com/yosupo06/library-checker-judge/blob/01fa3c63f036611cff8be611dc1c69a5605f6a70/langs/langs.toml)
at commit `01fa3c63f036611cff8be611dc1c69a5605f6a70`. Language id `cpp` is
"C++23", version label "GCC 15.2 + AC Library(1.6)", with this command:

```text
g++ -O2 -std=c++23 -DEVAL -DONLINE_JUDGE -march=native -o main main.cpp -I /opt/ac-library
```

The profile uses `std = "c++23"`, the ordered flags `-O2`, `-DEVAL`,
`-DONLINE_JUDGE`, `-march=native`, and `link = []`. Its preferred compiler
check is plain `g++`, matching the judge and docker-library image, followed by
`g++-15`. As with AtCoder, `-I /opt/ac-library` is deliberately omitted:
profile flags reject include paths, and ACL is a judge system header outside
the standard-header inventory. Its includes disable pruning. The
[Dockerfile](https://github.com/yosupo06/library-checker-judge/blob/01fa3c63f036611cff8be611dc1c69a5605f6a70/langs/Dockerfile.GCC)
clones ACL v1.6 and copies its `atcoder` directory into `/opt/ac-library`.
Its final compiler stage says only `FROM gcc:15.2`, with no digest. The
[README's Ubuntu 22.04 requirement](https://github.com/yosupo06/library-checker-judge/blob/01fa3c63f036611cff8be611dc1c69a5605f6a70/README.md)
describes the judge host; compilation runs inside the language container.

The [Docker Hub tag API](https://hub.docker.com/v2/repositories/library/gcc/tags/15.2)
was rechecked directly on 2026-11-17. Its index digest is unchanged from the
2026-11-16 research:
`sha256:3ae15afe768b06d0c0fe088d822ba5f8045c26630bdacc8d8e7713cf5d8e7289`,
`last_updated` 2026-06-11. Its linux/amd64 manifest is
`sha256:c101370f78e4a30be178c11dd18aeee64c65d617908a98157db2392ca73ab04f`.
The same index already identifies the GCC 15.2.0 scan in
`data/extensions/libstdc++.txt`. Use
`snapshot_compiler.image = "docker.io/library/gcc@sha256:3ae15afe768b06d0c0fe088d822ba5f8045c26630bdacc8d8e7713cf5d8e7289"`.
This is **approximate**, with **no `build`**: resolving today's mutable base
tag cannot identify the deployed judge image or its compiler build. CI must
verify that docker-library's `15.2` compiler reports exactly `15.2.0`.
**UNVERIFIED for the judge:** Debian trixie base, x86_64 architecture,
`x86_64-linux-gnu` triple (inferred from docker-library's `--build=$gnuArch`
convention), libstdc++/glibc versions and default include paths. CI records
`-dumpmachine`; no container or compiler was run locally.

The image row uses `snapshot-container` on ubuntu-24.04. The job resolves the
profile's preferred compiler to an absolute path, checks `-dumpfullversion`
before and after tool installation and before capture, and holds all installed
packages while adding diagnostic tools with `--no-upgrade`. This also handles
tools already installed in the GCC base image. Snapshot and probe use that same
compiler, with no archive compiler substitution or reproduction claim.

The judge CPU is unpublished. Native handling is exactly AtCoder's: shared
`snapshot.py` loads `data/native/gcc-15.2-x86.txt`, sweeps every ABI-compatible
CPU accepted by the compiler, and includes the native host dump in its check
for variation outside the model. These regression checks never infer states
from named presets. Every native-model name stays **unknown**, including names
absent on the CI host, unless explicitly fixed by a command `-D`/`-U` (none
of this profile's operations fix a model name). The container job also logs the
CPU model and GCC's native target selection, as AtCoder's runner job does.
`probe.py` retains the exact native argv and checks the resulting expected
output against the conservative model. No separate sweep implementation is
needed in the workflow; both acquisition paths call the same capture code
(design §4.3, native fixes #33/#39).

The pinned [submission handler](https://github.com/yosupo06/library-checker-judge/blob/01fa3c63f036611cff8be611dc1c69a5605f6a70/restapi/handlers_submissions.go)
accepts source lengths 1 through `1024*1024` bytes, so
`probe_source_bytes = 1048576`. No global output limit is published (limits
are per problem); retain the conservative 60000-byte default output budget.
There is no custom-test facility: use ordinary submissions only.
**UNVERIFIED:** probe output retrieval and an actual judge match. The snapshot
and expected output were pending branch CI capture at initial research; both are
now shipped as `library-checker-gcc15-cpp23-predefined.txt` and
`library-checker-gcc15-cpp23-probe-expected.txt`. They must not be fabricated locally.

Timus's [C/C++ help](https://acm.timus.ru/help.aspx?topic=cpp), re-fetched
2026-11-17, lists Microsoft Visual C++ 2022 17.8, GCC 13.2.0 and Clang 17.0.6.
Its GCC/Clang x64 builds come from WinLibs; the compiler switch dates to
2024-01-22. The published GCC C++ command is:

```text
g++ -x c++ -std=c++23 -O2 -fno-strict-aliasing -march=native -DONLINE_JUDGE -static -Wl,-s,--stack=67108864 -o %1.exe %1
```

`timus-gcc13-cpp23` (alias `timus`) keeps the preprocessing argv in published
order, separating the dialect and linker flags. The command classifier treats
`-fno-strict-aliasing` as harmless because it changes only code-generation alias
analysis. Both `-static` and this profile `-Wl,` option are harmless for pruning;
the latter contains only stripping and a decimal stack size. The profile selects
the same A1 inventories as Codeforces: `mingw-w64` and `libstdc++`.

**Timus live probe, 2026-11-17:** user submission to problem 1000 with the
GCC 13.2 C++ option, values from `#pragma message` in the compilation-error
log (undefined names printed as themselves; no account identity recorded):

```text
__VERSION__ = "13.2.0"
__GNUC_PATCHLEVEL__ = 0
__cplusplus = 202100L
__STRICT_ANSI__ = 1
_UCRT = (defined, empty)                 [after <cstdio>]
__MSVCRT__ = 1                          [after <cstdio>]
__MSVCRT_VERSION__ = 0xE00               [after <cstdio>]
__MINGW64_VERSION_STR = "11" "." "0" "." "1"
_WIN32_WINNT = 0x0601
__USING_MCFGTHREAD__ = undefined
_REENTRANT = 1
__SEH__ = 1
ONLINE_JUDGE = 1
__OPTIMIZE__ = 1
__AVX2__ = undefined
__AVX512F__ = undefined
__SHSTK__ = undefined
__clang__ = undefined
```

This confirms strict ISO C++23 (GCC 13 reports the provisional `202100L`), UCRT,
MinGW-w64 11.0.1, POSIX threads and SEH. CRT/header observations do not become
source-entry facts. The three missing ISA macros are **observations only** and
never fix native model states. `__VERSION__` contains no WinLibs build string,
so the exact release revision remains unknown. The profile has **no `build`**
and is **approximate**. The judge's exact `x86_64-w64-mingw32` triple spelling
is UNVERIFIED; CI records the archive compiler's actual `-dumpmachine`.

The [GitHub releases API](https://api.github.com/repos/brechtsanders/winlibs_mingw/releases)
was enumerated on 2026-11-17 (100 releases per page back through 2023).
The latest matching UCRT/POSIX/SEH x86_64 revision on or before 2024-01-22 is
[`13.2.0posix-17.0.6-11.0.1-ucrt-r4`](https://github.com/brechtsanders/winlibs_mingw/releases/tag/13.2.0posix-17.0.6-11.0.1-ucrt-r4),
packaged and published 2024-01-15. r3 was published 2023-11-21; r5 followed
2024-02-03, too late for the switch. The r4 tag includes both LLVM and GCC-only
assets; choose the smaller GCC-only
`winlibs-x86_64-posix-seh-gcc-13.2.0-mingw-w64ucrt-11.0.1-r4.zip` (222024256 bytes).
Its API `digest` is null. The adjacent
[`.zip.sha256`](https://github.com/brechtsanders/winlibs_mingw/releases/download/13.2.0posix-17.0.6-11.0.1-ucrt-r4/winlibs-x86_64-posix-seh-gcc-13.2.0-mingw-w64ucrt-11.0.1-r4.zip.sha256)
supplies `6e2bc5d50c9b2775193a5f9f41939de952ee5b6a550e9c3375bc52dda6162771`.
The release notes confirm GCC 13.2.0, MinGW-w64 11.0.1, POSIX and UCRT;
the asset identifies SEH. This is the closest dated snapshot choice, not proof
that Timus deployed r4.

On `windows-2025`, `ci/profiles/winlibs.py` downloads and hashes that archive
before extraction, refuses an existing destination, and checks the absolute
`mingw64/bin/g++.exe` for `-dumpfullversion = 13.2.0`, POSIX thread configuration,
UCRT and the x86_64 target in `-v`. A separate preprocessing-only header check
confirms MinGW-w64 11.0.1, UCRT, POSIX and SEH. CI logs `-v`, `--version`,
`-dumpmachine`, `-print-search-dirs` and `-E -v -x c++ NUL` search paths.
Snapshot and expected-output capture use that absolute executable, with PATH
limited to its bin directory and Windows system directories and with injected
GCC/include/library environment paths cleared. The MSYS2 installer remains
exclusive to Codeforces; no runner compiler can be selected as a substitute.
GCC's [documented configure option](https://gcc.gnu.org/install/configure.html)
is `--enable-threads=posix`; the check accepts that or `--with-threads=posix`,
requires `Thread model: posix`, and checks WinLibs' `x86_64-ucrt-posix-seh`
package identity rather than assuming GCC prints a CRT configure option.
The historical [WinLibs GCC recipe at 28d7b327](https://github.com/brechtsanders/winlibs_recipes/blob/28d7b327ad6ade3d92a124bee1e383c6c56bd46d/recipes/gcc.winlib)
(2024-01-12, GCC 13.2.0) confirms that option spelling and package identity
construction; this is a check on the snapshot compiler, not judge build proof.

Without a native model, both `snapshot.py` and the loader in
`src/core/profile/facts.cpp` reject this host-dependent command. The fallback
in `src/core/resolve/resolve.cpp` treats all reserved names as feature names for
invalidation when a registry is missing; that is not snapshot acquisition or
an initial-state guarantee. Timus therefore adds
`data/native/gcc-13.2-x86.txt`, audited from `releases/gcc-13.2.0`'s
`i386-c.cc`, `c-cppbuiltin.cc`, `driver-i386.cc` and `cppbuiltin.cc`. Its header
lists the CPU-independent ABI names excluded from the model, as for GCC 15.2.
The audit includes GCC 13's Knights Landing/Mill and AVX-512 spellings that
were later removed. Every model name is emitted **unknown**, even if always
defined/absent in the named-CPU sweep or host dump; the sweep plus host only
reject variation outside the audited inventory. The loader requires every
model record and `initialState` preserves these unknowns, including overlapping
allow-listed names such as `__SIZEOF_FLOAT80__` and `__FLOAT_WORD_ORDER__`.
`ONLINE_JUDGE` remains an explicit command fact. No judge/CI CPU observation
narrows this bound. `data/builtins/gcc-13.2.txt` audits all 17 `builtin_array`
entries from the release's `libcpp/init.cc`; `__has_embed`, `__has_feature` and
`__has_extension` are absent. GCC 13.3 has its own key: CSES remains unchanged.

The [judge guide](https://acm.timus.ru/help.aspx?topic=judge&locale=en) describes
an output limit with a large margin but supplies no numeric limit; no source
limit was found. Both probe budgets retain the documented **60000-byte defaults**.
There is no custom-test facility. A deliberately failing ordinary submission
does expose `#pragma message` output in its compilation-error log, as confirmed
by the dated live probe; the guide says the report is available for 15 minutes.
However, `--judge-probe` currently emits runtime stdout with manifests, hex
encoding and checksums. It cannot be used unchanged through compilation-error
logs, nor can manual pragma messages be passed to `--judge-check` as protocol
output. A full runtime probe match on Timus and its output retrieval remain
UNVERIFIED. Both snapshot and expected-output artifacts are shipped and included
in monthly reproduction comparisons.

**Adding a profile:** a TOML names its snapshot with `predefined`; the expected
output is its sibling `<name>-probe-expected.txt`. Both artifacts are required for
every shipped profile. This includes QOJ, Kattis, Library Checker, Timus and
each yukicoder dialect: capture them with branch CI before the PR.
Push the TOML and CI job on a branch,
dispatch `profiles.yml` on that branch for the new profile (it loads the TOML by
path), review the two uploaded artifacts, and commit them byte for byte to the
same branch before opening the PR, recording the run URL. Never edit the TOML
after capture without regenerating: the expected output binds its digest.

The 2026-12-26 QOJ alias/source update changes the v1 content digest. Its
`qoj-gcc15-cpp23-probe-expected.txt` was recaptured by profiles.yml run
https://github.com/jcg9129/cpp-distill/actions/runs/51940422933 (branch
`ucup-alias`, `profiles = qoj-gcc15-cpp23`) and imported byte for byte from the
`snapshot-qoj-gcc15-cpp23` artifact: only the digest-bound DPROBE/PART headers
and END checksums changed; `qoj-gcc15-cpp23-predefined.txt` is byte-identical.
The TOML digest excludes watch files and expected outputs; no other generated
source file needs an alias-only update.

All jobs upload snapshots for review; they never commit or publish changes.
Bundled snapshots are validated by embedded-profile tests. The four
shipped A1 inventories in `data/extensions/` come byte for byte from the merged
artifacts of [`extensions.yml` run 43768709866](https://github.com/jcg9129/cpp-distill/actions/runs/43768709866);
their comments record each scan.
A named missing snapshot is always an error; it never downgrades silently.
User profiles may omit `predefined` to use explicit command facts only.
For updates, recheck sources and date, regenerate snapshots and reachable-header
A1 inventories, and review their diffs together. See design §4.6: validation must
record its actual argv and omissions, probe that exact configuration (ordinary
and special macros), and use consistent build options. Matching facts used by a
resolution is weaker than target verification; local native options never confer
target equivalence. A reproduced snapshot alone does not make an arbitrary local
GCC equivalent: target verification also requires matching compiler facts, dialect
and command. AtCoder's `-march=native` varies across hosts and does not establish
target verification. A compatible cross GCC can check target builds while runtime
comparisons are skipped when target binaries cannot run here.

## Diagnostic judge probes (D6b)

The optional strict-schema TOML integer keys `probe_source_bytes` and
`probe_output_bytes` each accept 1024 through 16777216 inclusive. Both default
to **60000 bytes**. Codeforces, AtCoder, QOJ, Kattis, Baekjoon, SPOJ and Timus currently use this conservative
fallback: no published source/output limit has been established here, and these
values are not claims about those judges' limits. An override must cite the
judge's published limit in a comment. Probe output has a conservative static
bound: stringized values are limited to 256 bytes (larger expansions produce an
explicit probe failure), hex encoded on output. The bound includes protocol
lines and every fact, including unsupported records, with allowance for Windows
CRLF output. Both budgets apply to each
part; increase M in `--part N/M` until every part fits. There are no empty parts.
Every part is required by the checker. Source generation is deterministic for
the profile digest and distill build version; use that same version to check.

`--judge-probe <selector>` emits presence captures before any helper macro or
header include. It checks all snapshot/registry names and fixed judge-style
names (`ONLINE_JUDGE`, `EVAL`, `LOCAL`, `_DEBUG`, `DEBUG`, `ATCODER`,
`CODEFORCES`, `NDEBUG`, plus `__clang__` for compiler diagnostics). It next
stringizes audited object-like definitions with guarded `__distill_probe_*`
helpers. Transitive contextual builtins, `_Pragma`, unbalanced parentheses,
recursive expansions and token construction (`#`/`##`) are excluded;
function-like macros are presence-only. The latter exclusions conservatively
narrow the supported subset, never broaden it. Finally it diagnoses all headers
in the embedded standard-header inventory, the representative PBDS headers
`ext/pb_ds/assoc_container.hpp` and `ext/pb_ds/tree_policy.hpp`, and explicit
library version headers:
libstdc++ `bits/c++config.h`, glibc `features.h`, MinGW `_mingw.h`, and macOS
`Availability.h`. Version keys include the header stage. These diagnostics do
not validate header contents or A1 lists. Builtin activity is untested.

Native joined `unknown` permits either presence state, `defined-unknown`
requires presence, and invariant known/undefined bindings compare normally.
Expansion comparisons propagate dependencies transitively through the snapshot;
a variable joined native state permits a variable expansion without narrowing
the model. No native name is simply ignored because it appears in the model.

The output protocol (format **1**) is LF-delimited ASCII; CRLF transport is
accepted and normalized for the checksum. It has:

- `DPROBE|1|<profile>|<digest>`
- `PART|<N>|<M>|<part fact-set SHA-256>|<profile digest>|<full fact-set SHA-256>`
- `<category>|<key>|<hex UTF-8 value>` for each fact. Categories are `presence`,
  `expansion`, `builtin`, `header`, `version`, `assumption`. Unsupported values
  begin `unsupported:`; runtime probe errors begin `!probe-failure:`.
- `END|<number of preceding lines>|<decimal FNV-1a-32 checksum>`

Expected outputs record native-model facts with the host-independent `native`
marker, so reproduction stays byte-exact without normalization.
The literal wire value `native` replaces hex only for presence facts with
variable or defined-unknown native bindings and audited comparable expansions with a
transitive variable native dependency; fixed and presence-only diagnostic facts
retain their normal values. Real presence `0`/`1` encodes as `30`/`31`, and real
expansion text `native` encodes as `6e6174697665`, so the marker cannot collide
with encoded values. The checker accepts the marker only in expected files at
those permitted keys; judge output must still contain real encoded values and
satisfy the model (including required presence for `defined-unknown`). CI runs
the compiled probe normally for validation, then with `--distill-expected` for
the expected file; both modes produce their own correct trailers. Ordinary
judge runs use no arguments. The judge wire format and fact manifests are
unchanged, and legacy hex expected files remain readable during regeneration.

The checksum covers every preceding line including LF, starting at 2166136261,
XORing each byte then multiplying by 16777619 modulo 2^32. Fact-set hashes cover
ordered `category|key|unsupported-reason` records, each followed by LF (an empty
reason has an empty last field). Complete manifests may use a different partition
from the expected file, but may not mix partition totals or distill/profile
versions. Missing, duplicate, misplaced or mixed parts are rejected. These
checks detect accidents, not fabrication or mixing samples from machines whose
identity is unobservable. The checker reports each selected fact and classifies
failures as format error, wrong compiler or option selected, contextual field,
probe failure, fact mismatch, or contradicted assumption. Unsupported comparable
facts fail; intentionally presence-only/coverage records are skipped and counted.

`<name>-probe-expected.txt` is a sibling of the TOML/snapshot, optional for user
profiles and shipped for every bundled profile, embedded by
`cmake/EmbedProfiles.cmake`. It is **excluded from the v1 content digest**: its own output carries that digest, so including it would be circular.
Observations are also excluded. The digest rule above remains unchanged, and
expected headers still bind to the TOML and snapshot bytes exactly. Missing
expectations are explicit failures: `no expected output shipped for <profile>;
run profiles.yml`. `src/cli/judge.cpp` passes an empty expectation to the core
checker when none was loaded, so missing expectations fail with checked/skipped
counts of zero and can still be recorded with `--record`; they never pass. New
expectations must be committed from reviewed CI artifacts, never fabricated from
replacement lists. Fixture expectations only test the protocol.

`profiles.yml` first builds the LLVM-free `DISTILL_PROFILE_ONLY` diagnostic CLI
with the normal toolchain. Immediately after each snapshot step it runs
`ci/profiles/probe.py` with that job's snapshot compiler. This loads the freshly generated snapshot by explicit
TOML path, finds a partition satisfying both budgets for every part, compiles
and runs all probes, checks the complete result, and uploads the expected file
alongside the snapshot. It uses the snapshot's exact `-x c++ -std=<std> <flags>`
argv, retaining ordered macro operations and native options. Linker-only
`link` options are excluded as in snapshot capture: no judge-installed external
library is needed by this diagnostic. The AtCoder recipe build, Codeforces exact
MinGW package job and CSES exact Ubuntu package job follow this path. Do not substitute a local
compiler's stringization for this output.

`--judge-check <selector> <output-file>... [--record <dir>]` never changes
`initialState()` or profile facts. Records are named
`<name>-<YYYY-MM-DD>-<n>.txt`, starting with the next free positive number, and
include selector, resolved profile, origin/path, digest, UTC date, scope,
checked/skipped counts, result and original output. The scope is "custom test of
that option, that date" and a pass is labelled **user-reported match**. A1/A4/A5
remain assumptions. Any shipped-profile fact mismatch or contradicted assumption
blocks the next release until investigated, with no automatic downgrade.

Stored observations in `data/judges/observations/*.txt` are **embedded**, not
read from a runtime checkout. `--judge list` shows the latest date and numeric
sequence whose record names this exact profile and digest, with its status;
otherwise it shows `-`. This works in relocated release binaries. Submit records
for review; they are evidence, not authenticated execution. Updating observations
or expectations does not change a profile digest. Rebuild to display newly
stored observations. User profiles use the same embedded observations only when
their name and digest match.

## Maintenance

The serialized [profile maintenance workflow](../../.github/workflows/drift.yml)
checks evidence and complete artifact downloads weekly, and regenerates profiles
from a cold start monthly. Dispatch can select claims and full profile names.
All twelve profile definitions, including UOJ, Baekjoon and SPOJ, participate in availability,
reproduction and evidence checks. Timus availability downloads the complete
pinned WinLibs zip and verifies its SHA-256 without extraction or compiler
execution. Monthly reproduction compares both Timus outputs byte for byte,
and its evidence watch compares the published Russian C/C++ help page.
Baekjoon and SPOJ use the explicit observation-only unavailable watches described above.
Issues named `drift: <profile>: evidence|availability|reproduction` describe
separate claims: deployment/listing facts, obtainability with digest verification,
and byte equality with both shipped snapshot and probe output. Shared host
outages also appear in `drift: upstream: <host>`. Read the per-source status,
last success and failure counters in the body; only `same facts` passes evidence.
Listing availability never proves judge adoption. Closed tracking issues retain
state; do not delete their machine-readable comments. Availability alerts close
after verified recovery; evidence/reproduction alerts require human closure.
Four unavailable weekly windows require manual review by the recorded deadline.

Investigate changes against the original-language sources and run a judge probe
where possible. If the acquisition artifact vanished, submit a re-snapshot PR
using a successor artifact, documenting provenance and reviewing all byte
changes, or mark the profile **not regenerable** with the reason in its profile
comments and this README. Committed snapshots remain usable. A judge compiler or
option upgrade gets a **new profile name**; preserve the old name's meaning and
document alias moves. Do not refresh `updated` for an automated pass: it records
human review. The CLI suggests `--judge-check` after more than 180 days.

The [framework documentation](../../ci/drift/README.md) defines watch/result
schemas, the extractor interface and issue state model. After a reviewed profile
change, update its `watch/<profile>.toml` expectations and original-language
excerpt from the moving deployment source, retaining exact argument order,
duplicates and macro text. New shipped profiles must have availability plans,
both reproduction outputs and evidence watches; tests derive required coverage
from `data/judges/*.toml`. Refresh the dated parser fixture and its changed,
missing, duplicated and challenge variants, run
`python3 -m unittest discover -s ci/drift -p 'test_*.py'`, then run
`python3 ci/drift/evidence.py --output results/evidence.json` and review every
source classification. Keep availability listings separate from judge adoption;
never adjust expectations solely to make an automated drift result pass.
Ubuntu acquisition uses [recorded snapshot timestamps](../../ci/profiles/ubuntu-snapshots.md).

## Library feature-test macro data (L1c, part A)

Header-defined `__cpp_lib_*` facts are separate from predefined/source-entry
snapshots. `profiles.yml` now also uploads `<name>-library.json`, using the same
snapshot compiler, dialect and flags for one fresh TU per standard-list header
(including installed PBDS files). Missing headers, preprocessing errors and
successful headers with no feature macros remain distinct. The existing two
shipped outputs and DPROBE v1 protocol are unchanged.

The full [L1c workflow](../../.github/workflows/library.yml) combines these with
all eligible extension scans, audits actual installed conditional definitions
(GCC 13's distributed definitions and GCC 14+'s generated `bits/version.h`),
and regenerates `data/library/library.json`. Approximate facts require both
verified config independence and presence/value agreement across **all** CI
builds of that GCC major. Disagreements and unavailable/config-dependent facts
are explicit unknowns. Reproduced facts retain their own build's evidence.
See [design §4.3.3](../../docs/design.md#433-library-feature-test-macro-facts-l1c)
for the default-library-configuration gate, header identity, conflict union and
A9 rules to be implemented in part B. No resolver logic changes in part A.

Run `gh workflow run library.yml --ref <branch>`, download the
`library-generated` artifact, review the full diff and copy its `library.json`
byte for byte to `data/library/library.json` in a follow-up commit on the PR.
The first comparison intentionally fails while that baseline is absent. No
workflow commits the data. Exact download/import steps and the required review
coverage are in [ci/library/README.md](../../ci/library/README.md).

A diagnostic companion generates a separate judge-submittable TU for each
header and compares its `__cpp_lib_*` output with the snapshot:
`python3 ci/library/probe.py <name>-library.json --header charconv --output probe.cpp`,
then `--check <judge-stdout.txt>` instead of `--output`. This adds no compiler
execution locally, uses the separate `DLIB` format, reports mismatches and
never promotes observations into facts. The known macro universe comes from
CI; a submitted C++ program cannot enumerate previously unknown names.

Weekly drift now includes a fourth claim, `library`, running the full matrix,
regenerating snapshots, classifications/dependencies and agreement, and reporting
changes through `drift: <profile>: library` issues. A selected profile limits
issue reporting, while agreement always scans the full matrix. Missing/failed
matrix results cannot pass. As with reproduction, library alerts require human
closure after investigation; automatic passes do not update `updated`.

## UOJ C++ 20 activation and required CI imports

`uoj-gcc10-cpp20` (alias `uoj`, reviewed 2026-12-26) is the twelfth profile,
**approximate**. The official [FAQ](https://uoj.ac/faq) publishes GCC 10.3.0,
Linux/Ubuntu 20.04 64-bit, `g++ code.cpp -o code -lm -O2 -DONLINE_JUDGE`,
appending `-std=c++20` for this option. Thus `-O2` is published evidence.
The actual GCC 10 macro is `__cplusplus=201709L`; its nominal edition stays
C++20 and the mode is strict. The raw discovery chunks and fetched-page
provenance are in
[observations/uoj-observed-2026-12-26.md](observations/uoj-observed-2026-12-26.md).
The real FAQ extractor/fixture watches published facts only.

Acquisition reuses #174's focal image and all 36 exact package versions in
[ci/profiles/focal.md](../../ci/profiles/focal.md), including
`g++-10=10.3.0-1ubuntu1~20.04` and snapshot `20230302T000000Z`. Modern host
binaries and portable Python are separate from `/usr/bin/g++-10` and its
headers/runtime. This is snapshot provenance, not a judge build assertion;
no `build` or `--reproduced-build` is supplied. Compare the captured library
date, libc, fortify and PIE to the observation; a mismatch must be documented,
not hidden by fabricated definitions. Flags are exactly `-O2 -DONLINE_JUDGE`,
link is `-lm`, and no native model is needed. The special-builtin registry is
`gcc-10.3`; approximate identity/integer-constant and character-type source
audits still cover only their existing versions. PBDS remains not-covered.

A16/A19 remain closed (`CWG2518 not listed`). A18 now has an independent,
conservative `GCC 10 unverified` refusal on either judge or checking compiler:
constructors are retained until exact early-Concepts/tripwire behavior is
certified. The capability is serialized in worker protocol 23, immutable on
return and enforced by model validation. Other pruning remains available.
D3j retains the existing pre-C++23 inherited-guide gate. The x86_64 matrix
leg tests the exact acquisition, C++17/GNU C++17/C++20/GNU C++20 and C++2a/GNU
C++2a aliases, with explicit unsupported C++23 results. Compiler oracles use
modern-built executables, differential resolver evaluation, nonzero token/
location/runtime comparison counts and applicable pipeline fixtures. Shipped
UOJ smoke checks constructor retention and closed A16/A19 gates.

GCC 10 L1c is deliberately a **singleton** build,
`profile-uoj-gcc10-cpp20`, under existing agreement/lexical-audit rules.
`uoj-gcc10` is A1/A2 only and emits no library report. It must not be counted
as independent L1c corroboration. Full matrix completeness, missing/error
header distinctions and exact dialect/target/ordered-input checks still apply.
UOJ's observed ranges `201911L` is a review target, not a handwritten fact.

The observed custom-test output cap is about 100 characters. Full DPROBE
cannot fit even its header; partitioning does not repair this. The default
60000-byte budgets are CI/protocol limits, **not** measured UOJ limits. Shipping
without full judge-side DPROBE is accepted. CI captures the expected diagnostic
output, but the snippets must never be accepted as `--judge-check` evidence.

Dispatch the following **on the candidate branch**, in order; this patch does
not include locally generated snapshots, inventories or a library baseline:

1. `profiles.yml`, input `profiles=uoj-gcc10-cpp20` (other inputs at defaults).
   Review `snapshot-uoj-gcc10-cpp20`, including `acquisition.json` (exact package
   closure), the successful `uoj-gcc10-cpp20-regenerated.marker`, and compiler,
   dialect, builtin/native and provenance headers. Import **only**
   `uoj-gcc10-cpp20-predefined.txt` and `uoj-gcc10-cpp20-probe-expected.txt`
   byte for byte into `data/judges/`. Retain `uoj-gcc10-cpp20-library.json`
   as capture evidence; do not commit it or the marker. Confirm actual
   `201709L`, strict mode, libstdc++ 10/date and glibc, and record hardening
   differences from the observation without adding guessed flags.
2. `extensions.yml`, **no inputs**, full matrix. Require the exact focal
   `extensions-uoj-gcc10` acquisition and `*-identity.json` A2 report to pass;
   require no UOJ `*-library.json`. Review `extensions-merged` and import its
   four `libstdc++.txt`, `glibc.txt`, `mingw-w64.txt`, `macos-libc.txt` into
   `data/extensions/`, preserving the union and all prior names. Do not copy
   raw per-row lists over the union. Manually audit any A2 counterexample;
   never weaken identity policy to get a scan through.
3. `library.yml`, **no inputs**, complete matrix including all profiles and
   eligible scan rows. The first comparison is expected to differ. Review
   `library-generated/library-evidence.json`, all `library-snapshot-*` and
   eligible `extensions-*` evidence, major-10 singleton coverage, fact/unknown
   deltas and generated C++ size (cap 1,200,000 bytes). Import **only**
   `library-generated/library.json` byte for byte as `data/library/library.json`.
   Never use `--allow-subset`, assemble facts by hand, or import A1-only library
   reports. Keep full evidence and CI run URLs for review.
4. After imports, rerun `library.yml` (**no inputs**) and require a clean
   baseline comparison. Dispatch `matrix.yml` and `ci.yml` (**no inputs**);
   require the exact GCC10.3 x86_64 oracle/compatibility leg and normal checks
   to pass. `matrix-linux-x86_64` contains `uoj-acquisition.json`, oracle logs/
   attempt counts, capability reports and dialect results. Rerun
   `profiles.yml` with `profiles=uoj-gcc10-cpp20` if needed to verify imported
   byte equality.
5. Final read/check workflow: `drift.yml`, inputs
   `profiles=uoj-gcc10-cpp20`, `claims=evidence,availability,reproduction`.
   This checks fetched FAQ facts, package/image availability, and regenerated
   byte equality. It is not a new judge custom-test observation. The workflow's
   normal issue reporting is a maintainer action, not performed locally here.

Until step 1, UOJ lookup/alias/listing and diagnostics fail because the real
snapshot is missing; the unit suite's bundled UOJ/alias/catalog checks and
`ci/drift/test_reproduction.py::test_all_shipped_outputs_are_compared_including_timus`
fail deliberately. Until step 3,
`ci/library/test_library.py::test_committed_baseline_covers_complete_matrix`
fails and full `library.yml` comparison differs. Inventory verification needs
step 2; no local test can certify missing CI scan evidence. The UOJ shipped
compatibility smoke also requires step 1. Do not mask these failures or merge
before imports and final green checks.

Pre-import ARM64 validation used the release LLVM 23.1.5-1 SDK, Clang 22.1.8,
LLD, RelWithDebInfo `-O1 -g0`, one build job and timeout-bounded tests. The build
passed; CTest passed **106/120** (all 81 caide cases included). The 14 failures
caused by the missing UOJ snapshot are: `unit`, `library_macros`,
`library_macros_clang`, `library_macros_differential`, `resolver_clang`,
`resolver_differential`, `resolve_cases`, `resolve_cases_clang`,
`resolve_cases_differential`, `pipeline_cases`, `pipeline_cli`,
`pipeline_pruning`, `pipeline_clang`, and `cli_options`. Catalog loading affects
existing profiles too, so these failures must not be bypassed. The new
synthetic UOJ and A18 gate tests, full constrained-constructor suite and its
pipeline passed. Python suites passed **522 checks**, with only the two
artifact-dependent failures named above (64/65 drift tests and 270/271 library
tests passed). Profile (83), matrix (16), extension (19), LLVM (10), release
(20), retry (23), CI-selection (11) and measurement (6) suites passed fully.
Exact x86_64 GCC 10.3 oracle/compatibility execution remains a CI requirement.
