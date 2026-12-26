# CI cache and documentation-change validation (2026-12-26)

This change adds compiler-object caching and verified release-SDK download
caching. It keeps existing build/test commands, assertions, platform matrices,
job names, timeouts, isolation checks and macOS failure policy. Documentation
changes report the existing check names using inexpensive Ubuntu jobs. These
are estimates until the branch validation below has run; Actions cannot run in
the editing environment.

## Measurements and expected effect

Collected with `gh run list` and `gh run view RUN_ID --json jobs` on December 26.
Times below are execution time, excluding queue delay and the new change-detection
job (budget roughly 10–30 seconds). Warm estimates assume largely unchanged
sources, a usable compiler cache, and include approximately 10–40 seconds for
cache/tool setup and transfer. They are ranges, not measured speedups. Cold runs
can be slower by that overhead; cache eviction or new toolchains will reduce hits.

| Job | Measured before | Measured build / SDK step | Estimated warm after | Run |
| --- | ---: | ---: | ---: | --- |
| unit (linux) | 6.8 min | 117 s build | 5.5–6.5 min | 51978518907 |
| unit (linux, fork) | 7.9 min | 132 s build | 6.4–7.5 min | 51978518907 |
| unit (macos) | 5.2 min | 102 s build | 4.1–5.0 min | 51978518907 |
| unit (windows) | 6.3 min | 183 s build | 4.4–5.8 min | 51978518907 |
| resolver (linux, clang) | 37.4 min | 2,234 s combined SDK/build/tests/measurements | 34–38 min, low confidence | 51978518907 |
| matrix (linux-x86_64) | 10.5 min | 225 s | 8–10 min | 51978519002 |
| matrix (linux-arm64) | 11.3 min | 268 s | 8.3–10.8 min | 51978519002 |
| matrix (macos-arm64) | 7.6 min | 172 s | 6–7.5 min | 51978519002 |
| matrix (macos-x86_64) | 17.4 min | 437 s | 12–16 min | 51978519002 |
| matrix (windows-x86_64) | 7.8 min | 298 s | 5–7.3 min | 51978519002 |
| spike (linux-x86_64) | 119 s | 69 s | 90–150 s | 51978518962 |
| spike (linux-arm64) | 116 s | 68 s | 85–145 s | 51978518962 |
| spike (macos-arm64) | 62 s | 45 s | 50–95 s | 51978518962 |
| spike (macos-x86_64) | 109 s | 82 s | 70–130 s | 51978518962 |
| spike (windows-x86_64) | 124 s | 72 s | 90–155 s | 51978518962 |
| spike plan / summary | 11 / 14 s | none | approximately unchanged | 51978518962 |

