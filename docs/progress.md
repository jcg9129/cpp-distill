<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Progress

Where cpp-distill stands, so a new session can continue from the repo alone.
Design: [`design.md`](design.md) (approved v8). Reviews of each design round:
[`reviews/`](reviews/).

## How work is done

- Every design or significant decision is challenged by Codex (`peer ask
  --with codex --model gpt-6-astra --effort high --timeout 1200`) before it is
  final. Codex writes the code (`peer work --with codex --model gpt-6.1-sol
  --effort high --timeout 3600`, in its own worktree) and diffs get an
  independent `peer review --with codex ... --timeout 1200`. `--timeout` is
  required, in seconds (30–14400) per attempt;
  Claude (Opus) reviews the diff, coordinates and reports to the user. `peer`
  replaced the older `codex-run` (user, 2026-12-27); `codex-run` in dated
  reviews is historical.
- Claude pushes feature branches, opens PRs and merges them when CI is green,
  as squash merges unless splitting makes sense.
- LLVM is only ever built on GitHub runners. The development VM is shared and
  small: one heavy job at a time.
- Build output and artifacts are deleted as soon as the work they served is
  merged or abandoned (user, 2026-12-03), in the VM and on the Mac. Reports and
  logs that docs link to may stay. Codex briefs that build or download must end
  with this cleanup. It covers:
  - VM-local `~/.cache/distill-build/<task>/`: `build/`, the LLVM SDK in
    `spike-work/`, `tmp/`, temporary atl clones and bare repos;
  - the mounted project folder (stored on the Mac): `build/`, downloaded CI
    artifacts, generated outputs; nothing untracked is left behind;
  - Codex worktrees in `~/.persist/codex-worktrees` (stored on the Mac), once
    their work is merged or discarded: removed with `git worktree remove`
    after checking that no uncommitted work remains, never with
    `git worktree prune`;
  - CI artifacts downloaded to the session scratchpad, and temporary remote
    branches such as `sweep/*` after their run.

## 2026-12-31: readable blank-line squeezing

Uncommitted changes add `--squeeze-blank-lines` to CLI parsing, help and pipeline
options. A shared protection mask with `compactWhitespace()` preserves comments,
literals and entire spliced logical lines. Only runs of two or more unprotected
blank physical lines collapse to a truly empty line; single blanks and all other
layout stay byte exact. A collapsed run retains its first line's newline,
including when its last blank line was unterminated.

The checked `squeezed` stage follows `unmarked`, using exactly
`lineMarkerObservations()` as its position proof, the token invariant,
preprocessing comparison, judge build and samples. Speculative preparation,
deadlines and `--verify=final` deferral retain the best checked predecessor on
failure. The result field and diagnostic say `squeezed` / `blank lines squeezed`
or `kept: <reason>` / `blank lines kept`. Compaction and name shortening subsume
the option completely: no extra rendering, check or outcome field is published.

Coverage adds renderer boundary/protection/idempotence tests, parsing and
conflict tests, pipeline acceptance/refusal/failure/deferral checks, unchanged
combined-option checks and serial/parallel equivalence. Three real-worker/CLI
fixtures cover acceptance, `__LINE__` refusal and compaction subsumption.
README and the options guide include the flag and a readable-submission recipe.

Verification: the requested LLVM-free Release configure succeeded, followed by
`cmake --build /home/agent/.cache/distill-build/sq -j3` and
`ctest --timeout 600 -j2 --output-on-failure` in that directory. All 16 CTest
entries passed (269.51 seconds, zero failures), including all eight new squeezing
tests and the extended rendering deadline test. Build/test concurrency was
reduced because other sandbox jobs were active. `git diff --check` and the CLI
test script's Python syntax check passed. The build directory
`/home/agent/.cache/distill-build/sq` and generated `ci/library/__pycache__` and
`ci/extensions/__pycache__` directories were deleted by exact path.

No commit was made; changes remain uncommitted in this worktree. No local
verification or cleanup remains pending. Next step: review the diff and let CI
run the real Clang worker/CLI fixtures; the SDK worker was neither built nor
downloaded locally.

## 2026-12-30: opt-in timing trace (PR K)

Uncommitted changes add `--timings FILE` and the `DISTILL_TIMINGS` default
(the flag wins). A thread-safe, run-owned tracer captures steady-clock intervals
for every step/current-step change, actual process invocation and main-process
inline/comparison/resolution/configuration/render/retention phase. Timing ids
follow process records through buffered attempts and rollback snapshots; final
consumption marks retained records, leaving abandoned attempts discarded.
Condition-worker children also follow their caller's snapshot despite having no
report process record. Reused probes produce no execution event.

Pruning workers receive an extra trailing `--timings <input>.timings` pair only
when enabled. Worker scopes cover setup, ParseAST, extraction/constexpr analyses,
the second pass, cache lookup/store and serialization. The parent reads the
private sidecar before temporary cleanup, adding worker offsets to the actual
parent-recorded invocation start. Timing data is outside serialized models,
cache identities and reports; reports may show the additional worker argv.
The CLI reuses its alias check for input/output/report protection and writes
JSONL after all publication and diagnostics, including failures. Trace I/O is
best effort and preserves the exit status. `docs/options.md` documents the
format and `python3 docs/timings.py FILE` prints grouped step wall spans and
overlap (including discarded children).

Verification: seven focused timing tests passed with the fake runner and the
real CLI linked to test-only Clang stubs. Coverage includes disabled argv,
records/report/progress/artifact equivalence, cache/no-cache worker argv,
accepted/discarded speculative analysis and rendering, actual execution times,
timeouts/exceptions, malformed/missing sidecars, concurrent phases, escaping,
failed/successful CLI publication, environment precedence, unwritable paths and
normalized/hard-link/symlink aliases. The requested LLVM-free Release configure
and `cmake --build /home/agent/.cache/distill-build/prk -j3` succeeded;
`ctest --timeout 600 -j2` passed all 16 entries (205.15 seconds, zero failures).
A separate JSON parser/timeline smoke check passed with the real CLI and Clang
stubs in merge-only and no-prune modes: artifacts/statuses matched untimed
runs, condition-worker events were retained, and the timeline printed correctly.
`git diff --check` passed. The build directory
`/home/agent/.cache/distill-build/prk`, its smoke fixtures, and generated
`ci/library/__pycache__` and `ci/extensions/__pycache__` bytecode were deleted
by exact path. Only the new timing sources, tests and documentation are
untracked; no local verification or cleanup remains pending.

The `src/clang` changes are unbuilt here: LLVM is unavailable and was neither
built nor downloaded. Next maintainer step: review the uncommitted diff and let
CI build the worker and run the real Clang/worker suites, including timed cache
hits and second-pass extraction. No commit was made.

## 2026-12-30: cheaper condition resolution and configuration selection (PR L)

Uncommitted implementation changes are confined to `src/core/resolve/resolve.cpp`
and the new internal `src/core/resolve/facts.h`. `InitialFacts` memoizes the
unchanged `Profile::initialState(name)` for one resolver invocation and returns
references during header transitions. `NamePolicies` memoizes standard-name,
identity-name, selected-library identity and protected-user-name classifications
for that invocation's name lists and selected libraries. It also removes a
conditional-expression copy of the libraries vector on every name/header pair.
Both tables are lookup-only: state maps, traversal and report order stay ordered.
They die before another candidate or demotion rerun starts; no cache is stored
on the mutable public `Profile` or shared between calls. Source-derived facts,
external-provenance checks, header facts and branch joins still read current
path state. Invalidation clears the definition and assigns exactly one origin,
retaining the provenance vector's allocation.

The LLVM-free Release benchmark `tests/unit/resolve_bench.cpp` is an optional
`distill_resolve_bench` target. It inlines ATL's `delaunay/quick.cpp`, loads a
snapshot profile, probes one local flat configuration and exercises the same
`satisfies` rerun used by configuration selection. The existing GCC test oracle
records real answers before timing. Timed runs replay those answers in memory
and check every input (source, requirements, result tokens and deadline) in
order. The 484,047-byte inline has 74 judge + 67 satisfaction calls, 141 total,
and selects the local configuration. Worker/probe/inlining time is excluded.
No workers are removed, combined or cached in production.

Before implementation edits, Callgrind with `--toggle-collect` at the benchmark
functions reproduced the supplied hotspots: regex DFS 25.7% self, allocation
and free about 44%, `isStandardMacroName` 3.3%, plus repeated profile and name-list
lookups. For comparable per-stage totals, the benchmark also supplies client
collection boundaries (when Valgrind headers are available) and dumps around
just the two timed calls. Run those
with `--instr-atstart=no --collect-atstart=no`, without function toggles; the
`.1` dump is resolution and `.2` is selection. These totals include the
in-memory evaluator's input checks. They are a new benchmark baseline, not a
claim to reproduce the original release binary's absolute instruction count.

Cumulative measurements on this AArch64 VM, GCC 15.2, Release `-O3`:

| Cumulative change | Resolve instructions | Select instructions | Resolve median ms | Select median ms |
|---|---:|---:|---:|---:|
| Baseline | 9,308,300,432 | 1,904,872,237 | 843.458 | 258.366 |
| Profile initial-fact memo | 1,638,767,187 | 1,589,428,896 | 217.811 | 232.012 |
| Name-policy memo and library-vector copy removal | 424,900,971 | 375,178,065 | 56.441 | 53.418 |
| Provenance storage reuse | 410,908,006 | 366,474,960 | 61.315 | 57.586 |

Wall medians are nine timed replays after the oracle pass; the four variants
were measured sequentially. The last change reduces instructions another 2.8%;
its wall-time difference is small/noisy and is not a demonstrated standalone
wall-time improvement. Final combined instructions are 93.1% below baseline;
combined wall time is 89.2% below baseline in this run. An alternating-order
repeat (five processes per variant, nine timed replays each) gave medians of
66.318/63.286 ms for the name-policy version and 62.395/60.697 ms with provenance
reuse: 129.604 versus 123.092 ms combined. The small final change is sensitive
to VM noise; the large improvement from the two memos is consistent.
Raw scanning, snapshot-replacement tokenization and closure-body rescanning
still run per resolver invocation. No scan or derived-state sharing between
configuration candidates was introduced.

Every variant's 2,741,806-byte behavior artifact compared byte-identically:
full resolved text, offsets, line maps, decisions, reasons, ordered external
facts and origins, requirements, counts, library provenance, disabled reasons,
rendered reports, selected/not-selected result, and all ordered evaluator inputs
and answers. Artifact SHA-256:
`cdd4ef3799b81fd2e064071d7c958f96b20a18e245b57cea28fe9252970c5374`.
Unit tests compare both memos to the original functions on every Linux and
MinGW fixture snapshot name and edge names. Fresh contexts cover reproduction,
compiler identity, triple, flags, snapshot and ordered command-operation
changes, every library policy, missing/empty lists and modified extension lists.
The existing profile-related subset passed (69 passed, one platform skip).

Reproduce the final benchmark (external inputs are read only):

```sh
cmake -S . -B ~/.cache/distill-build/prl -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build ~/.cache/distill-build/prl -j3
cmake --build ~/.cache/distill-build/prl -j3 --target distill_resolve_bench
~/.cache/distill-build/prl/tests/unit/distill_resolve_bench \
  /tmp/claude-1000/s/522323704575/scratchpad/perf/atl \
  /tmp/claude-1000/s/522323704575/scratchpad/perf/prof/local-gcc15-cpp23.toml \
  ~/.cache/distill-build/prl/bench-tmp ~/.cache/distill-build/prl/result g++-15 9
valgrind --tool=callgrind --instr-atstart=no --collect-atstart=no \
  --callgrind-out-file=$HOME/.cache/distill-build/prl/callgrind \
  ~/.cache/distill-build/prl/tests/unit/distill_resolve_bench \
  /tmp/claude-1000/s/522323704575/scratchpad/perf/atl \
  /tmp/claude-1000/s/522323704575/scratchpad/perf/prof/local-gcc15-cpp23.toml \
  ~/.cache/distill-build/prl/bench-tmp ~/.cache/distill-build/prl/result-cg g++-15 1
ctest --test-dir ~/.cache/distill-build/prl --timeout 600 -j2
```

Verified on 2026-12-30: LLVM-free Release configure/build (`-j3`), both new
memo tests, `ctest --timeout 600 -j2` (all 16 entries passed, 216.58 seconds),
all four behavior-artifact comparisons, the alternating wall-time repeat and
`git diff --check`. No LLVM was built or downloaded. Real Clang worker process records,
end-to-end production reports/diagnostics, multiple real check compilers and
all ATL examples remain unverified here; LLVM is unavailable. The production
worker API, evaluator call sites, configuration-selection loop, checks and gates
are unchanged. The maintainer can run that release-binary comparison on an
LLVM-enabled build. No commit was made. The exact build directory
`/home/agent/.cache/distill-build/prl` (including saved benchmark binaries,
Callgrind dumps, behavior artifacts and oracle temporary roots), local
measurement/build logs, the temporary resolver source copy and generated Python
bytecode were removed by exact path after verification. Only the six intended
source/test/documentation files remain changed; no jobs are running. The next
step is review and the LLVM-enabled release comparison above.

## 2026-12-30: faster pruning-worker analyses (PR G)

Uncommitted changes in `src/clang/constexpr_arms.cpp`, its header and
`src/clang/prune_extract.cpp` share the closed system-evaluation membership
sets between the consecutive D3g/D3i and D3j analyses. The graph reads only
existing AST nodes, SourceManager locations and dialect-derived opaque trait
names. Intervening pruning decisions and target-equal flags are not graph
inputs. Its builder's opaque-trait memo is private to the originating Analysis;
consumers retain separate visitors, discovery/proof caches and diagnostics.
The cache is lazy and local to the combined call, ending before dependency
extraction and constructor probes. D3h builds independently; the second
extraction pass starts with a new AST and cache. No new Clang APIs are used.

Pointer membership guards and lookup-only trait/provenance memo tables now
use hash containers. The system-evaluation graph's unordered closure still
computes the same least fixed point and exports only membership. Ordered
source-range lookups, proof/trace containers and explicit discovery/work
vectors retain their previous ordering. No pruning classifiers or decisions
were removed or weakened; compiler teardown is unchanged.

Verified on 2026-12-30: LLVM-free CMake/Ninja Release configuration/build
(`-j3`), the complete absolute-path `distill_unit_tests` run (450 passed, zero
failed, three platform skips), and `git diff --check`. The initial relative
`./tests/unit/distill_unit_tests` invocation produced one unchanged helper-path
assertion because argv[0] retained `/./`; the absolute-path rerun passed.
`ctest --timeout 600 -j2` passed all 13 entries (229.80 seconds). The build
folder `/home/agent/.cache/distill-build/prg`, test logs and generated Python
bytecode were deleted by exact path after verification. No untracked files
remain and no commit was made.

The maintainer must compile all Clang sources, run `pipeline_pruning`,
`pipeline_clang` and the caide suites, and compare old/new release-worker model
bytes across all atl examples. LLVM is unavailable on this VM and must not be
built or downloaded. Next step: review the uncommitted diff, then run those
maintainer checks; no local checks are pending. Keep the changes uncommitted.

## 2026-12-30: start pruning analysis alongside flat comparison (PR I)

Uncommitted changes start attempt 0 at entry to `checkFlat` when speculation is
allowed, at least three jobs are configured, and two process slots remain.
Analysis reserves one slot; flat comparison/build uses the other slots after
baseline/raw reservations. Two jobs retain the previous start alongside flat's
build; one job retains serial execution. `analyzePruning` shares all preparation,
option flags, native-gate policy and extraction with the serial/retry paths.
Its captured configuration, raw source, published resolution, profile and keep
names cannot change before pruning after successful flat checks. Demotion
publishes its replacement resolution before analysis starts.

The attempt owns its model, process records, diagnostic and exception. Only
`prune()` consumes them, at the serial analysis step after flat records; progress
also remains in serial order. Flat rejection or any abandoned run awaits the
attempt and discards its effects. Native/worker RAII directories disappear
before gate cleanup, preserving baseline > raw > flat failure precedence and
kept-work contents. Non-standard worker exceptions also respect flat failure.
The retry without A16/A18/A19/D3j is serial.

Consumption charges only analysis work against the fresh step budget, excluding
predecessor/slot waits and idle result time. Expired or millisecond-clipped
attempts, and attempts that cannot fit the fresh remaining budget, are discarded
and repeated serially there. A reported timeout that fits that budget is retained,
including a one-shot fault. Native preprocessing and the worker still share one
analysis deadline. The pruning model and `--jobs 1` path are unchanged.

New matrix/deadline tests cover early overlap and the global process bound,
flat preprocessing/comparison/build failures, raw/baseline precedence, worker
failure/error/exception/timeout/caps (including one-shot timeouts), native gate
failures and deadlines, unknown exceptions and cleanup, option/keep propagation,
demotion and both retry outcomes. Native tests use a synthetic audited x86 GCC
probe identity so the native process path runs on ARM too. Comparisons normalize
temporary directory names and the actual launch-time `timeout_ms` echoed in
worker failure context, as process launch timeouts already vary by scheduling;
records retain their effective launch specs and deadline tests check fresh/shared
budgets explicitly. Long tests have matrix/deadline names and a separate CTest
analysis matrix entry, keeping `unit_jobs` fast.

Verified on 2026-12-30 with the LLVM-free configuration
`cmake -S . -B /home/agent/.cache/distill-build/pri -G Ninja -DCMAKE_BUILD_TYPE=Release`
and `cmake --build /home/agent/.cache/distill-build/pri -j3`. The final
`ctest --output-on-failure --timeout 600 -j2` passed 16/16 entries in 230.89 s:
468 unit tests passed, zero failed, and three expected platform skips (Windows
pipe cancellation, macOS close-on-exec, and the shipped x86-64 QOJ identity).
The first full run also passed 16/16 before the final one-shot/unknown-exception
additions. All ten new tests passed three additional focused runs each
(`--filter pipeline_jobs_matrix_analysis_` and
`--filter pipeline_jobs_deadline_analysis_`): 30/30 results, zero failed checks,
zero skips. `git diff --check` passed.

No LLVM was built or downloaded; LLVM-backed worker/CLI extraction, real-worker
performance, and other-platform builds remain unverified. The requested build
directory `/home/agent/.cache/distill-build/pri` and eight generated Python
bytecode files under `ci/library/__pycache__` and `ci/extensions/__pycache__`
were removed by exact path after verification. No commit was made and no
untracked files remain. The next step is reviewing the uncommitted changes in
`src/core/pipeline/pipeline.cpp`, `tests/unit/pipeline_test.cpp`,
`tests/unit/CMakeLists.txt`, and the three updated docs; no local checks are
pending.

## 2026-12-30: loaded-code identity for pruning worker cache (PR J follow-up)

Uncommitted changes in
`/home/agent/.cache/codex-worktrees/cpp-distill-20261230-175359-646918`
close the executable-only cache identity gap. New LLVM-free
`src/core/prune/cache_runtime.{h,cpp}` enumerates actual loaded code using
`dl_iterate_phdr` on ELF, dyld image APIs on macOS, and
`EnumProcessModules`/`GetModuleFileNameW` on Windows. Positive platform
allowlists refuse shared LLVM/Clang, libstdc++ and other non-system objects
with an explicit status reason. Allowed files contribute their paths and
SHA-256 digests in loader order. Digests are memoized per worker across
checks, with canonical-path alias sharing and size/mtime change detection.
ELF also requires loader paths and resolved targets in standard OS library
directories; renaming an arbitrary preload to an allowed SONAME is insufficient.
The vDSO contributes `uname` kernel identity; macOS contributes the OS build
and optional dyld shared-cache UUID. Actual mapped-header membership in the
dyld cache distinguishes cache images from on-disk overrides. Missing identity
information fails closed. Runtime files must be quiescent from process load
through worker completion, as described in design §4.7.1.

`src/clang/cache_worker.cpp` includes that identity before lookup, checks it
again after hit revalidation and before storage (after VFS revalidation), and
checks it during VERIFY recomputation. Changed/new/forbidden objects prevent
reuse or storage. The key also includes `LD_PRELOAD`, `LD_LIBRARY_PATH`,
`DYLD_INSERT_LIBRARIES`, `DYLD_LIBRARY_PATH`, and `DYLD_FRAMEWORK_PATH` with
unset/empty distinctions. `src/core/prune/cache.{h,cpp}` requires the loaded-code
identity and uses schema `cpp-distill-prune-cache-2`; old entries are ignored.
`CMakeLists.txt` builds the LLVM-free runtime component and supplies platform
loader libraries. Unit tests cover every platform allowlist, path/hash/order,
kernel/OS-build/cache-UUID changes, loader environment and old-schema refusal.
The SDK worker harness in `tests/runner/prune_cache_tests.cpp` retains its
miss/hit tests for eligible workers and checks protocol-preserving refusal
(including VERIFY and no writes) for dynamically linked developer workers.

Verified locally on 2026-12-30:

- Requested Release configure:
  `cmake -S . -B /home/agent/.cache/distill-build/prj2 -G Ninja -DCMAKE_BUILD_TYPE=Release`.
- LLVM-free Ninja build with `-j3`, including the SDK-independent worker
  harness compilation; the new runtime component compiled on Linux/AArch64.
- All 12 focused `prune_cache_` unit tests passed.
- `ctest --test-dir /home/agent/.cache/distill-build/prj2 --timeout 600 -j2 --output-on-failure`:
  **15/15 suites passed**, 317.40 seconds on the final code (the earlier run
  also passed 15/15 in 213.41 seconds).
- Temporary Linux runtime smoke programs confirmed stable identity with
  statically linked C++/GCC runtimes, rejection of a real `dlopen` library,
  restoration after `dlclose`, rejection of dynamic libstdc++, and rejection
  of an actual `LD_PRELOAD` library. A library deliberately named `libm.so.6`
  outside OS directories was also rejected after `dlopen`. These exercised
  enumeration and file hashing, without LLVM.

Unverified: all `src/clang` compilation and real worker/CLI cache execution,
macOS/Windows/other-ELF compilation and runtime behavior. No LLVM was built or
downloaded. Next: review the diff and run SDK-enabled CI, including
`ctest --test-dir build-resolver -R '^pruning_cache$' --output-on-failure`;
eligible Linux hit/store coverage requires a worker with statically linked
libstdc++ (dynamic builds intentionally test refusal). Do not build/download
LLVM on this VM.

Final incremental builds, the 12 focused tests, the runtime smoke checks and
the full CTest rerun passed after strengthening the ELF directory rule.
`git diff --check` and whitespace checks of the new files passed. The exact
directory `/home/agent/.cache/distill-build/prj2`, including every temporary
smoke source/library/executable, and the worktree's generated
`ci/extensions/__pycache__` and `ci/library/__pycache__` directories were
removed. No jobs remain running and no commit was made.

## 2026-12-30: opt-in exact pruning worker cache (PR J)

Uncommitted work adds `--cache-dir <dir>`, the `DISTILL_CACHE_DIR` default,
and `--no-cache` (which overrides both), with a report status line. Both internal worker entry
points share `src/clang/cache_worker.cpp`; the parent passes the absolute
directory on argv and reads an input-sibling status file. No cache status enters
the serialized model or worker stdout/stderr. Existing pruning, rendering and
verification gates remain in place. Prepared shortening analysis buffers its
cache status with its other speculative report state.

`src/core/prune/cache.{h,cpp}` implements the LLVM-free key/entry codec,
SHA-256 integrity, abstract observation revalidation, multiple states per key
and concurrent atomic publication. `src/clang/cache_vfs.{h,cpp}` records the
resource-over-real VFS and returned file handles, including negative searches,
full metadata, actual buffer hashes, listings, canonicalization, cwd and other
virtual operations. It records constexpr analysis's physical real_path call
without changing that call's semantics. The executable/input/environment key
also identifies embedded resources. Time-macro expansion, diagnostics, tracing,
non-regular reads, unaudited invocation/pragma paths and unrecorded operations
prevent storage. Hits revalidate every observation; `DISTILL_CACHE_VERIFY=1`
also recomputes and compares exact stdout. The full argument, source/environment
and VFS audits, quiescent-input requirement, conservative refusals and disposable
layout are in design §4.7.1. The repository actually pins LLVM 23.1.5 and C++20;
the brief's LLVM 22/C++23 labels do not change those existing build settings.
The VFS virtual surface was inspected in upstream 22.1.0 and 23.1.5 source.

Verified locally on 2026-12-30 in
`/home/agent/.cache/codex-worktrees/cpp-distill-20261230-172106-316658`:

- Requested LLVM-free CMake/Ninja Release configure and build (`-j3`), including
  compilation of the new Clang-independent CI harness.
- Seven focused `prune_cache_` unit tests passed (key framing/environment,
  binary entries, schema/integrity/corruption, negative/read changes, restored
  mtimes, concurrent writers, CLI precedence, worker argv/status plumbing).
- `ctest --timeout 600 -j2 --output-on-failure`: 15/15 suites passed, 209.56 s.
- After the speculative shortening report-state adjustment, the affected
  `unit`, `unit_jobs_matrix_rendering`, and `unit_verify_final` suites passed
  again (3/3, 82.83 s). Incremental builds passed. `git diff --check` passed.

Unverified: **every src/clang compilation and every Clang/CLI worker test**,
other-platform builds, and actual hit-rate/performance measurements. There is
no LLVM SDK on this VM, and none was built or downloaded. The new `pruning_cache`
CTest is wired only when both real worker targets exist; it covers protocol
identity, header changes with restored mtime, earlier -I and -isystem shadowing,
all three time macros in system headers, successful and forced-failing VERIFY,
corruption, changing parent worker directories, and real CLI hit/disable paths.
The next step is reviewing the uncommitted diff and running the SDK-enabled CI
build and `ctest --test-dir build-resolver -R '^pruning_cache$' --output-on-failure`
plus the existing Clang suites; do not build/download LLVM on this VM.

The designated build directory `/home/agent/.cache/distill-build/prj` and the
created `ci/extensions/__pycache__` and `ci/library/__pycache__` directories were
removed by exact path after verification. No jobs remain running; no commit
was made. New cache source/test files intentionally remain untracked with the
other uncommitted changes for review.

## 2026-12-30: reuse identical compiler probes within one run (PR D)

Uncommitted changes add a Pipeline-owned, success-only parsed probe cache keyed
by effective probe argv, compiler, cwd, inherited environment and all non-timeout
ProcessSpec fields, with generated probe operands normalized. Cache hits retain
all five process records at the requesting step, marked `reused probe`, and
check that step's remaining budget. No cross-run cache or build argv changes.
Startup `-dD -E` joins the initial batch; the batch finishes reading the empty
input before special-builtins preparation rewrites it. Serial execution and
report consumption order remain search/triple/macros/special/startup.

