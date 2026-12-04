<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: witness paths for L1c positive pairs (`__cpp_lib_to_chars` after `<chrono>`)

Date: 2026-12-04. Design proposal and analysis only: no code or data changed.
Base: cpp-distill main `a603df8`. Evidence: `library-evidence.json` of
`library.yml` run 45493416943 (its `library.json` is byte-identical to the
committed `data/library/library.json`).
Read: [design](../design.md) §1.3 (A9) and §4.3.3 (configuration audit,
default library configuration, include transition);
[L1c review record](2026-11-18-library-feature-macros.md);
[`ci/library/README.md`](../../ci/library/README.md).

Labels: **measured** = computed from the committed baseline or the CI evidence;
**estimate** = method stated.

## Summary

- `__cpp_lib_to_chars` is 201611L after `<charconv>` and `<version>` in the
  gcc-13 agreement row, but unknown (state 1, `config-dependent`) after
  `<chrono>` and `<format>`, although both GCC 13 builds captured 201611L
  after `<chrono>`. The resolver keeps that unknown sticky (A9 union rule), so
  a later `#include <charconv>` cannot repair it and `#if
  defined(__cpp_lib_to_chars)` stays unresolved; 8 of 23 realistic atl
  programs fall back to unpruned output (figure from the requesting session).
- **Root cause (measured).** The `<charconv>` write itself is clean in both
  roots. The extra requirements come from the *condition macros*
  `_GLIBCXX_FLOAT_IS_IEEE_BINARY32` / `_DOUBLE_IS_IEEE_BINARY64`: their writes
  are in `bits/c++config.h`, and `direct()` (audit.py L649–652) adds
  `inbound[c++config.h]` to them. That set is the union of the conditions on
  **every** include edge of **every** path to `c++config.h`, which in a large
  root is almost every conditional include in the closure (`_GLIBCXX_DEBUG`
  debug-mode includes, the COW-string ABI include, `!__has_builtin(...)` in
  `<format>`, ...). `dependency_expander` (L678/L688) then copies it into the
  to_chars pair (L702). Four of the names are only there because the audit's
  wrapper-guard matcher (L214) does not accept a tab before the `1` in
  `#define _GLIBCXX_STRING<TAB>1`.
- **Recommendation.** Keep the all-path union as *evidence* and for absence,
  but let a **positive literal pair** be independent on a *witness*: one
  include chain with trusted conditions that reaches the write, plus proof that
  the write's own conditions are *settled* (their value cannot depend on which
  path first entered the file), plus all writes of the name in that file
  agreeing under the same settled inputs. Alternative paths can then change
  only *when* the file is entered, never the result. Companion fix: accept
  whitespace before `1` in wrapper guards.
- **No new assumption and no widening of A9.** It changes an approved
  §4.3.3 rule sentence ("include-edge conditions on all paths ... propagate"),
  so it needs **user approval of the design amendment**, ideally after a Codex
  soundness review. No new trusted input is introduced.
- Expected effect (**estimate**, see §6): to_chars becomes 201611L after
  `<chrono>`/`<format>`/`<bits/stdc++.h>` for gcc-13 (part 1, form A). With
  part 2 (form B, request-gated `bits/version.h`) it flips for gcc-14/15/16
  after `<chrono>`, `<iostream>`, `<sstream>`, `<bits/stdc++.h>` and about a
  dozen more roots, all unknown today; `<format>` in 14+ needs a further rule.
  Overall about 1.8k (gcc-13) to 3.0k (gcc-16) `__cpp_lib_*` header facts and
  0.8k–2.1k standard-name facts (mostly errno constants) per major.

## 1. Problem and evidence

Committed baseline, gcc-13 row (`get_classification` / `get_agreement`),
**measured**:

| Root | to_chars classification | Agreement |
|---|---|---|
| `charconv` | independent, 201611L; deps `_GLIBCXX_{DOUBLE,FLOAT}_IS_IEEE_*`, `_GLIBCXX_HOSTED`, `__SIZE_WIDTH__`, `__cplusplus` | 201611L |
| `version` | independent, 201611L (no HOSTED) | 201611L |
| `chrono` | not independent; 19 deps (list in the request) | unknown, `config-dependent` |
| `format` | not independent; same minus `_GLIBCXX_USE_DEPRECATED` | unknown, `config-dependent` |

Both builds of the major (`profile-cses-gcc13-cpp23`, Ubuntu GCC 13.3, `-O2
-Wall`; `profile-timus-gcc13-cpp23`, WinLibs GCC 13.2 mingw, `-O2
-fno-strict-aliasing -march=native -DONLINE_JUDGE`) captured 201611L after
`<chrono>` and `<format>`, so the only blocker is classification.

Per-build audit records (`audit.root_records`), **measured**:

| Build | Root | record | `dependencies` | `unrecognised` |
|---|---|---|---|---|
| CSES | charconv | 1638 | IEEE×2, HOSTED, `__SIZE_WIDTH__`, `__cplusplus` | — |
| CSES | chrono | 1837 | *identical to 1638* | `_GLIBCXX_ATOMICITY_H`, `_CONCEPT_CHECKS`, `_DEBUG`, `_LOCALE`, `_PARALLEL`, `_PREDEFINED_OPS_H`, `_STRING`, `_USE_CXX11_ABI`, `_USE_DEPRECATED`, `_USE_WCHAR_T`, `__builtin_toupper`, `__has_builtin` |
| CSES | format | 5417 | identical | same minus `_USE_DEPRECATED` |
| Timus | charconv | 1915 | identical | — |
| Timus | chrono | 2133 | identical | CSES list + `_GLIBCXX_INCLUDE_NEXT_C_HEADERS`, `__i386__` |
| Timus | format | 6353 | identical | same minus `_USE_DEPRECATED` |

The **direct** dependencies of the pair are the same in all three roots. The
difference is entirely in `requirements`, i.e. in the SCC expansion of the
dependencies.

The only reachable to_chars writes (`audit.macros`) are in `0/charconv`
(conditions `!defined(_GLIBCXX_CHARCONV)`, `__cplusplus >= 201402L`, `IEEE32
&& IEEE64 && __SIZE_WIDTH__ >= 32 && _GLIBCXX_HOSTED`) and `0/version`;
`<version>` is not reachable from `<chrono>` or `<format>` in either build.
The include paths to `0/charconv` are clean: from `<chrono>` its only
ancestors are `chrono → bits/chrono_io.h → format → charconv`, with conditions
`__cplusplus >= 202002L` / own guards only. So `inbound[charconv]` contributes
nothing.

The IEEE candidates are written only in `1/bits/c++config.h` (conditions
`!defined(_GLIBCXX_CXX_CONFIG_H)` and `__FLT_MANT_DIG__ == 24 && ...` /
`__DBL_MANT_DIG__ == 53 && ...`). Recomputing `inbound[c++config.h]` from
`audit.includes` (approximating `clean()`; **measured**) gives exactly the
unrecognised sets above. In `<chrono>`'s closure, 151 (CSES) / 156 (Timus) of
236–306 reached files are ancestors of `c++config.h`, and the offending edges
are:

| Name | Example edge (file → target, condition) | Category |
|---|---|---|
| `_GLIBCXX_DEBUG` | `vector → debug/vector`, `stl_iterator.h → debug/stl_iterator.h` (`defined(_GLIBCXX_DEBUG)`) | user configuration |
| `_GLIBCXX_PARALLEL` | `stl_algobase.h → parallel/algobase.h` | user configuration |
| `_GLIBCXX_CONCEPT_CHECKS` | `concept_check.h → boost_concept_check.h` | user configuration |
| `_GLIBCXX_USE_DEPRECATED` | `stl_algo.h → cstdlib` (`__cplusplus <= 201103L \|\| _GLIBCXX_USE_DEPRECATED`) | c++config default, user-overridable |
| `_GLIBCXX_USE_CXX11_ABI` | `string → bits/memory_resource.h`, `basic_string.h → cow_string.h`, `cow_string.h → ext/atomicity.h` | library build value |
| `_GLIBCXX_USE_WCHAR_T` | `char_traits.h → cwchar` | library build value |
| `_GLIBCXX_STRING`, `_LOCALE`, `_PREDEFINED_OPS_H`, `_ATOMICITY_H` | own whole-file guard tests (`string`, `locale`, `predefined_ops.h`, `ext/atomicity.h`) | include guard not recognised |
| `__has_builtin`, `__builtin_toupper` | `format → cctype` (`!__has_builtin(__builtin_toupper)`) | compiler query |
| `_GLIBCXX_INCLUDE_NEXT_C_HEADERS` (Timus) | `stdlib.h → 6/stdlib.h` | transient header write |
| `__i386__` (Timus) | `6/malloc.h → 3/mm_malloc.h` (`defined(__x86_64__) \|\| defined(__i386__)`) | absent compiler predefine |

None of these edges is on a path to `charconv`, and none can change the IEEE
values: they decide only which *other* files include `c++config.h`, i.e. at
which moment the (already processed, guarded) header is re-entered.

## 2. Root cause in the audit

1. `inbound` (audit.py L561–570, `propagate`) is the union of edge
   conditions over all paths from H to each file. This is the documented
   rule of §4.3.3: "Include-edge conditions on **all** paths from H to the
   definition's file propagate transitively, including conditional
   alternatives and cycles". The small-graph oracle test
   (`test_per_root_all_path_evidence_against_small_graph_oracle`) freezes it.
2. `direct(w)` (L649–652) adds `inbound[w.file]` to **every audited write**,
   including support macros (the two `PURE_CANDIDATES` and `__glibcxx_*`),
   not only to the target name's own writes.
3. `dependency_edges[name] = deps | unknown` (L678) and
   `dependency_expander` (L688) expand each dependency of a target write to
   its writers' dependencies, so `inbound[c++config.h]` reaches the to_chars
   pair through `_GLIBCXX_FLOAT_IS_IEEE_BINARY32` (L702: `bad =
   ∪ expand(d)`).
4. `apply_trust` (L86–112) subtracts only approved inputs; none of the names
   above is approved (correctly, as blanket trust), so `independent=False`.
5. At merge, `macro_classifications.values` holds only pairs independent in
   every build; agreement needs the observed value in `values`
   (merge.py L176), so the gcc-13 row reports `config-dependent`.