Run [51978518907](https://github.com/jcg9129/cpp-distill/actions/runs/51978518907)
is PR #172. The corresponding matrix and spike runs are
[51978519002](https://github.com/jcg9129/cpp-distill/actions/runs/51978519002) and
[51978518962](https://github.com/jcg9129/cpp-distill/actions/runs/51978518962).
PR #171, run [51974486818](https://github.com/jcg9129/cpp-distill/actions/runs/51974486818),
had a 32.3-minute resolver and unit jobs of 424 / 374 / 302 / 509 seconds
(Linux / fork / macOS / Windows). This shows considerable runner variability.
The newer resolver measurements exceed the initially reported 27-minute floor.

The matrix tests remain substantial: macOS Intel spent 585 seconds on smoke
tests; Linux x86_64 spent 179 seconds on official GCC dialect tests alone.
Unit Linux tooling self-tests took 198 seconds. None of these checks is removed,
deduplicated or cached. SDK acquisition steps include extraction, configuration
and linking, which compiler caching cannot eliminate.

The resolver's existing single Actions step conceals the build/test boundary.
The attempt to read its job logs with `gh api .../jobs/ID/logs` was refused because
the response contains terminal escape sequences; it was not retried through
another route. Thus there is no measured internal breakdown to justify choosing
parallel test groups yet. This patch keeps the resolver intact and emits
`resolver phase sdk/build/ctest/measure-adversarial/measure-caide: N seconds`.
Use those measurements to decide whether a subsequent build-once/artifact/test
split is worthwhile. The aggregate timings suggest tests may dominate, but do
not establish their distribution. This patch does not promise a major reduction
of the resolver floor.

Documentation-only PR #170 still ran a 37.1-minute resolver in
[51965109530](https://github.com/jcg9129/cpp-distill/actions/runs/51965109530).
Its macOS unit job started 4,282 seconds after run creation (71 minutes, including
retries, not a pure queue metric). PR #171's macOS unit delay was 3,511 seconds;
PR #172's matrix macOS ARM delay was 1,519 seconds. Docs-only core/matrix/spike
runs should instead take roughly 0.5–2 minutes plus Ubuntu queueing, without
allocating any macOS or Windows runner.

Other affected builds have the same cache policy:

| Job | Before / diagnostic or SDK+build step | Estimated warm after | Run |
| --- | ---: | ---: | --- |
| release linux-x86_64 | 257 / 192 s | 110–230 s | 51870615695 |
| release linux-arm64 | 350 / 283 s | 150–290 s | 51870615695 |
| release macos-arm64 | 222 / 153 s | 110–200 s | 51870615695 |
| release macos-x86_64 | 608 / 420 s | 300–510 s | 51870615695 |
| release windows-x86_64 | 288 / 230 s | 140–260 s | 51870615695 |
| release assemble | 18 s, no build | unchanged | 51870615695 |
| profile snapshot AtCoder | 871 / 73 s | 820–880 s | 51978518993 |
| profile snapshot CSES | 132 / 77 s | 80–140 s | 51978518993 |
| profile snapshot Codeforces | 232 / 125 s | 145–235 s | 51978518993 |
| profile snapshot Timus | 162 / 104 s | 90–170 s | 51978518993 |
| profile snapshot yukicoder cpp23 | 145 / 70 s | 100–155 s | 51978518993 |
| profile snapshot yukicoder gnupp23 | 155 / 70 s | 110–165 s | 51978518993 |
| profile container QOJ | 129 / 64 s | 90–145 s | 51978518993 |
| profile container Kattis | 145 / 86 s | 90–150 s | 51978518993 |
| profile container SPOJ | 159 / 71 s | 110–170 s | 51978518993 |
| profile container library-checker | 171 / 100 s | 105–170 s | 51978518993 |
| official audit linux-x86_64 | 228 s total | 210–270 s | 43737400908 |
| official audit linux-arm64 | 183 s total | 170–225 s | 43737400908 |
| official audit macos-arm64 | 282 s total | 260–325 s | 43737400908 |
| official audit windows-x86_64 | 146 s total | 130–190 s | 43737400908 |

Release baseline: [51870615695](https://github.com/jcg9129/cpp-distill/actions/runs/51870615695).
Profile baseline: [51978518993](https://github.com/jcg9129/cpp-distill/actions/runs/51978518993)
(the sampled run did not contain a Baekjoon row; no measured estimate for it).
Official audit baseline: [43737400908](https://github.com/jcg9129/cpp-distill/actions/runs/43737400908),
from November 15, so comparison confidence is lower. The official audit only
caches stub compilation, not official archive downloads; setup can outweigh
its small build saving. Cold maintenance reproductions intentionally gain nothing.

## Cache contents, keys and fallbacks

`.github/actions/build-cache/action.yml` installs pinned sccache v0.10.0 through
a commit-pinned setup action, then uses commit-pinned `actions/cache` v4.2.3.
No system-package installation was added. CMake receives compiler *launchers*;
the actual compilers and flags remain unchanged. Judge probes, runtime compiler
comparisons, linking, tests and generated evidence always execute normally.

* Compiler key: `sccache-v1-OS-ARCH-CONFIG_HASH-TOOLCHAIN_HASH-SETTINGS_HASH-SHA`.
  The only restore prefix removes the final Git SHA. `CONFIG_HASH` hashes the
  named build variant, including Release/fork/profile-only mode, platform,
  SDK origin/version/revision and run ID where relevant. `TOOLCHAIN_HASH`
  hashes the native compiler executable (or resolved manylinux image ID),
  compiler/linker environment flags, SDKROOT/deployment target, INCLUDE/LIB,
  and hosted-runner image identity. `SETTINGS_HASH` covers every CMakeLists.txt,
  cmake/, ci/, workflow and local action file. There is no cross-OS/toolchain/
  configuration restore prefix. sccache separately keys each object using the
  actual compilation inputs, compiler, arguments and preprocessed source/header
  contents; source/generated-header edits do not rely on the outer Git SHA.
  Build trees, linked binaries, test results and measurement artifacts are not
  cached. Objects are limited to 500 MB per cache.
* SDK key: `sdk-download-v1-VERSION-REV-PLATFORM-ACQUISITION_CODE_HASH`.
  Only compressed release archives or their split parts are saved in
  `.ci-cache/sdk`; no extracted SDK or cached checksum manifest is reused.
  Every acquisition fetches current release SHA256SUMS, hashes every restored
  asset, redownloads a mismatch, and verifies downloaded bytes before extracting.
  Split archives are reassembled from individually verified parts each time.
  Fresh download checksum failures still fail the check. Cache IO failures use
  the ordinary download directory. Official and run-artifact transport and
  verification retain their previous behavior.
* Cache-action failures are nonfatal. A failed object restore is discarded;
  installation/copy/execution failures leave CMake using its normal compiler.
  `SCCACHE_IGNORE_SERVER_IO_ERROR=1` allows a failed server to fall back to the
  compiler. Unsupported compilations/cache misses compile normally. Compiler
  failures remain failures. No `continue-on-error` was added to any build/test.
* Manylinux uses the exact image ID resolved for the cache key, relocates the
  launcher/cache paths to `/work`, reports sccache stats, and returns cache-file
  ownership to the runner before saving. Existing SDK/build deletion still runs;
  only compressed archives and object cache entries survive outside those trees.
* Profile snapshots cache only the diagnostic CLI's objects; all snapshots,
  regenerated markers, captures and diffs are recomputed. Both profile partitions
  bypass the new cache entirely for `cold_start: true`. The existing AtCoder
  compiler installation cache and its cold-start semantics are unchanged.

Caches remain subject to GitHub's branch/PR access isolation and storage quotas.
PR caches do not become default-branch caches. Storage pressure can evict entries,
especially with many platform/configuration/SHA keys. Archive hashing, transfer,
preprocessing and linking remain costs. Compare total job time, not just hit rate.

## Check reporting and path decisions

Core, matrix and spike workflows still trigger on PRs. The matrix workflow's
top-level positive path filter is replaced with job-internal decisions, so it
cannot leave required checks pending. A small reusable workflow fetches just the
event base commit and diffs it against checkout HEAD. It uses NUL-delimited names,
includes deletions and both sides of renames, and has no 300-file API limit.
Missing/failed/empty diffs conservatively run all checks. Dispatches and schedules
always run all checks.

`docs/**` and ordinary Markdown documentation can skip builds. Markdown under
src/tests/data/ci/cmake/spike/.github conservatively keeps checks: for example,
`ci/test-measure.py` really asserts the contents of caide README.md and PORT.md.
It would weaken checks to blindly ignore every `**/*.md`. Mixed code/docs changes
always run the full original commands. Data workflows' trigger and correctness
semantics are unchanged.

Every existing unit/matrix/spike matrix row still expands with its original name.
For docs-only changes it runs a single decision/summary step on Ubuntu and skips
the expensive steps. Resolver retains its name and uses the same skip pattern.
The existing spike `summary` also runs and reports the docs-only decision, without
trying to download nonexistent artifacts. A failed detector makes the status
steps fail rather than falsely reporting a successful skip. For code changes,
runner selection and all original step conditions (including failure artifact
uploads and diagnostic reruns) are retained.

The branch-protection GET returned HTTP 403, so the exact required-check list
could not be read. The ruleset list reported an active `main` ruleset; no policy
was changed. Preserving individual names avoids requiring a migration to a new
aggregate check. `retry-unassigned.yml`, the retry script and workflow names are
unchanged: successful docs skips do not meet its failed/unassigned-run criteria,
and real unassigned platform jobs on code changes remain eligible as before.

## Local verification and branch validation

Local verification: all workflow and local-action YAML parses; Python syntax,
`bash -n`, ShellCheck and `git diff --check` pass. Cache/change-detection tests (11),
LLVM dependency/matrix tests (9), retry tests (23) and caide inventory/assertion
manifest tests (3) pass. A comparison against HEAD
verified all pre-existing workflow commands, action inputs, job names, matrix rows
and timeouts; the only altered planning command guards the spike release lookup
on docs-only changes. No Actions run or real sccache build was executed locally.
`actionlint` and `sccache` are unavailable locally; no system packages were installed.

Blocked reads were reported and not bypassed: branch protection (403), resolver
job logs (terminal escape sequence refusal), and `gh release view` for
`ccache/ccache` (repository outside this environment's allowlist). This is why the
resolver split is deferred and the new cache installer needs branch smoke testing.

On a review branch, run each dispatch twice, waiting for the first run to complete
and save its caches. The first run uses the new namespace; the second measures
warm caches. Use an actual branch name in place of `ci-opt`:

```bash
gh workflow run ci.yml --ref ci-opt
gh workflow run matrix.yml --ref ci-opt
gh workflow run spike.yml --ref ci-opt -f sdk_source=release -f llvm_version=23.1.5 -f sdk_rev=1 -f platforms=all
gh workflow run release.yml --ref ci-opt -f dry_run=true
gh workflow run profiles.yml --ref ci-opt -f profiles=all
gh workflow run llvm-audit.yml --ref ci-opt -f llvm_version=23.1.5
```

The existing workflows are already dispatchable on main; `ci.yml` gains dispatch
in this patch. If GitHub will not dispatch it before its trigger exists on main,
use two code-changing PR revisions instead. Do not tag or publish a release for
this validation. Core/matrix/spike concurrency cancels an earlier run on the same
ref, so wait before starting the second run of each workflow.

Then validate these cases:

1. Use `gh run list --branch ci-opt` and `gh run view RUN_ID --json jobs,createdAt`
   to compare each job and build/setup step with the baselines above. Include cache
   restore/save overhead and separately record start delays. Check Linux container
   stats and native sccache post-action stats, verified SDK-hit messages, unchanged
   test counts (including all 81 caide assertions), audits and measurement artifacts.
   Read the new resolver phase markers in the Actions UI before planning a split.
2. Push another small C++ edit on the same branch. The outer object key should
   restore the previous compatible prefix; affected objects must miss while
   unchanged ones hit. Change a generated-header input and confirm invalidation
   too. Check distinct keys for fork/non-fork, SDK revision, platform and compiler.
3. Use a disposable branch revision with the cache actions disabled, and compare
   test outcomes/artifact contents with warm runs (allow documented timestamps and
   timing measurements to differ). On another disposable revision, insert a cache
   corruption step after setup that overwrites one downloaded SDK part; acquisition
   must redownload it, never extract the altered bytes. The local fixture tests
   already exercise this recovery and fresh-download checksum rejection.
4. Open a docs-only PR based on the optimization branch (so the diff contains
   only documentation). Core/matrix/spike must report all their former check names,
   including `resolver (linux, clang)` and spike `summary`, using only Ubuntu.
   Confirm branch protection is satisfied. Add a code change and confirm the same
   names now execute on all original platforms, with macOS failures still blocking.
   A caide README/PORT edit must run tests, as must a code-to-doc rename.
5. Dispatch `gh workflow run library.yml --ref ci-opt` to check the unchanged data
   integration. Run `gh workflow run drift.yml --ref ci-opt -f claims=reproduction -f profiles=cses-gcc13-cpp23`
   to verify that maintenance reproduction bypasses both
   new diagnostic cache steps and still compares regenerated evidence normally.
   The unchanged retry tests cover unassigned versus real failed jobs; observe a
   natural unassigned-run retry if one occurs rather than forcing cancellations.

The remaining risk is performance variability and untested hosted-runner/tool
integration, especially sccache on Windows, native ARM and manylinux. Setup or
server failure should cost cache hits rather than check coverage; verify those
fallbacks on the branch. Small spike/audit builds may see no net improvement.
Increasing parallelism, caching installed apt trees, or caching generated data
was deliberately avoided. Existing checkouts are already shallow by default.
Making macOS checks non-blocking could reduce code-PR waiting time but would allow
macOS regressions to merge; that is a separate policy choice and is not implemented.

Changed files: `.github/actions/build-cache/action.yml`,
`.github/workflows/{changes,ci,matrix,spike,release,profiles,llvm-audit}.yml`,
`ci/cache/{identity,enable}.py`, `ci/changes.py`, `ci/test_ci_opt.py`,
`ci/llvm/{acquire.py,common.py,in-container.sh,linux-resolver.sh}`, `.gitignore`,
and this report. No commits or remote writes were made.