Unit coverage adds fake-runner cache identity, failure/timeout/parse retries,
environment changes, startup batch ordering and two-job overlap, plus Pipeline
reuse visibility, run isolation and expired-step checks. Launch-spec tests now
match actual launches only against non-reused records: hits are intentionally
visible without starting a process. Serial/parallel report comparisons retain
all records and also compare the reuse marker.

Verified on 2026-12-30: LLVM-free CMake/Ninja Release build (`-j3`), the focused
probe selection (36 passed), the complete `distill_unit_tests` run (446 passed,
0 failed, 3 platform skips), and `ctest --timeout 600 -j2` (13/13 passed).
The exhaustive serial/parallel matrices remain enabled. The existing skips
require Windows, macOS, or x86_64 Linux GCC; LLVM/SDK and other-platform builds
were not run. Build directory `/home/agent/.cache/distill-build/prd`, test logs
and generated Python bytecode were deleted by exact path after verification.
No commit was made and no untracked files remain. The next step is reviewing
the uncommitted worktree diff; no local checks are pending.

## 2026-12-29: raw and flat verification build overlap

Uncommitted work in the current worktree generalises baseline speculation to
raw and flat verification builds and changes the default `--jobs` to 2.
`-j 1` retains serial execution; runtime samples and unmodelled compiler flags
retain serial build gates. Each pending build captures its launch spec, output
cap and phase deadline, snapshots the result, and buffers successor progress.
Raw joins after flat preprocessing and before the flat build; flat joins after
pruning analysis/rendering/invariants and before the pruned build, or before an
analysis fallback. Outstanding builds reserve compiler slots, including while
the pruning worker runs. Failure restores the serial snapshot and diagnostic:
baseline has precedence, raw keeps work files, flat falls back to raw without
speculative pruning records or progress.

Tests added for raw/flat failures and success against explicit `jobs=1`,
including reports, result fields and progress, timeout/output caps, runner
exceptions, missing executables, raw failure precedence over flat preprocessing
failure, and flat failure precedence over a pruning `--keep` error. Rendezvous
tests exercise raw versus flat preprocessing and flat versus pruning worker
overlap at jobs 2 and 4, and the global process bound including serial jobs 1.
Existing comparisons now select serial jobs explicitly.

Verified on 2026-12-29: LLVM-free CMake/Ninja Release build (`-j2`), the complete
`distill_unit_tests` run under `timeout 580` (431 passed, 0 failed, 3 platform
skips), and `ctest --timeout 600 -j2` (11/11 passed), all through `sbx-check`.
The skipped unit cases require Windows, macOS, or x86_64 Linux GCC. No LLVM SDK
is available or downloaded, so LLVM-backed CLI/extraction checks remain for CI.
The temporary build directory `/home/agent/.cache/distill-build/prb-1149867`
was deleted after verification. `src/core/prune/prune.cpp` is unchanged. No
commit was made; the next step is reviewing the worktree diff.

## Milestones