6. Separately, `wrapper_guards` (L214) accepts only `#define G` or
   `#define G 1` (one space) after `#ifndef G`. libstdc++ spells exactly four
   guards with a tab: `string`, `locale`, `bits/predefined_ops.h`,
   `ext/atomicity.h` (checked on the installed GCC 15 headers; GCC 13 gives the
   same four names). They are therefore not verified guards, and their own
   `#ifndef` tests are never exempted.

`<charconv>` as a root is independent only because its closure (28–32 files)
contains no conditional edge into `c++config.h`; the rule is the same.

For gcc-14/15/16 the write is in `bits/version.h`, which every header
re-enters with different `__glibcxx_want_*` requests. Then the to_chars
write's **own** file inherits the all-path union directly (`inbound[version.h]`),
plus `__glibcxx_want_all` / `__glibcxx_want_to_chars` and many `__glibcxx_*`
edge conditions: 37–67 dependencies after `<chrono>` (measured).

## 3. What the union protects against, and what it over-approximates

For a positive pair (H, n, v) the agreement claims: in every configuration
consistent with the trusted inputs, a fresh `#include <H>` leaves n defined
as v exactly as in the captured builds. A write W of n in file F fires iff F
is entered at some point at which W's own conditions hold. The union rule
guarantees this by making *every* input that can influence the traversal up
to F (and up to the writers of W's condition macros) fixed.

Two different things depend on the alternative paths:

- **whether** F (or a condition macro's writer C) is entered at all;
- **when** it is first entered, and hence the macro state W's conditions see.

The first needs only one path whose conditions are fixed. The second matters
only if W's conditions read macros whose value changes over time (header
writes, request macros, guards). If the conditions are *settled*, so they
evaluate the same at every possible entry, the time of entry is irrelevant.
This is the over-approximation in the to_chars case.

## 4. Recommended change: witness-path independence for positive pairs

The audit keeps computing `dependencies` and the all-path `inbound` exactly as
today and keeps them in the evidence. Absence, identity, the `default`
classification, `<reset-undef>` and every taint still use the union. Only the
`independent` bit of a **positive literal pair** may additionally be
established by a witness. The rule fails closed: if any step does not hold,
the existing result stands.

Definitions, all per root H and per build, on the same parsed graph:

- *Trusted condition*: after the existing `clean()`/`external_guards`
  exemptions, every identifier is a compiler input not written in H's closure
  and not native-volatile (`compiler`), a literal `__has_include` query trusted
  by `header-presence-agreement`, or a settled support macro (below).
- *Completion*: a file X is completely processed before a point p in F if F,
  lexically before p and with trusted conditions, includes a chain F → X1 →
  ... → X (each edge trusted), and none of X1..X can reach F in the include
  graph (so none of them is on the include stack when p is evaluated, and a
  guarded re-entry implies earlier complete processing).
- *Settled macro at p*: M is a `PURE_CANDIDATES` member, `_GLIBCXX_HOSTED`
  (already trusted by `all-major-builds-hosted`) or another audited support
  macro, such that all reachable writes of M are object-like integer/alias
  writes in one file C (same content), there is no reachable `#undef M`, the
  writes' own conditions (minus C's own guard) are compiler inputs, and C is
  completely processed before p. Then M has the same value at p in every
  configuration, whichever path entered C first.

**Witness, form A (guarded or unguarded file, GCC 13).** The pair (H, n, v)
is independent if, in this build:

- A1. There is a chain H → ... → F whose edges are all trusted (so F is
  entered in every configuration);
- A2. every reachable write of n lies in F (one file content), has an integer
  literal value, and there is no reachable `#undef n`/unsupported write (the
  existing `invalid` test);
- A3. every identifier in each write's own conditions, except the existing
  own-`#ifndef` / own-guard exemptions, is a compiler input or settled at that
  write;
- A4. the writes in F whose conditions can select v are the only writes
  of value v, and the remaining writes in F carry settled conditions too
  (so in each configuration the same branch is selected at every entry);
- A5. the existing taint set for H is empty.

**Witness, form B (request-gated `bits/version.h`, GCC 14+).** As A, but
A1 is replaced by: a trusted chain H → ... → S, where S contains
`#define __glibcxx_want_X` immediately followed, in the same conditional
block with no intervening include or undef, by the literal include of F; and
A3 additionally requires: the request names in W's conditions
(`__glibcxx_want_all`, `__glibcxx_want_X`) have, at every reachable define,
this "define then include F" shape, F unconditionally undefines them, and
every such request site S' completely processes the condition macros' writer
C before its include of F. Thus W can fire only at request entries, each of
which sees settled conditions, and the first firing (`#if
!defined(__cpp_lib_X)`) fixes the same v as any other.

The witness (chain, settled macros, request sites) is recorded per pair in the
evidence (`witness`), and the pair's `requirements` become the union of the
trusted-input names used by the witness, so `apply_trust` still revokes it when
the matrix revokes HOSTED or a header query. Cross-build: unchanged. Each
build must find its own witness; the merger still requires the pair in every
build of the major and the same observed value everywhere.

**Companion fix.** In `wrapper_guards`, accept `#define G` followed by
whitespace and `1` (any blank). This is a lexical correction: all existing
guard checks (single writer content, values `''`/`1`, no override) remain.
It does not by itself flip the to_chars pairs (`_GLIBCXX_DEBUG`, the ABI and the
builtin query remain), so it is not an alternative to the main change.

