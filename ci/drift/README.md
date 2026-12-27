<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Profile maintenance protocol

`drift.yml` runs evidence and availability every Monday, cold reproduction on
the first of each month, and selected claims/profiles on dispatch. Only its
report job can write issues. Every external action is pinned to a commit.
Python 3.12 and the standard library suffice for every `ci/drift` command.
Workflow tests additionally use `pip install -r ci/drift/requirements-test.txt`
for YAML parsing.
All eleven profile definitions, including Baekjoon and SPOJ, have availability,
reproduction and evidence coverage. Selection is derived from `data/judges/*.toml`; tests
require every shipped profile to have all three claims.

`availability.py` enumerates **both** `snapshot_compiler` and `build` where
present. It fully streams exact MSYS2 package files, snapshot Ubuntu `.deb`s,
registry index + unique linux/amd64 child manifest + config and every layer
(including QOJ's pinned Ubuntu acquisition container),
Homebrew bottle blob, Timus WinLibs zip, and AtCoder GNU source/recipe. SPOJ's
Ubuntu 26.10 container and all nine GCC packages are included. Stonking requires
both main and universe indexes and publishes SHA512-only metadata; both
SHA256 and SHA512 index/package formats retain full digest and size checks. It verifies
every digest before reporting `verified`; metadata reachability is insufficient. Identical
pins shared by profiles are downloaded once per run. No package is installed,
unpacked or executed. See [MSYS2 signing keys](msys2-keys.md) and
[Ubuntu snapshot evidence](../profiles/ubuntu-snapshots.md). AtCoder's tarball
SHA512 comes from [GCC's release checksums](https://gcc.gnu.org/ftp/gcc/releases/gcc-15.2.0/sha512.sum).
Homebrew reuses `homebrew.download`; Timus's `winlibs=` provenance must match
`winlibs.PROVENANCE` and reuses `winlibs.download(destination)` with its audited
URL and SHA-256 pin. The entire zip is downloaded and hashed without extraction
or compiler execution; a digest mismatch is an `integrity alert`.

`reproduction.py` consumes `snapshot-<profile>/<profile>-predefined.txt` and
`-probe-expected.txt` downloaded from the callable `profiles.yml`. It compares
raw bytes for every selected profile, including Timus. Missing profile/probe
artifacts, any difference, and build failure are failures. The cold-start input
disables the AtCoder compiler cache; it
does not change the existing dispatch behavior.

## Evidence watch schema (version 1)

Files are `data/judges/watch/<full-profile-name>.toml`. Missing watch files mean
**no sources**, not successful evidence, and create no evidence issues. All
shipped profiles have watches; tests reject missing coverage. Normal CI selection
includes Timus and every other shipped profile. A watch contains exactly
`schema = 1` and a nonempty `sources` array. Every source has exactly the
following fields (the example is synthetic):

```toml
schema = 1
[[sources]]
id = "language-list" # stable unique source ID within this profile
url = "https://judge.example/languages" # moving source, not a historical commit
kind = "deployment" # or "availability": listing, never evidence of adoption
extractor = "example" # ci/drift/extractors/example.py
excerpt = "Original-language excerpt retained for human review."
[sources.expected]
language_id = "42"
compiler_family = "gcc"
compiler_version = "15.2.0"
compile_arguments = ["-std=gnu++23", '-DNAME="exact text"', "-O2"]
runtime_notes = ["Linux amd64"]
library_notes = ["libstdc++"]
language_label = "C++23 (GCC 15.2.0)" # optional; independently watched display text
```

All scalar facts are nonempty strings. All three array facts contain
strings; empty runtime/library arrays explicitly mean no recorded notes.
Argument order, whitespace, quoting and macro text are significant. No
normalization by the comparison, token sorting or version-prefix matching occurs. Pinned commit
URLs remain historical sources in the profile; watches track moving deployment
URLs. `availability` sources remain labelled as listings in every report.

Part 2 adds only the optional `language_label` fact to schema 1: the original
six fields could not independently watch both a language ID and its display
label. Six-field extractors/watches remain valid. Where an evidence page does
not publish a submission-form ID, `language_id` uses its language/dialect label
as a selector, documented in the watch comments; it never invents a numeric ID.
Codeforces/Library Checker's published minor release labels expand to the
profile's documented `.0` patch version; the original labels are also watched.
Compile arguments contain the full published command/template (or only the
published flags for CSES), including options omitted by approximate profiles.
QOJ's `XX` remains the published template; its supported C++23 selection is
checked separately. Runtime/library notes contain only published facts, not
inferred triples or locally probed UCRT/thread/ABI facts. Docker tag metadata
does not state a compiler family/version: both use `not published` and only
the tag, platform and digests are compared. Homebrew compares formula version,
revision, bottle rebuild and the Linux bottle digest. Neither listing proves
judge adoption or verifies artifact bytes (that is the availability claim).

Each extractor exports `extract(payload: bytes, metadata: dict) -> dict` with
the six required fact fields above, optionally with `language_label`. Metadata
contains final `url`, HTTP `status`, `headers`, original `source_url`, declared
`kind`, `profile` and `source_id`. The profile selects yukicoder's independent
ISO/GNU rows without extra requests or duplicated format parsers. Extractors
parse bytes as data; they never execute source text, interpolate it into shell commands or
fetch additional URLs. They must detect challenge/login content even at HTTP
200 and require exactly one complete matching entry. Errors are imported from
`evidence`:

| Result class | Meaning |
| --- | --- |
| `same facts` | All structured facts equal the watch expectations; the only pass. |
| `different facts` | Candidate drift; extracted structured facts differ. |
| `extractor failure` | `ExtractorFailure`, malformed facts, zero/multiple matches, missing fields, or unexpected extractor exceptions. |
| `fetch failure` | `FetchFailure`: login/challenge/non-source page despite HTTP 200. |
| `evidence unavailable` | HTTP errors (including 403/429), timeouts/transport errors or `EvidenceUnavailable`. |

Page-format production extractors have saved original, changed, missing, duplicated,
challenge, login and empty fixtures. See [fixture provenance](fixtures/README.md)
and [the initial live check](fixtures/live-2026-11-17.md). All extractor tests
run offline, including transport errors and exact macro/argument checks.
HTTP metadata requests use `cpp-distill-drift/1`, a 30-second timeout and a
4 MiB evidence response limit. Sources are fetched sequentially without retries.

SPOJ is observation-only: the user supplied a compilation-error discovery
summary, but no authentic official page baseline is available. The watch uses
`extractor = "manual_observation"` with `kind = "deployment"`, an explicitly
attributed user excerpt and no asserted compile arguments. This sentinel is
not a page parser: `evidence.inspect` performs **no fetch**, and the extractor
always raises `EvidenceUnavailable`, even for HTTP 200 or the observed label.
Runner access to SPOJ is unknown. The ordinary four-adjacent-week unavailable
counter opens a manual-review issue with a 14-day deadline; nothing can turn
this watch green until reviewed page evidence and a real parser replace it.
There are no invented SPOJ HTML fixtures. Offline tests verify no fetch and
no match using only the user-supplied label. Research notes live in
`data/judges/observations/spoj-observed-2026-12-26.md`, outside the digest-bound
runtime observation protocol. This is an explicit unavailable watch, rather
than omitting it (which would provide no evidence coverage or review issue).

Baekjoon uses the same observation-only sentinel: acmicpc.net returns HTTP
403 to automated clients and is never fetched by this watch. The user supplied
the `C++23` option label and GCC 14.2.0 GNU-mode discovery notes, but no visible
compile command. `compile_arguments` remains empty; inferred `-O2` is not
published evidence. Its pinned official docker-library GCC image participates
in availability and reproduction through the existing image acquisition path.
Offline tests verify no fetch and no successful match, even for the label.
See `data/judges/observations/baekjoon-observed-2026-12-26.md`; this research
summary is separate from digest-bound runtime observations. The same four-week
unavailable counter and 14-day manual-review deadline apply.

## Result artifacts and durable issue state

Each classified check prints per-profile/source status and failure details in
its job log. Reproduction includes the first differing line and a byte-preserving
unified diff capped at 40 lines. The reporter writes `out/drift/report.json`
with its validated issue-update plan before API writes and marks it applied
on completion; `drift-report` uploads it even after an API failure.

Each check job writes `<claim>.json` in artifact `drift-<claim>`. Envelopes contain
exactly `schema` (1), `claim`, full selected `profiles`, numeric-string `run_id`,
UTC ISO `timestamp`, ISO `[year, week]` `window`, boolean `complete`, and
`results`. Each row contains exactly `profile`, stable `source`, `host`, `kind`,
`status`, and bounded text `detail`. Availability results are `verified`,
`unavailable`, or `integrity alert`; reproduction results are `identical`,
`different`, `missing artifact`, or `build failure`. Reproduction's `kind` is
`availability` (it has no adoption claim or upstream host).

The reporter reconstructs expected source coverage from the checked-out locks
and watch files. It validates every selected artifact's schema, run identity,
profile selection, source coverage, hosts, kinds and result classes **before
any writes**. Missing, malformed or incomplete artifacts change no state for
any claim. A cancelled or skipped check job similarly blocks reporting. A
completed reproduction with failed/skipped individual profiles is different:
missing outputs are explicit reproduction failures. Fetched text is passed as
JSON through urllib, never evaluated by a shell. The `drift` label is created
when first needed.

One issue per profile/claim is titled `drift: <profile>: <claim>`. State lives
in its `<!-- distill-drift-state-v1 ... -->` JSON block, recording each source's
status, consecutive failures, consecutive unavailable weekly windows, last
success timestamp, last run ID, host, kind, detail and review deadline. Issue
state also records last full success and run ID. Initial passes and the first
three unavailable evidence windows create **closed tracking issues**, retaining
history without a premature open alert. Zero-source evidence creates none.
Do not delete tracking issues or their state blocks. Duplicate or corrupt
state stops the reporter for review.

Only status/source transitions generate comments; repeated failures still
update counters in the body. GitHub reruns with the same run ID and older runs
are ignored. Multiple dispatches within a week increment the unavailable-window
counter only once. Four adjacent ISO weekly windows of unavailability open the
profile's evidence issue as manual review, with a deadline 14 days later. Gaps
or a different result reset that sequence. Counters never advance `updated`.

Availability failures reopen on a new transition and auto-close only after
verified recovery. Evidence/reproduction issues never auto-close. Human closure
survives an identical repeated failure; a new failure transition reopens it.
`drift: upstream: <host>` aggregates transport failures affecting multiple
profiles. Its source map includes persisted unselected profiles, so checking
only one profile cannot recover the others. Availability-only aggregates close
after all their sources verify recovery; aggregates containing evidence remain
open for human review. No issue API is invoked by local tests.

Run `python3 -m unittest discover -s ci/drift` and
`python3 -m unittest discover -s ci/profiles`. Tests use local fixtures and
mock HTTP responses only.

## Weekly library feature macro drift (L1c)

The fourth claim is `library`. Weekly planning selects it with evidence and
availability; monthly planning still selects cold reproduction. Dispatch accepts
`library` alone or with other claims. `library.yml` regenerates per-header
snapshots and actual installed-header condition/dependency audits for every
profile and eligible extension row, then config-independent pairs and cross-build
agreement. It requires a complete matrix even when issue reporting selects only
one profile. Profile artifact namespaces differ between L1c and reproduction,
so a dispatch selecting both claims does not collide.

`ci/drift/library.py` compares `library-generated/library.json` with the committed
baseline and emits `drift-library/library.json`, using schema 1 and the same
statuses as reproduction (`identical`, `different`, `missing artifact`, `build
failure`). Every selected profile has the stable `library.json` source with
empty host and kind `availability`; this claims data equality, not judge adoption.
Missing baselines fail explicitly. Full diffs are in the generator log; the issue
excerpt uses reproduction's bounded byte-preserving diff. A failed producer
cannot pass merely because its partial output matches. Missing/failed matrix
results are classified failures; cancelled/skipped outer jobs and malformed
result artifacts leave issue state unchanged under the existing report guard.

Issues are `drift: <profile>: library`, with the existing state block and
transition-only comments. Like evidence/reproduction, these alerts do not
close automatically. A passing observation never changes facts or human review
dates. See [capture, schema and import instructions](../library/README.md).

UOJ differs from the observation-only watches: `https://uoj.ac/faq` returned
HTTP 200 and has an authentic full-page fixture with fetch time/hash in
`fixtures/uoj/fetch.json`. The `uoj` extractor watches the published GCC
version, Ubuntu/OS paragraph, ordered base command and the rule appending the
strict C++20 flag. It selects exactly one environment section and C++ paragraph;
missing/ambiguous structures fail extraction. It never uses the user's runtime
macro observations as page facts. No login, custom-test submission or judge-side
DPROBE is attempted. The observed ~100-character custom-test cap prevents a
full DPROBE check; generated CI expectations are distinct from live evidence.