| M | State |
|---|---|
| D0 design | done: v7 approved 2026-11-15 after five Codex rounds and the profile amendment |
| D1 distribution spike | done: SDK `llvm-23.1.5-1` published for all five platforms; spike passes everywhere (results in [`d1-spike.md`](d1-spike.md#results)) |
| D2 preprocessing half | implemented through D2e: configurations, preprocess checks and usable `--no-prune` CLI; SDK link/run verification belongs to CI |
| D2a command/process/probe | done (#5): C++20 core with unit tests, green on Linux (posix_spawn and fork paths), macOS and Windows CI |
| D2b scanner/names/inliner | done: text scanner, embedded C++26/C23 name tables, include search and guarded recursion, line-preserving raw output, unit and GCC equivalence/runtime case runner |
| D2c judge profiles and A1 lists | done: strict TOML subset/schema and injected lookup, researched Codeforces/AtCoder profiles, CI-produced snapshots and all four merged A1 inventories shipped; embedded-profile/list and generator tests |
| D2d resolver | implemented: four-state walk/joins and isolated condition inputs, optional Clang evaluator, test-only GCC oracle, adversarial cases and Clang/differential CI |
| D2e validation/pipeline/CLI | implemented: exact configuration probes, directional satisfaction, target/local verification, preprocess checks, no-prune orchestration/report, bounded Clang workers and shared core/CLI cases |
| D3 pruning | D3a–D3d implemented: analysis, rendering, adversarial/checker cases, corpus measurement harness and first-measurement fixes; complete except user corpus measurement, pending SDK CI verification |
| D4a runtime CLI and caide port | implemented: repeated `--verify-run`, individual assertions/reviews for all 81 caide cases; real CLI/extraction execution requires SDK CI |
| D4b compatibility matrix | implemented: five-platform moved-CLI smoke, GCC × six dialects, dependency/minimum-OS audits and Codeforces MinGW cross build checks; execution requires SDK CI |
| D5a release packaging/docs | done: five-platform release workflow, build identity, licenses/notices and user README; fixes in #27; **v0.1.0 published 2026-11-16** |
| D4/D5 remainder | user corpus measurement (keep the user's library and solutions outside the repo and measure with `ci/measure-local.sh`) and fixes from it; any remaining checker work; see design §7 |
| D6 judge profiles v2 | D6a names/aliases (#30), D6b probe/check (#31, #32) and the native fix (#33) done; D6c: CSES (#34), QOJ (#35), Kattis (#36), yukicoder (#42), Library Checker (#44), Timus (#48) shipped; SPOJ (#169, `spoj-gcc16-gnupp23`, alias `spoj`, 2026-12-26, approximate Ubuntu 26.10 GCC 16.2.0); `ucup` alias for QOJ with multiple aliases per profile (#168); Baekjoon (#171, `baekjoon-gcc14-gnupp23`, aliases `baekjoon`, `boj`, 2026-12-26, approximate upstream GCC 14.2.0 image); Luogu parked (see D6 section); UOJ activation prepared (`uoj-gcc10-cpp20`, alias `uoj`); CI data imports pending (see D6 section); further judges researched 2026-12-26 (see D6 section) |
| Profile maintenance | design §4.3.2; drift check (weekly evidence/availability, monthly reproduction) in the drift PR; no binary mirror |
| L1c library facts | part A (#100), part B (#102), once elision (#101), flag coverage (#103); standard integer macro extension implemented, CI data import pending (2026-11-22) |
| Pruning soundness D3d-5…7 | done (#104, 2026-11-20): instantiation-effect closure; A11 `instantiation-effects`; `--no-assume=instantiation-effects` |
| Member pruning D3e | done (#105, #106, 2026-11-20): unused member functions under A12 `library-spelled-members` (worker headers + scanned-build inventory); `--no-assume=library-spelled-members` |
| Compact output and prefetch | implemented 2026-11-22: implicit `__builtin_prefetch` allow-list entry; opt-in `--compact-whitespace` implies marker omission under the existing position/column proof; lexical, preprocessing, build and sample checks; ATL `compact` measurement variant |
| Pruned trimming and readable shortening | integrated 2026-11-24: repeated standard include removal, A14 generated guard removal, opt-in A15 `--shorten-names` after checked compaction; independent opt-outs and protocol 13 |
| Call-based member retention | started 2026-11-20: analysis only (see current state) |
| A16 discarded-arms (D3g) | done (#139–#142, #146): dead `if constexpr` arms replaced by tripwires; portable-condition classifier, argument provenance, target-equal facts, CWG2518 gate |
| A18 constrained-out constructors (D3h) | done (#144, #145, #147): constructors whose requires-clause is unsatisfied in every specialization are removed, with a class-scope tripwire |
| A19 never-instantiated bodies (D3i) | done (#148–#150): template bodies never instantiated become `{static_assert(false);throw;}`; constexpr bodies only for C++23+ judges |
| CTAD Stage 1/2 (D3g/D3h CTAD, D3j) | done: Stage 1 (#158), Stage 2 (#159, D3j arity-dead deduction guides) |
| Typedef resolution and identity operands (D3g/D3h) | implemented on branch `typedef-identity` (2026-12-05); review [`reviews/2026-12-05-typedef-identity.md`](reviews/2026-12-05-typedef-identity.md) |
| GCC code-generation attributes (policy D3e-1) | done (#165, 2026-12-26): `noinline`, `cold`, `flatten` and argument-free `malloc` on function declarations no longer disable pruning (atl edac5c0: 25 flat fallbacks); `malloc(deallocator)`, statement forms and `hot` still disable; an attribute nested in another attribute's tokens disables |

## Current state (2026-12-31, v0.5.1)

v0.5.1 is being prepared from main f333875 (#223). Since v0.5.0 (tagged at
c749ca8):

- #222: `--squeeze-blank-lines` keeps one empty line per run of blank or
  whitespace-only lines, as a checked rendering after marker removal. It
  implies `--no-line-markers` and needs only its proof; `--compact-whitespace`
  and `--shorten-names` subsume it and are unchanged (user request via the
  cpforge session, for readable submissions).
- #223: `unit_jobs_deadlines` gets the 300 s matrix timeout (it takes
  200–230 s on the macOS runner).

## State at v0.5.0 (2026-12-31)

v0.5.0 (tagged at c749ca8) added these changes since v0.4.1 (tagged at
e1aa0a9):

- Speed (#205–#214, #218, #220): verification builds, rendering builds, the
  baseline build, raw/flat checks and the first pruning analysis overlap;
  identical compiler probes are reused within a run; preprocessed-output
  comparison, scanning, system-header extraction and condition resolution are
  cheaper. Every check still runs and outputs are byte-identical to serial
  runs. A typical `#include <bits/stdc++.h>` run went from ~9 s to ~3.5–4 s
  (quiet arm64 VM, `--jobs 4`). Default `--jobs` is the hardware concurrency
  clamped to 2–4; measured `-j 6/8` was not faster on 6 cores.
- New options: `--cache-dir DIR` / `DISTILL_CACHE_DIR` (opt-in exact cache of
  pruning-analysis results, #215, #219), `DISTILL_JOBS` (default `--jobs`,
  #216), `--timings FILE` / `DISTILL_TIMINGS` (JSONL trace of steps,
  processes and worker phases; `docs/timings.py` prints it, #217).
- Pruning: allowlisted profile `-Wl,` options and `-f[no-]strict-aliasing`
  (#195), audited judge link libraries such as `-lstdc++exp` (#198), pruning
  under `-march=native` with the A21 x86-64 baseline and native gate
  (#199, #201), A22 x86-64 SSE math for approximate profiles (#203).
- Inliner: checked stubs after opaque headers replace the once-copy limit
  (#197, #200).

Remaining speed levers (not pursued): the pruning worker's Clang parse
(~1.5 s typical; a PCH/preamble was rejected because replay cannot be proven
byte-identical) and the mandatory pruned build (~1 s).

## State at v0.4.1 (2026-12-27)

v0.4.1 (tagged at e1aa0a9) added these changes since v0.4.0 (tagged at
669162d):

- #174: Ubuntu 20.04 (focal) `g++-10` 10.3.0 acquisition for UOJ, using
  snapshot `20230302T000000Z` and all 36 exact co-versioned/dependency
  package versions. Modern host tools are kept separate from the captured
  compiler, headers and runtime; acquisition, availability and A1 scanning
  share the locked package plan. The drift workflow self-test also accepts
  in-repo composite actions after checking that their external actions are
  pinned; matrix workflow integration preserves the docs-only changes job.
- #177: UOJ `uoj-gcc10-cpp20` (new alias `uoj`), approximate Ubuntu 20.04
  GCC 10.3.0 snapshot in strict C++20 mode (`__cplusplus=201709L`).
  CI-produced predefined macros, probe expectations, A1 inventories and
  singleton L1c library facts are imported. Exact judge build identity is
  unverified, and the observed custom-test output cap prevents a full
  judge-side DPROBE check. No existing bundled alias moved since v0.4.0.
- #177 also raises the L1c embedded-source budget from 1,200,000 to
  1,400,000 bytes for the GCC 10 major. GCC 10.3 libstdc++ leaves
  `__cpp_lib_to_chars` undefined pending floating-point charconv support;
  without a definition or absence agreement, the resolver keeps it unknown.
  The raw-string directive fixture uses line splices for GCC 10 compatibility.
- A18 now refuses constrained-out constructor removal when either the judge
  or checking compiler is GCC 10 (`GCC 10 unverified`); constructors are
  retained pending certification of early-Concepts/tripwire behavior.
  A16/A19 remain closed (`CWG2518 not listed`), and D3j retains its
  pre-C++23 inherited-guide gate. Other pruning remains available; GCC 10
  compiler oracles and applicable compatibility fixtures cover the new profile.

The fallback ladder is: pruned → pruned without A16, A18, A19 and D3j → flat.

Baseline (atl main 7439159, CSES, x86_64, `short`, all 155 examples pruned
and run ok; table `~/.persist/handoff/atl-main-7439159/summary.tsv`): total
4,331,807 B; the 23 realistic problems total 1,294,109 B, 5 under 49,152
(largest: composition-of-formal-power-series 72,084,
dynamic-tree-vertex-set-path-composite 71,376, down from 84,670 at v0.2.0).

atl `edac5c0` (2026-12-25, 74 commits after 7439159; CSES, x86_64, `short`;
tables `~/.persist/handoff/atl-main-edac5c0/summary.tsv` for v0.3.0, sweep
51832615048, and `~/.persist/handoff/atl-edac5c0-d3e1/summary.tsv` for #165,
sweep 51872108003). With v0.3.0, 25 of 170 examples fell back to flat (total
8,753,361 B): atl's new `[[gnu::noinline, gnu::cold]]`, `gnu::malloc` and
`gnu::flatten` were unsupported. With #165, 169 of 170 are pruned and run ok,
total 6,576,993 B, 107 under 49,152; the 23 realistic problems total
1,471,812 B, 4 under 49,152 (largest: dynamic-tree-vertex-set-path-composite
96,087, dynamic-tree-subtree-add-subtree-sum 85,465). The remaining growth is
atl's: the 135 examples pruned in both v0.3.0 sweeps grew 16.95% (none shrank)
with the same binary, and the graph examples (atl graph rewrite #53–#102) are
2–4× their baseline (lca-path-sum 20,433 → 81,703; in it only 12 declarations
are kept for a source directive, e.g. the `#if defined(__GNUC__)` around an
attribute). `euler-tour-tree-basic` fails distill's baseline build with the
CSES judge's GCC 13 (the unmodified example, before any distill change):
GCC 13 rejects the member `n_` inside the disabled `atl_assert`'s `sizeof` in
the generic lambda of `assign_parents` (euler_tour_tree_core.hpp:592). The
same example compiles with GCC 15, GCC 16 and Clang 22, and atl supports only
GCC 15+/Clang 22+, so this is a GCC 13 incompatibility, not a distill or atl
bug; an atl workaround is the atl side's choice.
The atl library is shrunk by a separate session; sweeps use atl main and
temporary `sweep/*` branches deleted after each run.

Parked: `std::same_as` on stable arguments as portable (<2 KB on atl);
statement macros in D3i bodies (≤0.25 KB); `is_ready_made` specializations
(<1 KB); constrained-template portability when its own constraints are
portable (atl side resolved it in #49).

Open items: drift issues #114–#122 (library, all nine profiles) come from the
MSYS2 rebuilds imported in #164; close them after the next green Profile
maintenance run. #71–#79 were closed by the user on 2026-12-25. The repo
token cannot write issues (`closeIssue`/`addComment` are refused), so closing
stays with the user.

## Profile link and strict-aliasing pruning options (2026-12-28)

From the atl sweep at 68ab30e (judge compilers), first of the pruning-gate items:

- Profile `link` options made only of `-Wl,` stripping (`-s`, `--strip-all`),
  `--as-needed`/`--no-as-needed` and a decimal `--stack` are harmless for pruning.
  Forced symbols (`-u`), archive controls and search paths (`-L`, `-R`, `-rpath`,
  which can shadow harmless libraries) still disable it. Compile commands still
  reject `-Wl,`; build argv is unchanged. Soundness: design.md §4.1.
- `-f[no-]strict-aliasing` is harmless (code generation only); Timus drops its
  `inert` entry, and only the digest framing of its probe expectations changes.
  `library.cpp::harmlessFlag()` is unchanged (scan identities).
- Pruning still needs the remaining blockers: Codeforces `-lstdc++exp` (audited
  libraries, next), Timus `-march=native`.
- Verified locally: build, 11 ctest suites, ci/profiles (84) and ci/drift (65)
  Python tests; SDK-backed pruning suites run in CI. Codex review: no findings.

## MinGW once-DAG expansion bound (2026-12-28)

- atl sweep at 68ab30e: 23 examples on each Windows profile (codeforces, timus)
  ended `output size limit exceeded`. Cause: MinGW ships `<intrin.h>`, so atl's
  include of it inside an unresolved `_MSC_VER` branch is found. That clears
  every once fact, so the shared header DAG is re-expanded: 270 MB for
  convolution-quick, simulated on Linux with a discoverable `<intrin.h>`.
- Fix: at most 16 full copies per once identity. Later copies become
  `#ifndef <guard>` / `#error` / `#endif`, which compiles only when the omitted
  body would be skipped, so it fails closed (design §4.4). After: raw 2.2 MB,
  Codeforces-profile flat 185 KB; original, raw and flat give identical output.
- A seven-node regression test fails before and passes after. The 11 CTest
  suites (normal and fork) and 551 Python tests pass locally. Windows and SDK
  runs come from CI. Codex review: no findings.

## Audited judge link libraries (2026-12-28)

Second pruning-gate item from the atl sweep at 68ab30e: Codeforces' `-lstdc++exp`.
- Profile key `link_audit`. `ci/profiles/link_audit.py` inventories the undefined,
  weak and common symbols of each non-default `-l` static archive, using the judge
  toolchain's `nm`/`c++filt`. An audited `-l` and `-Wl,-u,SYM` (when SYM is reserved
  or a bind) become harmless. Each non-reserved bind is never removed (all
  overloads of a mangled function; global variables for an unmangled name) and
  excluded from name shortening. Worker protocol 24.
- Limits: static archives only (shared objects can be preempted by executable
  definitions); the generator fails on a non-reserved mangled data or special-name
  bind, which distill cannot root. Soundness: design.md §4.1.
- Codeforces audit imported from the first CI artifact (L1c run 52287215030):
  `libstdc++exp.a` certified; binds are 25 libc functions,
  `handle_contract_violation` and global `operator new`/`delete`. Codeforces prunes
  once this merges (confirm with an atl sweep).
- Verified locally: Release build, 11 CTest suites, 286 Python tests (incl. a
  real GCC 15 `libstdc++exp.a` audit). ci/library pytest, SDK extraction and
  MSYS2 generation: CI. Implementation Codex (gpt-6.1-sol); archive-only and
  data-bind limits added in review.

### Link-audit soundness follow-up (2026-12-28)

From an independent review of the first version:
- Generation requires `-static`, passes the profile's `-m*` flags to archive lookup,
  and refuses a non-empty `__USER_LABEL_PREFIX__`. Classification requires `-static`
  for audited libraries; on i386–i686 Windows targets, audited libraries and forced
  symbols stay blocking. Every mangled `-Wl,-u` symbol needs an explicit bind.
- Common (`C`) symbols are inventoried. Mangled data and non-reserved conversion
  operators fail generation.
- Reserved mangled symbols are checked for user specializations on their
  `c++filt -p` form (template arguments; parameters of non-template std functions
  are irrelevant, e.g. POSIX `stat`). The local GCC 15 `libstdc++exp.a` audit passes.
- Verified locally: Release build (-j1), 11 CTest suites, ci/profiles, ci/drift and
  ci/matrix Python tests. Coverage: `ci/profiles/test_link_audit.py`, the audited
  library tests in `tests/unit/validate_test.cpp`; policy: design §4.1.

## Native model: x86-64 baseline (A21, 2026-12-28, PR 4 step 1)

User decision 2026-12-28: under `-march=native`, the judge's x86-64 CPU has the
x86-64 baseline ISA, superseding the 2026-11-17 "SSE baseline stays in the model".
- Source audit (GCC 13.2/14.2/15.2): 97/112/98 names are baseline-fixed and leave
  the model (232/264/265 remain), each with a source chain in
  [`reviews/2026-12-28-native-baseline-audit.md`](reviews/2026-12-28-native-baseline-audit.md).
  Among them: default new alignment 16, atomic lock-free values, `__FLT_EVAL_METHOD__` 0,
  extended float types and both interference sizes (64). Still varying: optional ISA
  and FMA macros, CX16, `__BIGGEST_ALIGNMENT__`, `__FLT_EVAL_METHOD_TS_18661_3__`.
- libstdc++ use sites of the remaining names:
  [`reviews/2026-12-28-native-header-audit.md`](reviews/2026-12-28-native-header-audit.md).
  The remaining library hazards are experimental SIMD and the SSE3 GNU
  normal-distribution `__generate`. The report ends with the gate's exclusion list.
- Existing snapshots keep these names `unknown` (the loader accepts retired
  names only as unknown) until profiles CI recaptures timus and library-checker
  with their exact toolchains.
- **Next:** exact-toolchain CI recapture after the step-3 gate below.

## Native pruning gate (A21, 2026-12-28, PR 4 step 3)

Implemented in `src/core/prune/native_gate.cpp`, called before extraction and
shortening. Only matching GCC 13.2 MinGW / 15.2 Linux ISO C++23 check
configurations with paired inventories can pass. Scope, headers, raw user
tokens, attributed `-E -dU` consultations and expanded `-E -dD` user tokens
all fail closed; reported alias replacements are checked too, and
macro-definition dependency closure also catches queries
manufactured by system concatenation wrappers. All user pasting and attribute
name identifiers are conservatively excluded. Success removes only the native
pending block; argv, `hostDependent()`, unresolved facts and other gates stay.
Design §4.7 records the first-consultation lemma and audit dependencies.

Local GCC 15.2 is aarch64: `-dU` omits undefined `#if __AVX2__` (also through
ALIAS, whose definition alone appears) and token-pasted `__has_builtin` queries.
Fixtures cover the x86 inventories; real compiler coverage is plumbing only.
Current snapshots still leave retired names unknown: the resolver regression
confirms they can independently block pruning. Recapture makes allowlisted
retired facts (e.g. `__SIZEOF_FLOAT80__`) usable; atomic defaults remain unknown
in approximate profiles even with new stored definitions. No recapture was performed.
profiles.yml already fully regenerates both acquisitions and uploads importable
snapshot/probe/library artifacts plus markers; a regression guards those routes.
Timus also has unrelated existing semantic/link pruning blocks, which this gate
preserves. Next action for the maintainer after review: run profiles.yml for
`timus-gcc13-cpp23,library-checker-gcc15-cpp23` in CI, inspect/import its regenerated
artifacts, and run the SDK/x86 suites.

Validation (2026-12-28): LLVM-free Clang builds use `-O0 -DNDEBUG` and `-j1`.
All 11 CTest suites pass in both normal and fork process configurations (the
first normal run exposed one stale AtCoder reason expectation; after correction
its unit suite passed on rerun). All 551 Python
tests pass across profiles (84), drift (65), matrix (17), extensions, release,
retry, ATL sweep, LLVM tooling, CI selection, measurement and library tests.
The 12 gate tests include all 497 remaining model names in the two approved
versions, fixtures for the x86 gate, multiline source locations and real GCC
15.2 AArch64 preprocessing. No step was killed. SDK and real x86 judge suites
were not run locally; snapshots were not recaptured.
The changes are unstaged and uncommitted against `b84bb88`. No jobs remain.
Builds and CTest logs remain under `build/` and `build/fork/`; temporary probes
and the worktree-local Python environment were removed.

Snapshots recaptured in profile CI (L1c run 52301449710) and imported:
`timus-gcc13-cpp23` and `library-checker-gcc15-cpp23` predefined and probe
expectations. Diff checked: only `unknown native-model` states of retired names
changed, each to its baseline-fixed value or to absent (40 definitions per profile;
MinGW `__code_model_medium__ 1`). The resolver regression now checks that the
recaptured profiles know these names (e.g. `__SIZEOF_FLOAT80__`).

## Native gate revision 2 (2026-12-29)

The Library Checker atl sweep (GCC 15.2, run 52368494742) kept all 170
examples flat on the native gate: 66 ordinary identifiers named like attributes
(`uint64 const target`, `mode`), 58 `max_align_t`'s `__aligned__` in GCC's
`stddef.h` (GCC-internal directories were untrusted) and 43 glibc
`bits/fp-fast.h` consultations of `__FP_FAST_FMA`. Revision 2 (design §4.7):

- attribute names are forbidden only inside attribute specifiers (bare
  `aligned` only), on raw and expanded user tokens; macro bodies are
  context-aware in the dependency closure; target/optimize pragmas stay blocked;
- GCC-internal directories are trusted; intrinsic headers must lie on the
  `<random>` SSE3 branch, which now has its own rules (below);
- a raw scan of every traced system file closes the `-dU` gap for C/CRT and
  other headers: each model-name spelling must be an audited site
  (`opt_random.h`, `pmmintrin.h`, glibc `fp-fast.h` matched whole, `math.h`
  comment, GCC `float.h`), and system directives that could paste a model name
  or query a CPU builtin block. `FP_FAST_FMA{,F,L}` are derived model names;
- `-dU` records are printed late by GCC (at the next text line or `#define`),
  so an audited name's own record is accepted while its site was active.

New finding: the SSE3 branch of `<random>` is not confined to `__generate`. It
includes `pmmintrin.h` → `emmintrin.h`, `xmmintrin.h`, `mmintrin.h`,
`mwaitintrin.h`, `mm_malloc.h`, and on GNU/Linux the libstdc++ `<stdlib.h>`
wrapper, whose `using std::abs; using std::div;` changes global overload sets
only on SSE3 CPUs. The gate forbids the reserved intrinsic names, blocks other
first inclusions on that branch, blocks global (non-`std::`) `abs`/`div` when the
wrapper first appears there, and blocks hosts without SSE3. On Library Checker
this keeps programs that use unqualified `abs`/`div` flat; Timus (MinGW, wrapper
included earlier by `<cassert>`) is unaffected.

Evidence: the gcc:15.2 image layers (profile digest) and the WinLibs GCC 13.2.0
r4 archive (profile SHA-256) were extracted to the session scratchpad; the
audited files are byte-equal to upstream GCC `releases/gcc-{13,15}.2.0` and glibc
`glibc-2.41`. Traces were emulated with local AArch64 GCC 15.2 (`-undef
-nostdinc`, snapshot predefined macros, judge search order, no/SSE3-only/all ISA
macros); the gate passes on them for `<bits/stdc++.h>`, `<random>` and `<cmath>`
programs, blocks global `abs` on Linux only, and blocks the no-SSE3 host. Not
verified on a real x86 judge or SDK build; the sweep should be rerun in CI.

Validation (2026-12-29): LLVM-free Release build (`-j2`), all 11 CTest suites,
Python suites profiles (96), drift (65) and matrix (17) pass. 15 gate tests.
Codex review (gpt-6.1-sol, high): two findings fixed (`aligned()` means the
biggest alignment; CPU-builtin names reached through system macro aliases in
system directives).

## Once stubs after opaque headers replace the copy limit (2026-12-28)

- Regression from #197: the Codeforces atl sweep at 68ab30e (run 52294410646,
  MinGW GCC 14.2) failed 23 examples with the expansion-limit `#error`. Twelve
  had passed before #197; the other 11 had hit the output limit.
  Reproduced on Linux with a found fake `<intrin.h>` and MinGW-like `-D/-U`.
  In crt-quick, with no limit, `assert.hpp` has 31 copies, 28 inside user
  conditionals. The first reached copy is the 19th, so with the limit of 16,
  3 stubs were reached. All 12 examples reproduce it locally (2–18 reached stubs).
- Fix (design §4.4): a second fact set records that a generated wrapper for
  the file was already processed on every path. Found non-standard headers do
  not clear it. Such sites become `#ifndef G` / `#error` / `#endif` stubs,
  which are sound without any fact. The per-file limit of 16 copies is
  replaced by a 16 MiB budget for repeated once copies
  (`InlineOptions::maxRepeatedOnceBytes`). No protocol or report change.
- After (Linux, fake MinGW system dir): all 23 examples flatten, raw
  118–480 KB. At most 3 copies per header, and no stub is reached in
  MinGW-like `-E`. Original and raw `-E -P` tokens are identical under the
  MinGW-like and native Linux macros. convolution-quick (270 MB before #197,
  2.2 MB with it) is now 251 KB.
  Host `-fsyntax-only` with the MinGW-like macros fails identically for the
  original and raw sources in 16 of the 24 checks, in aarch64 libstdc++
  `atomic_wait.h`. Native Linux `-fsyntax-only` of every raw file passes.
- Tests: atl-pattern regression (24 skipped `_MSC_VER` copies with found
  `<intrin.h>`, and 24 copies in separate skipped groups); conditional
  Fibonacci DAG bounded by the budget, unbounded run hits the output limit.
  Windows confirmation is the next Codeforces/Timus atl sweep.

## D1 findings (2026-11-15)

- The official LLVM 23.1.5 archives (Linux x86_64/arm64, macOS arm64,
  Windows x86_64; none for macOS x86_64) contain every library we need, and
  Windows uses the static CRT (LIBCMT). But their CMake exports require zlib
  and zstd at link time (`LLVMSupport` links `ZLIB::ZLIB` /
  `zstd::libzstd_static`), so using them means bundling those statically.
  Our own SDK builds disable both.
- GitHub API calls from runners must be authenticated: anonymous calls hit
  the shared 60/hour limit.
- Workflows with `workflow_dispatch` must be on `main` before they can be run;
  the token needs Actions: read and write.
- Our static SDK builds take 42–98 min per platform on the free runners and
  stay under 3 GB peak RSS per process; archives are 68–103 MB. The linked
  spike executable is 40–86 MB.
- The release `publish` job's `GITHUB_TOKEN` is refused (HTTP 403) when it
  creates a release, cause not yet known; see [`d1-spike.md`](d1-spike.md#results).
- AlmaLinux 8 images ship `coreutils-single`; don't install `coreutils` there.


## D2c follow-up (2026-11-15)

- Shipped profiles include the byte-identical CI snapshots: Codeforces from
  `profiles.yml` run 43771140647 (approximate), AtCoder from run 43768705680
  (reproduced). Missing named snapshots still fail instead of silently downgrading.
- Codeforces: GCC 14.2 MSYS2/MinGW-w64, `c++23`; AtCoder: GCC 15.2.0,
  `gnu++23`, after the June 2026 update. Judge sources and inferred facts are
  recorded in `data/judges/`. AtCoder's reproduced build confirms its target
  spelling; its OS release and judge-side architecture inference, plus Codeforces'
  target spelling and patch level, retain their UNVERIFIED notes.
- All four merged A1 lists (glibc, libstdc++, mingw-w64 and macos-libc) from
  `extensions.yml` run 43768709866 are shipped byte for byte, replacing local-only
  scans and placeholders. Every inventory is nonempty. Linux C++ profiles select
  both glibc and libstdc++; default no-profile recursion uses all four inventories.
- Remaining D2 work: resolver state/closure/evaluation and adversarial cases;
  validation configurations including preprocess checks; the usable `--no-prune`
  CLI. D2c supplies components, without wiring CLI judge selection prematurely.
- FIX1 implements the approved v7 amendment: ordered compile flags, separate link
  options and build provenance; strict per-name snapshots; four-state facts with
  reproduced/approximate modes and a commented approximate allow-list; embedded
  GCC 14.2/15.2 special-builtin and x86 native-dependency inventories.
- Snapshot tooling uses the full effective command, line markers for startup
  provenance (stdc-predef.h only), special-builtin probes and native CPU sweeps
  with outside-model failures. `libraries` explicitly selects independent sets.
- Extension generation now follows textual include/include_next reachability from
  the standard-header list and all ext/pb_ds headers, including inactive includes.
  Merged CI results: glibc 1505 names, libstdc++ 167, mingw-w64 409,
  macos-libc 600. Computed includes are not followed.
- Codeforces publishes only "GNU G++23 14.2 (64 bit, msys2)"; its MSYS2
  package revision is unknown. The profile omits `build` and uses available GCC
  14.2.0-3 as `snapshot_compiler`, producing an approximate snapshot with
  `reproduced: no`. All 16 locked compiler/dependency archives were downloaded
  and their `.PKGINFO` depend/provides closure checked against the live listing.
  CI validates that closure before installing exact files with `pacman -U`.
- AtCoder CI builds GCC 15.2.0 from the published recipe on ubuntu-24.04, using its
  configure options and a recipe-hashed compiler cache. Run 43768705680 confirms
  `-dumpmachine` is `x86_64-pc-linux-gnu`.
- Embedded-profile tests cover judge facts, command/A4/A5 provenance, approximate
  allow-list behavior (including `__has_include` definedness) and native uncertainty.
  Embedded-list tests load all inventories and check extension and user macro names.
- Resolver and validation orchestration (§4.5–4.6) remain subsequent D2 implementation;
  target verification will require exact probes and no unresolved native host.

## D2d resolver (2026-11-16)

- `resolve/` turns inliner output into line-preserving flat text, with decisions
  for every conditional directive, external macro/arithmetic requirements,
  reason counts, disabling reasons and the unknown-in-user-code precondition.
  Header and GCC option-pragma invalidation use the embedded A1/native inventories.
- Reuses profile facts and the probe's full macro-definition type. A3 conflict
  checking also catches definitions in approximate snapshots whose values are
  withheld. Known source bindings are derived facts; unknown alternatives start
  independently and join equal bindings.
- Optional `distill_clang` uses Clang 23.1.5's in-memory preprocessor. The core
  still builds without LLVM. Test-only GCC evaluation, fake logic tests and
  resolver cases run in existing CI jobs; the new `resolver (linux, clang)` job
  builds inside manylinux_2_28 and runs Clang plus differential suites.
- Cases capture actual local GCC facts for equivalence, replace local macro
  operations with fixture operations, compare every preprocessed token's file/line,
  and compare runtime stdout/exit. Shipped profiles only assert decisions. One
  deliberately invalid standard-header fixture must fail both equivalence checks.
- Arithmetic without a target model is deliberately limited to Boolean token
  trees; unsupported integer layouts and macro-generated `defined` stay unknown.
  Full worker/process containment for in-process Clang awaits pipeline/CLI wiring.
- Local verification and proposed design wording are recorded in temporary root
  `D2D-SUMMARY.md`; approved `docs/design.md` is unchanged.
- Next: D2e validation configuration orchestration and the usable `--no-prune` CLI.


## D2e validation and no-prune CLI (2026-11-16)

- `validate/` probes exact effective flags, ordinary/special macros and startup
  provenance, constructs resolver initial states using the snapshot fact rules,
  reruns directional satisfaction, and distinguishes target from local checking.
  Local native options always prevent target verification. Without a profile,
  resolution retains D2d's conservative facts and uses only the effective dialect.
- The production preprocess parser compares tokens, logical locations, user file
  identities and pragma boundaries. System headers compare by spelled path.
  Raw checks compare with the original; flat checks compare with raw under the
  selected satisfying configuration. Failed flat checks select checked raw;
  failed raw checks retain work files, report the path and return exit 1.
- `pipeline/` orchestrates the no-prune stages without LLVM, with injected
  evaluator/runner, shared phase deadlines, bounded outputs and exact checked
  bytes. `report/` supplies the non-pruning header and every conditional record.
- SDK-only `distill` supports output, judge name/file, report, strict, verbose,
  mandatory no-prune, help and exit codes 0/1/3. Clang evaluations run in bounded
  process-group/Job Object workers. Runtime remains not requested (D4).
- Shared pipeline cases cover no profile, captured reproduced/approximate facts,
  absent/present check compilers, native flags, disabled resolution, A3 conflict,
  local macro replacement, baseline/raw failures, token corruption, unknown/dead
  directives and strict results. The unchanged resolver CI job runs them through
  the actual CLI as well as the core Clang evaluator, plus CLI surface checks.
- D2 is implemented; LLVM linking, the real CLI run, and cross-platform behavior
  still require CI. Local normal/fork suites and published-SDK syntax checks are
  recorded in temporary `D2E-SUMMARY.md`. No design edits were made; proposed
  wording for implementation ambiguities is collected there for review.

## D3a pruning analysis (2026-11-16)

- Added an LLVM-free pruning model, preconditions, union-find retention closure
  for rules 1–5, static name invariant, strict worker protocol and separate
  analysis report with policy/registry identity and byte/cause attribution.
- A6 registry is embedded, versioned for C++20/23 and SHA-256 identified.
  Stable clauses were checked against N4861/N4950; N4861's exact error-code
  ADL permission remains explicitly UNVERIFIED and conservatively retained.
- The selected flat configuration supplies the parse target/search/dialect and
  ordered macro operations; unsupported semantic translations disable pruning.
  SDK-only extraction uses embedded resource headers in a bounded child process,
  physical ownership and D2 marker provenance, PP callbacks/token watching,
  AST/association/system edges, dependent names and syntactic inertness facts.
- Unsupported asm/attributes/dependent qualified or member lookup/pragmas,
  recovery/error ASTs, foreign macro pasting and unknown facts fail closed.
  GCC 14.2/15.2 PBDS inspection is incomplete: explicitly not covered, so PBDS,
  rope and other unaudited extension includes disable pruning.
- Core model tests run in every required unit job. The existing resolver job
  additionally builds the worker and checks extraction cases directly, including
  cross-target ADL retention/refusal and Mint retained-byte measurement.
- Local verification, counts, conservative decisions and proposed design wording
  are recorded in temporary root D3A-SUMMARY.md. No design changes were made.
  LLVM linking/extraction execution require CI. D3b/D3c still own rendering,
  comment stripping, pruned CLI/pipeline integration and the adversarial suite.

## D3b rendering, checked pruning pipeline and CLI (2026-11-16)

- Added LLVM-free rendering from immutable byte ranges, safe separators and
  generated-marker reconstruction. Independent re-lexing checks retained token
  spellings/locations and source-directive boundaries/order; the static name
  invariant checks final candidate bytes. Rendering maps physical provenance.
- `--strip-comments` transforms raw, flat and pruned before their checks. It
  preserves multiline directive semantics, resynchronizes following lines and
  keeps comments where a skipped marker cannot restore a later `#elif` location.
  Keep annotations bind to physical declaration occurrences before stripping and
  survive resolution/edit mapping separately from their comments.
- The pipeline derives pruning from the selected checked flat configuration,
  merges analysis/coverage/attribution into the report, builds pruned without user
  include paths, and falls back to exact checked flat bytes on rejection.
  Its internal sample API compares baseline/raw, same-configuration original/flat,
  and flat/pruned stdout and exit codes under bounded processes.
- The CLI prunes by default, supports repeated indexed `--keep` and stripping,
  rejects unknown keep names with exit 1 and retains D4's `--verify-run` rejection.
  Strict requires pruned/target. Its own private extraction mode preserves the
  single-binary distribution, and output uses a staged same-filesystem rename.
- Policy D3b-1 explicitly treats intrinsic `__LINE__`/`__FILE__` as location facts
  certified by rendering; definitions and external pasting retain their checks.
  Reports separate family-owned and structural source bytes and retain rejected
  analysis without certifying the selected fallback.
- Required core jobs cover byte-exact rendering and separator pairs plus synthetic
  pruning-worker pipeline faults. The unchanged resolver job adds real-worker
  and real-CLI pruning cases, including typical_library, target fixture, refusals,
  line markers, keep/strip combinations and deliberately bad removals. The CLI
  runner independently compares its published bytes with checked flat execution.
- Local normal/fork test counts, SDK-only syntax checks, design ambiguities with
  proposed wording, and CI-only limits are recorded in root `D3B-SUMMARY.md`.
  `docs/design.md` remains unchanged. D3c retains the broader adversarial suite.


## D3c adversarial cases, checker limits and measurements (2026-11-16)

- Added direct retention/removal assertions and pipeline samples for structured
  bindings, comparison/error/chrono/valarray customization, formatter/tuple/range
  specializations, trivia-only references, overload aggregation and shared-line
  `__LINE__`. Specialization pairs assert removal with the unused user type.
  Missing format/chrono library APIs skip real builds while explicitly labelled
  extraction-only standard-interface models keep their extraction assertions.
- The test runner forces a selected union family out after retention, probes
  each invariant independently, and uses the internal pipeline sample API for
  build/run checks. Cases demonstrate build, static-name, rendering and runtime
  catches plus LP64/LLP64 and unsampled-branch limits; an `x` witness demonstrates
  the latter's runtime difference. LLVM-free explicit models test the mechanism
  locally; real extraction and CLI checks remain in the unchanged resolver job.
- Added the SDK-only measurement runner and bounded per-solution driver, producing
  raw/flat/pruned byte counts, primary-rule/structural attribution, disable reasons
  and diagnostics. Resolver CI measures eligible adversarial fixtures and all 81
  copied caide case directories, and uploads TSV/Markdown/log artifacts. Original
  sources are hashed and licensed; expected-output assertions remain the D4 port.
- `tests/corpus/user/README.md` documents keeping the user's library and solutions
  outside the repo and measuring them with `ci/measure-local.sh`; solutions are
  never committed, and only generated tables are shared.
  D3 is complete except this user corpus measurement, subject to SDK
  CI checks; local verification cannot establish real extraction/CLI behavior.
- PBDS remains not covered in both GCC releases. Full transitive call, macro and
  inactive-branch classification for user-associated arguments is still needed;
  the existing refusal is retained, with no unsupported coverage claim.
- Root `D3C-SUMMARY.md` records local checks, case counts, CI-only checks and
  proposed design wording. Approved design v8 is unchanged.

## D3d first caide pruning measurement fixes (2026-11-16)

- Extended A6 to C++11/14/17 and GNU spellings with edition-specific
  N3337/N4140/N4659 clauses, exact per-dialect hook-set tests, and regenerated
  embedded SHA-256 identity. Older error conversion hooks retain explicit
  UNVERIFIED status; no pre-C++20 CPOs are claimed.
- Policy D3d-1 roots constructor/destructor/used/section/weak/visibility/asm-label
  and alias declarations. Alias/direct asm symbol references retain resolved
  user families; unresolved or uninterpretable symbol-bearing forms fail closed.
  Added extraction assertions and startup/shutdown stdout equality cases.
- A lexical ownership pass binds requires-expression/prototype/lambda parameters,
  init-captures and expression/type-local declarations before dependency traversal.
  Regression coverage includes template-template parameters, template structured
  bindings and range-for variables, with unrelated functions still removable.
- Preprocess checks allow 64 MiB per stream, independently of 4 MiB probes/builds;
  comparison reuses the initial scan and moves token text. A real standard-header
  fixture passes raw/flat checks; unit checks distinguish probes from checks and
  require oversized preprocessing to fail closed. Buffered memory costs are
  documented rather than treating the byte cap as an RSS quota.
- Added per-case caide outcome expectations and corpus-format/tooling checks.
  The untouched corpus `stl` command's unmodelled `-v` means raw-only after its
  output-cap error is fixed; this exception is documented explicitly. Expected
  classes are forecasts, not a claimed SDK remeasurement.
- Normal/fork local suites and arm64 SDK syntax-only results, memory measurements,
  CI-only extraction limits and proposed design wording are in root
  `D3D-SUMMARY.md`. Approved design v8 is unchanged; no CI run was requested.


## D4a runtime CLI and caide assertion port (2026-11-16)

- `--verify-run` accepts repeated files/directories, immediate sorted `*.in`
  selections, and rejects missing/empty inputs before pipeline work. The shared
  D3b API compares baseline/raw, original/flat in flat's configuration, and
  flat/pruned stdout and exit codes. Each sample has a bounded deadline within
  its phase budget; stderr is ignored for equality. Verbose output names every comparison.
- Result/report runtime status tracks comparisons, cross-target skips and no
  request. Runtime rejection falls back to checked raw/flat; raw differences
  keep work files and publish no source. Core tests cover selection, repeats,
  stderr/nonzero exits, cross skips, limits, diagnostics and fallbacks. SDK CLI
  cases cover files/directories/errors, nondeterministic pointer output and the
  existing test-only pruning fault with fallback to flat.
- All 81 caide cases have individual token-sequence assertions and per-case
  classification in `tests/corpus/caide/PORT.md`, reviewed against original
  numbered inputs and `etalon.cpp`. Copied hashes/adapters remain unchanged.
  Whole-record/root/name/static-assert/macro over-retention and unsupported
  input/legacy harness controls are explicit; errors require exit and message.
- Resolver CI registers each caide case separately with a 120-second timeout;
  worker/parse failures cannot pass as expected flat results. The measurement
  pass remains independent. Corpus-format/provenance tests guard all entries.
- Local normal/fork verification, CLI syntax checks, CI-only limitations and
  proposed design wording are in root `D4A-SUMMARY.md`. No LLVM is linked here;
  approved design v8 is unchanged. D4's compatibility matrix and further checker
  work remain outside D4a.


## D4b compatibility matrix (2026-11-16)

`.github/workflows/matrix.yml` adds independent `matrix (<platform>)` jobs for
all five `llvm-23.1.5-1` SDK platforms. It follows the D1 build toolchains,
statically linked runtimes and resource embedding already in CMake; it changes
no required job or ruleset. PR path filters, weekly runs and manual dispatch
exercise moved CLI binaries after deletion of SDK/build/downloads. macOS arm64
runs on macos-15 and audits minos 14.0; macos-14 is unavailable, so actual
execution at that minimum remains untested. Linux x86_64 reuses
the AlmaLinux 8 entry point with its system GCC.

`ci/matrix/` checks real CLI help, no-prune/default pruning, a typical library,
profile command facts, comment stripping, sample comparison, Unicode paths,
Apple default-g++ refusal and bits/stdc++.h parsing under all six C++17/20/23
spellings. Every installed Homebrew GCC and Linux toolset/system/official GCC
14.2/15.2 contributes table rows. Parse/worker errors cannot pass as a flat
fallback. Both moved executables are gated by the D1 dependency audits.

The Linux x86_64 cross checks assert a compatible Codeforces check compiler and
skipped target execution, including the baseline. Ubuntu MinGW's missing
libstdc++exp is tested as an exact shipped-profile failure before a clearly
labelled build-only adapter omits that one library. No reproduced-toolchain or
judge-equivalence claim is made. Per-platform TSV/Markdown/JSON tables and all
logs/reports are uploaded and summarized even on failures. See
[`src/core/README.md`](../src/core/README.md#d4b-compatibility-matrix) for dispatch,
coverage, adapter limits and acceptance rules. Local validation is LLVM-free;
SDK linkage and every platform observation remain for the first CI run.


## D5a release workflow, identity and distribution docs (2026-11-16)

- `release.yml` builds all five matrix toolchains on `v*` tags or manual
  dispatch. `dry_run=true` (default) runs build/audit/moved-binary GCC smoke,
  AlmaLinux 8 on both Linux architectures, packaging, checksums and release-note
  preparation; the publishing job and its write permission are skipped entirely.
- `--version` is parsed in LLVM-free core code. CMake injects version, commit
  and LLVM revision; local defaults are `0.0.0-dev` / `unknown`. The CLI returns
  before any probes, and packaging checks its exact output.
- Release mode reuses matrix scripts, static runtimes and the existing binary
  dependency/minimum-OS gates. It preserves SDK/source checksums, verified SDK
  dependency settings, compiler/flags, actual link commands and UTC build date
  before deleting SDK/build/downloads. The CLI re-invokes itself, so archives
  contain one executable plus the README, licenses/notices and BUILDINFO.
- The user README documents implemented options/results, profiles and conservative
  refusals, GCC/platform requirements, assumptions A1–A6 and corresponding source.
  LLVM's complete upstream license and bundled support/runtime notices are shipped;
  source links cover the distill tag and SDK's unmodified llvm-project archive.
- Publishing alone has `contents: write`, validates the existing tag, uploads
  checksummed assets to a draft then finalizes it, and prints HTTP failure bodies.
  The earlier release-API 403 remains unresolved; dry runs never call that API.
- Local normal/fork suites and release/script/workflow validation are recorded
  in `D5A-SUMMARY.md`. No publishing, tags, PRs, commits or LLVM links were run.
  First five-platform dispatch, dependency/link observations and actual release
  remain CI-only. Approved design v8 is unchanged; proposed wording records that
  macos-14 is unavailable and minos 14.0 is audited on macos-15 instead.

## D5a fixes and v0.1.0 (2026-11-16)

- The first dry run (run 43937032822) found two bugs, fixed in #27: Windows
  checkouts converted hashed/shipped documents to CRLF (now `-text` in
  `.gitattributes`, with tests), and generated `#pragma once` guard lines
  carried `#line … "raw.cpp"` into output (now marked with the guarded original
  file; the renderer refuses unset locations; pipeline test checks raw/flat/pruned).
- Second dry run 43958991611 green on all five platforms. Tag `v0.1.0` on
  `b9b72fa`; release run 43961194003 published
  https://github.com/jcg9129/cpp-distill/releases/tag/v0.1.0 (five archives +
  SHA256SUMS) after rerunning a macos-arm64 job that never got a runner.
- The previous session crashed the shared VM after local binary runs plus a
  Codex job that built and tested locally. Builds and tests now run in CI only;
  Codex briefs must not ask for local suites while anything else runs.

## D6 judges, round 2 (state 2026-12-26)

Compiler check of the nine profiles (Codex, 2026-12-26): all current; Codeforces
confirmed by the user, QOJ by the Dec 21 drift run (both refuse fetches from the
VM with HTTP 403). Reports: `~/.persist/handoff/judge-research-2026-12-26/`.

Candidates from cpforge's site list (Codex research, same report folder):
Universal Cup reuses QOJ (#168); SPOJ shipped (#169). Most others are blocked
on unpublished versions/flags or HTTP 403 (Baekjoon, CodeChef, DMOJ, LibreOJ,
oj.uz, Eolymp, AOJ) or offer only C++17 or older (USACO GCC 7.5,
laptrinhonline.club). Facts for SPOJ, UOJ and Baekjoon were observed by the
user with small discovery programs (`~/.persist/handoff/judge-discovery/`:
`discover-run.cpp`, `discover-compile-error.cpp`, short `uoj-part*.cpp`; the
distill probe is a checker and prints no compiler version without a snapshot):

- UOJ "C++ 20": GCC 10.3.0, strict c++20, Ubuntu 20.04 g++-10 (glibc 2.31,
  implicit _FORTIFY_SOURCE=2/PIE), -O2 -DONLINE_JUDGE, no -march=native.
- Baekjoon: "C++17" is GCC 11.1.0 gnu++17, but "C++23" and "C++26" are
  upstream GCC 14.2.0 (gnu++23 / 202400L), glibc 2.39: shipped as
  `baekjoon-gcc14-gnupp23` (#171).

UOJ activation now builds on merged #172 (GCC 10.3 registry/draft dialect)
and #174 (locked focal acquisition/host separation and A1-only scan). The
profile/alias, authentic FAQ watch and discovery notes, exact x86_64 compiler
oracles and applicable compatibility rows are wired. A18 conservatively
retains constructors for GCC 10 on either judge or checking side; A16/A19
remain closed. Singleton L1c and shipping without a full DPROBE route are
accepted. Snapshot/probe, A1 union and complete L1c imports remain CI-only and
are required before merge; dispatch order and expected pre-import failures
are recorded in `data/judges/README.md`. ARM64 validation with release SDK
23.1.5-1, Clang/LLD, RelWithDebInfo `-O1 -g0` and `-j1` built successfully.
CTest: 106/120 passed; all 14 failures came from the missing UOJ snapshot and
its effect on profile catalog loading. A18 constructor/gate/worker regressions
passed. Python: 522 passed, with only drift reproduction's missing snapshot
and the new library matrix-completeness check failing pending CI imports.
The exact x86_64 GCC10 oracle remains for branch CI. No generated snapshot,
probe, A1 or L1c baseline was produced locally. Codex plan:
`~/.persist/handoff/gcc10-11-plan.md` (written for GCC 10 and 11; this activation scopes GCC 10). Luogu: an official
"international version" is mentioned (release notes, 2025-10) without domain or
environment; new judge machines (2026-12-15 announcement) drop -march=native.
A one-off cloud routine re-checks Luogu on 2027-01-09.

## D6 judge profiles v2 (state 2026-11-17)

Design v9 §4.3.1 (#29). Done and merged, each with all 17 CI checks green:

- D6a (#30, `32033cb`): full names `<judge>-gcc<major>-<cppNN|gnuppNN>`,
  aliases, `--judge list`, `judge: X -> Y` on stderr, report digest.
  User profiles from 0.1.0 with free-form names must be renamed.
- D6b (#31 `a6e04ac`, #32 `512dc86`): `--judge-probe` / `--judge-check` /
  `--record`, diagnostic only. Expected outputs are produced by profiles.yml
  with each snapshot compiler; a unit test checks shipped expected files
  against the current generator. The probe header carries no distill version.
- Native fix (#33, `d621167`): under `-march=native` every native-model name is
  unknown unless a command `-D`/`-U` fixes it (design §4.3). Found by the
  AtCoder probe self-check: `__SHSTK__` was defined on 2 of 3 GitHub runners
  while the sweep-based snapshot said undefined (runs 43984033506,
  43984758811). This bug is in the released **v0.1.0**.
- D6c shipped: `cses-gcc13-cpp23` (#34, alias `cses`), `qoj-gcc15-cpp23` (#35,
  alias `qoj`), `kattis-gcc15-gnupp23` (#36, alias `kattis`), all approximate.
  New provenance forms: `ubuntu-YY.MM:pkg=rev` packages and snapshot-only
  `image = "docker.io/...@sha256:..."`; profiles.yml has a `snapshot-container`
  job (ubuntu:26.04 and the Kattis image). QOJ C++26 not shipped: the A6 ADL
  registry stops at C++23, so pruning is disabled for c++26.

How a profile lands (data/judges/README.md, "Adding a profile"): Codex writes
TOML + CI job without local builds; push the branch; dispatch
`gh workflow run profiles.yml --ref <branch> -f profiles=<name>`; review the
two artifacts (`<name>-predefined.txt`, `<name>-probe-expected.txt`); commit
them to the branch; then open the PR and merge when all checks are green.

Remaining D6c profiles, in this order; research in
[`d6-judge-research.md`](d6-judge-research.md) (claims, re-check sources):

1. Luogu: GCC 15.3.0 from Nix flake `luogu-dev/judge-env` (live rev
   unconfirmed); patched GCC disables `#pragma`/`__attribute__` optimize;
   `-march=native`.

Done 2026-11-17 (user decisions):

- **v0.1.1 published** on `3907fee`: dry run 44023971998, release run
  44024975423, https://github.com/jcg9129/cpp-distill/releases/tag/v0.1.1
  (five archives + SHA256SUMS). Includes the AtCoder native fix.
- Native ABI names (#39, `6edadc8`, after v0.1.1): 14 names GCC 15.2 defines
  from ABI options only or unconditionally (`__x86_64__`, `__x86_64`,
  `__amd64__`, `__amd64`, `_ILP32`, `__ILP32__`, `__code_model_*__`,
  `__SEG_FS`, `__SEG_GS`, `__SIZEOF_FLOAT128__`) left the native model and keep
  their snapshot state; the model file header cites each `i386-c.cc` line. The
  native host run now joins the regression check. Codex rejected a proposed
  "baseline" assumption: `__MMX__`, `__SSE__`, `__SSE2__`, `__FXSR__`,
  `__SSE_MATH__`, `__SSE2_MATH__` stay in the model (GCC reads each CPUID bit;
  VMs can mask them). `__SIZEOF_FLOAT80__` stays pending an XFmode layout audit
  (`gcc/config/i386/i386-modes.def`). New native models (GCC 13, 16, 15.3)
  need the same audit.

yukicoder (#42, `82665ba`, 2026-11-17): `yukicoder-gcc16-cpp23` (alias
`yukicoder`) and `yukicoder-gcc16-gnupp23`, approximate: the judge's
`noavx512` plugin is omitted (published source filters AVX-512 target
pragmas/attributes; deployed binary unverified). New snapshot-only provenance
`homebrew = "homebrew:gcc=M.m.p@sha256:<bottle blob>"`, installed by
`ci/profiles/homebrew.py` on ubuntu-24.04 (run 44043584293). GCC 16.2 builtin
registry added (same 20 names as 15.2); no GCC 16 native model (no
`-march=native`). A1 libstdc++ already included a GCC 16.2 scan. The GCC 15.3
option (`cpp23`) is not shipped.

Follow-up proposed (Codex review): regression test that allow-listed
`__cpp_lib_*` names become unknown after `#include <version>` / system headers
in approximate profiles (`__cpp_[a-z0-9_]+` in the allow-list also matches them).

Library Checker (#44, `37439a0`, 2026-11-17): `library-checker-gcc15-cpp23`
(alias `library-checker`), approximate: the judge's Dockerfile pins only
`gcc:15.2`; snapshot in the official image by digest `3ae15afe…` (run
44057015622). Flags `-O2 -DEVAL -DONLINE_JUDGE -march=native`; `-I
/opt/ac-library` omitted (judge system header). The container snapshot job now
takes the compiler from `check[0]`; the Kattis rerun was byte-identical.

Luogu: PARKED (2026-11-17, user: no Luogu account for a probe). Codex review
of the plan found:
- The dialect of "C++23" (`c++23` vs `gnu++23`) is unpublished. Approximate
  profiles still trust allow-listed `__STRICT_ANSI__`, `linux`, `unix`, so a
  wrong guess is unsound. Agreed resolution: a live probe on Luogu (IDE or a
  submission, C++23, O2 on and off) printing `__STRICT_ANSI__`, `linux`,
  `unix`, `__VERSION__`, `__GLIBC__`/`__GLIBC_MINOR__`, `__OPTIMIZE__`,
  `_FORTIFY_SOURCE`, `_GLIBCXX_ASSERTIONS`, `__PIC__`/`__pic__`/`__PIE__`/
  `__pie__`, `__SSP_STRONG__`, `__CET__`, `__AVX2__`, `__AVX512F__` and
  `__has_include(<testlib.h>)`. Without it: ship both dialects with no alias,
  or add a per-profile "uncertain names" field.
- The compiler is a nixpkgs cc-wrapper (`luogu-dev/judge-env`, `wrapCCWith`,
  testlib via `-idirafter` in libc-cflags). The wrapper may inject hardening
  flags (fortify can add `-O2` and `_FORTIFY_SOURCE`) depending on its
  environment; snapshot with the pinned wrapper, record effective argv and env,
  never treat wrapper `-D`s as command operations. `nix` provenance (full
  commit + explicit attr) would be snapshot-only; live revision unknown.
- The optimize patch makes GCC *error* on optimize pragmas/attributes when the
  `ONLINE_JUDGE` environment variable is set (not merely ignore them).
- GCC 15.3 needs its own builtin registry and native model with a full audit
  (not just a 15.2 diff). `-fPIC` must be modelled with the whole
  `-fpic/-fPIC/-fpie/-fPIE` family and all four macros; `-fno-asm` can be
  inert (masks `asm`/`typeof` keywords only).
- Don't use the broad alias `luogu` without the probe: the NOI GCC 9.3/C++14
  option is a separate environment.

Follow-up from the same review (applies beyond Luogu, unverified): the command
model's HARMLESS options include some that change predefined macros
(`-pthread`, `-O*` -> `__OPTIMIZE__`/`__NO_INLINE__`, `-W*` -> `__DEPRECATED`,
`-pedantic`). Probably safe because local configurations are probed and the
`-O` names are feature names, but check that every such fact is invalidated.

Timus (#48, `b262327`, 2026-11-17): `timus-gcc13-cpp23` (alias `timus`),
approximate. A live probe by the user (compilation-error log of a failing
submission to problem 1000 with `#pragma message` lines) confirmed strict
C++23 (`__cplusplus` 202100L, `__STRICT_ANSI__`), UCRT (`__MSVCRT_VERSION__`
0xE00), MinGW-w64 11.0.1, POSIX threads, SEH; no AVX2/AVX-512/SHSTK on that
host (observation only). Snapshot compiler: WinLibs
`13.2.0posix-17.0.6-11.0.1-ucrt-r4` zip by sha256 (new snapshot-only
`winlibs` provenance). New audited GCC 13.2 native model (checked against
`i386-c.cc`) and builtin registry (17 names). The compilation-error channel is
the way to probe Timus.

`__cpp_lib_*` regression tests (#47): no bug; reserved-name invalidation
already makes header-defined feature macros unknown after system includes.
Shipped-profile resolve cases must avoid arithmetic `#if` (the test GCC
oracle cannot represent other platforms' integer models).

Profile maintenance (2026-11-17, design §4.3.2, user decisions): drift check
with weekly evidence watch (`data/judges/watch/`, extractors in
`ci/drift/extractors/`) and availability (full digest-verified downloads),
monthly cold reproduction with byte equality, per-profile/claim issues with a
state block; CLI note after 180 days without review. No binary mirror (GPL
corresponding-source burden); Ubuntu packages come from `snapshot.ubuntu.com`
(timestamps in `ci/profiles/ubuntu-snapshots.txt`; CSES/QOJ reruns
byte-identical). `drift.yml` can first run after merge (workflow_dispatch on
main).

Done 2026-11-17 (evening):
- Drift check merged (#49) and fixed after its first run (#52): expected probe
  outputs of `-march=native` profiles recorded the CI runner's CPU; the probe
  now has an expected-only mode writing a `native` marker for exactly the
  facts `--judge-check` treats as native-model permitted (AtCoder, Timus,
  Library Checker regenerated). Report wiring fixed. Second full run
  44179368628 green end to end; the reporter created issues #53–#79 (one per
  profile and claim, closed while passing) that hold the state blocks.
- macOS jobs that never get a runner are rerun automatically (#50,
  `retry-unassigned.yml`, at most two reruns; real failures left for a human).
  Don't rerun an outdated run after `gh pr update-branch`: spike's
  cancel-in-progress group lets it cancel the current run.
- User README rewritten (#51): quick start, troubleshooting, judge table.

- Option-model audit (#81, `93c9c07`): several "harmless" options change
  predefined macros (`-O*`, `-Ofast`, `-pthread`, `-Wdeprecated`, `-Wvla`,
  `-Werror=vla`, `-pedantic`, `-fsanitize=`; modelled `-fno-exceptions`,
  `-fno-rtti`). Verdict imprecise but sound: without a profile they stay
  unknown, with a profile the mixed configuration is probed and resolution
  rerun, target verification compares all macros; worst case is a raw
  fallback. `-Oz` (unmodelled) disables resolution. Details and GCC source
  citations in `docs/reviews/2026-11-17-option-model-audit.md`; nine tests in
  `tests/unit/option_model_test.cpp`. No production change.

Open: Luogu (parked, needs a Luogu account for the probe); user corpus
measurement (D4/D5).

Idea (agreed 2026-11-17, optional): a CI report when a new snapshot matches an
existing profile with the same compiler build up to flag-explained differences
(QOJ vs Kattis differ only in 5 `-std` lines; AtCoder vs QOJ in 59). Would
catch a judge claiming one compiler but running another. Add only if the
remaining judges show a need; not required for soundness.

## L1c part A: library feature-test macro data (2026-11-18)

- Added design §4.3.3 and A9, with the separate monotone default-library Boolean,
  system-header identity requirement, cross-header value conflict rule and
  approximate config-independence plus all-build agreement gate. The review
  record documents both rejected proposals: source configuration first, then
  library build configuration/MinGW threads, conflicts, forced includes and
  header shadowing. This checkout has no A8; the approved identifier stays A9.
- Added CI-only per-header `__cpp_lib_*` snapshots with distinct missing/error/
  successful-empty states, installed-header conditional-stack audits for both
  distributed GCC 13 and generated GCC 14+ definitions, verified IEEE candidate
  macros, and versioned per-major classification/agreement with explicit unknowns.
  Unknown dependencies, native-model inputs and computed includes fail closed.
- The new PR/dispatch `library.yml` calls profiles/extensions, derives mandatory
  inputs from both matrices and diffs fresh data against the committed baseline.
  Weekly drift adds the `library` claim, complete result artifacts and existing
  stateful per-profile issues. Producers/uploaders never commit changes.
- The diagnostic `ci/library/probe.py` companion generates a separate TU per
  header and checks live-judge output without promoting facts; existing DPROBE
  v1 manifests and expected outputs are unchanged. Resolver/CLI integration is
  part B. No `src/` files changed.
- No real data was generated locally. The first branch `library.yml` run must
  produce `library-generated/library.json`; review it and import it byte for byte
  to `data/library/library.json` in a follow-up commit, recording the run URL.
  The initial check intentionally fails until that CI baseline lands. Exact
  commands and review coverage are in `ci/library/README.md`.
- Local validation: 159 offline Python tests passed (22 L1c, 66 profiles,
  16 extensions, 55 drift), plus `git diff --check`. Each pytest command was
  bounded by `timeout 300`; no C++ build, distill execution, commit or CI dispatch.
  Actual compiler captures, package-specific audit coverage and cross-platform
  workflow execution remain for CI.

## L1c part B — library feature resolver (2026-11-19)

Implemented header-only library facts from the reviewed `data/library/library.json`.
CMake validates and embeds a compact, interned table with per-major agreement
and reproduced-profile snapshots; the resolver tracks default library configuration
monotonically across paths, verifies compiler-directory provenance and retains
unknown/conflicting accumulated values. Resolved library decisions report A9,
generator/schema, baseline SHA-256 and the selected major/profile build. Local
satisfaction reruns use audited major agreement. The design now records the
2026-11-19 approved independent-library-macro, hostedness and header-presence
audit trust extensions already implemented in CI.

Coverage includes shipped CSES/Codeforces charconv acceptance, GCC 14+ jthread
uncertainty, reserved writes/command operations, forced includes, option/macro-stack
pragmas, joins/dead paths, shadow headers and persistent conflicts. LLVM-free
verification: `cmake --build build -j2` and all six CTest suites passed (272
unit tests passed, two platform-specific unit skips); 223 offline Python tests
passed (84 library, 66 profiles, 18 extensions, 55 drift). The generated source
is 303,920 bytes versus the 3,940,318-byte baseline; its compiled table sections
occupy 282,772 bytes in the local unoptimized build. SDK evaluator/worker and
other-platform coverage remain in CI. No LLVM was downloaded or built.

## L1c library header integer macros (2026-11-22)

The user-approved extension of §4.3.3 widens `__cpp_lib_*` to object-like macros
in `data/names/standard-macros.txt`. Generator 5/schema 2 captures the profile's
own compiler and exact argv, expands identifier chains, and retains noninteger
replacements as unusable evidence. Parenthesized/unary-minus literals are not
needed for the motivating `FLT_EVAL_METHOD` `0`/`2` values and remain unusable.
Function-like definitions supply no values; presence-only snapshot metadata
prevents them from becoming false absence claims. Merge agreement still makes
cross-build differences explicit unknowns.

The audit verifies compiler value aliases, retains native dependencies even in
unsupported alias chains, and handles GCC `float.h`'s initial undef prefix only
for observed positive pairs in a sole writer file. Later undefs and multiple
writers still fail closed. Two finite source-entry absence inputs cover the
C++ version gate and IEC type opt-in; source, command/startup and reachable-header
writes revoke their use. Raw writes, conditions, reset prefixes and source-entry
absence evidence remain reviewable.

The resolver uses the existing include transition, monotone configuration Boolean,
A9 union/conflict rule and provenance. Standard-list source/command writes and
GCC option pragmas invalidate the widened facts. Reserved/standard-list writes
also revoke cached header facts immediately, covering underlying alias changes
after an include. Generator-5 agreement requires
a compatible captured target and identical ordered flags after the existing
harmless allowlist; `-m32` or
`-mfpmath=387` never borrow default values, including in the reverse direction.
The new compiled CSES-like fixture runs through audit/merge/embed and checks ATL's
`rounded_binary64` with both `0` and `2`, missing data, overrides, include identity,
union conflicts, cross-build disagreement, option pragmas and argv differences.

The embed source cap is 3,200,000 bytes (formerly 620,000). The unchanged committed
generator-4 baseline embeds to 588,498 bytes with the new emitter. Generators 3/4
remain readable; they supply no new standard macro values. `data/library/library.json`
is deliberately untouched. Run CI `library.yml`, review both generated artifacts,
then import the compact file byte for byte. Expected data changes: generator 5,
standard object snapshots/classifications/agreement and function-like presence
metadata, changed content addresses and evidence digests. The widened production
JSON/source sizes and real CSES/ATL coverage await that CI artifact.

Validation: 127 Python library tests pass. All 109 CTest entries passed across
the full run and isolated retries: the parallel run hit one temporary-directory
creation failure and the existing 120-second `pipeline_cli_d3c` cap; both passed
alone. The final six unit/resolver/library-macro tests also pass after adding the
captured-target guard. The new fixture's unavailable-GCC skip path was checked.
Built with the checksum-verified Linux ARM64 LLVM 23.1.5 SDK, host Clang, `-O0`
and `-j2`, with hard build/test timeouts. GCC compilation exceeded the container's
memory limit before switching the host compiler. The downloaded SDK was deleted
after verification; the CLI and Clang regression also run after its deletion.
The branch remains uncommitted on the latest `origin/main`.

## A20 requirement-bounded operations: shelved (2026-12-05)

User decisions 2026-12-05: proceed with a new opt-in assumption A20 (library
code applies to a type only the operations the standard requires for the use
it is given), then shelve it. Implemented on branch `a20-requirement-bounded`
(567c3c3, not merged): registry `data/names/library-operations.txt`, narrowed
S1/S2 body seeds for D3g/D3i only, Stage 0 trace of every R edge. Three Codex
rounds found 9 escapes, all closed by failing closed. After round 2 the atl
programs convolution-mod-1000000007 / exp / composition went 51,742 → 51,247,
55,026 → 54,568, 72,266 → 71,826; closing round 3 (dependent member calls,
dependent iterator/allocator positions, comparator-taking overloads) fails
closed on atl's own concepts and reachable dependent code, so the sound
version is byte-identical to main. Recovering the gain needs a provenance
analysis or a further assumption (proposal §10). Details:
`docs/reviews/2026-12-05-trait-only-r{,-codex}.md`. The assumption list is
unchanged (A20 not adopted).

## A13 unreferenced-overloads: shelved (2026-11-24)

Per-declaration rule-1 pruning (PR #113) was closed unmerged. Review fixes cut
the atl gain from −1.81% to −0.26% nlm (guides only, 11.5 KB). Five review rounds
kept finding failed-check holes. Details and numbers:
`docs/reviews/2026-11-23-unreferenced-overloads.md`. D3e rule 1 is unchanged.

## D3f unspelled-functions (2026-11-24)

Rule 3 now skips eligible namespace-scope function families. Eligibility is
intersected across overload/redeclaration/template/shared-declaration unions;
operators, A6 names, C linkage, specializations/instantiations, macro-produced
and specially attributed declarations stay excluded. Lambda call operators
belong to their expressions and do not veto the enclosing namespace function.
Written local extern declarations still veto the aggregated family.

Only forward association retention changes. All association edges remain in
rule 6's reverse potential-effect graph. The report lists `D3f unspelled-functions` and
`rule3-unkept: declarations=N bytes=B`; the counter
replays the old forward fixpoint without rerunning the unchanged effect graph.
The opt-out travels through CLI/options, pipeline and immutable worker protocol
8, and restores the original association rule independently of A11/A12/A9.

Shared-syntax decision: use the existing overlapping-range unions. The return-
and parameter-type first declarations in the new fixtures remain aggregated
with their records, retaining `struct R* helper();` when the record is kept.
A separately declared enum does not prevent deleting an unused returning helper.
Weakref/ifunc fixtures preserve the existing unsupported-attribute refusal;
alias string targets use the existing symbol-root interpretation.

Validation: all **109 CTest entries pass** in a complete final run (two jobs,
120-second test caps); all **409 Python tooling tests pass**, including 200
library tests. All 96 extraction cases pass; their runtime fixtures compile/run under GCC
and Clang. A separately built pre-change worker/renderer and the
new opt-out produce **84/84 byte-identical original prune-corpus outputs**,
including unchanged flat text for expected refusals. The positive/negative
pipeline pair also builds and compares original and published output.

Built with the SHA256SUMS-verified LLVM **23.1.5** Linux ARM64 SDK
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang 22.1.8, LLD, `-O1 -DNDEBUG`, `-j2` builds and CTest `-j2`, six-GiB virtual
memory caps and hard configure/build/test timeouts. GCC compilation exceeded the
container memory limit; the unoptimized diagnostic build also hit the unit
suite's time cap before switching to the analysis's optimized build settings.
The complete final optimized run is green.

**CI atl sweep (merged result, #125).** Sweep 45350133687 against main sweep
45141534042, atl `5b14f2d`, judge cses, 126 examples: 126/126 pruned, 0 run
failures, no example grew. nlm 4,535,428 → 4,271,706 B (−263,722, −5.81%);
compact 4,051,059 → 3,811,229 B (−239,830, −5.92%); `rule3-unkept` totals 267
declarations / 197,525 B (transitive dependencies freed with them account for
the rest). Largest drops (nlm): delaunay-quick 141,794 → 70,810, circle-quick
71,572 → 55,756, convex-polygon-operations-quick 94,343 → 83,075,
halfplane-intersection-quick 73,995 → 63,491. Outputs over 64 KiB: nlm 23 → 21,
compact 20 → 17. 83 examples are unchanged. The analysis estimate (3.3%) counted
only owned bytes. Follow-up reviews added fixtures for redeclaration
certificates, macro declarators (only the declaration before the body vetoes),
C-linkage statics, mangled alias targets and the counter.

**caide comparison (2026-11-24).** The user's caide fork (`a8b990b`, public at
github.com/jcg9129-cp/caide-cpp-inliner, branch `personal/master`) ran on the
same 126 examples in CI (branch `caide-compare`, run 45360241444, not merged; branch deleted 2026-12-25 at 61e030a).
With its own verification all 126 pass, but 37 fall back to the unpruned
inline; with `--no-verify` 36 outputs fail to compile. Where caide's pruning
succeeds (89 examples) it is smaller than distill compact before D3f in every
case (1,489,583 vs 2,102,269 B; median ratio 0.77; delaunay 41 KB vs 127 KB);
on the 37 fallbacks it is larger (2,818,735 vs 1,948,790 B). Totals: caide
4,308,318 B vs distill compact 3,811,229 B after D3f. Open: a side-by-side
analysis of what distill keeps that caide drops on those 89 examples. The
workflow must first save outputs, detect fallback (it reported none) and not
fail on `--no-verify` compile failures.

Six-example local ATL comparison (pre-review version; read-only revision `5b14f2d`, CSES
`cses-gcc13-cpp23`, local GCC 13.3, `-O2 --strip-comments --no-line-markers`).


| Example | Opt-out bytes | D3f bytes | Delta | Artifact |
|---|---:|---:|---:|---|
| `delaunay/quick` | 190,805 | 190,805 | +0 | flat |
| `graph/quick` | 94,034 | 94,034 | +0 | flat |
| `graph-components/scc` | 96,625 | 96,625 | +0 | flat |
| `bipartite-matching/quick` | 114,953 | 114,953 | +0 | flat |
| `factorization/quick` | 25,433 | 24,387 | -1,046 | pruned |
| `sieve/quick` | 9,303 | 9,168 | -135 | pruned |

All **12/12** standalone builds and published sample-output checks pass.
Four examples fall back to flat because the ARM64 checking compiler disagrees
with CSES's x86_64 conditionals (`utils/hash.hpp`, plus geometry predicates for
Delaunay). Their zero deltas do not measure D3f pruning gain. No refusal gate
was waived; the two number-theory examples prune and save 1,181 bytes in total.
Generation/build/run caps are 240/120/30 seconds with 2,500,000-KiB address-space
caps and at most two examples running concurrently. Measurements and reports
remain under ignored `.checks/atl-six/`.

The downloaded SDK archive and extraction were deleted after validation.
A post-deletion CLI pruning/build/run smoke check also passes. Changes remain
uncommitted on `unspelled-functions`; nothing was pushed.

## Pruned preprocessor trimming (2026-11-24)

Added two independent pruned-renderer rules after declaration and empty-shell
pruning, before marker regeneration, the static name/rendering invariants and
exact-byte build/sample checks. Raw and flat rendering are unchanged.

`idempotent-standard-headers` keeps the first top-level standard C/C++ angle
include and drops later identical spellings. It excludes `cassert`/`assert.h`,
GNU extensions and other non-standard/user headers, linkage blocks, namespaces,
declarations and surviving conditionals. Surviving conditionals and retained
non-directive macro expansions conservatively prevent later scope proofs.
`unobserved-guard-macros` (A14) drops only provenance-confirmed generated empty
once-guard defines whose name has no other surviving identifier, including
conditional operands, undefines and macro replacements; worker-observed pasted
expansions also count as uses. Generated defines in
surviving conditionals remain to protect conditional position observations.
The input identifier collision check covers worker input; A14 covers judge-only
library/compiler headers. Markers preserve observed positions; marker omission
still uses the existing position-observation gate.

Both `--no-assume` switches travel through CLI/options, pipeline and immutable
worker/renderer model identity (originally protocol **10**; combined protocol
**13** below). Reports name the policy/A14,
their opt-outs, and `idempotent-includes-removed: lines=N bytes=B` /
`guard-defines-removed: lines=N bytes=B`, with source accounting separate from
family ownership. README, core guide, CLI help and design are updated.

New prune/pipeline fixtures compile and run with the existing harnesses, covering
assertion re-enablement after NDEBUG, standard-header spelling/scope exclusions,
non-standard headers, observed line numbers and generated guard observers.
A separately built pre-change worker/renderer and both new opt-outs produce
**113/113 byte-identical original prune-corpus outputs**, including expected
refusals. The test runner's `--baseline <directory>` mode compares saved bytes;
raw/flat equality and independent CLI modes have separate regression checks.

Built with the SHA256SUMS-verified LLVM **23.1.5** Linux ARM64 SDK
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang 22.1.8 and LLD, `-O1 -DNDEBUG`, `-j2`, six-GiB virtual-memory caps and
hard build/test timeouts. The requested
`docs/reviews/2026-11-24-caide-gap-analysis.md` is absent from this checkout and
its base `origin/main`; implementation follows the supplied rules and design.

Validation: **109/109 CTest entries pass** in the final full run (`-j2`,
120-second test caps), including **122 extraction cases**, and all **409 Python
tooling tests pass**, including 200 library tests. The new pasted-guard runtime
case verifies that a surviving synthesized macro use keeps its define. The
updated pipeline unit subset also passes, including raw/flat byte equality and
the observed-`__LINE__` marker gate.

The downloaded SDK archive/extraction were deleted after validation; acquisition
checksums and test logs remain under ignored `.checks/`. A post-deletion CLI
pruning/build/run smoke check passes with the default markers, removes one
include and one generated guard define, and preserves stdout `7 5` (including
the original line number). Changes remain uncommitted on `pp-trim`; nothing
was pushed.

## Readable shortening rebased onto preprocessor trimming (2026-11-24)

Rebased all five commits present on `origin/minify` (`3c016f6`, based on
`2256cfe`) onto `origin/main` (`8d61c9c`, #129), preserving their separate
history. The supplied task expected seven commits; a fresh anonymous fetch
confirmed five. Work is isolated to the current worktree's branch because the
local `minify` branch is checked out in another worktree.

CLI help, usage errors and `--no-assume` lists retain both trimming switches
and `library-spelled-names`. A14 remains `unobserved-guard-macros`; A15 is
`library-spelled-names`. All options travel through CLI, pipeline and immutable
worker identity. The combined protocol is **13**, rejecting both main's 10 and
the shortening branch's 12. Both extraction passes receive the trimming opt-outs.

The pipeline renders declaration and preprocessor deletions, records include/
guard removal counts, checks the pruned artifact, omits markers under the
position gate, checks compact whitespace, then audits and shortens the exact
compact artifact. Failed shortening retains those checked compact bytes.
Reports retain both trimming counters and the shortening result/assumption.
The ATL sweep still exposes both `compact` and `short` variants.

Both branches' renderer, worker identity, position-observation, fallback and
CLI tests remain. New pipeline and real-CLI coverage exercises all eight
combinations of the two trimming opt-outs and A15, checking independent bytes,
assumptions, counters and sample execution. The pipeline fixture also checks
that worker flags match the requested options and the second audit sees the
exact compact artifact. Protocol tests reject complete old-version models.

Validation uses the SHA256SUMS-verified LLVM **23.1.5** Linux ARM64 SDK
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8** and LLD, `-O1 -DNDEBUG`, `-j2`, a six-GiB virtual-memory cap,
and hard configure/build/test deadlines. All **432 Python tests** pass,
including 200 library tooling tests and both spelling-analysis suites, with
at most two suites running concurrently. The real-CLI option matrix passes;
its positive fixture uses a minimal standard header so the host's library
assertion defaults do not trigger unrelated source/name-observation refusals.
Existing assertion/refusal fixtures retain the conservative gates.

The final full CTest run passes **109/109** entries with `--timeout 400 -j2`
(482.82 seconds). A one-example ATL-format sweep passes all five variants
(`plain`, `strip`, `nlm`, `compact`, `short`), all pruned with matching standalone
sample output; compact is 77 bytes and short is 73 bytes. This is a sweep
harness smoke check, not a new full-corpus size measurement.

The downloaded SDK/archive/extraction were deleted. A post-deletion real-CLI
check still removes one duplicate include and one generated guard, shortens
one identifier, passes sample comparison, and compiles/runs standalone.
Checksums and build/test/sweep logs remain under ignored `.checks/`.

Rebased commits, oldest first: `4e80b47`, `3430fd6`, `e1bf1b8`, `4e4c782`,
`4f32eac`. The final protocol/plumbing, integration tests and documentation
corrections remain uncommitted in this worktree; nothing was pushed.

## Unit CI runtime (2026-11-27)

Measured HEAD `345fc95` before changes and the updated tests in a Release,
LLVM-free build with GCC 15.2 on Linux ARM64. All ten registered CTest suites
pass in each selection below. The three existing platform/architecture unit
skips remain; SDK-only cases are outside this build, as in the unit CI job.
These are local measurements, not native macOS/Windows timings.

| Complete CTest selection | Wall seconds |
| --- | ---: |
| Before, exhaustive, `-j1` | 129.74 |
| After, exhaustive Linux selection, `-j1` | 129.22 |
| After, macOS/Windows selection, `-j1` | 98.09 |
| After, exhaustive Linux selection, CI's `-j2` | 69.13 |
| After, macOS/Windows selection, CI's `-j2` | 60.07 |

Individual test wall times from timestamped CTest `-V` RUN/PASS output, with
one suite running at a time:

| Test | Before seconds | After, macOS/Windows selection |
| --- | ---: | ---: |
| `pipeline_shortening_runs_after_trimming_and_compaction` | 13.592 | 6.932 |
| `pipeline_jobs_output_reports_and_fallbacks_match_serial` | 7.507 | 2.034 |
| `pipeline_jobs_baseline_raw_builds_and_failure_precedence` | 4.425 | 0.960 |
| `pipeline_verify_final_matches_all_when_renderings_pass` | 5.068 | 1.615 |
| `pipeline_verify_final_steps_back_through_failed_renderings` | 3.454 | 1.287 |
| `pipeline_verify_final_checks_last_available_stage_and_preserves_core_gates` | 7.973 | 4.516 |
| `process_timeout_kills_grandchild_holding_pipe` | 1.065 | 0.258 |
| `pipeline_jobs_expired_batch_has_no_launch_records` | 0.055 | 0.012 |

`unit_jobs` falls from 16.54 to 5.45 seconds and `unit_verify_final` from 22.28
to 9.45 seconds serially. The three unit-binary CTest entries together fall
from 97.39 to 66.11 seconds serially. The default and each independent trimming/shortening
opt-out still run everywhere; combined opt-outs, extra fault/source/job-count
equivalence combinations and the full final-verification step-back matrix run
in both `unit (linux)` and `unit (linux, fork)`. No test function is disabled.

The existing success rendezvous already release on arrival: the mocked batch
test takes 0.3 ms, with no CPU-affinity or stress-repetition loops in this
checkout. Intentional timeout/grace tests remain. The deadline test now starts
with an expired phase; the descendant test immediately checks release of an OS
file lock. A negative control confirmed that a live holder blocks reacquisition
and termination releases it, including a spaced Unicode lock path.

All configure/build/test runs used hard timeouts and `ulimit -v 6000000`,
building with at most `-j4` and testing with `-j1` or `-j2`. CI's ten-minute job
limit and all CTest timeouts are unchanged. Logs and per-test timing JSON remain
under ignored `build/{before,after-linux,after-portable}*`.

A fresh `DISTILL_FORCE_FORK_SPAWN=ON` build defaults to exhaustive coverage
without an override and passes all ten suites with CI's `-j2` in 71.48 seconds.
Its configure/build/CTest logs are `build/fork-*.log`.

## A16 discarded-arms (2026-12-02)

Decision (user, 2026-12-02): adopt mechanism (a) of
[`reviews/2026-12-02-compile-time-dead-code.md`](reviews/2026-12-02-compile-time-dead-code.md):
dead `if constexpr` arms are replaced by a `static_assert` tripwire on the
condition, under A16 `discarded-arms` (policy D3g), with target-equal facts and
trivial accessors, default on, `--no-assume=discarded-arms`. Unselected
specializations (b) and overloads (c) stay shelved; body stubbing (d2) is a
later separate proposal. Codex review:
[`-codex.md`](reviews/2026-12-02-compile-time-dead-code-codex.md); its one gap
(tripwire well-formedness before CWG2518) became a profile-compiler gate.

Design amended: §1.3 A16, §4.6 fallback ladder (pruned with A16 → pruned
without A16 → flat), §4.7 "Discarded arms (policy D3g, A16)" and the arm
invariant, §4.8 arm replacements and the rendering invariant, §4.9 report
lines, §6 fixtures.

Evidence: CI sweeps on six `ds/` examples (release 45506554063, atl `05625cc`,
cses): baseline 46926811288, tripwire 46927946607 (−3.34% short, −3.42%
compact, an upper bound without the classifier), bare deletion 46927940764
(−4.84% / −4.93%, not adopted). Corpus estimate ≈25 KB compact strict, ≈52 KB
with target-equal facts.

CWG2518 gate: Clang ≥ 17 verified (Clang 17 release notes; Clang DR status
2518: Clang 17). GCC ≥ 13 verified (GCC 13.1.0 `gcc/cp/ChangeLog`,
2023-02-18, "DR 2518 … finish_static_assert: Don't diagnose in template
context", with no dialect check; absent in 12.1.0). All shipped GCC 13–16 profiles qualify.

Second Codex review (design text pasted in): blockers fixed in §4.7 D3g. The
tripwire now uses `static_cast<bool>(C)`; new vetoes cover lambda-expressions,
condition declarations, immediate invocations and NRVO-relevant returns; the
classifier is tightened and system use is certified by use provenance. See the
`-codex.md` second section.

User decisions 2026-12-02: add the *pure constexpr functions* tier to the
classifier (for atl's `ntt_modulus`/`static_is_prime` conditions), and commit
and open PRs for this work.

Next steps (superseding the earlier list): a Codex `ask` review with file access
of the amended §4.7 D3g text; then implementation steps 2–10 of the proposal
(registry, worker visitor and classifier, target-equal facts, core retention,
renderer replacements and invariants, pipeline fallback, options/report,
fixtures, full atl sweep against a same-SHA baseline).

### Implementation notes (D3g part 1)

The worker now records discarded-arm decisions without applying edits. Protocol
14 carries A16, the judge/checking compiler gate and arm records with physical
ranges and per-instance values. Reports say `would-remove` and count the candidate
bytes. Retention reads every original token and AST edge; rendering inserts no
tripwires. Rendered provenance drops analysis ranges tied to the old buffer.
The portable-traits registry is generated reproducibly, embeds with its SHA256
at configure time, and admits only verified rows for the audited dialect.

Conservative implementation choices where written provenance is incomplete:

- An unavailable written argument, default, deduction source, pack expansion or
  alias form keeps the arm, with a provenance reason; a folded type/value is
  never a replacement for that evidence. Certification checks the complete
  enclosing argument lists, so an unrelated tainted argument may also retain an
  arm whose condition uses only part of that list.
- Qualified user static-member lookup additionally certifies the qualifier's
  transitive base lists. The design does not specify how to certify a callee
  inherited through a target-selected base; that lookup keeps the arm when the
  base proof is unavailable. Static calls through an evaluated object expression
  stay outside the integer-only call grammar and keep the arm.
- Strict `sizeof...` comparisons against small nonnegative integer literals are
  certified without assuming a width for its language-supplied `size_t` result.
  Arithmetic on that result still requires stable widths. Unresolved or recursive
  pure-call and alias proofs retain the arm rather than use evaluation results.

Review revision choices (2026-12-02):

- Completed declaration proofs are cached by classification context. Each arm
  proof is capped at 16,384 traversal nodes and 192 nested proof steps; either
  limit keeps it with `analysis budget`. The earlier inert-initializer proof
  also caches successful suffixes at the same depth, preserving its old rules.
- Omitted arguments are tied separately to defaults or structurally deducible
  function parameters. Unsupported deduction positions (including alias forms,
  packs and unavailable written sources) keep the arm. Implicit copies and
  deduced `auto` variables lead back to the original written expression.
- Registered containers are opaque; only registered element projections and
  alias chains directly spelling those projections qualify. Explicit allocators
  must directly spell the default `std::allocator<Element>`; indirect allocator
  aliases stay conservative. Extents certify their written expression before the
  library's implicit conversion to `size_t`. Clang's split `>>` locations are
  distinguished from real macro expansions; every written range still checks
  macro invocations and directives.

System-use certification revision (2026-12-02):

- R tracks concrete user records separately from seeds S1–S4. Its closure
  includes member return/parameter types, pointees/referents, aliases,
  fields (including variants) and bases. A separate ADL closure visits
  enclosing classes, bases and type arguments for their friends and associated
  namespaces; it does not add those classes' other members to R. Instantiated
  non-template members and non-generic lambda bodies are not seeds. A member's
  self type does not promote its seed to the enclosing class; a different
  specialization still contributes its edge. Virtual members of templated
  classes have a separate veto.
- Non-dependent references to exact non-template functions or members of a
  concrete class specialization stop at completed bodies. Completion requires
  the actual definition's body after the end-of-TU instantiation drain; a
  pattern body, pending friend definition, queued instantiation or declaration
  is insufficient. Qualifier type references cannot reopen the completed body.
  Dependent lookups retain their pattern edges. Instantiated member templates
  normalize back through their member-template patterns, and dependent lambda
  closures are not mistaken for the concrete closures exposed to system code.
- Function specifications have graph nodes separate from bodies; parameter
  defaults, field initializers and static initializers retain their declaration
  nodes. The cutoff still follows defaults, initializers, `noexcept`, constraints
  and explicit specifications, including written defaults on redeclarations.
  Signature types close R without promoting a completed member to a class seed.
- Dormant references, defaults, constraints, exception/explicit specifications
  and name-wide dependent lookups still propagate at pattern level. Parameter
  defaults and default member initializers map back to their written pattern
  declarations (fields by declaration order, including unnamed fields).
  `via <seed>` diagnostics retain BFS discovery order. HandleTranslationUnit
  runs after Clang's end-of-TU instantiation drain. The ADL closure reads the
  existing AST and written patterns: Clang's Sema ADL helper can instantiate
  incomplete classes during its completeness checks, so it is not used.
- Conservatively, a class with no formed definition uses its pattern and seeds
  its uninstantiated members. Defaults, default member initializers and static
  initializers are seeds even when Clang cannot prove which uses instantiated
  them. User specializations of system templates additionally seed their whole
  specialization pattern, retaining the full-specialization `std::hash<UserT>`
  fixture even when its non-template call body is already available.
- ADL namespace candidates with dependent parameters are seeded without trying
  to prove overload viability or guessing which names another library might
  use. This can retain generic namespace helpers in the real ATL reports.
  Zero-argument helpers and functions taking only unrelated fixed types do not
  qualify merely by sharing a namespace. Portability-only container fixtures
  place their helper in an unrelated namespace to keep testing the classifier.
  Written system references to user templates conservatively count as S3 when
  forwarded versus computed arguments cannot be distinguished; implicit
  substituted type references only add R.
- Target-equal type macros compare normalized specifier multisets: redundant
  `int` and signed integer spellings normalize, order is ignored, and all three
  char types remain distinct. Numeric macro tokens stay exact. Long-double
  format dimensions and capability flags are compared explicitly; redundant
  decimal renderings of floating constants and GCC-only conformance flags are
  not format dimensions. GCC prints more decimal digits for the same format.
- The approximate-profile resolver allowlist is unchanged. GCC 13–16 snapshot
  builtin char16/char32 type spellings travel in a separate immutable A16
  certificate (worker protocol 15), since their effective resolver facts are
  unknown. They do not become preprocessor or retention facts. Command-origin
  facts and parse overrides still reject the certificate. The CSES profile
  matches x86_64-linux-gnu Clang predefines; LLP64 and ARM64 remain strict.

The visitor traverses patterns, instantiations and implicit code, collects system
use edges across the complete TU, then propagates uncertified patterns before
making decisions. A non-dependent condition in an uninstantiated pattern does not
count as an observed instance. Each `if` location has one candidate record; for
`both values` and `never instantiated`, its then range represents the kept
location and the reason applies to both arms. Outer would-remove candidates
subsume nested records before byte accounting. These records affect reports only.

Validation used the SHA256SUMS-verified LLVM 23.1.5 Linux ARM64 SDK with
Clang 22.1.8, LLD, `-O1` and `-j2`, with hard configure/build/test timeouts
and VM-local SDK/build directories. The final complete CTest run passed
113/113 tests, with zero failures (243.41 seconds). The complete unit selection
passed 381 cases with zero failures and three platform skips; extraction corpus
cases passed 149/149, extraction model cases 117/117, discarded-arm cases 118/118,
and real CLI cases 74/74. Registry generation validation and enabled/disabled
output-byte identity checks passed. The downloaded SDK was removed afterwards;
the discarded-arm suite passed another 118/118 cases without it. Build artifacts
and logs remain outside the repository. No commit was made.

Review real-world check: archived atl commit
`9f653713e886d7ee88f3f49e2168e23a862b8bb2` without modifying its checkout,
then ran `distill --judge cses --report` on
`docs/examples/series-composition/quick.cpp`. The ARM64 parse and CSES x86_64
facts differ, so the report uses **strict** mode: 0 would-remove, 22 kept.
`include/atl/nt/series_composition_ntt.hpp:104` else is kept for the written
`size_t`; `include/atl/nt/detail/series_composition_native_base.hpp:338` then
is kept for both values. The alias/default-engine pattern fixture passes under
target-equal facts and keeps the arm in strict mode. The real generated output
is byte-identical with A16 disabled and with the earlier analysis output.

Review validation: the final complete CTest run passed **113/113** entries with
zero failures (272.77 seconds, `-j2`): **381** unit cases with three platform
skips, **149/149** extraction cases, **117/117** extraction-model cases,
**187/187** discarded-arm cases and **74/74** CLI cases. The D3g fixtures compare
A16-enabled/disabled rendered bytes, and registry regeneration checks pass.
The real atl output also compiles and matches `quick.out` under GCC and
Clang 22.1.8. This used the same SHA256SUMS-verified LLVM 23.1.5 ARM64 SDK
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang 22.1.8, LLD and `-O1`, with hard command timeouts and six-GiB build/test
address-space caps. The SDK and temporary atl archive were deleted afterward;
reports and build logs remain under `~/.cache/distill-build/d3g-review`.
No commit was made.

System-certification revision ATL check: ran `distill --judge cses --report`
with `g++ -std=c++23 -O2 -Iinclude` against temporary worktrees of the
read-only `~/projects/atl-cpp` repository: series-composition/quick.cpp at
`9f653713e886d7ee88f3f49e2168e23a862b8bb2`, and top-tree/basic.cpp at
`05625cc`. The parse is ARM64 and the CSES judge is x86_64, so both reports
use **strict** facts and local checking. Decisions by reason, omitting the
`via <seed>` detail:

| Reason | series-composition | top-tree |
| --- | ---: | ---: |
| system instantiation | 10 | 41 |
| never instantiated | 9 | 16 |
| both values | 2 | 8 |
| not portable: library typedef uint64_t | 1 | 0 |
| Total kept | 22 | 65 |
| would-remove | 0 | 0 |

There are **no would-remove lines** in either report. Output bytes match both
A16-disabled rendering and the saved pre-revision output: series-composition
186,263 B and top-tree 164,479 B. The temporary ATL worktrees and their private
bare repository were removed. Reports and validation logs are under
`~/.cache/distill-build/d3g-certification`.

Final system-certification revision validation: **113/113 CTest entries passed**
with zero failures (298.79 seconds, `-j2`): **382 unit passes, three platform
skips**, **149/149 extraction cases**, **117/117 extraction-model cases**
(1,102 checks), and **223/223 D3g cases**. The D3g run includes A16-enabled /
A16-disabled byte comparisons and GCC/Clang compile/runtime oracles, plus the
incomplete-associated-class regression that would fail if analysis instantiated
it. Built with the SHA256SUMS-verified LLVM 23.1.5 Linux ARM64 SDK
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang 22.1.8 and LLD 22.1.8, `-O1 -DNDEBUG`, `-j2`, six-GiB address-space
caps and hard configure/build/test timeouts. The SDK was removed after the
final run; its acquisition record and the build/test/report logs remain under
`~/.cache/distill-build/d3g-certification`. No commit was made.

Completed-body cutoff revision ATL check (2026-12-02): reports from the same
read-only ATL source, commits, commands and ARM64/strict facts as above are saved
under `~/.cache/distill-build/d3g-cutoff/` (`series.rep`, `top.rep`, and
`report-summary.json`). Decisions by reason, stripping the `via` detail:

| Reason | series-composition | top-tree |
| --- | ---: | ---: |
| system instantiation | 10 | 41 |
| never instantiated | 9 | 16 |
| both values | 2 | 8 |
| not portable: library typedef uint64_t | 1 | 0 |
| Total kept | 22 | 65 |
| would-remove | 0 | 0 |

Every would-remove line: **none in either report**. Top first-seed counts (all
seeds are listed here, including ties; the full constructor template spelling
is preserved in `top.rep` and `report-summary.json`):

| series-composition seed | Count |
| --- | ---: |
| `atl::detail::miller_rabin_impl`, `include/atl/nt/detail/primality_base.hpp:11` | 4 |
| `atl::detail::is_same_sequence`, `include/atl/nt/detail/convolution_base.hpp:49` | 1 |
| `atl::detail::engine_square`, `include/atl/nt/detail/convolution_base.hpp:67` | 1 |
| `atl::series_power`, `include/atl/nt/power_series_ntt.hpp:142` | 1 |
| `atl::detail::points_tree_storage::build`, `include/atl/nt/detail/polynomial_points_native_base.hpp:375` | 1 |
| `atl::detail::points_shift_factorial`, `include/atl/nt/detail/polynomial_points_native_base.hpp:143` | 1 |
| `atl::series_compositional_inverse`, `include/atl/nt/series_composition_ntt.hpp:98` | 1 |

| top-tree seed | Count |
| --- | ---: |
| `atl::detail::top_tree_impl::init`, `include/atl/ds/top_tree_engine.hpp:1152` | 21 |
| `atl::detail::top_tree_impl::top_tree_impl<...>`, `include/atl/ds/top_tree_engine.hpp:1427` | 15 |
| `atl::detail::forward_element`, `include/atl/ds/detail/forward_element.hpp:47` | 3 |
| `atl::detail::move_or_copy`, `include/atl/ds/detail/algebra.hpp:25` | 1 |
| `atl::detail::splay_is_root`, `include/atl/ds/splay_engine.hpp:97` | 1 |

Both outputs are byte-identical to A16-disabled rendering and the saved
pre-revision outputs: series-composition **186,263 B**, top-tree **164,479 B**.

Completed-body cutoff validation: **113/113 CTest entries passed**, zero failures
(331.55 seconds, `-j2`): **382 unit passes with three platform skips**,
**149/149 extraction corpus cases**, **117/117 extraction-model cases**
(**1,102 checks**), **241/241 D3g cases**, and **74/74 CLI-options cases**
(637 checks). The 18 added D3g fixtures cover enclosing/associated-class friends
and the corresponding absence of member seeds, inherited members/templates,
completed versus merely attached definitions, dependent references, unused
defaults, initializer/specification nodes, and non-generic lambdas inside
function templates. Enabled/disabled rendering comparisons and the GCC/Clang
runtime oracles pass. The downloaded, SHA256SUMS-verified LLVM **23.1.5** Linux
ARM64 SDK used SHA256
`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`;
the build used Clang **22.1.8**, LLD **22.1.8**, `-O1 -DNDEBUG`, `-j2`, six-GiB
address-space caps and hard configure/build/test timeouts. The SDK and temporary
ATL worktrees/private bare clone were removed afterward. Build/test/report logs
and the SDK acquisition record remain under `~/.cache/distill-build/d3g-cutoff/`.
`git diff --check` passes. No commit was made.


### D3g first-reason trace (analysis only)

`DISTILL_D3G_TRACE=1` adds an optional report section with the first reason
for every R insertion, including the system declaration and source location,
reference kind, referenced user declaration, and closure parent. S1/S2 seed
lines name their R class and distinguish member, friend, ADL namespace and
direct system references; reached nodes retain the existing BFS predecessor.
Protocol 16 transports only diagnostic strings. No discovery order, cutoff,
retention decision or source edit changed. The worker fixture compares the
entire serialized analysis with tracing on/off after removing the trace, plus
rendered bytes, environment gating, first-discovery uniqueness and seed ownership.

ATL traces, full reports, CSV inventories, selected full chains and JSON counts
are under `~/.cache/distill-build/d3g-trace/` (`report.md`,
`selected-chains.json`, `trace-summary.json`, `top.rep`, `series.rep`).
The source checkouts were a private shared bare clone of read-only
`~/projects/atl-cpp`, with detached temporary worktrees at `05625cc` for
`docs/examples/top-tree/basic.cpp` and
`9f653713e886d7ee88f3f49e2168e23a862b8bb2` for
`docs/examples/series-composition/quick.cpp`.

First-discovery chains:

- Top-tree: `std::__detail::__or_fn`, `/usr/include/c++/15/type_traits:182`,
  has a dependent `value` lookup. The existing name-wide fallback reaches the
  `value` parameter of `atl::detail::top_tree_impl::reset_node`,
  `include/atl/ds/top_tree_engine.hpp:892`. Its owning class joins R at :549:
  the pattern (R75) and the `extremes<long long>` / `diameter<long long>`
  concrete specializations (R76/R77). R75's member constructor template at
  :1427 becomes an S1 seed. Separately,
  `std::basic_ostream::basic_ostream`, `/usr/include/c++/15/bits/ostream.h:93`,
  has a dependent `init` call; name-wide fallback reaches `top_tree_impl::init`
  at :1152 and directly makes it an S1 seed. The artifacts preserve full specialization names and all
  first seed attributions, including specification and special-member nodes.
- Series-composition: `std::vector`,
  `/usr/include/c++/15/bits/stl_vector.h:458`, receives
  `atl::detail::series_sparse_term<Coefficient>` as a template argument.
  Its pattern at `include/atl/nt/detail/power_series_extensions_native_base.hpp:68`
  joins R (R6). Its ADL-associated namespace is `atl::detail`, so S1 admits
  `atl::detail::miller_rabin_impl`,
  `include/atl/nt/detail/primality_base.hpp:11`; its dependent
  `Arithmetic const&` parameter passes the conservative association check.
  The first seed cause is an ADL-associated namespace template. There is no
  member-template predecessor for this seed in the unchanged analysis.

| First reason for joining R | Top-tree | Series-composition | Total |
|---|---:|---:|---:|
| Call | 0 | 0 | 0 |
| Member access | 42 | 28 | 70 |
| Construction or destruction | 0 | 0 | 0 |
| Template argument of a system template | 8 | 2 | 10 |
| Element type | 0 | 0 | 0 |
| Concept satisfaction check | 8 | 0 | 8 |
| Type trait instantiation | 72 | 30 | 102 |
| Implicit special member | 0 | 0 | 0 |
| Closure over a base, member or signature | 6 | 1 | 7 |
| **All R classes** | **136** | **61** | **197** |

Counts include every record inserted by the existing analysis, including
patterns; later references do not replace the first reason. Both rendered
outputs and all arm decisions match trace-disabled runs; source bytes also
match the saved pre-change outputs: top-tree **164,479 B**, series-composition
**186,263 B**. The cses profile selects GCC 13.3; it is unavailable on this
ARM64 host, so the CLI reports local GCC 15.2 verification.

Validation: **113/113 CTest entries passed**, zero failures (329.96 seconds,
`-j2`): **382 unit passes with three platform skips**, **149/149 extraction
corpus cases**, **117/117 extraction-model cases** (1,102 checks),
**242/242 D3g cases**, and **74/74 CLI-options cases** (637 checks).
All **409 Python tooling tests passed**, including 200 library tests.
The final complete suite ran with fixed binaries after updating the stale
protocol-version assertion. Trace on/off model identity, source-byte comparisons
and the existing GCC/Clang runtime oracles pass.

Built with the SHA256SUMS-verified LLVM **23.1.5 Linux ARM64 SDK** (SHA256
`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2`, six-GiB address-space caps,
and hard configure/build/test timeouts. The SDK, temporary ATL worktrees and
private bare clone were removed. Logs, the acquisition record and validation
summary remain under `~/.cache/distill-build/d3g-trace/`.
`git diff --check` passes. No commit was made.

### D3g A6-bounded ADL and user-only dependent lookup (analysis only)

The amended §4.7 system-use rules now use the existing embedded A6 registry,
selected by the model's dialect, to gate ADL-only seeds. Namespace templates
in associated namespaces and friends of R or ADL-associated classes must have
an operator name or an A6-listed name. Member templates of R classes retain
their unconditional S1 seeds, and concrete references from instantiated system
code retain their existing traversal. Unresolved lookup/member expressions and
deferred name-wide lookup use only user contexts; unresolved user names include
every same-named user declaration, and dependent spellings in system patterns
no longer expose
unrelated user parameters, fields or member templates to R/S1.

Updated the earlier arbitrary-name friend/namespace positive fixtures to use
`swap`, and added negative arbitrary-name friends and namespace `N::helper<T>()`
fixtures (including a dependent defaulted parameter), positive `swap` → helper
and arbitrary-name R member-template cases, and regressions for user `value`
parameters/fields and `init` member templates alongside `<type_traits>` and
`<ostream>`. Additional synthetic-system regressions distinguish dormant
unresolved candidates from concrete instantiated calls, and check name-wide
user lookup across namespaces. The new trace fixture asserts that these
spurious R classes and seeds are absent, checks the surviving ADL/member seed
attributions, and compares the entire serialized analysis after removing
diagnostic strings and the rendered
bytes with tracing on/off. Every ordinary D3g fixture also retains its A16
on/off byte comparison. No source-edit or retention rule changed.

Validation (2026-12-03): the final complete CTest run passed **113/113 entries**,
zero failures (334.95 seconds, `-j2`): **382 unit passes with three platform
skips**, **149/149 extraction corpus cases**, **117/117 extraction-model cases**
(**1,102 checks**), **257/257 D3g cases**, and **74/74 CLI-options cases**
(637 checks). The first full run passed 254 D3g cases; the final run includes
three additional unresolved-name regressions. One intermediate run was stopped
to replace a new fixture's nonportable `is_same<T, int>` condition with a literal,
so the negative lookup test isolates lookup under strict facts.

Built with the SHA256SUMS-verified LLVM **23.1.5 Linux ARM64 SDK** (SHA256
`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2`, six-GiB address-space caps,
and hard configure/build/test/report timeouts. The SDK archive/extraction and
temporary ATL worktrees/private bare clone were removed. A real CLI extraction
and report still passed after SDK deletion.

ATL reports used `distill --judge cses --report` with
`g++ -std=c++23 -O2 -Iinclude`, with `DISTILL_D3G_TRACE` unset and set to exactly
`1`, plus fresh A16-disabled comparisons. The detached temporary worktrees came
from a private shared bare clone of read-only `~/projects/atl-cpp`:
`docs/examples/top-tree/basic.cpp` at `05625cc`, and
`docs/examples/series-composition/quick.cpp` at
`9f653713e886d7ee88f3f49e2168e23a862b8bb2`. Both reports use **strict** facts:
the parse is ARM64 and the CSES profile is x86_64. CSES selects GCC 13.3,
unavailable locally; checking used local GCC 15.2.

Decisions by reason, stripping the `via <seed>` detail (identical with tracing
on/off):

| Reason | Top-tree | Series-composition |
| --- | ---: | ---: |
| system instantiation | 41 | 10 |
| never instantiated | 16 | 9 |
| both values | 8 | 2 |
| not portable: library typedef uint64_t | 0 | 1 |
| **Total kept** | **65** | **22** |
| **would-remove** | **0** | **0** |

Every would-remove line: **none in either report**. All first seeds attributed
to arm decisions, including ties, and their first R reasons:

| Example / first seed | Count | First R reason |
| --- | ---: | --- |
| Top-tree: `atl::splay_engine::splay_pushed`, `include/atl/ds/splay_engine.hpp:532` | 37 | R53 `atl::splay_engine` (:505), type trait instantiation: `std::is_class_v<atl::splay_engine>`, `/usr/include/c++/15/type_traits:3457`. |
| Top-tree: `atl::detail::integer_key_table::entry_value`, `include/atl/ds/detail/edge_id_table.hpp:121` | 3 | R71 `atl::detail::integer_key_table<unsigned int>` (:31), closure through `atl::detail::forest_edge_registry::ids`, `include/atl/ds/detail/forest_edge_registry.hpp:22`, from R50 `atl::detail::forest_edge_registry`. R50's first reason is type trait instantiation: `std::conditional`, `/usr/include/c++/15/type_traits:2466`. |
| Top-tree: `atl::splay_engine::rotate`, `include/atl/ds/splay_engine.hpp:543` | 1 | R53, the same `std::is_class_v` first reason above. |
| Series-composition: `atl::mod_int::unchecked`, `include/atl/nt/mod_int_static.hpp:87` | 4 | R0 `atl::mod_int<unsigned int, 998244353>` (:47), type trait instantiation: `std::enable_if`, `/usr/include/c++/15/type_traits:139`. |
| Series-composition: `atl::scalar_ntt::forward_with`, `include/atl/nt/detail/ntt_engine_base.hpp:252` | 3 | R4 `atl::scalar_ntt` (:168), type trait instantiation: `std::conditional`, `/usr/include/c++/15/type_traits:2461`. |
| Series-composition: `atl::ntt_engine_base::convolve`, `include/atl/nt/detail/ntt_engine_base.hpp:102` | 3 | R8 `atl::ntt_engine_base<atl::scalar_ntt>` (:89), closure over R4 `atl::scalar_ntt`'s base; the root first reason is the same `std::conditional` at :2461. |

All six first seeds are member seeds. R now contains **74** top-tree classes
and **10** series-composition classes (previous trace: 136 and 61). The earlier
`std::__or_fn` / dependent `value` and `basic_ostream` / dependent `init` sources
no longer contribute name-wide system seeds; `miller_rabin_impl` is no longer
an arbitrary-name ADL namespace seed. The remaining member seeds still reach
the same arm locations, so the aggregate decision counts stay unchanged.

Both outputs are byte-identical with tracing on/off, with A16 disabled, and to
the saved pre-change outputs: top-tree **164,479 B**, series-composition
**186,263 B**. Complete reports, every trace line, R CSV inventories, seed counts
and full first-reason closure chains, command/revision records, SDK acquisition,
cleanup and validation summaries, and all logs are saved under
`~/.cache/distill-build/d3g-a6/` (`report.md`, `report-summary.json`,
`atl-runs.json`, `validation-summary.json`, `top.rep`, `series.rep`).
`git diff --check` passes. No commit was made.

### D3g opaque standard traits (analysis only)

System-use R now excludes user types referenced only as arguments of the
opaque standard traits in §4.7. Classification uses the outermost standard
name under global `std`, allowing inline ABI namespaces and transparent
linkage contexts. The registry accepts the new `opaque` classifier and adds
`enable_if`, `conditional`, `type_identity` and their available alias forms
without replacing existing category/identity/base/transform rows. These new
rows certify system-use opacity only; the portable-condition whitelist does
not expand.

A preliminary system-template use graph tracks concrete specializations and
substituted alias types before R collection. It excludes
namespace-sibling helper instantiations used only to evaluate opaque traits,
including `__detail::__or_fn` and `__and_`, while preserving helpers also reached
from operation-testing traits or concepts. Written instantiation locations
supplement concrete references only for concepts, because successful concept
satisfaction need not retain its evaluated expression in the AST. Class,
function and alias primaries do not merge the uses of their distinct concrete
specializations. Unknown origins remain conservative.
Opaque trait objects also stop recursive argument exposure; a selected alias
result passed to another system template still exposes its actual type.
User specializations retain S4 handling. First-reason diagnostics remain
separate from the classification and graph.

Fixtures cover the requested `is_class_v`, `conditional_t` and `enable_if_t`
negative cases, `constructible_from` and `is_invocable_v` positive cases, the
other listed opaque concepts and registered transforms, operation-testing
concepts/traits, nested system containers, helper reuse for the same and different
types in either evaluation order, inline namespaces and
same-named templates outside the standard-name boundary. Helper regressions
compare complete serialized analysis with tracing on/off and rendered bytes
with A16 on/off.

Validation (2026-12-03): the final complete CTest run passed **113/113 entries**,
zero failures (325.30 seconds, `-j2`): **382 unit passes with three platform
skips**, **149/149 extraction corpus cases**, **117/117 extraction-model cases**
(**1,102 checks**), **288/288 D3g cases**, and **74/74 CLI-options cases**
(**637 checks**). All 31 added D3g cases pass, including trace/analysis/source
identity and the ordinary fixtures' A16-enabled/disabled source comparisons.
The expanded D3g suite completed in 72.75 seconds under its unchanged hard
120-second cap. Intermediate validation was restarted while adding the
specialization/alias regressions; the final full run is green.

Built with the SHA256SUMS-verified LLVM **23.1.5 Linux ARM64 SDK** (SHA256
`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2`, six-GiB address-space caps,
and hard configure/build/test/report timeouts.

ATL reports use judge **cses**, `g++ -std=c++23 -O2 -Iinclude`, and detached
temporary worktrees from a private shared bare clone of read-only
`~/projects/atl-cpp`: `docs/examples/top-tree/basic.cpp` at `05625cc`, and
`docs/examples/series-composition/quick.cpp` at
`9f653713e886d7ee88f3f49e2168e23a862b8bb2`. Both have **strict** facts (ARM64
parse, x86_64 judge); local checking uses GCC 15.2 because CSES's GCC 13.3 is
unavailable. `DISTILL_D3G_TRACE` is unset for the plain reports and exactly `1`
for traced reports. Fresh A16-disabled reports are included.

Decision counts with `via <seed>` stripped are identical with tracing on/off:

| Reason | Top-tree | Series-composition |
| --- | ---: | ---: |
| system instantiation | 41 | 10 |
| never instantiated | 16 | 9 |
| both values | 8 | 2 |
| not portable: library typedef uint64_t | 0 | 1 |
| **Total kept** | **65** | **22** |
| **would-remove** | **0** | **0** |

Every would-remove line: **none in either report**. All first seeds attributed
to arm decisions, including ties, with their first R reasons:

| Example / first seed | Count | First R reason |
| --- | ---: | --- |
| Top-tree: `atl::detail::top_tree_impl::has_tags`, `include/atl/ds/top_tree_engine.hpp:561` | 21 | R52 `atl::detail::top_tree_impl` (:549), concept satisfaction check: `std::constructible_from`, `/usr/include/c++/15/concepts:161`. |
| Top-tree: `atl::detail::top_tree_impl::top_tree_impl<...>`, `include/atl/ds/top_tree_engine.hpp:1427` | 15 | R52, the same `std::constructible_from` first reason. |
| Top-tree: `atl::detail::top_tree_impl::values_source`, `include/atl/ds/top_tree_engine.hpp:1184` | 3 | R52, the same `std::constructible_from` first reason. |
| Top-tree: `atl::detail::top_tree_impl::make_pool`, `include/atl/ds/top_tree_engine.hpp:1173` | 1 | R52, the same `std::constructible_from` first reason. |
| Top-tree: `atl::detail::top_tree_impl::splay_compress_pushed`, `include/atl/ds/top_tree_engine.hpp:622` | 1 | R52, the same `std::constructible_from` first reason. |
| Series-composition: `atl::mod_int::unchecked`, `include/atl/nt/mod_int_static.hpp:87` | 10 | R0 `atl::mod_int<unsigned int, 998244353>` (:47), type trait instantiation: `std::__type_identity`, `/usr/include/c++/15/type_traits:167`. |

All six first seeds are member seeds. R contains **63** top-tree classes and
**7** series-composition classes (previously 74 and 10). The previous opaque
`is_class_v`, `conditional` and `enable_if` first reasons no longer contribute;
other system uses still reach the same arm locations, so aggregate decision
counts remain unchanged.

Both source outputs match tracing on/off, A16 on/off, and the saved pre-change
outputs from both `d3g-a6` and `d3g-trace`: top-tree **164,479 B**,
series-composition **186,263 B**. Reports, full seed spellings and first-R
attributions, trace lines, R CSV inventories, commands/revisions, acquisition
records and validation logs are saved under `~/.cache/distill-build/d3g-opaque/`
(`report.md`, `report-summary.json`, `atl-runs.json`, `validation-summary.json`,
`top.rep`, `series.rep`). The downloaded SDK, temporary ATL worktrees and
private clone were removed. A real CLI extraction/report still passed after
SDK deletion. `git diff --check` passes. No commit was made.

### Implementation notes (D3g part 2)

Codex review (2026-12-03): a `#define`/`#undef` between the condition and
the arm could change what the re-spelled condition means at the tripwire, so
a violated A16 would assert the wrong value silently. Arms with any
preprocessor directive between the condition and the arm are kept (`directive
before arm`; fixture `tests/cases/discarded-arms/directive-gap.cpp`).

Arm replacements now participate in lexical retention and AST dependency
extraction. The worker skips entire replaced subtrees, including local
declarations, dependent names, type edges and system-use edges. For arms whose
tripwires are not shorter, it extracts one alternate dependency model with all
such arms restored. Retention runs its fixpoint once on each model and restores
all candidates only if every family's kept bit agrees. Nested decisions remain
subsumed even if their outer range is subsequently restored; this conservative
choice avoids a second eligibility/retention loop.

The renderer preserves physical newlines inside replaced ranges, emits each
tripwire at the arm's first token, and recomputes subsequent markers. This
preserves later `__LINE__` observations even on the same source line. The
rendering invariant independently derives polarity wrapper tokens and the
condition's tokens from the immutable flat model. Raw/flat renderings never
consume replacement decisions. Shortening's existing invariant checks both
condition copies under the same spelling map.

Conservative interpretation: a condition containing a physical newline is kept
(`multiline condition`). The specification requires both a byte copy of the
written condition and assignment of every inserted token to the arm's first
logical line; without modifying that copy, these cannot both be guaranteed for
multiline conditions, especially comments, splices and raw literals. Conditions
or arms crossing generated markers are also kept. No design semantics were
changed.

The pipeline re-extracts and fully checks pruned output without A16 after any
failed A16 candidate containing replacements, before using flat. The retry is
sequential and bounded to one candidate. Worker protocol 17 adds the alternate
dependency extraction; all existing policy input identity checks remain.
Fixtures exercise both assertion polarities, nested ranges, jointly removed
helper references, joint restoration, dependent return deduction, init-statements,
user `operator!`, shared-line `__LINE__`, opt-out byte identity, the no-profile
CWG2518 gate, and a forged live-arm certificate that fails an actual compiler
assertion and falls back to pruned without A16 with both verification modes.

The pre-existing `member_dependent_using` extraction fixture explicitly disables
A16 so it continues testing D3e retention through a discarded statement. A new
portable `dependent-using` runner fixture checks that A16 removes that statement's
dependent type and member references. Fixture expectations for part 1's former
analysis-only byte identity now require unchanged raw/flat bytes, opt-out byte
identity and monotone retention, with both pruned variants compiled and run.

Validation (2026-12-03): final full CTest **114/114**, zero failures,
**300.36 seconds**, `-j2`; **288/288** existing discarded-arm cases,
**28/28** new GCC/Clang pipeline fixture runs, **149/149** extraction corpus
cases, **117/117** extraction-model cases (1,102 checks), and **74/74** CLI
cases (637 checks). The final build used the existing
`~/.cache/distill-build/d3g-opaque/build` setup, the release-SHA256SUMS-verified
LLVM **23.1.5 Linux ARM64 SDK**, host Clang **22.1.8**, LLD,
`-O1 -DNDEBUG`, `-j2`, and six-GiB address-space caps. Configure, build and
full CTest had hard timeouts of 180, 900 and 1,200 seconds, respectively;
CTest entry timeouts remain in force. `git diff --check` passes.
Summary: `~/.cache/distill-build/d3g-part2/report.md`. No commit was made.

### Implementation notes (D3h part 1)

A18 `constrained-out-members` now reports potential constructor removals,
bytes and distinct class/conjunct tripwires. Protocol 18 carries the immutable
setting and candidate records, including out-of-line definitions. Retention
and rendering do not consume these records. Sema checks each conjunct as a
separate nested requirement with the specialization's multi-level arguments,
after all existing retention inputs have been extracted. Concept-ids and
disjunctions stay whole. Portability, argument provenance, target-equal facts
and the R/S1–S4 graph reuse D3g. Current-specialization provenance requires
unchanged arguments in the written pattern; folded equality is insufficient.

Conservative keeps, for consideration in part 2:

- Declared specializations whose primary/partial selection is unresolved do
  not trigger definition instantiation: potentially affected constructors are
  kept with `specialization definition unavailable`.
- Parameter-dependent partial-specialization CTAD without a D3g source
  certificate is kept with `not portable: argument provenance unavailable`.
  Partial constructors with literal false conjuncts can still be certified.
- Unbound `using T::T` keeps all candidates in that translation unit
  (`inheriting constructors: unresolved`). Dependent bases that could select
  a partial specialization keep constructors of the primary and every partial.
  A dependent derived template without formed specializations, or with a
  declared specialization whose inheriting using-declarator is unavailable,
  is also kept: its base specialization cannot be certified against the formed
  base set. Resolved derived specializations use condition 4's CTAD, survivor,
  literal-type and chain checks after all per-candidate decisions. These checks
  repeat when a keep changes the removal set; the first candidate needing a
  survivor is kept deterministically in AST discovery order. A dependent
  constructor friend without a resolved overload identity keeps the named
  class's constructors.
- Direct references to class constexpr functions and user non-member
  variables are kept under the incomplete-class/name restriction; permitted
  static constexpr flags and their initializers still need the D3g proof.
- Unavailable evaluation or declaration ranges keep a diagnostic record.
  Suppressed probe diagnostics remain visible to Clang's diagnostic error
  trap, so hard errors in nested instantiations keep the constructor without
  changing the original parse's success or its retention inputs.

Condition 7's lambda check now excludes each constructor redeclaration's body
and ctor-initializer, including out-of-line definitions. Other shared D3g
vetoes still inspect those expressions; lambdas in declarators, defaults and
constraints still keep the constructor. Retention and output remain unchanged.

The task's minimal `Impl`/`Pub` example leaves only `Impl()` after removal,
so it conflicts with condition 4's non-default/copy/move survivor requirement.
The implementation follows that requirement: the exact example is kept with
`inheriting constructors: no inheritable survivor`; the alias-based variant
with a surviving `Impl(double)` reports would-remove.

Original part 1 validation (2026-12-03), with fixed final binaries:
**115/115 CTest entries passed, zero failures** (351.42 seconds, `-j2`): **383 unit passes, zero
failures and three platform skips**; **149/149 extraction corpus cases**;
**117/117 extraction-model cases** (1,102 checks); **288/288 D3g cases**;
**67/67 D3h cases**; **30/30 discarded-arm pipeline fixtures** (GCC and Clang);
and **75/75 CLI-options cases** (651 checks). All **398 Python tooling tests
passed**, including 200 library tests. D3h fixtures compare enabled/disabled
retention inputs and flat/pruned bytes, round-trip the protocol, and cover all
eight conditions and the proposal's constructor review examples. CLI checks
also compare ordinary and shortened output bytes with A18 enabled/disabled.

Amended conditions 4/7 validation (2026-12-03): **115/115 CTest entries
passed, zero failures** (352.07 seconds, `--timeout 400 -j2`, with a
1,200-second hard suite timeout). This includes **96/96 D3h cases**, checking
enabled/disabled retention inputs and output bytes, **288/288 D3g cases**,
**149/149 extraction cases**, **117/117 extraction-model cases** (1,102 checks),
**30/30 discarded-arm pipeline fixtures**, and **75/75 CLI-options cases**
(651 checks). The same SDK, compiler, build flags and address-space cap below
were used; build/configure commands also had hard timeouts.

Built with the SHA256SUMS-verified LLVM **23.1.5 Linux ARM64 SDK** (SHA256
`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2`, six-GiB address-space caps,
and hard configure/build/test timeouts. The build, extracted SDK and temporary
Python environment were removed. The SDK tarball alone is retained for part 2
at `~/.cache/distill-build/a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz`,
alongside verification logs and `verification.json`. Generated repository
caches were removed; no untracked files remain. `git diff --check` passes.
No commit was made.

### Implementation notes (D3g provenance and member access)

Reproduced with public ATL `bb7c6878d438dc5871bb76d60e25065b03f8d25a`
(`top-tree-no-std-seed`), all four `docs/examples/top-tree` programs, and
`--judge cses`. The immediate failure was an **implicit current-class type in
an instantiated constructor-template signature**: Clang supplies argument
TypeLocs with invalid locations. This is a reference to the enclosing instance,
not a written instantiation site. Excluding only source-less current-class
references exposes the second gap: alias uses were checked against the underlying
class's parameters (`sum_top_tree<long long>` appeared to omit `top_tree::Path`).
Sites now retain the alias specialization and use its own parameters/defaults.
Alias proofs pair the written expansion with its instantiated types to resolve
member type aliases, while still checking original tokens, qualifiers, arguments,
pack expansions and used defaults. Arguments after a pack expansion do not
borrow positional type certificates from expanded elements. Folded `decltype`
is not a source certificate.
Selected deduction guides record CTAD even beside an explicit use of the same
specialization; dependent arguments without a written source stay tainted.

Dependent qualified static-member lookup may defer only during pattern checking.
Every valued arm/constructor instance resolves a user static constexpr member,
checks its qualifier's argument provenance and recursively checks its initializer,
with cycle detection. Provenance proofs themselves cannot defer unresolved member
expressions. Library members, non-constexpr members, function references and
strict-mode `sizeof(long)` remain tainted. D3h still changes reports only.
Conjunct histories retain each attempted reason, including attempts before a dead
conjunct and later survivor vetoes; excerpts and the accumulated history are bounded.

Final native ARM64 CSES reports (counts are the final report's kept/replaced
records, including restoration and enclosing-declaration effects):

| Example | Arms before: kept / replaced | Arms after: kept / replaced | D3h would-remove before / after |
| --- | ---: | ---: | ---: |
| basic | 65 / 0 | 55 / 9 | 0 / 0 |
| subtree | 62 / 0 | 55 / 6 | 0 / 0 |
| path | 61 / 0 | 61 / 0 | 0 / 0 |
| diameter | 66 / 0 | 58 / 6 | 0 / 0 |

The baseline contained 50 `type provenance unavailable` arm reasons across
these reports; none remain afterwards, nor do `argument provenance unavailable`
or `dependent member access` arm reasons. Path remains system-seeded. The VM
and CSES differ in plain-char signedness and long-double format (113 versus 64
mantissa bits), so target-equal facts correctly remain unavailable. Constructor
flag conjuncts now report strict integer-identity taint; `constructible_from`
conjuncts retain their own library-trait reason. All four generated programs
compile with native GCC 15.2 and match ATL's checked-in `.out` files. Commands,
per-example reasons and exact counts: `~/.cache/distill-build/d3g-port/measurements.json`;
before/after reports remain beside it.

Validation: complete CTest **115/115 passed**, zero failures, **639.82 seconds**,
serially with the existing entry timeouts and a 1,200-second hard suite limit.
This includes **307/307 D3g cases**, **117/117 D3h cases**, **30/30 GCC/Clang
arm pipeline fixtures**, **149/149 extraction cases**, **117/117 extraction-model
cases** (1,102 checks), and **75/75 CLI cases** (651 checks). Parallel attempts
alongside corpus measurements hit the arm suite's existing 120-second timeout;
the final full run isolated tests serially (arms: 78.49 seconds). Build/configure
used the SHA256-verified LLVM 23.1.5 ARM64 SDK, Clang 22.1.8, LLD,
`-O1 -DNDEBUG`, `-j2`, six-GiB address-space caps and hard timeouts.
`verification.json`, `ctest.log` and `ctest-details.log` remain in the cache path
above. `git diff --check` passes.

Removed `d3g-port/{build,sdk,atl,venv,pip-cache}`, intermediate outputs,
generated sources/binaries and repository Python caches. Kept the original
`a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz` archive and measurement reports/logs.
No untracked repository files remain. No commit was made.

### Implementation notes (D3g portability review fixes)

Alias binding now peels type sugar on both sides without canonicalizing away
written template arguments or their default markers. Substitution proofs retain
member typedef sugar so their owning specialization is checked even through a
namespace alias that uses the member alias as an argument. A pack expansion must
have an exact instantiated argument list at that site; missing or still-dependent
expansion arity taints the proof instead of counting one argument per spelling.
Defaults actually used by the underlying template are checked at their source.
The source whitelist still checks the original spelling, including rejected
`decltype`/deduction forms.

Qualified static constexpr member certification now requires the specialization's
definition to be instantiated from its primary template. A whole-translation-unit
inventory rejects any declared partial or explicit specialization, including
forward declarations and declarations after the lookup. Member class templates
are traced through their enclosing instances and source templates; member
aliases and alias templates check both their enclosing definition and the reached
specialization. Explicitly specialized member-template definitions also taint
that source template's family. This is the conservative rule recorded in
§4.7; initializer and argument provenance checks still apply.

Added 21 fixtures each to D3g and D3h: empty/nonempty qualified alias packs,
used versus explicitly supplied defaults, unresolved pattern expansion arity,
selected and competing constrained partials, late partial/explicit declarations,
member template and enclosing-instance selection, member aliases/alias
templates, and namespace aliases with member-alias arguments. Primary-only
positive fixtures, including the existing ATL-like alias/default/member chain,
remain certified. The member review example was
certified before the fix and is now kept. With the pinned LLVM 23.1.5 SDK, the
qualified empty-pack review example already reports `sizeof` taint; its regression
and the new fail-closed arity rule preserve that outcome.

Re-ran all four top-tree examples at public ATL
`bb7c6878d438dc5871bb76d60e25065b03f8d25a`, freshly cloned into
`~/.cache/distill-build/d3g-port/atl`, with `--judge cses` on native ARM64.
Counts compare the PR head immediately before these review fixes with the final
classifier (including restoration/enclosing-declaration effects):

| Example | Arms before: kept / replaced | Arms after: kept / replaced | D3h would-remove before / after |
| --- | ---: | ---: | ---: |
| basic | 55 / 9 | 55 / 9 | 0 / 0 |
| subtree | 55 / 6 | 55 / 6 | 0 / 0 |
| path | 61 / 0 | 61 / 0 | 0 / 0 |
| diameter | 58 / 6 | 58 / 6 | 0 / 0 |

All eight generated programs (four before, four after) compiled with GCC 15.2
and matched the checked-in `.out` files. Commands, counts, reasons and runtime
results are in `~/.cache/distill-build/d3g-port/review-measurements-{before,after}.json`;
reports and logs remain in `review-{before,after}/` beside them.

Validation used the retained SHA256-verified LLVM **23.1.5 Linux ARM64 SDK**
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2` builds and
`ulimit -v 6000000`. Configure/build/full-suite hard limits were
180/900/1,200 seconds; individual CTest entry limits were unchanged. The full
suite ran serially to avoid the contention recorded in the preceding notes.

Final complete CTest: **115/115 passed**, zero failures, **658.63 seconds**.
This includes **328/328 D3g cases**, **138/138 D3h cases**, **30/30 GCC/Clang
arm pipeline fixtures**, **149/149 extraction cases**, **117/117 extraction-model
cases** (1,102 checks), and **75/75 CLI cases** (651 checks). The final arm suite
took 85.75 seconds under its unchanged 120-second limit. Exact verification and
full test output remain in `review-verification.json`, `review-ctest.log` and
`review-ctest-details.log` under the cache directory above.

Removed `d3g-port/{build,sdk,atl}`, all eight generated corpus sources/binaries,
the temporary measurement script, and repository Python caches. Kept the
original SDK tarball at `a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz` and the
measurement/verification reports and logs. `review-cleanup.json` records every
removal. No untracked repository files remain; `git diff --check` passes. No
commit was made.

### Implementation notes (D3h actual CTAD targets)

Conditions 4/5 now distinguish actual deduction from merely declaring implicit
deduction guides. Clang also declares those guides when an explicit guide is
declared, even if every use supplies template arguments. Used/referenced guides
(implicit or explicit), instantiated implicit guide candidates, and every
`DeducedTemplateSpecializationType` reachable in the translation-unit AST
establish a CTAD target. Type/TypeLoc traversal includes system code and
uninstantiated templates; guide evidence covers placeholders whose source
TypeLoc Sema replaces after deduction. Scanning ASTContext's allocation
inventory instead would count abandoned speculative parser types (including
ones created while parsing explicit guides and ordinary library headers).
Alias targets are followed to their underlying class template and member
templates map to their source definition. Unresolved targets, including
template-template parameters, conservatively keep all candidates, including
partials. Known primary-template deduction retains the existing
partial-specialization rule: primary implicit guides are not formed from
partial constructors.

Added 21 D3h regressions covering explicit/implicit guides without deduction,
explicit-guide deduction, alias chains, template bodies, dependent and ordinary
`decltype`, new-expressions, functional casts, template arguments, NTTP
placeholders, system code, unrelated templates, unresolved deduction and
derived-class deduction. Enabled/disabled retention inputs and output bytes
continue to be compared by every fixture; D3h remains report-only.

Re-ran all four top-tree examples at public ATL
`bb7c6878d438dc5871bb76d60e25065b03f8d25a`, cloned into
`~/.cache/distill-build/ctad/atl`, using `--judge cses --no-line-markers`:

| Example | D3h would-remove | Kept | Remaining kept reason |
| --- | ---: | ---: | --- |
| basic | 0 | 12 | class template argument deduction: unresolved target |
| subtree | 0 | 12 | class template argument deduction: unresolved target |
| path | 0 | 12 | class template argument deduction: unresolved target |
| diameter | 0 | 12 | class template argument deduction: unresolved target |

The old `inheriting constructors: CTAD on atl::top_tree` false positive is
gone. These zero counts now follow the requested whole-TU uncertainty rule:
the CSES profile parses C++23, and GCC 15's system `<ranges>` contains
uninstantiated deduction placeholders naming the template-template parameter
`std::ranges::__detail::_Cont` (declarations at lines 9503, 9508 and 9514).
It cannot be resolved to a class template, so every constructor is kept
conservatively, even though the examples explicitly supply ATL template
arguments. A temporary diagnostic trace confirmed these reachable types;
it was removed from the implementation. This limitation is also covered by
the new unresolved-system-template fixture.

All four generated programs compiled with GCC **15.2.0** and matched their
checked-in `.out` files. Validation is local ARM64; the report skips target
compiler checks because the CSES judge profile targets x86-64. Commands,
counts, exact reasons and output comparisons are retained in
`~/.cache/distill-build/ctad/measurements.json`, beside the four `.report`
files and run/build logs.

Built under `~/.cache/distill-build/ctad` with the retained SHA256-verified LLVM
**23.1.5 Linux ARM64 SDK**
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2` and
`ulimit -v 6000000`. Configure/build/full-suite hard timeouts were
180/900/1,200 seconds. The full suite uses `ctest --timeout 400 -j2`;
`discarded_arms` is marked `RUN_SERIAL` in the temporary generated CTest
configuration to avoid the contention timeout documented above. All test
contents and individual timeout properties are unchanged.

Final complete CTest: **115/115 passed, zero failures**, **461.34 seconds**.
This includes **159/159 D3h cases**, **328/328 D3g cases**, **149/149
extraction cases**, **117/117 extraction-model cases** (1,102 checks),
**30/30 GCC/Clang arm pipeline fixtures**, and **75/75 CLI cases**
(651 checks). The unit entries total **383 passes**, zero failures and three
platform skips. The isolated arm suite took 96.39 seconds under its unchanged
120-second limit. Exact results and complete test output are retained in
`ctad/verification.json`, `ctad/ctest.log` and `ctad/ctest-details.log`.

Removed `ctad/{build,sdk,atl,tmp}`, all generated corpus sources/binaries,
the temporary measurement script, intermediate diagnostic outputs and repository
Python caches (21 paths, listed in `ctad/cleanup.json`). Kept the original
`a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz` tarball and the final reports,
measurement/verification JSON, diagnostic evidence and logs. No untracked
repository files remain; `git diff --check` passes. No commit was made.

### D3h template-template CTAD targets and D3g deferred enumerators

Supersedes the global-uncertainty result in the preceding CTAD notes.
A deduction placeholder naming a template-template parameter, including a
qualified/dependent name rooted in one, now uses the class/alias templates
passed as template-template arguments anywhere in the translation unit. The
existing constructor traversal collects that set once, including system code,
uninstantiated code, explicit/default arguments, argument packs and instantiated
class/variable/function specialization arguments. Targets are applied after the
traversal, so arguments written after a placeholder count too. Alias chains
still resolve to their underlying class template. Aliases for dependent member
types or `decltype` expressions, commonly passed to standard detection helpers,
are not deducible templates and contribute no class target. Only unclassifiable
template names retain the global unknown-target fallback. Merely passing a
template argument still establishes no deduction without a placeholder.

Deferred dependent qualified names now retain their identifier locations through
substitution in both D3g and D3h. Each resolved lookup must name a user static
constexpr data member and pass `memberSelection()` before the general expression
whitelist can admit it. Deferred enumerators stay tainted even when their chosen
initializer is portable, including the LP64/LLP64-sensitive constrained `Pick<T>`
example from review. Ordinary nondeferred enumerators retain their existing
initializer checks. Design §4.7 explicitly excludes enumerators from this lookup
exception.

Added 14 D3h fixtures (12 CTAD cases and two enumerator cases), updated three
existing template-template placeholder expectations, and added two D3g fixtures.
Coverage includes unused system placeholders, actual system-template deduction
with the user class, unrelated arguments, uninstantiated uses, late arguments,
class/function/alias defaults, alias chains, non-deducible aliases, system
defaults, arguments without any deduction, and both primary-only and constrained
partial-specialization enumerators. Enabled/disabled retention inputs and output
comparisons remain in the fixtures; D3h remains report-only.

Re-ran the four top-tree examples at public ATL
`bb7c6878d438dc5871bb76d60e25065b03f8d25a`, freshly cloned into
`~/.cache/distill-build/ctad/atl`, with `--judge cses --no-line-markers`:

| Example | D3h would-remove / kept | D3g kept / replaced | Remaining D3h kept reasons |
| --- | ---: | ---: | --- |
| basic | 0 / 12 | 55 / 9 | No dead conjunct: portability/class-name checks below |
| subtree | 0 / 12 | 55 / 6 | Same as basic |
| path | 0 / 12 | 61 / 0 | All 12: system instantiation via `atl::detail::top_tree_impl::top_tree_impl<...>`, `top_tree_engine.hpp:1442` |
| diameter | 0 / 12 | 58 / 6 | Same as basic |

For basic/subtree/diameter, the eight flag/range constructors retain strict
`builtin integer identity` taint in `has_tags`/`has_reverse_callable`; the four
range constructors also report the unregistered library trait
`std::constructible_from`. The two ready-made-cluster constructors report
`top_clusters::is_ready_made` and `std::default_initializable` library-trait
rejections (the range overload also has flag/constructibility taint). The two
variadic constructors report integer-identity taint in
`is_commutative`/`has_edge_values` and `conjunct names class` for
`top_tree_constructible<top_tree_impl, Args...>`. No unresolved-CTAD or inherited
CTAD reason remains in any example. D3g kept/replaced counts are unchanged.

All four generated sources compiled with native GCC 15.2.0 and matched their
checked-in `.out` files. The CSES profile selects C++23; judge-target compiler
checks remain skipped on this ARM64 VM because the profile targets x86-64.
Exact commands, all constructor reasons, D3g counts and output comparisons are
in `~/.cache/distill-build/ctad/measurements-narrow.json`, beside the four
`*-narrow.report` files and logs. The temporary diagnostic capture identified
non-deducible system aliases; no diagnostic instrumentation remains in source.

Validation used the retained SHA256-verified LLVM **23.1.5 Linux ARM64 SDK**
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2` and six-GiB address-space caps.
Configure/build/full-suite hard limits were 180/900/1,200 seconds. The full run
used `ctest --timeout 400 -j2`, with `discarded_arms` marked `RUN_SERIAL` only
in the generated build configuration; all individual test timeouts are unchanged.
Corpus runs/builds/programs also had hard timeouts.

Final full CTest: **115/115 passed, zero failures**, **429.10 seconds**.
This includes **173/173 D3h cases**, **330/330 D3g cases**, **149/149 extraction
cases**, **117/117 extraction-model cases** (1,102 checks), **30/30 GCC/Clang
arm pipeline fixtures**, and **75/75 CLI cases** (651 checks). The three unit
entries total **383 passes**, zero failures and three platform skips (368 +
10 + 5 passes). The isolated arm suite in the full run took **86.15 seconds**
under its unchanged 120-second limit. Full test output and exact totals are in
`ctad/ctest-narrow{,-details}.log`, `ctad/ctest-narrow.xml` and
`ctad/verification-narrow.json`.

Removed `ctad/{build,sdk,atl,tmp}`, all eight generated corpus sources/binaries,
the intermediate diagnostic report and both repository Python cache directories
(15 paths, listed in `ctad/cleanup-narrow.json`). Kept the original SDK tarball
at `a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz`, final reports, diagnostic
logs and measurement/verification records. No untracked repository files remain;
`git diff --check` passes. No commit was made.

### Implementation notes (D3h part 2)

A18 now edits pruned output: every selected constructor's recorded declaration
ranges, including out-of-line definitions, are deleted. Distinct byte-identical
conjuncts share one tripwire per class definition, immediately before its closing
brace. Constructor removals subsume enclosed D3g arm replacements, including if
the constructor is later restored. The D3h eligibility rules are unchanged.

Dependency extraction uses a fresh parse when certification finds removals.
The first parse still probes constraints after collecting retention inputs;
its additional instantiations cannot leak into the second parse's dependency
closure. Rule 2 skips removed spelling and considers only conjunct names at
the tripwire location. The AST dependency visitor skips removed constructors,
including their signatures, bodies, dependent names and out-of-line definitions.
The existing alternate dependency model now restores both non-saving arms and
whole class removal sets. As in D3g, one post-fixpoint comparison restores these
candidates together only when the kept-family set is identical. Class candidate
costs include all declarations and deduplicated tripwires. The protocol remains
version 18; its existing restoration field carries this alternate model.

The rendering invariant independently reconstructs tripwire tokens from the
recorded conjunct ranges, alongside constructor deletions. Copied conjunct
newlines retain their spelling; generated markers restore the closing brace's
position afterward. Rendered provenance drops the immutable analysis ranges.
The bounded second fallback candidate disables both A16 and A18, re-extracts
retention, and receives every normal check. Reports name the failed check and
print actual removed/restored constructor counts, declaration bytes, distinct
tripwires and inserted bytes, preserving individual reasons.

Added 40 GCC/Clang pipeline runs covering one formed specialization, distinct
and duplicate conjuncts, whole class cost accounting, out-of-line removal,
constructor-only families and dependent names, subtree-local pruning gates,
subsumed arms, restoration with
and without A16, dependency gains despite larger tripwires, static-member
conjunct names, multiline conjunct spelling, source positions, shortened output,
opt-out byte identity and protocol round trips. Both compilers compare original
and pruned runtime output. A worker-boundary certificate hook makes a live
conjunct appear dead; the real tripwire fails compilation and forces exactly
one successful second-rung retry under both verification modes. This directly
tests fallback without weakening the closed-specialization/portability rules to
manufacture a parse/check discrepancy.

Freshly cloned public ATL branch `top-tree-no-std-seed-on-split` at
`d1c53c392886c8a6d0c6722ab39f7f75329b15e2` into
`~/.cache/distill-build/a18-part2/atl`. Ran each example with
`--judge cses --shorten-names`, comparing `--no-assume=constrained-out-members`
with the default:

| Example | Short bytes without A18 | Short bytes default | Removed | Kept |
| --- | ---: | ---: | ---: | ---: |
| basic | 69,255 | 69,255 | 0 | 12 |
| subtree | 67,886 | 67,886 | 0 | 12 |
| path | 61,235 | 61,235 | 0 | 12 |
| diameter | 59,941 | 59,941 | 0 | 12 |

All eight generated outputs compiled with `g++ -std=c++23 -O2`, ran, and
matched their example's checked-in `.out`. The local target is ARM64 and CSES
is x86_64, so target equality is unavailable: the reports preserve strict
builtin-integer-identity taint and unregistered trait/class-name vetoes.
No constructor is restored or removed in this corpus. All eight short outputs
have unchanged sizes. Exact commands, counters, reports and output comparisons
are retained in `a18-part2/measurements.json` and the eight `*.report` files.

Built under `~/.cache/distill-build/a18-part2` with the retained LLVM
23.1.5 Linux ARM64 SDK tarball (SHA256 checked again:
`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang 22.1.8, LLD, `-O1 -DNDEBUG`, `-j2` and six-GiB address-space caps.
Configure/build/full-suite hard limits were 180/900/1,200 seconds; corpus
invocations/builds/programs had 300/300/30-second limits. Full CTest uses
`--timeout 400 -j2`, with `discarded_arms` marked `RUN_SERIAL` only in the
generated build configuration, preserving all source-defined test timeouts.

Final full CTest: **116/116 passed, zero failures**, **340.64 seconds**.
This includes **173/173 D3h cases**, **330/330 D3g cases**, **40/40 GCC/Clang
D3h pipeline fixtures**, **30/30 GCC/Clang arm pipeline fixtures**, **149/149
extraction cases**, **117/117 extraction-model cases** (1,102 checks), and
**75/75 CLI cases** (651 checks). The three unit entries total **383 passes**,
zero failures and three platform skips (368 + 10 + 5 passes). All **409 Python
tooling tests passed** (200 library, 18 extensions, 66 profiles, 55 drift,
10 LLVM, 20 release, 23 retry, 6 measurement and 11 matrix tests), using the
repository's pinned test dependencies in an isolated environment. The final
D3g suite took **71.69 seconds** under its unchanged 120-second limit.
Exact counts and full output are in `a18-part2/ctest-final{,-details}.log`,
`ctest-final.xml` and `verification.json`.

Removed `a18-part2/{build,sdk,atl,venv,pip-cache}`, 26 generated sources,
binaries and comparison outputs, both repository Python cache directories and
the empty `.checks` directory: **34 paths**, listed in
`a18-part2/cleanup.json`. Kept the original SDK tarball at
`a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz`, final reports, logs and
measurement/verification records. No untracked repository files remain;
`git diff --check` passes. No commit was made.

### Implementation notes (D3i part 1)

A19 `uninstantiated-bodies` is analysis only. The immutable worker input carries
its opt-out and the profile's C++ language level independently of the checking
configuration's dialect; protocol 19 carries body ranges, byte counts, qualified
names and decisions. Reports print `would-stub` counts and reasons. A19 adds no
retention assumptions, dependency filtering, rendering edits or output header
text in this part, preserving enabled/disabled output bytes. Rendered provenance drops D3i ranges
alongside the existing D3g/D3h ranges, since they belong to the immutable input.

The analysis shares D3g's R/S1–S4 graph, completed-body cutoff and first-seed
ordering. With A16 disabled it constructs the same graph independently. It runs
after end-of-TU pending instantiations and before D3h constraint probes; if D3h
requires a fresh extraction pass, D3i is recomputed on that unprobed AST. A
completed definition must belong to an instantiated declaration, have its own
body, and be neither pending nor awaiting late parsing. Source patterns and
out-of-line definitions are grouped by canonical function/member-template
identity. Instantiated bodies remain report rows with a kept reason. Lambda
operators, local-class members, in-class friend definitions, and implicit,
defaulted or deleted members are excluded from candidate rows entirely.

An explicit class specialization conservatively vetoes the primary and all
partial definitions of that template, even when a specialization would bypass
one of them. Explicit class instantiations veto the selected definition and the
primary. Unknown judge dialects keep constexpr/consteval bodies, and the shared
CWG2518 gate still refuses all positive decisions without a qualifying profile.
Unavailable body ranges are kept with a reason. Constructor function-try-blocks
record the `try` token separately from the compound-statement and handlers, so
ctor-initializers remain outside the recorded body spans. The stub costs exactly
29 bytes; equal-cost and smaller bodies are kept as `no gain`. Multiple kept
bodies may share a macro expansion range; positive decisions must have unique
body locations. With A11
opted out, the D3g veto for non-dependent template-specialization references
also keeps bodies that could drop definition-time instantiation effects;
dependent-only constructions and bodies without such references remain eligible.

Measured public ATL `324792593d4c9d40463b4f6a9f25f9d927f71a1b`, freshly
cloned into `~/.cache/distill-build/d3i-part1/atl`, with
`--judge cses --shorten-names`:

| Example | Would-stub | Body bytes | Stub bytes | Kept | Selected output |
| --- | ---: | ---: | ---: | ---: | --- |
| top-tree/basic | 2 | 132 | 58 | 240 | pruned |
| top-tree/subtree | 2 | 132 | 58 | 210 | pruned |
| top-tree/path | 2 | 132 | 58 | 210 | pruned |
| top-tree/diameter | 2 | 132 | 58 | 203 | pruned |
| discrete-log/quick | 23 | 4,036 | 667 | 164 | flat |
| convolution/quick | 10 | 1,457 | 290 | 111 | pruned |
| delaunay/quick | 77 | 33,691 | 2,233 | 161 | flat |

Byte counts are the original flat source spans, before compaction, and include
all analysis candidates independently of retention. They are not measured
short-output savings. In each top-tree case the two positive bodies are
`splay_links_base::pull_size` and `splay_links_base::node_count`; system-use
reachability keeps most other dormant bodies. Discrete-log and Delaunay already
select flat output: the checking ARM64 configuration disagrees with the judge's
architecture-dependent conditionals in `hash_extensions.hpp:76` and
`predicates_floating.hpp:34`, respectively. Their counts describe analysis only.
No target equality is claimed: this VM is ARM64, and CSES targets x86-64.

All **14** enabled/disabled generated outputs are byte-identical within their
seven pairs. Each selected source compiled with native GCC **15.2.0**
(`-std=c++23 -O2`), ran, and matched its checked-in `.out`. Exact commands,
counters, hashes and output comparisons are retained in
`d3i-part1/measurements.json`, beside all fourteen reports and run/build logs.

Validation used the retained SHA256-verified LLVM **23.1.5 Linux ARM64 SDK**
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang **22.1.8**, LLD, `-O1 -DNDEBUG`, `-j2` and
`ulimit -v 6000000`. Configure/build/full-suite hard limits were
180/900/1,200 seconds; corpus invocations/builds/programs had
300/300/30-second limits. Full CTest used `--timeout 400 -j2`, with
`discarded_arms` marked `RUN_SERIAL` only in the generated build configuration;
all source-defined individual timeouts were unchanged.

Final complete CTest: **117/117 passed, zero failures, 348.70 seconds**.
This includes **65/65 D3i cases**, **330/330 D3g cases**, **173/173 D3h cases**,
**40/40 GCC/Clang D3h pipeline fixtures**, **30/30 GCC/Clang arm pipeline
fixtures**, **149/149 extraction cases**, **117/117 extraction-model cases**
(1,102 checks), and **76/76 CLI cases** (665 checks). The three unit entries
total **384 passes**, zero failures and three platform skips (369 + 10 + 5).
All **409 Python tooling tests passed** (200 library, 18 extensions, 66 profiles,
55 drift, 10 LLVM, 20 release, 23 retry, 6 measurement and 11 matrix), using the
repository's pinned test dependencies in an isolated environment. The D3i suite
compares complete retention inputs and output bytes with A19 disabled for every
fixture, and checks protocol round trips and removal of stale analysis ranges
from rendered provenance. The final isolated D3g suite took **74.16 seconds**
under its unchanged 120-second limit. Exact counts and full output remain in
`d3i-part1/ctest-final{,-details}.log`, `ctest-final.xml`, `verification.json`
and the Python tooling logs.

Removed `d3i-part1/{build,sdk,atl,tmp,venv}`, all **14** generated corpus
sources and **7** binaries, the two temporary measurement/test scripts, both
repository Python cache directories and the empty `.checks` directory:
**31 paths**, recorded in `d3i-part1/cleanup.json`. Kept the original SDK tarball
at `a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz`, reports, logs and
measurement/verification records. No untracked repository files remain;
`git diff --check` passes. No commit was made.

### Implementation notes (D3i part 2)

A19 now replaces retained eligible bodies by exactly
`{static_assert(false);throw;}`. Each definition uses its own immutable flat
ranges. Constructor initializers remain; constructor function-try-blocks lose
only the recorded `try` token and compound-statement plus handlers. Constructor
removals subsume body stubs, and stubs subsume enclosed D3g arms. Subsumption runs
both after initial analysis and after D3h certification, before the fresh parse.
Protocol validation rejects overlapping certified body edits. Edits inside
removed declarations are excluded from actual stub counts and fallback triggers.

Dependency extraction and rule 2 skip stubbed statement text through the same
predicate as D3g/D3h. Signatures, ctor-initializers and other spelling outside
the recorded ranges keep their dependencies. No-gain body decisions are now
deferred to the post-fixpoint restoration comparison: each body is a candidate
when its source spans cost no more than the stub. The existing alternate
extraction restores these bodies together with non-saving arms and constructor
sets. As in D3g, restoration applies only when the kept-family set is identical;
otherwise dependency gains retain the edits. The worker schema remains version
19; its existing alternate-model field carries the restored dependency inputs.

The rendering invariant independently derives the exact stub token sequence,
and the normal marker path preserves subsequent source positions. A19 appears
in the artifact assumptions even without an edit. Reports print actual
`stubbed-bodies: stubbed=N bytes=B stub-bytes=S restored=R kept=K` counts and
per-body `stubbed`/`kept` decisions. Any A16, A18 or A19 edit can trigger one
second candidate without all three assumptions, with the failed check named in
the diagnostic. A19 opt-out retains the previous policy's output bytes.

Added GCC-mandatory, Clang-optional runtime pipeline tests for class members,
function templates, out-of-line definitions, ordinary and function-try-block
constructors, retained initializers and signature references, body-only ordinary
and dependent references, no-gain/equal-cost restoration, dependency gains,
D3g/D3h interactions, independent A19 operation/restoration without A16,
shortening, opt-out byte identity, protocol round trips, corrupted stubs and
`__LINE__` after multiline replacements. A worker-boundary forged certificate
makes a real stub fire in the checking compiler and verifies exactly one
successful second-rung retry under both verification modes. Existing D3g/D3h
fallback expectations now name all three disabled assumptions; the D3h hook
also subsumes its forged constructor's body. Two D3f spelling/effect fixtures
explicitly opt out of A19, and their runner now honors that option; the CLI
fixture checks actual stubs and repeated opt-out byte identity. The final
part-1 non-dependent
member-call fixture now expects its already-instantiated `C::size` row.

Freshly cloned public ATL at
`d1c53c392886c8a6d0c6722ab39f7f75329b15e2` into
`~/.cache/distill-build/d3i-part2/atl`. Ran the four top-tree examples with
`--judge cses --shorten-names`, comparing `--no-assume=uninstantiated-bodies`
with the default:

| Example | Short bytes without A19 | Short bytes default | Stubbed | Restored |
| --- | ---: | ---: | ---: | ---: |
| basic | 69,255 | 62,609 | 29 | 13 |
| subtree | 67,886 | 58,717 | 30 | 13 |
| path | 61,235 | 57,568 | 25 | 12 |
| diameter | 59,941 | 54,344 | 27 | 13 |

All eight selected outputs are pruned, compiled with native GCC 15.2.0 using
`g++ -std=c++23 -O2`, ran and matched their checked-in `.out`. These are local
ARM64 checks; CSES targets x86-64, so local checking is not target-equal.
Exact commands, counters, source hashes and output comparisons are retained in
`d3i-part2/measurements.json`, beside all eight reports and build/run logs.

Built under `~/.cache/distill-build/d3i-part2` using the retained SHA256-verified
LLVM 23.1.5 Linux ARM64 SDK tarball
(`5ca712f18c710592a8fa89758246a6b6cbdbd16c1fbd5f12c7f5bcdf35fe06de`),
Clang 22.1.8, LLD, `-O1 -DNDEBUG`, `-j2` and `ulimit -v 6000000`.
Configure/build/full-suite hard limits were 180/900/1,200 seconds; corpus
invocations/builds/programs had 300/300/30-second limits. Full CTest uses
`--timeout 400 -j2`, with `discarded_arms` marked `RUN_SERIAL` only in the
generated build configuration; source-defined individual timeouts are unchanged.

Final full CTest: **118/118 passed, zero failures, 362.55 seconds**.
This includes **66/66 D3i analysis cases**, **42/42 GCC/Clang D3i pipeline
fixtures**, **330/330 D3g cases**, **173/173 D3h cases**, **30/30 arm pipeline
fixtures**, **40/40 constructor pipeline fixtures**, **149/149 extraction
cases**, **117/117 extraction-model cases** (1,102 checks), and **76/76 CLI
cases** (669 checks). The three unit entries total **384 passes**, zero failures
and three platform skips (369 + 10 + 5 passes). The D3g suite took **74.47
seconds** under its unchanged 120-second limit. All **409 CI tooling tests**
passed (200 library, 18 extensions, 66 profiles, 55 drift, 10 LLVM, 20 release,
23 retry, 6 measurement and 11 matrix), plus **12 measurement-analysis tests**,
with the repository's pinned test dependencies in an isolated environment.
Exact counts and complete output remain in `d3i-part2/ctest-final{,-details}.log`,
`ctest-final.xml`, `verification.json` and the per-group Python logs.

Removed `d3i-part2/{build,sdk,atl,venv,pip-cache,tmp}`, all eight generated
corpus sources, eight binaries, eight program-output files, the temporary
measurement script, both repository Python cache directories and the empty
`.checks` directory: **34 paths**, recorded in `d3i-part2/cleanup.json`.
Kept the original SDK tarball at
`a18-part1/llvm-sdk-23.1.5-1-linux-arm64.tar.xz`, reports, build/run logs and
measurement/verification records. No untracked repository files remain;
`git diff --check` passes. No commit was made.

### Implementation notes (CTAD Stage 1, 2026-12-04)

User decision "All, staged" on
[`reviews/2026-12-05-ctad-provenance.md`](reviews/2026-12-05-ctad-provenance.md)
(Codex review [`-codex.md`](reviews/2026-12-05-ctad-provenance-codex.md);
revision §7). Stage 1 = Part A (CTAD argument provenance with closure types
and the inherited-guide gate) and the D3h arity rule replacing the blanket
CTAD vetoes of conditions 4 and 5 (design §4.7). Stage 2 (D3j arity-dead
guides) is separate and starts with the R-reachability quarantine and the
range-for fixture.

- The inherited-guide gate uses the profile's compiler major and dialect:
  `cses`/`timus` (GCC 13) are `absent on judge`; GCC ≥ 14 C++23 judges are
  `possible` unless the checking compiler is GCC ≥ 14 C++23. Protocol 20.
- New kept reasons: `CTAD: <why>` under `argument provenance unavailable`
  (alias template, aggregate deduction, range-for declaration, inherited-guide
  gate, selected guide unknown, unaccounted placeholder, capture-default
  lambda, …) and `class template argument deduction: arity N | unknown arity
  | parameter pack or ellipsis`.
- Local ARM64 runs (VM build tree, deleted afterwards): `unit`,
  `discarded_arms` (361 cases), `discarded_arms_pipeline`, `constrained_out`
  (190 cases), `constrained_out_pipeline`, `uninstantiated_bodies`(+`_pipeline`),
  `member_pruning`, `prune_extract_models` pass.
- Real program (indicative, ARM64, `short`, cses): atl `5f3ca87`
  vertex-set-path-composite 84,503 → 79,319 B; 30 arms replaced and 6
  `top_tree_impl` constructors removed (proposal §7.6). CI x86_64 sweep still
  to run.
- Codex review of `6a8d274`, one P1: a judge-only system header spelling
  `X x(static_cast<int*>(nullptr), 0);` runs a CTAD the parse cannot see, so
  the arity rule would remove the `X(T*, int)` it needs (silent change; the
  old blanket veto kept it). User decision 2026-12-05: **widen A6** (system
  headers never spell a user-declared name; design §1.3). A6 is now reported
  with any arm replacement or constructor removal; fixture
  `a6-judge-only-system-ctad`; proposal §7.7.

### Implementation notes (typedef resolution and identity operands, 2026-12-05)

User-approved request of 2026-12-05 (atl `read_one` dispatch). Proposal,
Codex check and addendum:
[`reviews/2026-12-05-typedef-identity.md`](reviews/2026-12-05-typedef-identity.md),
[`-codex.md`](reviews/2026-12-05-typedef-identity-codex.md); design §4.7
*Identity operands*, *Target-equal facts*, user variable templates and
constraint contexts. No assumption changes.

- (a) Target-equal facts also compare `__{INT8,UINT8,INT16,UINT16,UINT32}_TYPE__`
  (`src/core/prune/extract.cpp`). Library typedefs `[u]int{8,16,32,64}_t`,
  `size_t`, `ptrdiff_t`, `intmax_t` at global scope or in `std` resolve only
  to the builtin the parse's own predefine spells (`Analysis::predefinedIntegers`).
- (b)/(c) `Portable::identity`: identity-row operands admit plain `char` and
  `std::string` (typedef of `std` over `basic_string<char, char_traits<char>,
  allocator<char>>`); cleared by expressions, other rows, alias templates,
  member typedefs and qualifiers; `identityOnly` decides the site mode (arms
  and D3h); cache keys include it.
- (d) The "library trait is_signed_integral_v" reason was a misreport: user
  variable templates in an `UnresolvedLookupExpr` were sent to the registry.
  They are now certified like user concepts (no specializations, no
  constraints). atl's arm stays kept, now as `dependent member access`
  (`value` inherited from `std::bool_constant`).
- Codex finding (constrained templates inside a constraint can decide its
  value by substitution failure; partly pre-existing): `Portable::constraint`
  in concept constraint expressions and D3h conjuncts taints constrained user
  class/alias/variable templates.
- Tests: `discarded_arms` 420 (+42), `constrained_out` 212 (+6); local ARM64
  runs (`~/.cache/distill-build/typedef-identity`, deleted afterwards) of
  `unit` (370 passed, 3 skipped), `unit_jobs`, `unit_verify_final`,
  `prune_extract_models`, `member_pruning`, `discarded_arms`(+`_pipeline`),
  `constrained_out`(+`_pipeline`), `arity_dead_guides`(+`_pipeline`),
  `uninstantiated_bodies`(+`_pipeline`) pass.
- Indicative (ARM64, atl `5f3ca87`, `--shorten-names`, short bytes):
  `--judge cses` is not target-equal here, so nothing changes (48,610 /
  44,139). With a local target-equal aarch64 GCC 15.2 profile (scratch, not
  shipped): `convolution-mod` 44,139 → 43,963 (−176; `reader.hpp:405/406/411`
  replaced, `read` stubbed), `dynamic-tree-vertex-add-path-sum` unchanged
  48,775 (blocked by `atl::signed_integral`). All outputs build with GCC 15.2
  and Clang 22.1.8 and match `.out`. CI x86_64 sweep still to run.

### Implementation notes (CTAD Stage 2, 2026-12-05)

Policy D3j `arity-dead-guides` (user decision "All, staged", 2026-12-04;
proposal [`reviews/2026-12-05-ctad-provenance.md`](reviews/2026-12-05-ctad-provenance.md)
Part B and §8; design §4.7 *Arity-dead deduction guides*). A written user
deduction guide is removed, as text, when no CTAD attempt in the TU has an
argument count it accepts. No tripwire, no new assumption: the
R-reachability quarantine (Codex finding 1) relies on widened A6.

- Worker (`src/clang/constexpr_arms.cpp`): `analyzeArityDeadGuides` reuses the
  D3h attempt accounting (`Constructors`), adds `GuideReach` (what system
  code is passed: R, ADL-associated classes, `SystemArguments` for every
  argument of a system template specialization, concept-id or dependent
  system call, S3 template-template arguments, S1/S2 signatures; closed over
  template arguments, bases, members, member aliases and templates,
  signatures and placeholder-return bodies), the aggregate rule, and spelling
  vetoes. Runs before dependency extraction; removed guide text is skipped
  like removed constructors, and the guide stays united with its class.
- Core: `ArityDeadGuide` model rows, `removedGuides` in the result, protocol
  21, validation (disjoint from other edits), rendering deletions, report
  `arity-dead-guides: removed=N bytes=B kept=K` and per-guide lines,
  `D3j arity-dead-guides` policy label, A6 on any removal, option
  `--no-assume=arity-dead-guides`, and the ladder's second rung now also
  disables D3j (`… retried without A16, A18, A19 and D3j`).
- Kept reasons seen: `class template argument deduction: arity N [(CTAD on D)]`,
  `… unknown arity` (range-for, class-type NTTP, template-template
  placeholder, pack expansion, alias CTAD), `system-reachable class template`,
  `member of a system-reachable class`, `aggregate deduction possible`,
  `macro or source directive`, `lambda-expression`,
  `instantiation-effects disabled`.
- Tests: new `arity_dead_guides` (46 worker cases) and
  `arity_dead_guides_pipeline` (12 GCC 15.2/Clang 22.1.8 `-std=c++23`
  runtime fixtures, including P2582 inherited guides, shortening, opt-out
  byte identity and a forged removal taking the second rung); unit tests for
  the option, model, protocol and report. Existing pipeline tests now expect
  the new ladder wording and the `D3j` policy label.
- Local ARM64 runs (VM build tree under `~/.cache/distill-build/ctad-stage2`,
  deleted afterwards): `unit`, `unit_jobs`, `unit_verify_final`,
  `discarded_arms`, `discarded_arms_pipeline`, `constrained_out`,
  `constrained_out_pipeline`, `uninstantiated_bodies`(+`_pipeline`),
  `member_pruning`, `prune_extract_models`, `arity_dead_guides`(+`_pipeline`)
  pass.
- Real programs (indicative: ARM64 VM, not target-equal with the x86_64 CI
  judge facts; atl `5f3ca87`, `--shorten-names --judge cses`, `short` bytes,
  before = `--no-assume=arity-dead-guides`, i.e. Stage 1):

  | Example | Before | After | Guides removed |
  |---|---:|---:|---|
  | `problems/dynamic-tree-vertex-set-path-composite` | 79,319 | 72,575 (−6,744, −8.5%) | 17 of 18 (`top_tree`; 2054 kept, arity 7) |
  | `problems/dynamic-tree-diameter` (ready-made alias, no CTAD) | 68,514 | 61,494 (−7,020, −10.2%) | 18 of 18 |
  | `problems/dynamic-tree-vertex-add-path-sum` (`link_cut_tree`) | 51,191 | 49,047 (−2,144, −4.2%) | 11 of 14 (3 kept, arity 4) |

  All six outputs build with GCC 15.2 and Clang 22.1.8 (`-std=c++23 -O2`) and
  reproduce the examples' `.out`. CI x86_64 sweep still to run.

Revision after Codex's review of `20793f2` (three P1 escapes from the
reachability closure: a template parameter default, an unused partial
specialization, a `void` callback body). The closure is now conservative by
construction (design §4.7 D3j item 3): reachable declarations are traversed
whole and everything they reference joins, to a fixpoint; dependent names
reach every same-named user declaration; an unresolvable name quarantines all
guides; calls through non-user callees pass their argument types; the
category-trait exemption is dropped. The three counterexamples are worker
fixtures run with GCC against Codex's judge-only headers (original returns 1;
the guide is kept, pruned returns 1). The atl gains above are unchanged
(72,575 / 61,494 / 49,047 bytes, same guide counts, GCC 15/Clang 22 runs ok):
100% of the gain survives. Rebased onto main `59ecdff` (#158).

Revision after Codex round 2 (on `c776ec0`/`e6b6502`): explicit
function-template and variable-template specializations were normalized to
their primary and never traversed. Every reachable template, member function,
static data member or member class now brings all its partial and explicit
specializations (indexed TU-wide) as independent declarations; normalizing
to a pattern only adds. Both counterexamples are worker fixtures with the
GCC judge-header oracle (original 1, guide kept). All 13 suites pass; atl
before/after re-measured: 79,319 -> 72,575, 68,514 -> 61,494,
51,191 -> 49,047 (17/18/11 guides removed, GCC 15/Clang 22 ok): unchanged.

Revision after Codex round 3 (on `30ec11a`): reaching a class template now
brings its user deduction guides; every user specialization of a system
template or member (std::hash, tuple_element, formatter, ...) and every user
declaration in a system namespace is a root; `using enum` is followed.
Fixtures: a reachable template's guide return type, std::tuple_element and
std::hash (GCC judge-header oracle). All 13 suites pass; atl unchanged
(72,575 / 61,494 / 49,047, 17/18/11 guides removed, GCC 15/Clang 22 ok).

Revision after Codex round 4 (on `d21edef`): the traversal model changed
instead of a fifth patch. Every reached or traversed declaration brings all
its redeclarations and its described template's (each head with defaults);
templates are traversed with every instantiation as well as the pattern;
nested declarations bring their instantiated form and the template
arguments of enclosing specializations. Reaching the enclosing function body
(as first tried) made `main` reachable through any lambda passed to
`std::sort` and removed every atl guide (72,575 -> 79,319); it was narrowed
to arguments, with fixtures for both directions. Codex's two cases and six
own `adv-*` cases are worker fixtures (GCC judge oracle; the out-of-class
member variable-template default is analysis-only, GCC 15.2 rejects the
judge program). atl unchanged: 72,575 / 61,494 / 49,047.

### Implementation notes (per-member argument rule, 2026-12-05)

Design §4.7 *Per-member argument dependence*; proposal, Codex review and
addendum in [`reviews/2026-12-05-per-member-portability.md`](reviews/2026-12-05-per-member-portability.md).
The argument rule is checked per template parameter: static constexpr member
qualifiers at `dep(M)`, enclosing contexts and written sites at the recorded
positions, CTAD only when every same-arity user guide agrees; everything
else falls back to the all-arguments check. Codex's two recording gaps are
closed in the classifier (enclosing-template parameters of member
types/enums/enumerators; template-template names). The `discarded_arms`
provenance-chain fixtures now read the tainted parameter (they relied on the
over-approximation). Local ARM64 runs (`~/.cache/distill-build/per-member`,
deleted afterwards): `unit`(+`_jobs`, `_verify_final`), `discarded_arms`
(378), `discarded_arms_pipeline`, `constrained_out` (206),
`constrained_out_pipeline`, `uninstantiated_bodies`(+`_pipeline`),
`arity_dead_guides`(+`_pipeline`), `member_pruning`,
`prune_extract_models` pass. atl indicative: path-sum 49,047 → 48,610 (25
arms), subtree-sum 53,573 → 53,323 (24 arms), GCC 15/Clang 22 ok; the 15
`link_cut_tree_impl` constructors stay kept by D3h condition 4 (arity-4
inherited guides). CI x86_64 sweep still to run.

## L1c re-import after A21 (2026-12-29)

`data/library/library.json` was not re-imported after #199/#201, so the three
`-march=native` builds kept the 98/98/97 baseline-fixed names volatile (e.g.
`ATOMIC_*_LOCK_FREE` stayed unknown). Re-imported byte for byte from L1c run
52468774352 (main 00ad7d7): only those builds change; volatile lists now equal
`data/native` models, standard inputs gain `__GCC_ATOMIC_*_LOCK_FREE 2` (Timus
also `__cpp_aligned_new`), no value changes. The AtCoder snapshot had been
missed by the #199 recapture: `atcoder-gcc15-gnupp23` predefined and probe
expectations imported from the same run's `library-snapshot-atcoder-gcc15-gnupp23`
artifact. Diff checked: only `unknown native-model` states change (40 definitions)
plus digest-bound DPROBE/PART/END lines.

`FLT_EVAL_METHOD` in atl `predicates_floating.hpp` stays unknown under
`-march=native`: the float.h classification depends on
`__FLT_EVAL_METHOD_TS_18661_3__` (16 with AVX512-FP16). Decision 2026-12-29:
atl nests its `defined(__i386__)` test instead of a generator change.

## D3e rule 4 refinement measured, not pursued (2026-12-29)

atl sweep at 68ab30e, qoj-gcc15-cpp23 (170 examples, 6.71 MB pruned `short`):
rule 4 (library or language spelling) keeps 430 KB (6.4%). Replacing the global
scanned member-name union (32,663 names) by the judge build's own inventory
(26,026) would remove 6.8 KB (0.1%): `power`, `mul`, `reduce`, `add` are spelled
in the build's own reachable libstdc++ headers. Only names from the headers each
example includes would remove 161 KB (2.4%, ~950 B/example; measured with local
GCC 15.2 headers), which needs per-header member inventories in the L1c generator
and schema. Decision (user, 2026-12-29): not worth the generator/schema change;
A12 stays as is.

Also on 2026-12-29: atl-cpp PR #154 (3ce1aee) with #202/#203 prunes the three
geometry examples on 9 of 12 judges. The remaining three are atcoder and kattis
(link libraries; audits deferred) and uoj gcc10 (atl does not build on GCC 10).

## PR C: overlap more verification builds (2026-12-29)

Uncommitted work on the PR #206 base extends the verification scheduler without
changing the serial acceptance order. With three or more jobs, raw, flat and the
pruning worker can overlap; raw is joined before consuming flat's outcome, and
flat before pruned's build or an analysis fallback. Two jobs retain the previous
raw-before-flat join. Raw failure reaps flat before deleting speculative files,
retaining the serial kept-work listing and baseline > raw > flat precedence.

Pruned's mandatory build overlaps preparation and builds of unmarked, compact
and shortened candidates. Builds, preprocessing and both pruning workers share
the N-process budget; an outstanding rendering can be reaped without publishing
its outcome to make room. Shortening preparation buffers its records and
diagnostic. Rendering outcomes are consumed at the original check points;
failed predecessors discard all unused descendant state. `--verify=final`
continues to defer intermediate builds and checks them only on step-back.
Unmodelled flags and runtime samples keep speculative builds disabled.

CLI and SDK defaults now use the hardware thread count clamped to 2–4 (2 for an
unknown count). Scheduling stays absent from reports. Help and option/design
references describe the new joins, scheduling and default.

The expanded unit matrix compares jobs 2, 3, 4 and 8 against 1 for raw, flat,
pruned and rendering faults, including failures, timeouts, output caps,
preprocessing failures, kept-work listings and progress, with shortening and
final verification independently on/off. Rendezvous tests cover raw/flat/worker
overlap, rendering overlap, and the global process bound. Rendering launch specs
are compared with the actual runner calls. No files in `src/core/prune/` changed.

Validation (2026-12-29): LLVM-free Release/Ninja configure and build passed
with `-j2`. The complete unit binary under `timeout 580` passed: **433 passed,
0 failed, 3 applicability/platform skips**, with no failed checks. The targeted
overlap selection also passed (3 tests). Complete `ctest --timeout 600 -j2`
passed **11/11** entries: `unit`, `unit_jobs`, `unit_verify_final`,
`embedded_members`, `library_macros`, `portable_traits_generator`, `inline_cases`,
`resolve_cases`, `pipeline_cases`, `checker_models`, `caide_assertion_tokens`.
The enlarged real-compiler fault matrix (640 pipeline runs) is split into the
`unit_jobs_matrix_raw_flat` and `unit_jobs_matrix_rendering` entries, 300 seconds
each, so `ctest -j2` runs them concurrently. Like the other equivalence matrices,
macOS and Windows run representative faults (5 per half) at 2, 3 and 8 jobs;
both Linux CI entries run every fault at 2, 3, 4 and 8 jobs; the CI unit job limit is 15 minutes,
since a cold compiler cache build alone took 6.5 of the previous 10.
LLVM SDK tests were not run; no SDK was downloaded.

The temporary build directory `$HOME/.cache/distill-build/prc-2423195` and
worktree scratch file were deleted. Changes remain uncommitted and ready for
review; no running jobs, untracked worktree files or remaining blockers.

## PR E: fast preprocessed-output comparison (2026-12-30)

Marked and unmarked comparisons now use a lightweight instantiation of the
existing scanner core, borrowing token spellings, interning file names and
keeping tokens, locations and marker membership in flat vectors. It omits line
text, identifier duplicates, directive operand copies and per-byte location
arrays. Splices, raw strings needing CRLF normalization and scanner errors
fall back to the unchanged owning parser. Marker parsing, pragma boundaries,
diagnostic spelling and error precedence stay the same; file mappers retain
their per-line calls and left-before-right order, including stateful mappers.
The shared lexer also checks a candidate's first character before comparing
literal prefixes and punctuation spellings.

Added an owning-parser comparison oracle and four differential tests: the
adversarial cross-product, 1,600 seeded generated cases, a header-shaped stream
with interning rehashes and mismatches at several positions, and mapper call
order/exceptions. They cover markers/system flags, raw marker-shaped text,
pragmas, splices, CRLF, malformed directives and exact errors. All four also
pass with AddressSanitizer and UndefinedBehaviorSanitizer.
An additional temporary verifier compared every owning scanner field (including
line text, byte offsets, comments, identifier duplicates and directive operands)
against the original HEAD scanner on the corpus, 5,000 generated/binary inputs
and the real `-E` output: zero differences.

Local GCC 15.2 Release timing used real `g++-15 -std=c++23 -O2 -E` output from
`<bits/stdc++.h>` and a small main: **5,340,678 bytes / 194,828 lines**.
One warmup, median of five comparisons of distinct buffers with an added space
(no byte-equality shortcut); marked comparison includes an identity FileMapper:

| Comparison | Before (unchanged HEAD sources) | After | Speedup |
| --- | ---: | ---: | ---: |
| Marked | 1111.59 ms | 319.964 ms | 3.47× |
| Unmarked | 1151.55 ms | 342.803 ms | 3.36× |

The optional `distill_preprocess_bench` target is excluded from the default
build and CTest. Build it explicitly, then run
`tests/unit/distill_preprocess_bench path/to/output.E`; it also times the owning
reference with the current scanner. Local timings are indicative, not a CI
performance threshold.

Validation: the requested LLVM-free Release/Ninja configure and `-j3` build
passed. `tests/unit/distill_unit_tests` completed with **441 passed, 1 failed,
3 platform/applicability skips**: the existing
`pipeline_jobs_deadline_rendering_slot_waits_do_not_spend_step_budget` test exceeded
its 3000 ms step budget once (13 assertions in that one test). Its isolated
retry passed **1/1**, and the subsequent complete `ctest --timeout 600 -j2`
passed **13/13** entries in **155.61 seconds**, including `unit_jobs` and both
exhaustive matrices. No timeout or assertion was changed. An earlier full run
also had 441/1/3, solely because invoking the binary with `./` left a literal
`/./` in the path expected by `process_explicit_path_lookup`; that test passes
with the documented invocation. The four new tests pass under ASan/UBSan;
the targeted preprocess selection passes 9/9. LLVM SDK tests were not run,
and no SDK was downloaded.

Cleanup completed: `$HOME/.cache/distill-build/pre` and the worktree's
`.preprocess-scratch` directory (fixtures, temporary verifiers, binaries and
logs) were deleted by exact path. Changes remain uncommitted and ready for
review; no running jobs, untracked worktree files or remaining blockers.

## PR F: defer baseline acceptance through successor analysis (2026-12-30)

At four or more jobs, eligible runs leave the baseline gate open through
condition resolution, configuration selection, flat checks and pruning
analysis/retention/rendering. Baseline is accepted before raw, raw before flat,
and flat before the pruned build or an analysis fallback. Four slots cover the
baseline, raw and flat builds plus the pruning worker; jobs 2–3 retain the old
baseline join before resolution, and jobs 1 stays serial.

Baseline rejection uses the existing gate snapshot, progress buffering and work
file inventory. It reaps descendants before removing later files, retains only
the serial baseline check and records, and remains authoritative through later
fallback/exception handlers. Repeated joins restore the rejected snapshot so a
non-speculative flat handler cannot append state to a baseline failure. Existing
predecessor-wait accounting excludes baseline waits from the waiting step;
baseline/raw/flat builds retain their launching deadlines and later phases get
fresh budgets.

The baseline fault matrix covers failures, timeouts, caps, runner exceptions and
missing executables, including paired successor failures, both rendering modes
and both verification modes at jobs 2, 3, 4 and 8. Representative combinations
run on every platform and the complete selection runs on Linux. Rendezvous
tests cover baseline overlap with resolution, selection, flat preprocessing,
flat building and analysis, and all four processes together within the bound.
New 3000 ms/1700 ms deadline tests check fresh phase budgets, the shared flat
preprocessing/build budget and exclusion of a baseline join from a synchronous
flat build's budget. Evaluator throws and non-speculative flat fallbacks also
preserve baseline failure precedence. CTest gives the baseline matrix its own
entry alongside the existing raw/flat and rendering matrices.

The optional pruning-worker launch before flat preprocessing completes was
skipped: it would add worker-result rollback and deadline accounting before the
comparison passes. The existing pruning launch already overlaps baseline,
raw and flat without that extra path. Design §4 and the jobs option notes now
describe the joins, threshold and budgets.

Validation (2026-12-30): the requested LLVM-free Release/Ninja configure and
`-j3` build passed. The complete `tests/unit/distill_unit_tests` binary passed
**450 tests, 0 failures, 3 platform/applicability skips**, with no failed checks.
Complete `ctest --timeout 600 -j2` passed **14/14** entries in **204.10 seconds**;
`unit_jobs` completed in 173.05 seconds. All three exhaustive fault matrices
passed. No timing-sensitive failures or isolated retries occurred. The three
unit skips cover Windows pipe cancellation, macOS spawn inheritance and the
x86_64-only shipped-profile fixture on this aarch64 Linux VM. LLVM SDK and
other-platform tests were not run; no SDK was downloaded.

Cleanup completed: `$HOME/.cache/distill-build/prf`, including the temporary
build and test logs, was deleted by exact path. `git diff --check` passes;
changes remain uncommitted and ready for review, with no running jobs,
untracked worktree files or remaining blockers.

## 2026-12-30: `DISTILL_JOBS` default for `--jobs`

`DISTILL_JOBS=N` sets the default concurrency for flatten runs, so a machine with more cores than the 2–4 default
can set it once instead of passing `-j N` every time. `--jobs` overrides it; an empty value is ignored and an invalid
one is a usage error unless `--jobs` is given. Test: `options_jobs_environment_default_and_flag_precedence`.

## Overlap raw comparison with resolution and selection (2026-12-31)

Eligible speculative runs execute the CPU raw preprocessed comparison and then
the raw build in the existing raw gate's reserved job slot. Resolution and
configuration selection depend on the immutable inline result, command, options
and compiler facts, rather than comparison output; the first pruning analysis
can therefore start while comparison is still running. Preprocessing scheduling,
serial/unsafe-command/sample paths, predecessor joins and checks are retained.
Comparison and compilation share the original raw-check deadline; existing
predecessor waits remain excluded from successor budgets.

The raw gate snapshots state before comparison, buffers progress and publishes
the compiler record at its serial position only if compilation was launched.
Raw rejection restores that snapshot, reaps descendants and removes their work
files. Accepted records also enter the flat rollback snapshot, preserving order
on a later flat failure. No resolution, selection or analysis result survives
raw rejection.

The jobs matrices now cover comparison failures, resolution/satisfaction errors
(including thrown standard and unknown exceptions), disabled resolution,
merge-only, cache-status rollback and baseline failure precedence. Trace tests
check comparison overlap with resolution/selection and worker launch at jobs
3/4/8, including rejected comparisons, while checking the process bound. A new
deadline test checks the shared raw budget. Deliberately retaining resolution
after raw rejection made the new rollback test fail with 16 checks; that
temporary mutation was reverted.

Validation: the requested LLVM-free Release/Ninja configure and `-j4` build
passed. `ctest --timeout 600 -j3` passed **16/16** entries in **198.24 seconds**;
the unit selections passed **495 tests**, with three platform/applicability
skips. SDK pruning-worker integration cases were skipped in this LLVM-free
build; real-worker speedup was not measured. `git diff --check` passes.
`$HOME/.cache/distill-build/prm` (including test logs) was deleted by exact path.
Changes remain uncommitted for review, with no running jobs or remaining
temporary files; no known serial/parallel output differences in the tested cases.