### Rejected alternatives

| Alternative | Why rejected |
|---|---|
| Trust `_GLIBCXX_DEBUG`, `_PARALLEL`, `_CONCEPT_CHECKS` because the default-library Boolean forbids user writes | Blanket trust of configuration names, explicitly excluded by §4.3.3; profile `-D` flags and approximate judges remain uncovered; it would also need an A9-scope decision. The witness makes these names irrelevant instead of trusted. |
| Trust c++config build values (`_GLIBCXX_USE_CXX11_ABI`, `_USE_WCHAR_T`) when all builds of a major agree, like `_GLIBCXX_HOSTED` | A new assumption about unscanned judge builds (round 2 of the L1c review rejected exactly this); does not cover `__has_builtin` or `__i386__`. |
| Trust absent compiler predefines (`__i386__`) and `__has_builtin(...)` answers by matrix agreement | A possible future rule, but it fixes 2 of 14 names and needs new evidence (builtin probes). Not needed once alternatives stop mattering. |
| Drop `inbound` of any file that some trusted path reaches (witness without A3/A4 and settledness) | Unsound: an earlier entry through a configuration-dependent path could see unset condition macros (C not processed yet) or a missing request and, for a guarded F, suppress the later trusted entry. |
| Drop support-macro inbound only (part 1 alone, as a rule) | Covers GCC 13 but not `bits/version.h`; the settledness proof is needed anyway, and form B shares it. Kept as the first implementation step instead. |
| Resolver: let a later `#include <charconv>` overwrite an unknown | Contradicts the A9 union rule ("a later equal include cannot erase a conflict") and would need an A9 decision; it also does not help programs that never include `<charconv>`. |
| Use the profile's own snapshot | CSES and Timus are not `reproduced`; `__cpp_lib_*` uses the major row by design. |

## 5. Soundness by dependency category

The argument for a witnessed pair: F is entered in every configuration (A1 /
B chain). At every entry where any write of n can fire, its conditions read
only compiler inputs and settled macros, whose values at that point are the
same in every configuration (completion plus single-file writers with
compiler-only conditions). So the branch selected and the literal written are
the same at every firing entry, and at least one entry fires iff the captured
build fired. No reachable undef or unsupported write can remove or change it
afterwards (A2). Alternative paths can change only the moment F or C is
entered. Per category:

- **User configuration macros** (`_GLIBCXX_DEBUG`, `_PARALLEL`,
  `_CONCEPT_CHECKS`, `_USE_DEPRECATED`). They appear only on non-witness edges,
  so their value is irrelevant: the argument holds for every value, including
  a profile `-D` flag, and does not use the default-library Boolean. If one
  appeared on the witness chain or in W's conditions it would remain
  unrecognised (no witness).
- **Include guards / include order.** Guards decide whether a re-entry is
  skipped. A skipped re-entry of F or C implies an earlier complete
  processing (completion excludes the case where it is still on the include
  stack), and settledness makes the earlier entry produce the same values.
  Guard-dependent *writes* (a write conditioned on another file's guard) are
  not settled and get no witness. The union rule for sequences of includes
  across user code (A9) is untouched.
- **c++config build values** (`_GLIBCXX_USE_CXX11_ABI`, `_USE_WCHAR_T`). Same
  as user configuration: only on alternative edges here. A pair whose own
  conditions or witness chain test them stays dependent, e.g.
  `__cpp_lib_syncbuf` (`test_gcc15_to_chars_trust_fixture_and_config_negatives`).
- **Compiler predefines** (`__cplusplus`, `__SIZE_WIDTH__`, `__FLT_MANT_DIG__`,
  `__i386__`). Defined before the first line and never written by headers in
  the closure (otherwise they are not compiler inputs), so time-invariant.
  Absent predefines such as `__i386__` are still not trusted; they only stop
  mattering when they sit on alternative edges. Native-volatile names remain
  excluded as today.
- **`__has_builtin` / `__builtin_*`.** Unchanged: `identifiers()` still
  reports both tokens as unrecognised, so they block any witness whose chain
  or conditions test them. Here the test is on `format → cctype`, an
  alternative edge.
- **CSES vs Timus.** Each build proves its own witness on its own include
  graph (both find `chrono → bits/chrono_io.h → format → charconv` and
  `charconv → bits/requires_hosted.h → c++config.h`, **measured**). Agreement
  still requires the pair in every build and equal observations. For an
  approximate GCC 13 judge, the proof is independent of every dropped input,
  so no assumption about its build configuration is added beyond those L1c
  already makes (HOSTED by matrix agreement, same-major header text).

What is **not** claimed: absence (it needs "no path fires", which is
inherently all-path), identity/default classifications, reset proofs, or
alias chains through non-literal values (A2 requires literals; aliases fall
back).

## 6. Expected effect and breadth

Upper bound (**measured**, committed baseline, standard-list headers):
agreement state `config-dependent` although every build of the major captured
the same value.

Witness proxy (**estimate**): of those, the facts where another root proves the
same (name, value) independent and, in **every** build of
the major, the root reaches that other root's file through include edges whose
conditions (after own-guard removal) use only the build's compiler inputs,
`__cplusplus`, approved trusted inputs and entry absences. This is computed from
`audit.includes` of all 14 builds; it does not check A2–A4 or the settledness of
`_GLIBCXX_HOSTED` on chain edges (may overcount) and does not count chains
through per-root library-macro conditions such as `defined(__cpp_lib_format)`
(undercounts, see below). GCC 13 needs only form A; 14–16 need form B.

| Major | `__cpp_lib_*` upper bound | `__cpp_lib_*` with witness | standard names upper bound | standard names with witness |
|---|---:|---:|---:|---:|
| 13 | 4,633 | 1,824 | 1,964 | 935 |
| 14 | 4,537 | 2,732 | 1,965 | 835 |
| 15 | 4,959 | 2,879 | 6,762 | 2,128 |
| 16 | 5,235 | 3,047 | 1,962 | 835 |

(Restricted to names that some other root proves independent with the same
value, the `__cpp_lib_*` upper bound is 3,676 / 3,645 / 3,958 / 4,201.)

`__cpp_lib_to_chars` with a witness (**estimate**):

- gcc-13: `chrono`, `format`, `bits/stdc++.h`. Checked by hand for `chrono`
  and `format` in both builds (§1, §5).
- gcc-14: 20 roots, including `chrono`, `iostream`, `istream`, `ostream`,
  `sstream`, `iomanip`, `fstream`, `memory`, `thread`, `bits/stdc++.h`.
- gcc-15/16: 15 roots, the same family without `memory`, `future`,
  `condition_variable`, `stop_token`, `regex`.
- Not covered by this proposal: `<format>` in 14+ (its include of `<charconv>`
  is conditioned on `defined(__cpp_lib_format)`, a library macro written by the
  preceding `bits/version.h` request; settling it needs a further rule that a
  witnessed library macro is settled after its request site), and `<string>`
  (charconv is included only for `__cplusplus > 202302L`, so to_chars is not a
  `<string>` fact in C++23 anyway).

Per-root feature flips (estimate): `chrono` 44 (gcc-13) / 64–65 (14–16),
`iostream` 21 / 59–62, `bits/stdc++.h` 128 / 159–171, `vector` 31 / 38–42,
`algorithm` 29 / 40–45.

Standard integer names: the flipped ones are almost all `<cerrno>` constants
(`E2BIG`, `EAGAIN`, ...) reached from library headers. `INT_MAX`, `LLONG_MAX`,
`SIZE_MAX`, `INT64_MAX`, `CHAR_BIT`, `EOF`, `RAND_MAX` and `FLT_EVAL_METHOD` do
not flip. `INT_MAX` is already `config-dependent` in `<climits>` itself and
`cross-build-disagreement` after `<iostream>`, a different cause (libc
`limits.h` machinery and target differences) outside this proposal. Standard
names also use scoped rows, which this proxy does not model.

## 7. Changes to design.md §4.3.3

- Replace "Include-edge conditions on **all** paths from H to the
  definition's file propagate transitively, including conditional
  alternatives and cycles." by: the all-path union is recorded for every
  write and decides absence, identity and defaults; a positive literal pair is
  additionally independent when a witness (form A or B, as in §4 above) holds
  in that build. Record the witness in the evidence.
- Add the wrapper-guard whitespace sentence to the guard paragraph.
- A9 text, the default-library Boolean, the include transition and the
  trusted-input list are unchanged. **No new or widened assumption.** Because
  §4.3.3 was approved by the user (2026-11-18 / 11-19 / 11-23) after
  adversarial reviews, the amendment should be approved by the user too; a
  Codex soundness review of §4–5 first is recommended.

## 8. Implementation plan

1. `ci/library/audit.py`:
   - `parse()` records the directive index of every write and include (needed
     for "lexically before" and "immediately followed by").
   - `wrapper_guards`: whitespace-tolerant `define G [1]` match.
   - In `classify()`, after `inbound`/`expand`, compute per root: completion
     sets (reverse reachability to F, cached), settled support macros, request
     sites (form B), and for each positive pair whose existing result is
     dependent try form A then B. Store `witness` (chain, settled macros with
     writer file, request sites) and set the pair's `requirements` to the
     witness's trusted inputs; keep `dependencies` and the old union as
     `union_requirements` for review.
   - `apply_trust` unchanged in shape; `VERSION` stays 5 (evidence fields are
     additive), but `evidence_sha256` changes for every build.
2. `ci/library/merge.py`: no logic change expected; check that matrix trust
   reapplied to `requirements` still covers witness inputs, and that absence
   keeps using the per-name union (`entry['independent']` of the name-level
   record must remain union-based).
3. Tests (`ci/library/test_library.py`):
   - GCC 13 shape: `<chrono>`-like root reaching `c++config.h` through a
     `_GLIBCXX_DEBUG` and a COW-ABI edge stays dependent today and becomes
     independent with a witness; absence of another name in the same root
     stays dependent.
   - Negative cases: write conditioned on a guard of another file; condition
     macro whose writer is reachable only through a dependent edge; writer
     file that can reach F (cycle, not completed); two writes of n in
     different files; undef of a condition macro anywhere in the closure;
     request define not followed by the include; request site not completing
     c++config; native-volatile name on the chain.
   - Extend the small-graph oracle: `independent` equals "a SWITCH-free path
     exists" for the unconditional unguarded fixture, while `dependencies`
     still equals the all-path union.
   - Tab guard accepted, conflicting tab guard still rejected.
   - `test_embed.py`: unchanged expectations except data-driven sizes.
4. Update design.md §4.3.3 and `ci/library/README.md` (audit rules, evidence
   fields).
5. CI regeneration per `ci/library/README.md`: dispatch `library.yml` with no
   inputs on the branch; the comparison is expected to fail; download
   `library-generated`; review both artifacts (every changed pair has a
   `witness`; GCC 13 CSES/Timus, GCC 14 Codeforces, MinGW, GCC 14–16 rows;
   no absence changes; embedded source still under the 1,000,000-byte
   budget); copy `library.json` byte for byte to `data/library/library.json`
   in a follow-up commit with the run URL; rerun for a clean comparison.
6. Re-measure the atl programs (8 of 23 fallbacks) on cses, and on a GCC 14+
   judge after part 2.

Order: part 1 (form A + tab guards, GCC 13) and part 2 (form B, GCC 14+) can
ship in one regeneration; form B carries most of the GCC 14+ benefit and
most of the risk.

## 9. Risks

- **Proof bugs** in completion/settledness turn a dependent pair into a false
  positive fact, which can mis-resolve `#if` and prune live code. Mitigation:
  fail-closed construction, negative tests per condition, the recorded witness
  for review, and Codex review.
- **Form B relies on the textual request protocol** of `bits/version.h`.
  A future libstdc++ that defines requests differently simply fails the
  shape check (no witness), but the checker must not accept partial shapes.
- **Embedded size**: more `defined` entries per row may grow generated
  source; the budget check fails loudly if so.
- **Review load**: the regeneration changes thousands of agreement entries
  and every `evidence_sha256`.
- The existing semantics that a *different* dependent write of another value
  does not block an independent pair (merge.py L176–183, features only) is
  unchanged; A4 is stricter than today for witnessed pairs.

## Revision after Codex review (2026-12-04)

Codex's soundness review is recorded verbatim in
[`2026-12-04-library-config-dependence-codex.md`](2026-12-04-library-config-dependence-codex.md).
It rejected §4 as written (form B request suppression, alias "settledness",
trusted-but-false edges, cross-header writes) and found a narrow GCC 13 rule
and the wrapper-guard fix sound once those gaps are closed. **User decision
(2026-12-04): "Narrow GCC 13 rule".** Implemented in `ci/library/audit.py`
(`Witnesses`, `evaluate`, `structure`), tests in `ci/library/test_witness.py`.
This section supersedes §4 and §5 where they differ; §6 estimates remain
upper bounds for form A only.

### Narrowed rule (form A only)

Form B is dropped entirely: there is no request-gated or `__glibcxx_want_*`
handling. Absence, identity, `default`, `<reset-undef>` and taint keep the
all-path union unchanged; the union stays in the evidence. A positive literal
pair (H, n, v) whose union requirements are not empty may additionally be
independent on a witness, per build and fail closed, when all of these hold:

1. **Untainted root.** The existing taint set of H is empty.
2. **Executable path.** A chain H → … → F in which every include edge is
   *provably taken*: each enclosing level is either a verified wrapper guard of
   that file (exactly one wrapper define in the file content) or evaluates to
   true (`#if` evaluator using this build's compiler predefine values and
   settled macros). Fixed-false or unknown edges do not count. Any unproven
   operand makes the **whole** expression unknown, with no short-circuit
   rescue: identifiers without a proven signed integer value, `defined` of a
   name with unproven definedness, calls (`__has_include`, `__has_builtin`,
   function-like macros), character literals, unsigned or out-of-range
   literals, overflow, division by zero, `?:` and `,`. Compiler predefine
   values count only for single-operand replacements (`N`, `-N`, `(N)`,
   `(-N)` or another stable predefine). A file's body is completely processed at its first entry
   (wrapper guards are false only after that, `#pragma once` only blocks later
   entries), so each chain file is entered in every admitted configuration. Its
   edge conditions may read only stable compiler inputs and macros settled
   *lexically earlier in that same file*, so an earlier entry through another
   path takes the same edge; otherwise the edge fails closed.
3. **Writes.** Every write of n reachable from H lies in one file content F;
   each is an object-like integer literal; there is no reachable undef,
   unsupported write, `push_macro`/`pop_macro` mention, command/startup
   definition of n, and F cannot include itself. Their conditions (wrapper
   guards and the own `#ifndef n` handled by simulation) read only stable
   compiler inputs and settled macros. Simulating the first and every later
   processing of F, with conditional groups decided once in execution order
   (never reconstructed from the current macro state), determines one final
   literal; only that value can be witnessed. A write inside an undecided
   group fails closed.
4. **Settled support macro** M at a read point in file X:
   - every write of M in the **whole audited file set of the build** is an
     object-like integer **literal** in one file content C (no aliases); no
     undef or `push_macro`/`pop_macro` of M anywhere; M is reserved, not a
     compiler predefine or command/startup definition, and absent from
     unparsed files;
   - the writes' conditions read only stable compiler inputs (names that no
     header in the build writes) or M's own state, and C's first and later
     processings reach the same fixed state;
   - C is completed before the read: X contains, lexically before the
     condition, an include taken in the same entry (shared enclosing branches,
     other levels wrapper guards or provably true with compiler inputs only)
     whose target cannot reach X, and C lies in that target's closure of
     always-taken includes. Since the target cannot reach X it cannot be on the
     include stack, so it has been processed completely, now or earlier.
   - File identity is **content**: identical contents may be one physical file
     (symlinked spellings, GCC's `#pragma once` content comparison), so
     reachability is over contents, and an edge counts only when every
     spelling of the content resolves it to the same target content.
5. **Trusted input `_GLIBCXX_HOSTED`.** GCC 13.3 `bits/c++config.h` defines
   `_GLIBCXX_HOSTED __STDC_HOSTED__` (checked in Debian's
   `libstdc++-13-dev_13.3.0-16`), and `<charconv>`'s to_chars write tests it.
   A witness may read it only under the settled-macro conditions above, except
   that its single write may alias one stable compiler predefine with an
   integer value. It is not thereby trusted: the name stays in the pair's
   requirements and `all-major-builds-hosted` must still approve it at merge.
   This is the existing trusted input with an additional timing proof, not a
   new one. Header queries are never evaluated (unknown).
6. **Recording.** A witnessed pair keeps `dependencies`, moves the union
   requirements to `union_requirements`, records `witness` (`chain` of spellings,
   `settled` macro → writer spelling, `trusted`) and sets `requirements` to the
   witness's trusted inputs, so `apply_trust` still revokes it. A witness is
   used only when its requirements are a strict subset of the union's. The
   merger is unchanged: every build of the major must find its own witness and
   observe the same value.

The wrapper-guard fix is as proposed: `#define G`, `#define G 1` and
`#define G<blanks>1` (exact name, empty or the single token `1`) after
`#ifndef G`; all other guard checks remain.

### How each Codex finding is closed

| Finding | Closure | Tests |
|---|---|---|
| (1) Form B: an earlier guarded or `#pragma once` entry, or an earlier conditional undef, suppresses the request | Form B removed. Request macros are never settled (empty-body defines, undefs), so request-gated writes keep the union result | `test_codex_1_request_suppressed_by_earlier_entry` (guard, pragma once, conditional undef) |
| (2) An alias is not settled by completing its writer file | Settled macros need literal writes only; `_GLIBCXX_HOSTED` may alias only a compiler predefine that no header writes, and stays a revocable trusted input | `test_codex_2_alias_support_macro_is_not_settled`, `test_unsettled_support_writer` |
| (3) A trusted, fixed-false edge (`#if 0`) is never taken | Edges must evaluate to true; completion includes too | `test_codex_3_fixed_false_edge_is_not_executable` |
| Cross-header boundary: another permitted header undefs/redefines a support macro | Settled-macro writes, undefs and `push_macro`/`pop_macro` are checked over the whole build file set; stable compiler inputs exclude names any header writes | `test_cross_header_undef_or_redefine_of_support_macro` |
| Partial processing, physical identity | Completion targets must not reach the reading file; content identity over all spellings | `test_unsettled_support_writer`, `test_completion_must_precede_the_use_in_the_writer_file` |
| Guarded chain file pre-empted by an earlier path | Chain edges read only macros completed earlier in the same file | `test_guarded_chain_file_preempted_by_earlier_path` (guard, pragma once, unverified guard, with positive control) |

The cross-header boundary for the **target** name n is unchanged and remains
A9's ("no library header changes such a macro ... after another header has
defined it"). The same boundary for support macros under the unchanged
all-path rule (a support macro written only in H's closure) is pre-existing
and not widened here. A9 is unchanged and no assumption is added.

### Local check on real headers (not CI data)

Debian GCC 13.3.0 libstdc++ headers (arm64) with this VM's glibc, `g++`
predefines for `-std=c++23 -O2` with `__cplusplus` set to 202100L; 874
header keys, 140 roots; audit 7.0 s (4.4 s before), 115 MB RSS:

- `__cpp_lib_to_chars` 201611L becomes independent after `<chrono>` and
  `<format>` with requirements `[_GLIBCXX_HOSTED]` only; chain
  `chrono → bits/chrono_io.h → format → charconv`, settled IEEE macros and
  `_GLIBCXX_HOSTED` from `bits/c++config.h`.
- 4,455 witnessed pairs at `a2b8a0e`; 6,249 pairs flip with
  `_GLIBCXX_HOSTED` trusted (the remainder from the tab-guard fix); no pair
  lost independence. After the evaluator fixes below: 4,407 witnessed pairs
  (48 lost, none gained), to_chars after `<chrono>`/`<format>` unchanged.
- Empirical cross-check with real preprocessing (`g++ -nostdinc++` on the
  GCC 13 headers): every witnessed independent pair in 82 roots kept its value
  in 1,066 TUs under `-D_GLIBCXX_DEBUG`, `-D_GLIBCXX_USE_CXX11_ABI=0`,
  `-D_GLIBCXX_CONCEPT_CHECKS`, `-D_GLIBCXX_USE_DEPRECATED=0`,
  `-D_GLIBCXX_ASSERTIONS` and random earlier standard includes (0 violations).

### Second Codex review (of `a2b8a0e`)

Three P1 evaluator bugs, fixed fail closed and tested
(`test_codex_review_1_group_decided_once_in_execution_order`,
`test_codex_review_2_3_unproven_operands_never_prove_an_edge`,
`test_evaluator_fails_closed_on_any_unproven_operand`,
`test_compiler_predefine_values_only_single_operands`):

1. Conditional tests were re-evaluated after their operands changed (a write
   in `#ifndef n` after an earlier write defined n). The simulation now runs
   conditional directives in order with a group stack, deciding each group and
   `#elif` once.
2. An unknown macro or call was an opaque scalar, so `unknown || 1` was proven
   true although GCC expands first (`1 ? 0 : x || 1`). Now any unproven operand
   poisons the whole expression; only `defined` of a name with proven
   definedness is exempt.
3. `?:` discarded the unselected operand's unsigned type. `?:` and `,` are now
   unknown; unsigned and out-of-range literals already were, so all accepted
   operands are signed intmax_t and no signed/unsigned mixing remains.

On the local GCC 13.3 check this loses 48 of 4,455 witnessed pairs (for
example `__cpp_lib_semaphore`, written under `__cpp_lib_atomic_wait ||
_GLIBCXX_HAVE_POSIX_SEMAPHORE`, and `__cpp_lib_allocator_traits_is_always_equal`
in 15 roots); `__cpp_lib_to_chars` after `<chrono>`/`<format>` stays
independent with requirements `[_GLIBCXX_HOSTED]`.

### Third Codex review (of `027824b`)

Two more P1 bugs, fixed fail closed and tested
(`test_codex_round2_1_another_header_writes_the_target`,
`test_witness_must_hold_from_a_prior_definition`,
`test_codex_round2_2_special_names_defined_as_macros`):

1. Target writer uniqueness was checked only in H's closure, but an earlier
   permitted header can define n first, and F's `#ifndef n` or guard then
   keeps that value. Now every write of n in the **whole build file set** must
   be the same object-like literal v, with no undef, `push_macro` or
   `pop_macro` anywhere, so each prior state is undefined or v; the simulation
   must reach v from both. GCC 13.3 writes `__cpp_lib_to_chars` only as
   `201611L` (`<charconv>` and `<version>`).
2. `true`/`false` were constants before macro replacement. Names with special
   meaning in the evaluator (`true`, `false`, `defined`, `__has_*`) now make
   the expression unknown when any header or the command line may define them.

Local GCC 13.3 check: 57 more witnessed pairs lost (4,350 of 4,407 remain;
54 are `__cpp_lib_array_constexpr`, whose headers write two values);
`__cpp_lib_to_chars` after `<chrono>`/`<format>` stays independent with
requirements `[_GLIBCXX_HOSTED]`.

### Fourth Codex review (of `750e994`) and A9 note

`self.stacked` saw `push_macro`/`pop_macro` only on physical lines, so a
two-level `_Pragma(#x)` wrapper fed by `#define _PUSH push_macro`, or a
backslash-continued `#pragma`, could restore the target macro around a
`#pragma once` writer. **User decision (2026-12-04): "Bounded scan + A9
note".** After line splicing, direct `#pragma push_macro/pop_macro("N")` and
literal `_Pragma("push_macro(\"N\")")` forms are recognised and N can never
be witnessed or settled. A stringizing wrapper `#define W(p) _Pragma(#p)`
(also multi-level) is bounded: stringizing does not expand its argument, and
an argument can only spell those words through text that the build-wide check
rejects. Any other `_Pragma` operand, or the text push_macro/pop_macro
anywhere else in the build's file set (identifiers, strings, macro bodies,
arguments), disables every witness of that build, recorded as
`witness_disabled`. Tests: `test_codex_round3_macro_stack_pragmas_fail_closed`
(the counterexample, the backslash-continuation and literal `_Pragma` forms,
and other unbounded forms), `test_stringizing_pragma_wrappers_stay_bounded`
(`pstl/pstl_config.h:36` and glibc `sys/cdefs.h:807` shapes).

Token pasting that builds these words is not proven. A9 (design §1.3 and
§4.3.3) therefore gains one sentence: "Library headers do not construct
macro-stack pragmas (push_macro/pop_macro) by token pasting; the audit bounds
every other form textually (user decision 2026-12-04)." This is the only
assumption change in this revision; the earlier "no assumption is added"
statements above are superseded on this point.

A fifth Codex review found that a raw-text prefilter skipped files whose
`push_ma\<newline>cro` only appears after splicing. The prefilter now runs on
spliced text, and so do the unparsed-file names used for the special-name
check; tests cover split `push_macro`, `_Pragma` and `true`. Trigraphs are not
decoded: GCC ignores them in gnu++ modes and C++17 removed them, so the C++23
profile builds never see them.

Local GCC 13.3 check: no build-wide blocker, `witness_disabled` absent, the
4,350 witnessed pairs unchanged; `__cpp_lib_to_chars` after
`<chrono>`/`<format>` stays independent with requirements `[_GLIBCXX_HOSTED]`.

The production baseline is regenerated only by `library.yml` and reviewed as
documented in `ci/library/README.md`.
