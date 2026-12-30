# cpp-distill design

Status: **approved v9**, 2026-11-16 (user): v8 plus §4.3.1 (profile names,
aliases and the diagnostic judge probe) after Codex round J1
(`docs/reviews/2026-11-16-codex-judges-r1.md`, cited as *J1-n*). v8 was v7 plus the D3 pruning amendment
(A6, §4.7, §4.8, §4.9, §6, §7), after Codex's two rounds on the pruning rules
against v7 and D2 (`docs/reviews/2026-11-16-codex-pruning-r1.md`, `-r2.md`,
cited as *D3-1-n*, *D3-2-n*). v7 (2026-11-15) was v6 plus the §4.3 amendment
(judge command, build provenance, special builtins, host-dependent options,
A5), challenged by Codex in two rounds
(`docs/reviews/2026-11-15-codex-profiles-r1.md`, `-r2.md`, cited as *P1-n*,
*P2-n*). Opus drafted v1; Codex challenged v1–v5
(`docs/reviews/2026-11-15-codex-design-r1.md` … `-r5.md`, cited as *R1-n* …
*R5-n*). Round 5 found no blocker for D2; v6 closed its two D3 holes (§4.7:
predefined macros used as values, template-selected aliases).

`distill` turns a C++ solution that `#include`s a personal library into one
self-contained `.cpp`, removes code it can show unused, and checks the result
with a real compiler.

It is a from-scratch successor to `caide-cpp-inliner` (slycelote's tool, the
user's fork at `a8b990b`). The code is new; the knowledge comes from that
repo's `docs/redesign.md` (*caide §n*), `docs/redesign-progress.md`,
`docs/optimizer-hardening-todo.md` and its 79 test cases.

## 1. Goals, contract, assumptions

Goals:

1. **Correct output first, small output second.** The output must build and
   behave on the judge like the original sources would. Where `distill` can't
   establish a fact, it keeps code; it writes only files that passed their
   checks.
2. **The local machine is not the judge.** The user develops on macOS or Linux
   and submits to Codeforces (Windows), AtCoder (Linux) and others. Nothing
   that depends on platform, architecture, compiler or judge is decided from
   the local compiler.
3. **One self-contained binary per platform** on GitHub Releases: Linux x86_64
   and arm64, macOS arm64 and x86_64, Windows x86_64, all in the first
   release.
4. **CLI only.** Internally a library, so tests can drive it.
5. **Explainable:** every resolved or kept `#if`, every kept or removed
   declaration, and every assumption relied on is in the report.

Non-goals: removing unused system `#include`s (caide §7 item 5); MSVC as a
judge compiler; minimal output; inlining system headers; editor integration.

### 1.1 What "behaves the same" means (user, 2026-11-15)

Same stdout and exit status, for the same stdin, on the judge's
configuration. Not part of behaviour: stderr (so `assert` messages may
differ), `__DATE__`/`__TIME__`/`__TIMESTAMP__`, and the text of `__FILE__`
(`distill` keeps the user-visible file name). Line numbers *are* part of
behaviour where the program can observe them (§4.4).

### 1.2 Supported input

Rejected with an error (exit 1, nothing written):

- more than one source file; a compile command that doesn't build an
  executable, or names other inputs; options in the rejected list (§4.1);
- any computed include (`#include MACRO`) in user code (R3-5);
- `#include_next`, `#pragma GCC system_header`, `#line` in user code;
- `__has_include`/`__has_include_next` naming a header found in a user path;
- a quoted `#include` in a branch Clang doesn't parse, if the header isn't
  found locally (it can't be classified as user or system header, R3-5);
- `__INCLUDE_LEVEL__`, `__BASE_FILE__`, `__builtin_COLUMN`,
  `__builtin_source_location`, `std::source_location` in user code;
- a recursive inclusion that §4.4 can't prove to be a no-op, and any
  recursive inclusion if user code contains `push_macro`, `pop_macro` or
  `_Pragma` (R4-F);
- a preprocessing path that needs a once body after its textual expansion
  budget is exhausted (§4.4); the retained guard check diagnoses this during
  compilation rather than allowing unbounded output.

Accepted with transformations disabled (only `raw.cpp` can be written):
`__COUNTER__`, `#pragma push_macro`/`pop_macro`, `_Pragma` in user code;
unmodelled compile-command options (§4.1).

Accepted with pruning disabled (`flat.cpp` at best): an unknown `#if` left in
user code after resolution; an include of a system header outside the
standard-header list; libraries other than `-lm`, `-lpthread`, `-lstdc++`
(external code can call into user code, R4-K), except profile libraries covered
by a link audit (§4.1).

### 1.3 Trust assumptions (user, amended through 2026-12-28)

Some judge facts can't be proved from the user's machine. The design relies on
these, and only these; the report lists each one an output depended on, and
§4.6 checks them wherever a compiler for the configuration is available.

- **A1** The judge's standard library headers (the C and C++ standard headers
  and the libstdc++ extension headers in the standard-header list, §4.5)
  define only reserved names, names the C or C++ standard specifies, and the
  names in `distill`'s extension list for that library (POSIX/GNU names such
  as `M_PI`, built from the libraries' headers, §4.5).
- **A2** Those headers never `#undef` or redefine a non-reserved macro the
  user's code defines, unless the name is in the lists of A1. Also (user,
  2026-11-15): (a) they never `#undef` or redefine a macro the compiler
  predefines (`__GNUC__`, `_WIN32`, …). Amendment (user, 2026-11-18): for
  compiler/target identity names in `data/names/identity-macros.txt`, they
  also never define a name absent from the compiler's initial environment,
  subject to the registry's library coverage. All selected libraries must
  cover the name; an absent inventory uses the intersection of the supported
  libraries. MinGW-w64 coverage excludes its six synthesized `_M_*` aliases
  and `_WIN64`. Audited target architecture and data-model names are included;
  glibc coverage excludes `__ARM_ARCH` and `__thumb__`, and macOS coverage
  excludes `_LP64` and `__ILP32__` (see the registry's audit). This preserves
  known external initial facts, including
  profile command operations, not facts written by source `#define`/`#undef`;
  (b) an expansion of one of their
  macros refers to a user-declared name only if that name appears verbatim as
  an identifier token in the invocation's arguments (no names synthesized with
  `##`, R5-3).
- **A3** The judge doesn't predefine (on its command line or in the compiler)
  a macro that the user's code itself `#define`s, such as an include guard.
- **A4** A judge profile's facts are accurate as of its `updated` date: its
  command, and for a *reproduced build* (§4.3) that the judge's compiler is the
  named package or was built from the published recipe, without further patches,
  specs or startup headers, so the reproduced compiler's preprocessing
  environment is the judge's.
  A profile link audit likewise assumes that the audited library bytes are
  those used by the judge; SHA-256 pins them and toolchain reproduction drift
  checks their inventory. An approximate compiler remains approximate.
- **A5** (user, 2026-11-15) The judge's compiler and command add no
  non-reserved macro beyond the profile's macro operations.
- **A6** (user, 2026-11-16) The judge's standard library headers call a
  user-declared function, function template or hidden friend (unqualified,
  through argument-dependent lookup, or through a customization point object)
  only under a name in `distill`'s ADL list, or as an operator function. The
  list is the names the C++ standard specifies as found by argument-dependent
  lookup from library code or as customization points (`swap`, `iter_swap`,
  `iter_move`, `begin`, `end`, `cbegin`, `cend`, `rbegin`, `rend`, `crbegin`,
  `crend`, `size`, `ssize`, `data`, `cdata`, `empty`, `get`, …), kept in
  `data/names/adl.txt` (D3-1-2). The registry is versioned per supported
  dialect and records for each name its lookup mechanism and normative clause
  (D3-2-2). It covers library and language-generated lookup, including
  unevaluated probes and constraints: at least swapping and iterator
  customization (`swap`, `iter_move`, `iter_swap`), range access and range-for
  (`begin`, `end`, `rbegin`, `rend`, `size`), structured bindings (`get`),
  error-code conversion (`make_error_code`, `make_error_condition`),
  comparison customization (`strong_order`, `weak_order`, `partial_order`),
  chrono parsing (`from_stream`) and the valarray mathematical functions
  (`abs`, `acos`, … `tanh`). It distinguishes public CPO names from the names
  they look up; names kept only because a CPO of that name exists are harmless
  over-retention. Member customization, callbacks (a function passed as a
  value) and permitted template specializations (`hash`, `formatter`,
  `tuple_size`, `tuple_element`, iterator traits, range variable templates)
  are not in the registry; separate rules cover them (§4.7). A6 covers the
  standard headers only, not GNU extension headers (§4.7 preconditions); an
  unsupported dialect disables pruning.
  Widened (user, 2026-12-05): the judge's standard library headers refer to
  user-declared classes, class templates and alias templates only through
  types and templates passed to them (template arguments, deduced argument
  types, and base and member types reached from those) and the names in the
  ADL list; they never spell a user-declared name. This excludes, for
  example, a judge-only header performing class template argument deduction
  on a user template by its name, which no parse-side analysis can see
  (§4.7 *CTAD provenance*, D3h conditions 4/5). A6 is reported whenever a
  family is removed, an arm is replaced, a constructor is removed or a
  deduction guide is removed.
  Policy D3j (§4.7 *Arity-dead deduction guides*, user 2026-12-04, Stage 2)
  adds no assumption. It removes guides without a tripwire, counting only
  the attempts the parse can see; its R-reachability quarantine (every class
  template reachable from what is passed to system code keeps all its
  guides) is sufficient only because widened A6 excludes judge headers that
  spell a user template's name.
- **A7** (user, 2026-11-18) The program's observable behaviour does not depend on
  constant evaluation reaching an implementation limit (constexpr call depth,
  loop/operation limits, template instantiation depth); in particular no
  constraint, SFINAE or if-constexpr outcome is decided by limit exhaustion or
  by compiler evaluation caches. Every pruned artifact relies on A7, including
  deletion of unused enums or templates that could otherwise seed an
  evaluation cache. The report lists A7 for every pruned artifact.

- **A9** (L1c, user, 2026-11-18; widened 2026-11-23) In default library
  configuration (§4.3.3), the `__cpp_lib_*` macros and the approved standard
  object-like integer macros (§4.3.3) defined after any sequence of standard-list
  includes equal the union of the per-header snapshots, with their recorded
  values: no library header changes such a macro, or a compiler predefine its
  captured definition depends on, after another header has defined it.
  Different values for a name make that name unknown. The report lists A9
  whenever a resolution relies on these header-derived facts.
  `--no-assume=library-macro-values` keeps A9 for `__cpp_lib_*` only.
  Library headers do not construct macro-stack pragmas (push_macro/pop_macro) by token pasting; the audit bounds every other form textually (user decision 2026-12-04).

- **A11 (`instantiation-effects`)** (user, 2026-11-20) The program's observable behaviour and its compilation success do not depend on whether the definition of a function friend declared in a template has been instantiated (friend injection / stateful metaprogramming, cf. CWG 2118), nor on the destruction of template parameter objects, of constexpr variables and the temporaries whose lifetime they extend, or of block-scope variables with static or thread storage duration whose declaration control never reached.
  By default every pruned artifact relies on A11; reports print
  `A11 instantiation-effects` alongside A7. `--no-assume=instantiation-effects`
  disables this assumption while keeping pruning enabled (§4.7).
- **A12 (`library-spelled-members`)** (user, 2026-11-20) The judge's standard library headers call, name or take the address of a member of a user type only through an identifier spelled in, or produced by macro expansion of, the library headers the translation unit includes on the worker, or spelled in the headers of a scanned library build, or as an operator function, conversion function, constructor or destructor.
  Every enabled member-pruning analysis reports `A12 library-spelled-members`,
  even when it removes no unit, consistently with A11. The assumption is disabled
  by `--no-assume=library-spelled-members`; only whole-family pruning then remains.
  An unavailable worker raw/expanded header inventory also disables member pruning
  with a reason, without disabling whole-family pruning (§4.7).

- **A14 (`unobserved-guard-macros`)** (user, 2026-11-24) The judge's library and
  compiler headers never test, define or expand a macro named `DISTILL_ONCE_<hash>`;
  these names are generated by distill and checked against every identifier of
  the input. The existing collision check covers the worker's input; this
  assumption covers judge-only headers. Enabled pruned artifacts report
  `A14 unobserved-guard-macros`, consistently with A11; disable it with
  `--no-assume=unobserved-guard-macros`. Raw and flat artifacts are unchanged.

- **A15 (`library-spelled-names`)** (user, 2026-11-24) The judge's standard
  library headers and predefined macros spell no identifier that the original or
  the shortened program spells, other than identifiers spelled in the worker's included library
  headers, produced by their macro expansions, or spelled in a scanned library build.
  `--shorten-names` uses A15 for spelling-based identifier shortening. Disabling it with
  `--no-assume=library-spelled-names` keeps all identifier spellings; compact layout still applies. The worker
  computes the same raw-header, expanded-system-macro and scanned-build union as
  A12 even when member pruning is disabled. An unavailable union refuses shortening.

- **A16 (`discarded-arms`)** (user, 2026-12-02) For every `if constexpr` arm that
  distill replaces (§4.7 policy D3g), the judge's compiler instantiates no
  specialization of the enclosing templated entity, and evaluates no
  non-template condition, that selects the arm. distill replaces an arm only
  when every instance in its parse discards it, the condition and its arguments
  are portable, and no instance is triggered from system code; the replacement
  is a static assertion that fails to compile if A16 is violated, so a violation
  is a compile error, never a behaviour change. Enabled pruned artifacts report
  `A16 discarded-arms`, even without a replacement, consistently with A11;
  `--no-assume=discarded-arms` keeps every arm. Raw and flat artifacts are
  unchanged. Proposal, measurements and review:
  [`reviews/2026-12-02-compile-time-dead-code.md`](reviews/2026-12-02-compile-time-dead-code.md),
  [`-codex.md`](reviews/2026-12-02-compile-time-dead-code-codex.md).
  Scope (user, 2026-12-04, wording unchanged): A16 is also relied on for
  specializations formed by class template argument deduction, including
  closure-type arguments (§4.7 argument rule, *CTAD provenance*). A judge
  that deduces differently forms a different specialization, so a violation
  is still a compile error, as for any judge-only overload difference.

- **A18 (`constrained-out-members`)** (user, 2026-12-03) For every constructor
  that distill removes (§4.7 policy D3h), the judge's compiler instantiates no
  definition of the enclosing class template, for a specialization, in which
  the removed constructor's dead conjunct is satisfied. distill removes a
  constructor only when a top-level conjunct of its requires-clause is
  unsatisfied in every specialization its parse forms, the conjunct is
  portable, and the conditions of §4.7 D3h hold; each class definition with
  removals gets a tripwire `static_assert(!requires { requires (C); });`, so a
  violation is a compile error, never a behaviour change. Enabled pruned
  artifacts report `A18 constrained-out-members`, even without a removal;
  `--no-assume=constrained-out-members` keeps every constructor. Raw and flat
  artifacts are unchanged. Proposal and two review rounds:
  [`reviews/2026-12-03-constrained-out-members.md`](reviews/2026-12-03-constrained-out-members.md).
  Scope (user, 2026-12-04, wording unchanged): as for A16, also for
  CTAD-formed specializations; D3h conditions 4 and 5 use the arity rule.
  Proposal, Codex review and Stage 1 record:
  [`reviews/2026-12-05-ctad-provenance.md`](reviews/2026-12-05-ctad-provenance.md),
  [`-codex.md`](reviews/2026-12-05-ctad-provenance-codex.md).

- **A19 (`uninstantiated-bodies`)** (user, 2026-12-03) For every function body
  that distill replaces (§4.7 policy D3i), the judge's compiler instantiates no
  definition of that function. distill replaces a body only when its template
  pattern has no instantiated definition in the parse and the conditions of
  §4.7 D3i hold; the replacement `{static_assert(false);throw;}` keeps the
  declaration, and any instantiation of the body is a compile error, never a
  behaviour change. Enabled pruned artifacts report `A19
  uninstantiated-bodies`, even without a replacement;
  `--no-assume=uninstantiated-bodies` keeps every body. Raw and flat artifacts
  are unchanged. Proposal and review:
  [`reviews/2026-12-04-uninstantiated-bodies.md`](reviews/2026-12-04-uninstantiated-bodies.md).

- **A21 (`x86-64-baseline`)** (user, 2026-12-28) The judge's x86-64 CPU
  provides the psABI x86-64 level 1 ISA: CMOV, CX8, FPU, FXSR, MMX, OSFXSR,
  SCE, SSE and SSE2. The target triple fixes the TARGET_64BIT ABI. This
  supersedes the 2026-11-17 decision to keep the SSE baseline unknown because
  a VM can mask its CPUID bits. Other detectable CPUID bits, cache parameters
  and tuning remain unconstrained; CX16 and SSE3 are not baseline features.
  Only GCC source proofs for every successful `-march=native` outcome under
  this assumption can remove a name from the native dependency model.
  The model's audited CPU-independent section records those proofs and values;
  explicit command options still determine the ordinary snapshot state.
  The removals hold for the default `-mfpmath` and long-double format only:
  with explicit `-mfpmath=`/`-mlong-double-*`, `__FLT_EVAL_METHOD__` and
  `__FP_FAST_FMAL` can follow CPU features again, so such options are never
  admitted under A21 without a separate audit. Independent verification:
  [reviews/2026-12-28-native-baseline-verification.md](reviews/2026-12-28-native-baseline-verification.md).
- **A22 (`x86-64-sse-math`)** (user, 2026-12-29) On an x86-64 target, the
  judge's GCC uses the default `-mfpmath=sse`: it was not configured
  `--with-fpmath=387`. Approximate profiles of audited GCC 13–16 with an
  `x86_64-` triple may therefore use their snapshot's `__SSE_MATH__` and
  `__SSE2_MATH__`. Explicit ISA options such as `-mno-sse` are reflected in
  the snapshot itself; judge options `-m32`, `-m16`, any `-mfpmath=` and any
  forwarded preprocessor option (`-Wp,`, `-Xpreprocessor`) keep both unknown,
  because A22 does not establish agreement of those defaults. Other ISA, optimization and floating-evaluation macros, including
  `__SSE2__` and `__FLT_EVAL_METHOD__`, stay outside the approximate
  allowlist. Under `-march=native`, both names are also A21 baseline-fixed.

**Reserved** means what C++ reserves: identifiers containing `__` anywhere,
or beginning with `_` and a capital letter (R4-A).

## 2. Usage

```
distill [distill options] [<compile command>]
```

The compile command is what the user would type to build the solution:

```
distill -o submit.cpp g++ -std=gnu++23 -O2 -I ~/lib main.cpp
distill --judge codeforces -o submit.cpp g++ -I ~/lib main.cpp
distill main.cpp                      # same as: distill g++ main.cpp
```

Distill options (before the compiler name):

| Option | Meaning |
|---|---|
| `-o <file>` | output (default stdout) |
| `--judge <name\|file>` | judge profile (§4.3) |
| `--keep <name>` | extra root; in source: `// distill: keep` before a declaration |
| `--verify-run <path>` | also compare runs on a sample input (a file, or a directory of `*.in`, sorted, no recursion); repeatable |
| `--jobs=N`, `-j N` | Run independent compiler invocations concurrently, at most N at a time (default: hardware thread count clamped to 2–4; 2 if unknown). Options precede the compiler; compiler arguments are left intact. |
| `--verify=all\|final` | Check every rendering by default; `final` defers intermediate rendering builds and runs, checking them in reverse if the last fails. Raw, flat and pruned checks and every transformation invariant remain mandatory (§4.8). |
| `--report <file>` | the report (§4.9) |
| `--no-prune` | keep every declaration, but still resolve preprocessor conditionals for the judge and remove inactive `#if` branches (result `flat`); use `--merge-only` to keep everything |
| `--merge-only` | inline local headers only (result `raw`), keeping every conditional and line of code; keep baseline and raw checks, skip resolution, pruning and later renderings |
| `--no-assume=<name>` | disable a switchable assumption or policy while keeping pruning; repeatable, comma lists accepted; `instantiation-effects` (A11), `library-spelled-members` (A12), `library-macro-values` (A9 standard macros), `library-spelled-names` (A15), `unspelled-functions` (D3f), `arity-dead-guides` (D3j), `idempotent-standard-headers` (policy), and `unobserved-guard-macros` (A14) are switchable; any other name is a usage error (exit 1) listing switchable names |
| `--strip-comments` | remove all comments |
| `--no-line-markers` | omit generated `#line` markers from a `pruned` result when no observation of source positions is possible (§4.4); otherwise keep them and report why |
| `--shorten-names` | opt-in readable identifier shortening after preprocessor trimming and checked compaction; implies `--strip-comments --no-line-markers --compact-whitespace`; A15 controls renaming independently (§4.8) |
| `--compact-whitespace` | opt-in line-edge/empty-line trimming; implies `--no-line-markers` and uses its source-position proof, including columns; otherwise unchanged with a reported reason (§4.8) |
| `--strict` | exit 3 unless the written file is `pruned` with verification `target` |
| `-v` | progress on stderr |

Without a compiler name the compiler is `g++` from `PATH`. If the probe finds
Clang (the stock macOS `g++`), `distill` stops and asks for a real GCC (e.g.
`g++-16`) or a profile with a cross compiler. Clang named explicitly is
accepted and noted.

**Result.** The written artifact is the most transformed one that passed its
checks (§4.6): `pruned`, else `flat` (resolved, not pruned), else `raw`
(inlined only). Its verification level is `target` (checked with a compiler
whose preprocessing environment is the judge's, §4.6) or `local` (checked with a
compiler that matches only the facts the transformation used). Runtime
comparison has its own status: `compared N samples`, `skipped: can't run
target binaries here`, or `not requested`.

| Exit | Meaning |
|---|---|
| 0 | a file was written |
| 1 | nothing written: invalid or unsupported input, the original doesn't build, or not even `raw` passed its checks |
| 3 | `--strict`, a file was written, and it is not `pruned`/`target` |

The result is one line on stderr and the header of the report.

`--merge-only` selects the exact checked `raw` fallback bytes and reports
`resolution disabled: --merge-only`. The baseline build, raw preprocessing
comparison against the original, local-command build and `--verify-run` sample
comparisons against the baseline remain. `--judge` keeps the usual raw check
configuration and verification level. `--strip-comments` is allowed because raw
already renders stripped comments before its checks. `--no-prune` is redundant
and accepted. Combining `--merge-only` with `--no-line-markers`,
`--compact-whitespace`, `--shorten-names`, `--keep`, `--strict`, `--no-assume`
or `--verify=final` is a usage error (exit 1). `--jobs` is allowed.

## 3. Pipeline

```
compile command ─► 1 command model ─► 2 probe ─► 3 baseline (build original, run samples)
main.cpp + headers ─► 4 inline (text) ─► raw.cpp ─► 5 resolve #if ─► flat.cpp
                                       6 parse + prune ─► candidate
                                       7 validate each artifact in a configuration that satisfies its facts (§4.6)
                                       8 write the most transformed artifact that passed; report
```

Every step runs under limits: include depth (200), total inlined size
(64 MiB), macro-expansion steps, wall clock per step and per run.
Captured process output is capped at 4 MiB per stream, except the `-E`
output of preprocess checks, capped at 64 MiB (D3d). Clang
parses, compilers and sample programs run in child processes, in a process
group (POSIX) or Job Object (Windows) killed as a whole on timeout, with pipes
drained concurrently, output capped and children reaped. A step that hits a
limit fails its artifact; a deadline never promotes an unchecked artifact.

## 4. Components

With `--jobs=N` (default `min(4, max(2, hardware_concurrency()))`), the pipeline
batches independent initial compiler probes and the preprocessing pairs for raw,
flat, marker omission and compaction. Without runtime samples and with at least
two jobs, it also overlaps the baseline build with raw preparation and its build,
the raw build with resolution, configuration selection and flat preprocessing
checks, and the flat build with pruning analysis, retention, rendering and
invariants. With at least three jobs, the first pruning-analysis attempt starts
at entry to `checkFlat`, alongside the flat preprocessing comparison, provided
`availableJobs()` leaves two free slots: one reserved for analysis and one for
flat checks. Raw reserves one slot; baseline also reserves one at four or more
jobs. Preprocessing batches use only the remaining slots. Two jobs retain the
later analysis start alongside flat's build. With at least three jobs, flat's
build and pruning analysis start while raw's build may still run. With two jobs, raw is joined before the flat
build to leave a slot for analysis. With at least four jobs, baseline also stays
unjoined through resolution, configuration selection, flat checks and pruning
analysis/retention/rendering. Baseline, raw, flat and the pruning worker can then
occupy four slots together; two or three jobs keep the earlier baseline join
before resolution. Baseline is joined before consuming raw's outcome, raw is
joined before consuming flat's outcome, and flat is joined before launching
the pruned build or publishing an analysis
fallback. A baseline failure reaps all descendant builds, restores its snapshot
and removes later work files. Its failure remains authoritative through later
exception handlers. Gate rollback awaits the analysis attempt before deleting
files. A raw failure first reaps analysis and flat, then removes all speculative
work files, so even the kept-work listing matches serial execution.

After rendering the pruned bytes and passing flat's gate, launch the mandatory
pruned build and prepare the requested marker-free, compact and shortened
candidates. Their builds overlap pruned and each other within the same process
budget. Shortening's analysis worker also counts towards that budget; its records
and diagnostics are buffered until shortening is reached. If a slot is needed,
reap an outstanding rendering build without consuming its outcome. Rendering
build records and outcomes are consumed only at their original serial check
points, after preprocessing comparisons and predecessor acceptance. Refused or
failed predecessors discard all unused descendant records, checks, diagnostics
and progress. Candidate files are never rewritten while a compiler reads them;
all outstanding builds are reaped before retrying or cleaning up.

Outstanding builds reserve slots from the same N-process budget, which includes
the pruning worker and preprocessing batches. `-j 1` keeps the serial pipeline.
Commands with unmodelled flags stay serial because those flags may introduce
shared side effects. Runtime samples disable speculative builds. The CPU-based
default affects scheduling only; reports omit it and remain deterministic.

Every child retains its timeout and output cap; batches share the enclosing
phase deadline. Speculative baseline, raw and flat builds keep the deadline of
their launching phase. Waiting for baseline/raw acceptance does not consume the
waiting step's budget; later steps start with their own fresh budgets. Pruning
analysis receives a fresh step budget at its serial consumption point. Its
early attempt buffers the prepared/extracted model, native-gate diagnostics,
process records (all labelled `pruning analysis`) and any exception; only
`prune()` publishes them, after the flat records and the usual step progress.
The captured configuration is exactly the one installed as `flatConfiguration`
on success. Raw and options are constant, and the authoritative satisfying
candidate cannot republish resolution. Demotion publishes its replacement
resolution before entering `checkFlat`, so it too captures the final inputs.
Flat failure or an abandoned run awaits the attempt and discards all its
effects; native/worker RAII directories disappear before work-directory cleanup.
Only attempt 0 starts early; the rung without A16/A18/A19/D3j stays serial.

As for rendering preparation, analysis charges its launch-to-completion work
to the fresh budget, excluding predecessor waits, result idle time and slot
waits. Capturing/launching analysis does not spend flat's budget. An expired
analysis deadline (including millisecond clipping), or attempt that cannot fit
the remaining fresh budget is discarded and repeated serially in that budget:
an early absolute deadline cannot decide which native/worker processes serial execution
would launch or which timeout diagnostic it would produce. This serial fallback
also retains the native gate/worker shared deadline. No discarded attempt
publishes a process record or diagnostic. Reported worker/native failures and
timeouts that fit that budget are retained, including one-shot injected faults.

Each speculative rendering records its own preparation (including worker processes) and build duration. At serial
consumption, that work is charged to the fresh step budget together with the
checks performed there, including preprocessing comparisons. Waiting for
predecessors or free process slots consumes no part of that rendering's budget;
a completed shortening preparation never restores an old absolute deadline.
Results and report records are consumed in serial order, including
failure precedence. Each record retains the actual launch specification,
including its deadline-clipped timeout; a process that never launches has no
record. Runner exceptions become result errors before rollback. Builds are
verification gates by outcome: successor work may run speculatively, but its
snapshot changes and buffered progress callbacks are discarded unless the gate
passes. Baseline failure takes precedence over raw failure; raw failure keeps
the work files, and flat failure emits raw without speculative pruning records,
diagnostics or progress. `--verify=final` changes only the rendering gates
described below.

Reports omit scheduling metadata (`--jobs`) and default check selections.
Default reports retain their existing format, also with explicit `--verify=all`.

`--verify=all` (default) retains every rendering check in serial acceptance order,
while their builds may run speculatively.
`--verify=final` keeps every raw, flat and pruned check, including builds,
preprocessing comparisons, invariants and sample runs. Only intermediate
renderings of the checked pruned artifact defer their builds/runs and the
preprocessing comparisons used to validate that rendering. All transformation
invariants, including re-lex/token checks, still run at every stage. The last
requested rendering receives all of its usual checks. If it fails or is
refused, fully check the previous deferred rendering, then continue backwards
until one passes; if none passes, emit the already checked pruned bytes.
A preprocessing comparison required by the stage being checked still runs,
even if its input is a deferred rendering.

The owner accepts that these modes can differ: if an intermediate rendering
would fail but a later one passes, `final` emits the later checked rendering
where `all` would stop at an earlier one. Every emitted artifact has passed a
full build and all checks of its own stage. Rendering checks use the same
selected flat configuration and judge flags as `all`.
This does not permit bypassing flat's build: a pruned program can link after
deleting a dead function even when flat cannot link. It works with `--jobs`. Reports
include `option verify=final` only for the non-default mode and exactly one
`verify: <stage> build skipped (--verify=final)` line per deferred stage
(`unmarked`, `compact`), even if a later failure causes it to be checked on
step-back. Deferred stages have no build or passed check record unless
subsequently checked. Only the last requested rendering is built ahead under `final`; builds
needed on step-back start when that deferred stage is checked. Comment stripping
is already part of raw/flat/pruned rendering and keeps those mandatory checks; it
has no separate redundant build to skip.

### 4.1 Command model

The compile command is parsed into a structured invocation by exact option
spelling, never by prefix (R3-8). Response files (`@file`) are expanded
first.

| Class | Options | Treatment |
|---|---|---|
| input | exactly one `.cpp`/`.cc`/`.cxx` | the source |
| modelled | `-I`, `-iquote`, `-isystem`, `-D`, `-U`, `-std=`, `-m32`, `-m64`, `-funsigned-char`, `-fsigned-char`, `-fshort-wchar`, `-fno-exceptions`, `-fno-rtti`, `-fmodules`, `-fopenmp`, `-march=`, `-mtune=`, `-mcpu=` | represented in the configuration object (§4.6); explicit supported translations feed the Clang parse. Modelled does not imply translated: modules, OpenMP and explicit CPU options disable pruning as untranslated semantic options; native CPU options require the A21 gate (§4.7). |
| harmless | `-O0`…`-O3`, `-Os`, `-Og`, `-Ofast`, `-g`, `-g0`…`-g3`, `-W<name>` and `-Wno-<name>` for warning names (not `-Wp,` `-Wl,` `-Wa,`), `-w`, `-pedantic`, `-pedantic-errors`, `-pthread`, `-static`, `-static-libstdc++`, `-static-libgcc`, `-s`, `-lm`, `-lpthread`, `-lstdc++`, `-fdiagnostics-color=…`, `-fmax-errors=…`, `-pipe`, `-fsanitize=…`, `-f[no-]strict-aliasing` | passed to every build unchanged |
| libraries | unaudited other `-l<lib>`, `-L<dir>` | passed to builds; pruning disabled (R4-K) |
| controlled | `-o`, `-MD`, `-MMD`, `-MF`, `-MT` | `-o` replaced per build by a temporary path; dependency outputs dropped |
| rejected | `-c`, `-S`, `-E`, `-include`, `-imacros`, `-Wp,…`, `-Xpreprocessor`, `-Wl,…`, `-Xlinker`, `-Wa,…`, `-Xassembler`, `-save-temps`, `-B…`, `--sysroot`, `-isysroot`, `-M`, `-MM`, more than one input | error |
| unmodelled | anything else | passed to builds; disables resolution and pruning (only `raw.cpp`), with a message naming the option; exact profile-origin `inert` occurrences have a preprocessing permission exemption (§4.3), while the semantic pruning gate remains |

Profile `link` options beginning with `-Wl,` are also harmless when every
comma-separated item is `-s`, `--strip-all`, `--as-needed`, `--no-as-needed`,
or `--stack=<decimal digits>` (also `--stack,<decimal digits>`), or `-u,<SYM>`
when SYM is reserved under the link-audit rule below, or the profile has a
`link_audit` containing SYM as a raw `bind` symbol. Every mangled (`_Z`)
symbol needs a bind, including std entities: the mangling can name a permitted
user specialization. Only unmangled `__*`, `_[A-Z]*` and `DW.ref.*` names
qualify for the reserved shortcut. On 32-bit Windows targets (triples
containing `mingw32`, `cygwin` or `windows` that are i386–i686, or whose profile
`flags`/`link` contain `-m32` or `-m16`), neither this shortcut nor audit
acceptance is available: the symbol prefix can disguise a user name as reserved.
Those forced-symbol and audited-library options remain libraries. Empty items,
malformed numbers and every other item keep the whole option classified as
libraries. Search paths (`-L`, `-Wl,-R`, `-rpath`) remain outside this allowlist:
they can shadow otherwise harmless libraries. Compile commands still reject
`-Wl,` options.

The allowlisted link options and strict-aliasing flags act only at link time
or code generation and add no reference into the translation unit. Pruning removes only declarations that no reference
reaches, and the original and the candidate are built with the same options.
`--as-needed` changes only DT_NEEDED for libraries that are themselves classified
separately. For the harmless libraries this matches what static archives already
do: their members are pulled only when referenced.

**Audited judge libraries (R4-K).** An optional profile `link_audit` names a
UTF-8 file next to the profile, with the same filename-only validation and
embedding as `predefined`. Each `library|<name>|<basename>|sha256:<hex>` line
must name a `-l<name>` in `link`; only those occurrences become harmless,
and only when `link` also contains `-static` and the target passes the symbol
prefix gate above. Without `-static`, the linker could select a shared object
instead of the audited archive.
Unaudited `-l` options and `--whole-archive` continue to block pruning. All
build arguments retain their original spelling and order.

`ci/profiles/link_audit.py <profile.toml> --cxx <exact-judge-compiler>` locates
the static archive (`lib<name>.a`) with the compiler's `-print-file-name` and
passes the profile's machine (`-m*`) options, including `-m32`, `-m64`,
`-march=` and `-mabi=`, in their original order so it selects the same multilib.
The dialect is irrelevant to this lookup. The generator requires `-static` in
`link` and queries `<cxx> <machine-options> -dM -E -x c++ -` with empty input;
a missing or nonempty `__USER_LABEL_PREFIX__` makes generation fail. It fails
for any other library kind. Profile loading likewise rejects a `library` line
whose basename is not a `.a` (or is a `.dll.a` import library). The generator
runs that toolchain's `nm` and `c++filt` and inventories every undefined
(`U`, `w`, `v`), weakly defined (`W`, `V`) or common (`C`, small-common `c`) symbol. It drops
reserved unmangled `__*`/`_[A-Z]*` names, `DW.ref.*`, and Itanium entities in
`std::`, `__gnu_cxx::`, `__cxxabiv1::` or a namespace beginning `__`, including
their typeinfo/vtable/VTT/guard/construction-vtable special names.
Before dropping a mangled reserved symbol, it tokenizes its `c++filt -p`
demangling, which removes the top-level function parameter list but keeps
every template argument list (and the types nested in it). It fails if any
name there (including a single-component name like `Key`) starts outside
builtin type keywords or reserved scopes (`std`, `__*`). A user can provide a
reserved-scope entity only by specializing a template, and the user type then
appears in a template argument: `std::hash<Key>::operator()` and
`std::function<void (Key)>::operator()` fail. A non-template std function
cannot be user-defined, so its parameter types are irrelevant:
`std::experimental::filesystem::equiv_files(char const*, stat const&, ...)`
is dropped. Anonymous namespaces, lambdas and local names are accepted only
under reserved owners, with their own arguments still checked. Unrecognized
demangler annotations or syntax fail closed, so permitted user
specializations in std are never silently discarded.

Global `operator new`/`operator delete` remain binds and are already never removed.
Each remaining `bind|<qualified-name-without-parameters>|<raw-symbol>` roots
all overloads/function templates of that qualified function name. An unmangled
bind roots global-namespace variables with that name; C-linkage definitions
are already never removed. Bound name spellings, including namespace
components and type names encoded in the raw mangled signature, are also
excluded from identifier shortening.

Soundness: an audited static archive can only reach user code
through the symbols it references, weakly defines or defines as common (or
through pointers passed by retained user code, covered by the dependency
closure). Reserved names without user type arguments cannot be user
definitions. Every remaining name is kept, so pruning removes nothing the
library can reach. The audit pins each library by SHA-256
and CI drift compares the generated file as raw bytes against the judge
toolchain. This relies on A4's compiler/library identity, including for
approximate profiles; an audit does not upgrade reproduction status. Libraries
that look up user names dynamically (`dlsym`, `GetProcAddress`) or use a
different ABI need a separate model; the audited toolchain libraries do
neither for user names. Shared objects are excluded because their
default-visible strong definitions can be preempted by executable definitions,
which an undefined/weak inventory does not list. Roots cover mangled function
families and unmangled global variables: a non-reserved mangled bind that is not
a function (its `c++filt` and `c++filt -p` demanglings are equal: a namespaced
variable, or a vtable/typeinfo/guard of a user type) makes the generator fail,
so no such library can be certified. A non-reserved conversion operator also
makes generation fail: erasing its destination type's template arguments would
not match the extraction spelling. An unmangled common definition becomes a
variable bind; a non-reserved mangled common data definition fails like other
unsupported data binds.

`-D`/`-U` in the compile command are local settings (e.g. `-DLOCAL`): they
apply to the baseline and the `raw` checks only; configurations that check
`flat.cpp` and the candidate replace them with the profile's macro operations (§4.6).

Processes are started with `posix_spawn` on POSIX and `CreateProcessW` with
explicit MSVC-runtime argument quoting on Windows, never through a shell. The
original is built from its own directory.

### 4.2 Probe

For each compiler `distill` uses, run with an empty temporary source file:
the `"…"` and `<…>` search lists (`-E -v`), the target triple
(`-dumpmachine`, cross-checked with `-m32`/`-m64`), predefined macros
(`-dM -E`, with the configuration's defines), compiler family and version from
those macros, and the dialect from `-std=` (or the compiler's default from
`__cplusplus` and `__STRICT_ANSI__`).

Each Pipeline owns an in-memory cache of successful, completely parsed probe
outcomes. Its key contains the compiler and full effective probe argv (only
generated input/output operands are normalized), cwd, inherited environment,
stdin, output cap and memory limit, plus the requested dialect. Timeouts are
budgets rather than identity; reuse still checks the requesting step's deadline
and records its clipped timeout. Failures, timeouts, truncated output and parse
errors are never cached. Nothing is persisted or shared between Pipeline runs;
the environment is used only for identity and is never reported.

With batching enabled, `-dD -E` startup-header provenance joins `-E -v`,
`-dumpmachine` and `-dM -E` in the initial batch, within the existing process
bound and deadline. The batch joins before its empty input is rewritten for
the special-builtins `-E -P` probe, whose prefix depends on the macro table.
Results are consumed in serial order: search, triple, macros, special builtins,
startup. Without a batch runner (`--jobs=1`), execution keeps that same order.

The Clang parse uses `-nostdinc++ -nostdlibinc`, the probed search lists in
order minus GCC's own compiler-internal include directory (Clang's embedded
resource headers replace it, placed so `include_next` from libstdc++ reaches
them), the probed triple and dialect, the modelled flags. Clang keeps its own
predefined macros. A parse error in a system header disables pruning.
Which compiler is probed for the parse: §4.7 "Parse configuration".

A **cross compiler** for the judge's target (e.g. `x86_64-w64-mingw32-g++` for
Codeforces, `brew install mingw-w64`) can give verification `target` for builds (§4.6);
the Clang parse then uses the judge's triple.

### 4.3 Judge profiles

A data file (TOML), shipped for **Codeforces** and **AtCoder** first; user
profiles in `~/.config/distill/judges/<name>.toml` (`%APPDATA%\distill\judges`
on Windows):

```toml
name = "codeforces"
description = "Codeforces, GNU G++23 14.2 (64 bit, msys2)"
triple = "x86_64-w64-mingw32"
compiler = { family = "gcc", version = "14.2.0" }
std = "c++23"                      # the language the user selects on the judge
flags = ["-O2", "-DONLINE_JUDGE"]  # compile options in order, -D/-U in place
link = ["-static", "-Wl,--stack=268435456", "-lstdc++exp"]
# Judge package revision unknown; this compiler produces an approximate snapshot.
snapshot_compiler = { package = "msys2:mingw-w64-x86_64-gcc=14.2.0-3" }
libraries = ["mingw-w64"]          # selects the A1 extension lists
predefined = "codeforces-predefined.txt"
link_audit = "codeforces-link.txt"  # audited external symbol binds (optional)
check = ["x86_64-w64-mingw32-g++"] # compilers for the judge's target, tried in order
updated = "2026-11-15"
sources = ["https://codeforces.com/blog/entry/133046"]
```

Researched from the judge's published information when written, dated, and
updated by PR. Without a profile the dialect comes from the compile command
and nothing else about the judge is known. Local probes do not establish judge
compiler/platform facts; pruning code with target-dependent conditionals needs
a profile supplying the required facts, otherwise the unresolved conditions disable it.

**Command** (P1-5, P1-6, P2-6). `flags` is parsed structurally by the §4.1
command model with the same rejected list (no `-include`, `-imacros`, `-Wp,…`,
`-specs=`, `-B…`, …); an unmodelled option is a profile error unless the
profile lists it in `inert` (options it documents as not affecting
preprocessing, such as `-fconstexpr-depth=…`). This is a preprocessing-only
guarantee for exact occurrences originating in the selected profile's `flags`;
the same unmodelled spelling in a local command still disables permission.
It does not prove safe omission from the AST dependency parse: untranslated
semantic options independently disable pruning (§4.7). `-D`/`-U` stay an ordered list
of macro operations with exact replacement text (`-DX` is `1`, `-DX=` is
empty). The profile's `std` is the dialect: a `-std=` in `flags` is a profile
error, and `std` overrides `-std=` in the user's compile command (warning if
they differ). `link` holds linker-only options and never affects macros.
`link_audit` certifies individual libraries and supplies pruning roots (§4.1);
its filename and original bytes join the profile content digest after
`predefined`, with the same length framing.

**Build provenance** (P1-4, P2-1, P2-2). `build` names the judge's compiler:
an exact distribution package or the judge's published build recipe (source
release and configure line). The snapshot is produced in CI by that package or
by a compiler built there from that recipe: a **reproduced build**. A profile
whose snapshot comes from another compiler of the same version and target is
**approximate**. When the judge build is unknown, omit `build`; the optional
`snapshot_compiler` names the actual snapshot compiler using the same exact
`package` or published `recipe` form, or a snapshot-only
`image = "docker.io/<namespace>/<repository>@sha256:<64 lowercase hex>"` form.
Image references require a digest and forbid tags; `build` does not accept
`image`. A snapshot-only `homebrew` value matches
`homebrew:gcc=[1-9][0-9]*\.[0-9]+\.[0-9]+@sha256:[0-9a-f]{64}` in full:
a core GCC version and exact bottle blob digest. It is also forbidden in `build`
and records `reproduced: no`. The image pin identifies snapshot acquisition without asserting that
the judge grades in that image. It supplies provenance, not reproduction:
the snapshot records `snapshot-compiler` and `reproduced: no`. A snapshot claiming
reproduction without `build` is rejected. Codeforces publishes only
"GNU G++23 14.2 (64 bit, msys2)", with no package revision, so its profile uses
an available MSYS2 package as `snapshot_compiler` and remains approximate.

A snapshot-only `winlibs` value fully matches
`winlibs:[A-Za-z0-9][A-Za-z0-9._+-]*/[A-Za-z0-9][A-Za-z0-9._+-]*\.(zip|7z)@sha256:[0-9a-f]{64}`:
an official `brechtsanders/winlibs_mingw` release tag, asset basename and archive
blob digest. The scoped form fixes the repository and avoids arbitrary download
URLs. CI hashes the downloaded bytes before extraction. Like `homebrew`, it is
forbidden in `build`, records `reproduced: no`, and does not identify the judge's
compiler revision. Timus uses this form for an approximate WinLibs snapshot.

SPOJ uses `snapshot_compiler = { package = "ubuntu-26.10:g++-16=16.2.0-3ubuntu1" }`
in a digest-pinned Ubuntu 26.10 (Stonking) container, extending QOJ's package
acquisition. Official Ubuntu compiler/glibc versions fit the user observation;
judge build identity remains unknown. Boost on the default include path is an
external system-header dependency, not an installed-package schema field:
`libraries` selects only the existing libstdc++/glibc A1 inventories.

Baekjoon uses the official docker-library `gcc:14.2.0` image, pinned to the
same index digest as `.github/workflows/extensions.yml`, through the existing
image acquisition path used by Library Checker and Kattis. The observed
compiler is unpatched upstream GCC 14.2.0 without implicit hardening macros.
The Debian image's glibc differs from the observed 2.39, so the profile remains
approximate with no `build` identity. Boost is an external system-header
dependency, as for SPOJ; only libstdc++/glibc A1 inventories are selected.
The command is unseen and `-O2` remains unverified. Baekjoon's `C++26` option
is deferred, as for QOJ, because the audited A6 ADL registry ends at C++23.

**Snapshot** (P2-3): the macro state at the first token of an empty source
under `-x c++ -std=<std> <flags>` (macro operations included, in order),
recorded per name with its provenance: compiler builtin, startup header
(`stdc-predef.h`, detected from the line markers of a separate `-E` run, since
`-H` starts tracing after it), or command operation. Any other header
processed before the source is a profile error.

Header-defined library feature macros have a separate per-header CI snapshot,
configuration audit and cross-build agreement file (§4.3.3). They do not add
source-entry compiler facts.

**Special builtins** (P1-1, P1-2, P2-5). An embedded registry per compiler
family and version, taken from the compiler's source (`libcpp/init.cc` for
GCC): `__LINE__`, `__FILE__`, `__COUNTER__`, `__has_include`, `__has_embed`,
`__has_extension`, …. The snapshot step probes each with `#ifdef` under the
profile's command. A name's state follows the probe and the effective macro
operations (`-U__has_include` makes it undefined; `-D__has_include(x)=0` makes
it an ordinary known macro); a name the registry lists and the probe confirms,
without an ordinary definition, is *defined, definition unknown*. A condition
is unknown when it invokes an active special builtin (directly or through
expansion), not when it only tests `defined(name)`. A compiler version without
a complete registry entry makes the profile approximate.

**Host-dependent options** (`-march=native`, `-mtune=native`, `-mcpu=native`;
P1-3, P2-4). Their effect is modelled by an audited, versioned **native
dependency model**: macros whose states can vary with the CPU it runs
on, audited from its target code (`gcc/config/i386/i386-c.cc` for x86: ISA feature
macros, `__tune_*`, CPU-name macros) and its common code
(`c-family/c-cppbuiltin.cc`: `__FP_FAST_FMA*` and floating-point facts;
its interference-size parameters are also checked). The configurations a native
option allows are the CPUID feature masks and cache parameters the driver can
detect, not the named `-march=` values: the driver enables ISA options no named CPU carries
(`-mshstk`, `-mrtm`, …) and passes measured cache sizes. Every model name is
therefore *unknown* under a native option, unless a command macro operation
(`-D`/`-U`, applied after the target's builtins) fixes it on every CPU; those
names take the joined state (absent everywhere *undefined*, one definition
known, differing definitions *defined, definition unknown*, otherwise
*unknown*). `-mtune=native` alone varies only tuning-derived macros. Names the
source audit shows depend only on ABI options or nothing, listed in the model
file header, are outside the model and keep their snapshot state. Under A21,
the GCC 13.2/14.2/15.2 source audit also excludes the x86-64 baseline and its
proved consequences, including scalar atomics, default new alignment,
extended-float availability and `__FLT_EVAL_METHOD__`. The TS evaluation
method and biggest alignment still vary. Both interference-size macros are
explicitly defaulted to 64 by these x86 backends, independently of native
cache detection. The [baseline audit](reviews/2026-12-28-native-baseline-audit.md)
records every original model name and the exact per-version evidence.
Audit revision 2 keeps the two-column row format; comments are not macro facts.
Older authentic snapshots may retain *unknown* native records for retired
names, preserving their conservative state and diagnostic probe markers until
CI recaptures them. Known/defined-unknown/undefined native records outside the
reduced model still fail closed. No captured definition is reconstructed.
The regression sweep over the compiler's `-march=` values
plus the native run already fails a snapshot if a name outside the model
varies; it never supplies states (fixed 2026-11-17 after the AtCoder
probe found `__SHSTK__` defined on a runner while the sweep-based snapshot
recorded it as undefined).

**GCC 10.3 language identity** (2026-12-26): the complete upstream
special-builtin registry has 15 names, audited from
[`releases/gcc-10.3.0/libcpp/init.c:394–416,478–502`](https://github.com/gcc-mirror/gcc/blob/releases/gcc-10.3.0/libcpp/init.c#L394-L502),
including conditional `__STDC__`. Ordinary definitions and ordered command
operations still win. The source's lines 537–547 establish C++20's actual
`__cplusplus = 201709L`; a profile retains nominal C++20 (`202002`) separately.
The loader requires the actual value in both strict and GNU C++20. Probes
recognize that draft value for GCC 10.3 when inferring a dialect, and normalize
its `c++2a`/`gnu++2a` spellings to C++20 while retaining the original argv.
Unknown aliases and other compiler releases retain existing handling.
The source independently establishes GNU C++14 as GCC 10.3's default; no
command default changes. See [`data/builtins/README.md`](../data/builtins/README.md)
for the audit scope. Other 10.x minors and GCC 11/12 remain unregistered.
This foundation adds no judge profile or library/extension data and does not
extend the approximate identity/integer-constant, character-type or CWG2518
audits. A16/A19 stay closed for GCC 10. A18 remains a separate capability, conservatively refused for GCC 10
on either judge or checking compiler (`GCC 10 unverified`). Its immutable
`constrainedOutGate` travels in worker protocol 24; validation rejects removal
when refused. This does not claim an early-Concepts compiler defect.

**Facts** a profile supplies, each with its provenance recorded:

- reproduced build: every name as the snapshot, the special-builtin probes and
  the native dependency model give it;
- approximate profile: only allow-listed facts (compiler identity, target OS
  and architecture, dialect, type sizes and limits, character signedness) are
  taken from its snapshot, with the conditional additions below; every other
  reserved name is *unknown* (P2-1);
- every profile: an unlisted non-reserved name is *undefined* (A5); an
  unlisted reserved name is *undefined* for a reproduced build (A4) and
  *unknown* for an approximate one.

**Approximate GCC additions** (user, 2026-11-18), audited in
[`reviews/2026-11-18-approximate-allowlist.md`](reviews/2026-11-18-approximate-allowlist.md):
for GCC 13–16 snapshots, the finite non-GCC identity list in
`approximate-allowlist.txt` licenses initial **absence only** (`_MSC_VER`,
the listed `_M_*`, Clang, Intel, CUDA and Emscripten identities). Unexpected
positive definitions remain unknown. This relies on A4's GCC/command assertion;
it does not rule out downstream specs or unrecorded command definitions.
Existing A2 library restrictions still apply after headers, notably MinGW's
six `_M_*` aliases. Explicit profile `-D`/`-U` operations retain precedence.

For the ten `__INTn_C`/`__UINTn_C`/`__INTMAX_C`/`__UINTMAX_C` helpers,
only positive compiler-builtin definitions matching GCC's mechanical rule
are admitted. Require known, allow-listed, compiler-builtin type facts from
the same snapshot: exact-width and matching least-width types for `n`, or
the corresponding MAX type. Recognize canonical standard integer spellings;
unsigned char/short additionally need their width and int width to apply
integer promotions. Require GCC's single `c` parameter and exact `c` or
`c ## SUFFIX` replacement. Missing, overridden or inconsistent prerequisites,
unsupported types, missing helpers and inconsistent definitions stay unknown.
The derivation never rewrites the snapshot. It establishes consistency
conditional on already trusted type facts, including inferred ABIs, and
does not upgrade the profile to reproduced. `--judge-check` remains
presence-only for these function-like helpers and does not probe every newly
admitted absent identity; no additional detection coverage is claimed.

### 4.3.1 Profile names, aliases and the judge probe

Added in v9 (2026-11-16, user), after Codex round J1
(`docs/reviews/2026-11-16-codex-judges-r1.md`, cited as *J1-n*).

**Names** (J1-14). One profile per judge compiler option, named
`<judge>-<family><major>-<std>`: `codeforces-gcc14-cpp23`,
`atcoder-gcc15-gnupp23` (charset `[a-z0-9-]`; `c++23` is spelled `cpp23`,
`gnu++23` `gnupp23`). A further `-<variant>` suffix (`-32bit`, `-msvcrt`, …)
appears only when two options of one judge would otherwise collide. Full names
never change meaning; a judge change that alters a profile's facts beyond a
re-research of the same option gets a new name. Clang and MSVC options are out
of scope (the checks need GCC).

**Aliases** (J1-13). Optional `alias = "<judge>"` or a nonempty string array,
for example `alias = ["qoj", "ucup"]`. The existing TOML subset supports string
arrays, so extending `alias` keeps existing profiles valid without adding a
second key for the same concept. Internally both forms become an ordered list.
Each alias must match `[a-z0-9-]+`; duplicates within a profile are errors.
Names and every alias share one namespace, with at most one profile per
identifier within each origin. An alias equal to its own profile name is allowed
and claims that identifier only once. Aliases point at the judge's newest GCC
option (user: "most recent compiler, most features"). The QOJ profile also serves
Universal Cup (`ucup`), which uses the same QOJ software and environment.
UOJ's `uoj` alias selects `uoj-gcc10-cpp20`, strict C++20 with GCC 10.3's
actual `201709L` compiler macro. Its published FAQ supplies `-O2
-DONLINE_JUDGE` and link `-lm` on Ubuntu 20.04; exact focal package provenance
remains approximate. Fortify/PIE observations do not create extra command
facts. The authentic FAQ extractor watches published deployment facts, while
custom-test discovery remains separate. The observed ~100-character cap
prevents full DPROBE; default budgets describe CI/protocol limits. GCC-10 L1c
uses one profile capture under existing singleton rules; the exact-toolchain
A1/A2 scan supplies no second L1c build. Activation requires CI-only snapshot,
probe, A1 union and complete library imports, as listed in `data/judges/README.md`.

SPOJ's `spoj` alias selects `spoj-gcc16-gnupp23`: the observed C++23 label
uses GNU mode (`__STRICT_ANSI__` undefined), rather than ISO `c++23`.
Baekjoon's `baekjoon` and `boj` aliases select `baekjoon-gcc14-gnupp23`,
the observed `C++23` option in GNU mode.
Aliases move between releases; full names are the way to pin.
Every run prints `judge: <selector> -> <resolved name>` on stderr, the report
records it, and release notes list alias moves. Resolution is deterministic:
a user profile whose file name or any alias equals a bundled identifier shadows
the bundled one, with a warning on every run; two user profiles claiming one
alias, or a name equal to another profile's alias, is an error. The report
records selector, resolved name, origin (bundled, or user with path) and the
profile content digest (J1-15). The selector actually used is preserved even
when multiple aliases resolve to one profile. `--judge list` prints names,
all aliases in declaration order (comma-separated in one column, `-` if absent),
descriptions, `updated`, reproduced/approximate and the latest stored
observation. The shipped `codeforces` and `atcoder` profiles are renamed with
those aliases, so `--judge codeforces` keeps working.

**Judge probe** (J1-1…J1-12, J1-16). A diagnostic, never a source of facts.

1. `distill --judge-probe <profile>` prints one self-contained C++ source,
   deterministic per profile digest and probe-format version, with that
   version, the profile name and digest in its output header. The distill
   version is not part of it, so expected output from a CI build stays valid
   for released binaries; any change to the generated facts or encoding bumps
   the probe-format version, and a unit test checks every shipped expected
   output against the current generator.
2. Run in the judge's custom test (Codeforces "Custom Invocation", AtCoder
   "コードテスト") under the profile's option, it prints one line per checked
   fact and a trailer with the line count and a checksum, which detects
   truncation and accidental edits (not fabrication):
   - presence (`#ifdef`) of every snapshot name, every registry special
     builtin, and a fixed list of judge-style names the profile treats as
     undefined (`ONLINE_JUDGE` when not set, `EVAL`, `LOCAL`, `_DEBUG`, …);
     presence is captured before the probe defines anything;
   - then, with helpers under reserved generated names
     (`__distill_probe_…`), the stringized expansion of each object-like
     snapshot macro in an audited subset: its replacement, transitively per
     the snapshot, contains no contextual builtin (`__LINE__`, `__COUNTER__`,
     `__FILE__`, `__BASE_FILE__`, `__INCLUDE_LEVEL__`, `__DATE__`, `__TIME__`,
     `__TIMESTAMP__`), no `_Pragma` and only balanced parentheses (J1-5…J1-7).
     Function-like macros and all others are presence-only and reported so;
   - then `__has_include` for the headers the A1 lists rely on and library
     version macros, each read after the library header that defines it; these
     lines are diagnostics and never validate A1 inventories (J1-9). The L1c
     companion (§4.3.3) additionally prints and compares library integer macro values
     after each header in a separate TU; it remains diagnostic only.
3. The expected output is produced in CI by compiling and running the probe
   with the snapshot compiler under the profile's command, in the job that
   produces the snapshot, and ships as `<name>-probe-expected.txt`, so both
   sides stringize with a real GCC.
4. Native-dependent names (`-march=native`) are compared against the states
   the native dependency model permits; names it holds invariant are compared
   normally; samples never narrow the model (J1-8).
5. The probe has source and output budgets per profile (from the judge's
   published limits). Above them, `--part N/M` emits parts whose output
   carries a manifest (part id, fact-set hash, profile digest); the check
   rejects missing, duplicate or mixed parts (J1-11).
6. `distill --judge-check <profile> <output-file>…` validates header,
   trailer and manifest, then reports per fact: match, mismatch (expected vs
   judge), missing, extra, unsupported, with checked/skipped counts. Failures
   are classified: format error, wrong compiler or option selected,
   contextual field, probe failure, fact mismatch, contradicted assumption (a
   name the profile treats as undefined was found defined). Exit status 0 only
   when nothing failed. `--record <dir>` writes the observation as
   `<name>-<YYYY-MM-DD>-<n>.txt` for a PR to `data/judges/observations/`.

**Meaning of an observation** (J1-1…J1-4, J1-10, J1-12). It is evidence,
scoped to "custom test of that option, that date", and is labelled
*user-reported match*, never *verified*. It never changes the facts of §4.3:
equal stringized expansions do not imply equal definitions (`X` = `Y`, `Y` = 1
versus `X` = 1), presence says nothing about a function-like macro's
definition or a builtin's activity, pasted output is not authenticated, and a
custom test need not equal the grading configuration. A passing check claims
nothing about unlisted names: A4 and A5 remain assumptions. A fact mismatch or
contradicted assumption on a shipped profile blocks the next release until it
is investigated; there is no automatic downgrade.

### 4.3.2 Profile maintenance (drift check)

Added 2026-11-17 (user), after a Codex review of the first draft. Three
separate claims are monitored separately, because success in one says little
about the others: the judge still matches the profile (**evidence**), the
pinned toolchain still reproduces the shipped snapshot (**reproduction**), and
the pinned artifacts are still obtainable (**availability**). None of them
advances `updated`, which stays the date of the last human review (A4).

**No binary mirror** (user, 2026-11-17). Republishing judge compilers is
GPL/LGPL redistribution with full corresponding-source obligations for every
mirrored item (including all Docker layers). Instead acquisition uses durable
upstreams (exact Ubuntu packages through `snapshot.ubuntu.com` at a recorded
timestamp, registries by digest, GNU archives) and records exact locks and
source links. A vanished artifact is an availability issue: shipped snapshots
stay valid (they are committed); the profile is re-snapshotted from a
successor artifact by PR, or documented as no longer regenerable.

**Evidence watch.** `data/judges/watch/<profile>.toml` lists each evidence
source: URL, kind (`deployment`: what the judge runs; `availability`: a package
or release listing, never evidence of adoption), an extractor
(`ci/drift/extractors/`, tested against saved pages including changed, missing,
duplicated and challenge pages) and the expected structured facts (language
ID, compiler family and version, ordered compile arguments with exact macro
text, runtime/library notes), plus the original-language excerpt for review.
Moving deployment URLs are watched; pinned commit URLs stay as historical
evidence. Each fetch is classified: same facts; different facts (candidate
drift); extractor failure (zero or multiple matches, missing fields); fetch
failure (login/challenge page with HTTP 200); evidence unavailable (403,
timeout, rate limit). Only "same facts" counts as a pass. A source unavailable
for four consecutive weekly windows becomes a manual-review issue with a
deadline; it is never silently green.

An observation-only source without an authentic fetched page baseline uses
the `manual_observation` extractor (Baekjoon and SPOJ, 2026-12-26). It performs
no fetch and always returns `evidence unavailable`, entering the same four-window
manual-review path and 14-day deadline. Its excerpt is attributed to the user,
and empty compile arguments mean the command was not observed, not an empty
judge command. No synthetic page fixtures or successful matches are invented.
Replace this sentinel with a page parser only after reviewing authentic source
text and fixtures; a runner's potential HTTP 200 alone cannot establish facts.
Baekjoon reports HTTP 403 to automated clients; its watch never fetches acmicpc.net.

**Availability.** Every pinned artifact is fully downloaded (registry index,
selected child manifest and blobs for images) and its digest verified; Ubuntu
packages through the pinned snapshot URL. Metadata reachability alone is not a
pass. A digest mismatch is an integrity alert.

**Reproduction** (monthly, and on demand). `profiles.yml` regenerates every
profile from a cold start; outputs must be byte-identical to the shipped files.
No normalization is applied (reruns of Kattis, Codeforces and both
Linux runner paths were byte-identical on 2026-11-17, runner paths included).
Expected outputs record native-model facts with the host-independent `native`
marker, so reproduction stays byte-exact without normalization.
Native-model names are already `unknown` in snapshots, so host CPUs do not
enter them; a sweep or host-check failure is a reproduction failure. Any other
difference, a skipped probe, or a missing artifact is a failure, never a pass. Each profile job
uploads a `-regenerated.marker` only after all of its steps succeed; a profile
without its marker is a build failure whatever the workflow result, while other
profiles keep their own byte-comparison result.

**Schedule.** Evidence, availability and L1c library data (§4.3.3) weekly;
reproduction monthly; all by
`workflow_dispatch` too. Fetch, download and build jobs have read-only
permissions and treat fetched text and binaries as untrusted data (never
interpolated into shell or scripts). A separate reporting job alone has
`issues: write`.

**Reporting.** One issue per profile and claim (`drift: <profile>:
evidence|availability|reproduction|library`), plus one aggregated issue when a shared
upstream (Homebrew, GitHub, Docker Hub) fails for several profiles. The issue
body carries a machine-readable state block (consecutive failures per source,
last success), so history survives ephemeral runners. Comments only on state
transitions. Availability issues close automatically after a verified
recovery; evidence, reproduction and library issues stay open until a human closes
them. A cancelled, skipped or partial run changes no state. Runs are serialized
(`concurrency`).

**Heartbeat.** GitHub disables schedules in public repositories after 60 days
without activity, so the run cannot vouch for itself. The user-side signal is
independent of CI: `distill --judge X` prints a stderr note when the profile's
`updated` is older than 180 days, suggesting `--judge-check` (§4.3.1). It does
not change any fact or exit code.

### 4.3.3 Library feature-test macro facts (L1c)

Approved 2026-11-18 after two adversarial reviews; see
[`reviews/2026-11-18-library-feature-macros.md`](reviews/2026-11-18-library-feature-macros.md).
Part A supplies CI producers, comparisons and diagnostic tooling; part B
embeds the reviewed baseline and implements resolver header transitions.
Extended to **library header integer macros**; A9 widened by user decision on
2026-11-23 to cover the approved standard object-like integer macros.
This is an extension of the approved L1c design, with the same include transition,
default-configuration Boolean, agreement, union rule, invalidation and A9 provenance.
The embedded universe is `__cpp_lib_*` plus names in
`data/names/standard-macros.txt` that at least one captured header actually defines
as an integer. Usable definitions must expand through complete
object-like identifier chains to a single integer literal. Other replacements
have presence-only metadata; function-like macros also have presence-only metadata. Parenthesized
literals, unary minus, floating literals and expressions are not admitted: the
motivating `FLT_EVAL_METHOD` captures need only bare `0`/`2` literals. These are
header facts, separate from the source-entry compiler snapshot and identity registry.
`--no-assume=library-macro-values` disables all standard-macro header facts,
including absence and preservation across includes: those names become unknown
at a standard include as before this extension. `__cpp_lib_*` facts retain A9.
The report records that the standard-macro assumption is disabled, and its A9
resolution line distinguishes standard-macro use from feature-test-only use.

**Profile data.** For each profile, CI uses the same snapshot compiler and
exact `-x c++ -std=<std> <flags>` argv, including ordered macro operations.
For every C/C++ standard-list header, `bits/stdc++.h`, `ext/rope` and every
installed file below `ext/pb_ds/`, a fresh TU contains only `#include <H>`.
Its `-dM -E` output supplies the selected object-like names and values. A missing header,
a preprocessing failure and a successful header defining no selected macros
are distinct states; failed output never proves absence. Internal object-like
aliases (GCC 14+ `__glibcxx_*`) are expanded through the dump to their integer
values. Snapshots retain only integer values, plus `noninteger` and
`function_like` presence lists; neither list can prove absence or a value.
Preprocessing precedes auditing so non-feature standard names never observed as
integers need no detailed value audit. Their per-root `noninteger` lists retain
possible writes, including function-only names. If another build supplies an
integer candidate, these unaudited writes block absence and major independence;
all native inputs conservatively block reproduced absence for such names.
Dependencies on omitted names remain unrecognised. Selected names still retain
every write, including unsupported replacements and undefs, and every existing
pair, reset, taint, configuration and native-input rule applies.

`ci/profiles/snapshot.py` additionally produces `<profile>-library.json` beside
the existing outputs. `ci/extensions/scan.py` produces analogous build reports
using the same reachable-header closure as A1/A2. This includes GCC 13 through
its Ubuntu and WinLibs profile builds, GCC 14–16, current MinGW, and the older
AlmaLinux build; macOS libc-only rows are explicitly excluded. Compatibility
scans select a supported ISO dialect by GCC major; profile scans always retain
the profile's exact dialect and flags. Adding a profile or eligible compatibility
matrix row automatically adds a required input to the merger.

**A12 member inventory.** Generators 4 and 5 additionally raw-tokenize the complete
reachable-header set already computed for each eligible build, including libc,
inactive branches and macro definitions. Comments, character/string literals and
pp-numbers contribute no identifier names; line splices and universal character
names are decoded. The compact schema-2 file stores one sorted global
`member_names` union, plus each build's name count/digest, reached-header count
and `token_pasting` boolean. Full evidence retains per-build sorted names and
the header keys containing `##` or `%:%:`. Pasting is report-only, since the
worker already inventories actual expansions. The binary embeds the union and
reports its build count and generator; this is independent of resolver fact
selection and applies even for builds without reproduced profile snapshots.
Old generator-3/4 baselines remain accepted; generator 3 has worker-only member provenance.
Until CI data is imported, the old feature-only baseline supplies no new standard
macro values, so `FLT_EVAL_METHOD` after `<cfloat>` stays unknown.
Regenerate using `library.yml` (manual dispatch, no inputs; it calls profiles
with `profiles: all` and the complete eligible extension matrix), review
`library-generated`, and import its `library.json` byte for byte as documented
in `ci/library/README.md`.

**Configuration audit.** Analyse actual installed headers, not `version.def`
alone: lexical `#if`/`#ifdef`/`#ifndef` stacks, including nested inactive
branches and previous `#elif` tests controlling `#else`. This handles GCC 13's
distributed definitions and GCC 14+'s generated `bits/version.h`. For root H
(a fresh TU containing only `#include <H>`), each literal
(H, name, value) pair is config-independent only when every controlling
dependency is compiler-predefined (including `__cplusplus`/`__STRICT_ANSI__`),
verified include-guard/own-`#ifndef` plumbing, verified internal feature
requests, an explicit reviewed library-macro candidate, or the reviewed trusted
inputs below (user-approved 2026-11-19). Request and internal
value macros are followed through all writes reachable from H and their
conditions; a prefix alone grants no exemption. Undefined request alternatives
are known false only when installed writes establish their internal request
role. Include-edge conditions on **all** paths from H to the definition's file
propagate transitively, including conditional alternatives and cycles, and are
recorded for every write; this all-path union alone decides absence, identity,
`default` classifications, `<reset-undef>` and taint. A **positive literal
pair** whose union is not empty may additionally be independent on a **form A
witness** in that build (user, 2026-12-04, "Narrow GCC 13 rule", after a Codex
soundness review; see
[`reviews/2026-12-04-library-config-dependence.md`](reviews/2026-12-04-library-config-dependence.md),
"Revision after Codex review"). It needs an untainted root; an include chain
from H to the target file F whose every edge is provably taken (each level a
verified wrapper guard of its file or true under this build's compiler
predefine values; fixed-false and unknown edges do not count, and any
unproven operand, call, character or unsigned literal, `?:` or overflow makes
the whole test unknown, with no short-circuit rescue), reading only
stable compiler inputs and macros completed lexically earlier in the same file;
every reachable write of the name in F's content, as object-like integer
literals with no reachable undef or unsupported write (and in the whole build
file set every write of the name is that same literal, with no undef or
macro-stack pragma, and the simulation also holds when another header defined
it first), with conditions that
read only stable compiler inputs and settled macros and select one value
(conditional groups simulated once each, in execution order). A
settled support macro has, in the **whole** build file set, only literal
writes in one file content with compiler-input conditions and no undef or
macro-stack pragma, and its writer is completed before the read by a taken
include whose target cannot reach the reading file. Files are identified by
content. `_GLIBCXX_HOSTED` may be read under the same timing proof and may
alias one compiler predefine; it remains the trusted input below. The pair's
requirements become the trusted inputs the witness used (so trust revocation
still applies); the union is kept as `union_requirements` and the witness is
recorded. Request-gated writes (`__glibcxx_want_*`, GCC 14+) get no witness.
Macro-stack pragmas are scanned over the whole build after line splicing:
direct `#pragma push_macro/pop_macro("N")` and literal `_Pragma` forms put N
out of reach of any witness; stringizing wrappers `_Pragma(#param)` are
bounded; any other `_Pragma` operand, or the text push_macro/pop_macro
anywhere else, disables every witness of that build (`witness_disabled`).
A9 gains one sentence for this rule: Library headers do not construct macro-stack pragmas (push_macro/pop_macro) by token pasting; the audit bounds every other form textually (user decision 2026-12-04). Otherwise A9 is unchanged. Paths
from other roots cannot contribute. Classification is per root and literal
value; it is never a library-wide property of a name. Compiler-looking names
written in H's closure or overridden by command/startup definitions lose
compiler-input status. Trusted compiler definitions are retained so changes to
their replacements are detectable too.

A standard macro's value alias may terminate at an actual compiler predefine
from this capture's exact argv. Its recorded object-like identifier chain must
end in an integer literal; missing, locally written, overridden or native-volatile
links fail closed. Unusable alias chains still retain their transitive identifier
dependencies so reproduced snapshots cannot hide native inputs behind them. No worker or default-argv value is substituted. Compiler-origin
undef/redefine sequences retain the final compiler definition; command/startup
writes still revoke compiler-input status.

GCC `float.h` explicitly undefs `FLT_EVAL_METHOD` before its definitions, and
`cfloat` adds a fallback definition in another file. For a standard-list macro
only, the established sole-writer initial-undef rule licenses **observed positive
literal pairs**. When there are additional writer files, a reset prefix may
also be ignored when subsequent definitions in that same file cover every reset
path. The additional proof resolves complementary lexical branch atoms; it
does not evaluate configuration expressions. Other writer files are audited
separately. Every remaining definition and condition must still pass the audit.
All raw writes and per-root `reset_prefixes` remain in evidence. A later undef,
an uncovered reset path or unsupported replacement still invalidates the pairs.
This rule does not prove absence/identity for a header that resets the name.

Standard integer agreement additionally partitions each major's captures by
compatible target triple, dialect and ordered non-harmless argv. All captures
in that partition must independently justify the value; every capture of the
major must still observe the same value/presence with an available header. Thus a native
MinGW Timus capture cannot block or license a CSES Linux `-O2` value. Native
compiler inputs remain untrusted, including both evaluation-method predefines.
Scoped refinement adds positive values only; absence/identity proofs retain the
existing major-wide rules, including omitted-write blockers.
The compact baseline retains these optional `standard_scopes`, their root
classifications/agreements and each build's `standard_scope`. Feature macros
continue to use the complete major matrix. At embedding, a scoped row combines
its standard values with the existing major feature agreement; identical rows
fall back to the major row. The selector checks target, dialect and exact ordered
non-harmless flags before selecting a scope. Each build's `standard_inputs`
also records compiler definitions and source-entry absences needed by approved
standard facts. The selector compares these with the profile's raw snapshot
compiler facts (including provenance), without promoting them to general
source-entry facts. Default-library invalidation still protects against later
reserved-name or standard-macro writes. Old baselines without these fields keep
their existing major agreement and selection behavior.

The embedded candidate allowlist in `ci/library/audit.py` is exactly
`_GLIBCXX_FLOAT_IS_IEEE_BINARY32` and `_GLIBCXX_DOUBLE_IS_IEEE_BINARY64`.
Neither is assumed pure: every scanned definition/undefinition, replacement
and controlling condition must pass the compiler-only dependency audit before
it is admitted. Their installed definitions and conditions remain in the
review artifact. Build switches (`_GLIBCXX_USE_CXX11_ABI`, `_GLIBCXX_HAS_GTHREADS`,
`_GLIBCXX_USE_*`, `_GLIBCXX_HAVE_*`, threads, locale, etc.) and unrecognised
dependencies fail closed, except for the narrowly justified inputs below.
Native-model names are excluded from trusted compiler inputs under native flags. Unsupported
replacement forms and unresolved computed includes also fail closed; they
may reduce coverage and are visible in reports. Whole-file guards and nested
`#ifndef X` / `#define X` wrappers carry textual evidence; the wrapper define
is `#define X`, `#define X 1` or `#define X` followed by any blanks and `1`
(libstdc++ spells four guards with a tab). All installed writes must have the matching guard role and
identical file contents (aliases are allowed); conflicting writes,
undefinitions and command/startup overrides revoke guard trust. Only the
wrapper's actual negative test is exempted, never arbitrary positive/value
tests of the same name. This also handles C wrappers such as
`_GLIBCXX_STDLIB_H`, whose guard is inside an outer conditional, and whole-file
`_GLIBCXX_CMATH` guards surrounding `#include_next`. For a negative guard test
before entering another file, the audit proves that no guard writer is
reachable from H without that include edge. The guard is then unset on first
traversal in the fresh TU. Possible earlier/sibling inclusion defeats that
proof and remains untrusted. There is no unconditional promotion of library
configuration macros.

Unparseable files remain in the full audit with their reasons. A malformed file,
computed include or unsupported absolute include reachable from H taints every
feature/absence result for H; unreachable failures do not affect it. Recoverable
literal includes in a malformed file still contribute reachability. Literal
include operands and `__has_include`/`__has_include_next` arguments are never
macro-name tokens. The audit additionally trusts:

- The source-entry absence of `__STDC_VERSION__` in C++ mode and the user opt-in
  `__STDC_WANT_IEC_60559_TYPES_EXT__`, needed by GCC 13 `float.h`. These two names
  must actually be absent from the captured entry definitions, have no
  command/startup override, and have no write anywhere in H's closure. The
  default-library Boolean forbids intervening user writes. This finite rule
  licenses no other library build switch; `source_entry_absences` records it.

- Independent `__cpp_lib_*` and `__glibcxx_*` condition macros justified for
  the same root. SCC expansion follows conditions and request/value aliases;
  a grounding queue requires reachable writers and all lexical/value
  prerequisites, including include-edge conditions. Unanchored cycles and
  unsupported writes remain dependent.
- `_GLIBCXX_HOSTED` when every scanned build of the GCC major records value 1.
  A missing or non-hosted observation revokes trust for the entire major.
- Literal `__has_include` and `__has_include_next` queries when every build of
  the major agrees on presence or absence. Reproduced profiles use their own
  build's query set. Query keys preserve quote lookup and `include_next`
  position with source-relative identities. Missing/disagreeing evidence and
  computed operands remain untrusted.

`audit.trusted_inputs` and per-root `trusted_inputs` record the rules. Captures
retain hosted values, context-sensitive header-query observations and unfiltered
SCC requirements. The merger reapplies matrix-approved trust to those requirements
without rerunning the audit, retaining effective rules and build sets in full
evidence. Per-header preprocessing status remains independent.

Capture retains search-index/include-spelling keys, including symlink aliases.
Literal edges follow compiler search order, quoted-include directory and
`include_next` search position. Reading and include parsing are shared by
resolved file; condition identifiers are cached. Per-root inbound conditions
and integer alias values propagate with a changed-node queue. Request/value
dependencies are expanded by strongly connected component, with the grounding
proof above admitting independently justified library-macro conditions and
leaving unanchored cycles unrecognised. Tests check per-root propagation against
a small-graph oracle, request cycles exhaustively, compiler-call/header-snapshot behavior, and compact
round trips. Each capture logs discovery, audit, preprocessing, writing and
total times plus header-key and `-dM` probe counts. Each available requested
header is preprocessed once.

`ci/library/merge.py` requires reports from the complete profiles and extensions
matrices and never unions old facts into fresh results. Schema 2/generator 5
separates the compact baseline `data/library/library.json` from the uploaded
`library-evidence.json`. The latter retains complete captured build reports,
including candidate definitions, conditions, include paths, compiler inputs and
per-root/per-value classifications. The baseline retains build metadata,
per-header snapshots/status (with optional `function_like` presence-only names
that are excluded from object-value facts), per-major/root classification (`independent`,
permitted `values`, sorted dependency names) and per-header agreement
(`defined`, `absent`, `unknown` with short reasons). A function-like definition
of a name that is object-like in another capture is unknown, never evidence of
absence, for both major agreement and reproduced snapshots. Each compact build also
retains a full `evidence_sha256`: SHA-256 of its entire report encoded as ASCII
JSON with sorted keys, separators `(',', ':')` and no trailing newline. Any
evidence change therefore fails comparison even when facts do not change.
Captures store identical per-name/per-value audit records once in an optional
`audit.root_records` array; root macro maps reference capture-local integer
indexes. These indexes are not content addresses: the merger reapplies matrix
trust to their retained requirements. Old expanded generator-5 reports remain
readable with byte-identical baseline output. Raw captures and merged evidence
use compact JSON; the reviewed baseline keeps its one-record-per-line format.

The merger streams input JSON into a temporary SQLite store beside its output,
decoding one root at a time, rather than loading the entire matrix. Matrix trust
is persisted before classification. Evidence hashes and output stream canonical
stored root bytes without decoding them again. Exact encoded-size calculations
and set differences choose the same delta bases and ties without serializing
every candidate. CI logs loading and merge phases. The benchmark-only
`--allow-subset` option cannot be combined with `--check`; ordinary runs still
require the complete matrix. Temporary storage is removed on normal/error exit.

Sorted content-address tables share repeated snapshots, classification maps,
common dependency sets and agreement records. References use 16 hexadecimal
digest digits with collision detection; name maps may use deterministic,
acyclic base-plus-delta records. One table entry occupies one JSON line. The
format and expansion helpers are documented in `ci/library/README.md`; compact
records are reviewable without duplicating library-wide evidence for every
header/build. An approximate profile may use a positive (H, name, value) only
if that literal pair is independent for H in every participating build and all
snapshots agree. Features use the entire major; standard names use the compatible
target/dialect/ordered-argv partition and checked snapshot inputs described above.
Absence requires all possible
definitions reachable from H to be independent; a complete untainted closure
with no definition also proves absence. Unknown, dependent, unavailable or
disagreeing entries remain explicit. A reproduced profile uses its own snapshot,
including build-dependent facts, subject to the native model's uncertainty.

Part B generates a compact, interned table at CMake configuration time and
rejects missing/malformed baseline data. It embeds per-major/scoped agreement and
per-reproduced-profile snapshots for standard-list headers, rather than full
JSON. Reproduced lookup checks the profile's recorded build/command identity;
native-dependent entries remain unknown. Local satisfaction reruns use audited
agreement, since compiler observations alone do not reproduce a named judge's
library build. Reports include generator/schema, the baseline SHA-256 and the
selected profile build, GCC major or standard scope when a resolved decision uses a fact.
Major agreement (including satisfaction reruns) requires a dialect scanned for
that major and one scanned build of that major and dialect containing every
profile/configuration flag outside the explicit harmless
warning/debug/diagnostic/constexpr-limit/pipe allowlist. Flag order does not matter,
and extra build flags are allowed; optimization flags require a scanned match
because they change predefines. This is the legacy generator-3/4 feature-only
coverage rule. Generator 5 requires a compatible captured target triple and
equality of the **ordered** flag sequences
after removing only the harmless allowlist, including the absence of extra
scanned-build flags. Thus an unflagged profile cannot borrow `-m32` or
`-mfpmath=387` values, and a flagged profile cannot borrow a default capture.
Reproduced snapshots still require their complete exact argv and build identity.

Local satisfaction retains the legacy coverage rule specifically for
`__cpp_lib_*` when strict generator-5 selection fails. These values already
require config independence and agreement across every target/argv of the
major. Rejecting them solely because the local target has no exact capture
would demote otherwise valid feature decisions (including Codeforces
`__cpp_lib_to_chars`). Standard integer names retain strict target/ordered-flag
selection; the feature fallback cannot supply their values or absences.

The embedder enforces a 1,200,000-byte generated-source budget. The complete
14-build generator-5 input matrix measured on 2026-11-22 produces a 74,900,608-byte
baseline and 1,654,630 source bytes before integer-only standard-name selection.
Selection retains 503 names (248 feature-test, 255 standard), including
`FLT_EVAL_METHOD`, and reduces the source to 916,768 bytes, leaving about 9%
headroom. The unchanged generator-4 committed baseline emits 588,498 bytes.
These measurements do not import or approve a new production baseline.

The form A witness baseline imported on 2026-12-05 (library run 47419376856)
embeds to 1,074,038 bytes, so the budget was raised from 1,000,000 to
1,200,000 bytes (about 12% headroom).

**Default library configuration.** Track a separate, monotone Boolean at every
point. It holds iff on every path to that point there has been no user
`#define`/`#undef` of any reserved or standard-macro-list name, macro-stack `push_macro`/`pop_macro`
pragma, system include outside the standard-header list, or `#pragma GCC
target`, `optimize`, `push_options`, `pop_options`. Macro-stack pragmas
continue to disable resolution. At entry, extra user-command reserved or standard-macro-list `-D`/`-U`,
`-include` or `-imacros` beyond the profile's own flags lose the Boolean;
profiles whose own flags have `-include` or `-imacros` get no library facts.
The existing command model rejects these include options; this rule supplies
no new permission to accept them. Joins take logical AND independently of
macro-value joins; losing the Boolean on a path cannot be repaired by a later
matching definition, undefinition or header include. Reserved/standard-list user
writes also revoke already captured header facts immediately: writing a compiler
macro after H can change a header macro that aliases it. Dead paths have no effect.

**Include transition (part B).** A standard-list spelling must resolve to an
actual file inside the compiler's own system include directories. A user file
shadowing `<charconv>` never qualifies, even when marked `-isystem`. While
default library configuration holds, and usable data exists for H:

- Each usable positive fact in the widened universe in snap(H) becomes defined with its
  value. A name proven not to be defined by H keeps its previous state.
- Each unusable, disagreeing or conflicting name becomes unknown. Values
  accumulated from previous headers must agree: different snapshot values for
  the same name make it unknown; a later equal include cannot erase a conflict.
- All other reserved names follow today's invalidation and identity rules.

Otherwise all names in the widened universe become unknown at the include.
GCC option pragmas also invalidate these header facts immediately. These
facts are header transitions, never initial facts or identity exemptions.
A9 asserts the union rule for sequences of qualifying includes; report it when
relied on, alongside the provenance of the snapshots and classification.

**CI and drift.** `library.yml` runs on relevant PR changes and by dispatch,
calls both producer workflows, regenerates the combined data and compares it
byte for byte with the committed baseline. Missing baseline/input, new/removed
name, changed value, condition, dependency, classification or agreement fails
with a unified diff. It uploads both `library-generated/library.json` and
`library-generated/library-evidence.json` even on a comparison failure. Review
both files, then import only the compact `library.json` byte for byte in a
follow-up commit; no baseline is fabricated locally. The weekly drift workflow
runs the full check as the separate `library` claim, with the existing complete
result protocol and per-profile stateful issues. Evidence/availability remain
weekly and source-entry cold reproduction remains monthly. Neither workflow
commits data or advances a profile's human review date.

**Live judge diagnostic.** The `ci/library/probe.py` companion to §4.3.1's
judge probe emits a self-contained TU for a selected standard-list header,
printing the known `__cpp_lib_*` universe's values/absence after that header.
Submit each header as a separate TU to avoid contamination by prior includes.
It adds no diagnostic library includes. `--check` reports missing/extra records,
changed values and header availability differences against that build's
snapshot. Unknown new macro spellings cannot be discovered by a submitted C++
program; CI's complete dump discovers them. A preprocessing-error snapshot has
no successful expectation. This diagnostic uses its own `DLIB` protocol and
does not change the existing DPROBE v1 manifest or shipped expected output.
Like `--judge-check`, live observations never promote facts; part B may expose
this companion through the CLI without changing that restriction.

### 4.4 Inliner (text level)

Textual substitution, not preprocessing:

- Each `#include` naming a user header is replaced by the header's text, in
  place, recursively, also inside conditional blocks. Lookup follows the
  compiler's rules separately for `"…"` (including file's directory,
  `-iquote`, `-I`, system) and `<…>` (`-I`, system). A header found in a user
  path is a user header; one found in a system path stays an `#include`; an
  angle include not found locally (e.g. `<windows.h>` on Linux) stays; a
  quoted one not found locally is rejected (§1.2). A quoted include that
  resolves to a system header is rewritten to `<…>`.
- Everything else stays where it is. No hoisting, no deduplication here.
- `#pragma once` is converted to a guard only as the first directive of a
  file, outside any conditional: `DISTILL_ONCE_<hash of file identity>`
  (device + inode, or volume + file index on Windows), checked against all
  identifiers in the input. Any other `#pragma once` is rejected.
  Generated guard directives have no original D2 location. Their presumed
  coordinates use the guarded original file, followed by a marker restoring
  its first source line; no marker may name an internal raw/flat/pruned file.
  Raw retains the complete guard. When resolution proves its condition true,
  flat removes the `#ifndef`/`#endif` and keeps the harmless `#define` so later
  inclusions still resolve as dead. Pruned may remove an unobserved generated define under A14 (§4.8).
- **Recursive inclusion** (a header reached again while on the include stack)
  is dropped only if the header's whole content is one guard `G`, `#define G`
  textually precedes the recursive include, no `#undef G` appears in user
  text, user code contains no `push_macro`/`pop_macro`/`_Pragma`, `G` is a
  non-reserved name that A2 protects, and between them there is no system
  include outside the standard-header list. Otherwise rejected (R4-F).
  Repeated non-recursive inclusions are inlined again, except that a
  `#pragma once` file can be elided when its generated guard is guaranteed
  defined under A1–A3 and the same name and macro-stack protections. These
  facts use file identity, intersect at conditional joins (including the
  implicit untaken alternative without `#else`), and are invalidated by
  existing system headers outside the standard-header list. Missing angle
  headers cannot change macros in a compiling translation unit. A possibly
  skipped generated guard cannot export new nested include facts. This
  avoids expanding once include DAGs into exponential output trees before
  the resolver can remove dead copies.
  Opaque headers can nevertheless invalidate these facts repeatedly,
  including when their includes appear in conditionals that the text inliner
  does not evaluate (atl includes MinGW's found `<intrin.h>` under
  `_MSC_VER`). Invalidation therefore only stops elision. A second fact set
  records that on every path a generated wrapper for the file was already
  processed, so its guard `G` was defined at some point. It follows the same
  joins, macro-stack and name protections, and a possibly skipped body (a
  repeated copy) does not export new facts. Found non-standard system headers
  do not clear it: once `G` has been defined, only such a header could
  undefine it, because user text never spells generated names and A2 covers
  the standard headers. A site with this fact and without the elision fact
  becomes `#ifndef G`, `#error` (generated guard undefined after a
  non-standard system header), `#endif`.
  As a last bound, repeated copies (a once file's second and later copies)
  may total at most 16 MiB (`InlineOptions::maxRepeatedOnceBytes`, counted
  at the outermost repeated copy). After that, a repeated site without either
  fact gets the same stub with an expansion-limit diagnostic. First copies are
  always emitted. The 64 MiB output limit still applies.
  **Soundness:** both stubs rely on the same argument, which needs no fact.
  If `G` is defined at the site, the original generated wrapper would skip
  its entire body, so the stub has the same effect. If `G` is undefined, the
  stub fails compilation; it never silently drops a body that would execute.
  After a stub, `G` is defined on every path that still compiles, so the
  elision fact holds again. The facts above only decide where a stub goes, so
  that it is not reached with `G` undefined. With the wrapper fact that takes
  a found non-standard header that undefines or predefines a distill-generated
  name. The original `#pragma once` file would not be read again either way.
  The mandatory raw preprocessing/build checks reject such input before any
  artifact is written. Checks on unknown paths remain in raw/flat unless the
  resolver proves them dead, so different judge-side macro effects also
  produce an explicit compilation error. Neither stub adds a trust assumption
  or uses A14; the elisions they enable record A1–A3 as before.
  Supported-input bounds: a required copy reached after the 16 MiB budget is
  exhausted is rejected, even if the original program compiles. The same
  holds where a non-standard system header changes a generated guard.
  The budget replaces a per-file limit of 16 copies (2026-12-28), which counted
  copies in branches that GCC skips. atl's first 18 copies of `assert.hpp` on
  MinGW were of that kind, so the first reached site became a failing `#error`.
  Guard checks, markers and ordinary unguarded includes still count against
  the output limit.
- **Line numbers are always preserved** (R4-G): `#line` markers are emitted
  wherever a step changes line numbering (start and end of every splice,
  every resolved directive, every deletion), and the renderer (§4.8)
  maintains them to the final bytes. Every line of the output has the logical
  line it had in its original file, so `__LINE__`, `__builtin_LINE` and
  default arguments that capture the call site behave as before. Cost: one
  `#line` per change point. A marker is spelled `#line N` without the file
  name ([cpp.line] keeps the presumed name) exactly when the previous
  generated marker in textual order names the same file and no directive
  other than `#define`, `#undef` or `#pragma` lies between them; otherwise,
  and always for the first marker, it is `#line N "file"`. Both then lie in
  the same conditional group, so every preprocessing path has that presumed
  name; a marker after a kept `#if`/`#elif`/`#else`/`#endif` or a system
  `#include` always names its file. Each stage re-spells every marker it
  writes, and every reader of generated markers applies the same rule
  (`PresumedFile`), rejecting a short marker without a marker in its segment
  ([reviews/2026-11-18-short-line-markers.md](reviews/2026-11-18-short-line-markers.md)).
- **Opt-in exception** (`--no-line-markers`, user, 2026-11-18): markers
  only change presumed positions of user text, so they are unobservable in a
  program that never reads them. Only the pruning parse (§4.7) can show that,
  so the option applies only to a written `pruned` artifact (else
  `line markers kept: no parse` or `no checked pruned artifact`). The worker
  records every *position use* with a user expansion location: expansions of
  `__LINE__`, `__FILE__`, `__FILE_NAME__`, `__BASE_FILE__`,
  `__INCLUDE_LEVEL__` (also nested and in conditions); final tokens
  `__builtin_LINE`/`FILE`/`FILE_NAME`/`COLUMN`/`source_location`,
  `__PRETTY_FUNCTION__` and MS signature names, `__builtin_dump_struct`;
  call-site default arguments or default member initializers containing a
  source-location builtin (including from system headers:
  `std::source_location::current()`); values, declarations and types of
  `std::source_location`, `std::basic_stacktrace`, `std::stacktrace_entry`,
  `std::contracts::contract_violation`, and uses of `std::meta` or
  `std::contracts`; system macros with a non-standard name invoked from user
  code (their judge definition is unconstrained). A `-Werror…` option or a
  user `#pragma GCC|clang diagnostic error` also keeps them (line-dependent
  warnings would decide compilation). Any one keeps the markers and is
  reported (`line markers kept: __LINE__ expanded at atl/x.hpp:12`). So does
  any function-name expression (`__func__` included), source-location
  builtin, unique-stable-name expression or naming builtin call *anywhere*
  in the parsed translation unit, system or user, template pattern or
  instantiation, or in a default argument evaluated at a call (one
  fail-closed whole-TU visitor; Clang prints `(lambda at file:line)` in
  function names); this loses omission when libstdc++ assertion paths
  (`_GLIBCXX_ASSERTIONS`) are parsed.
  Otherwise the checked `pruned` bytes minus exactly their generated marker
  lines are checked again (§4.8) and written. This is not "markers on
  demand" (§8): a program that can observe positions always keeps them
  ([reviews/2026-11-18-no-line-markers.md](reviews/2026-11-18-no-line-markers.md)).

Within the supported expansion bound, `raw.cpp` behaves under any judge's
preprocessor like the original files would with the user headers present.
Overflow sites retain a diagnostic on paths that would need the omitted body.

### 4.5 `#if` resolution

Removes branches of `raw.cpp` that are dead on the judge, given the facts and
A1–A3. Result: `flat.cpp`. Disabled by `__COUNTER__`, macro-stack pragmas,
`_Pragma` and unmodelled options (§1.2).

**State.** At each program point every macro is *undefined*, *defined with a
known definition* (object- or function-like, full replacement list),
*defined, definition unknown*, or *unknown*.

**Initial state** (R3-1, R3-3, R4-E). These are the *external
requirements* of a resolution (§4.6):

- the dialect (`__cplusplus`), the target's preprocessor arithmetic and
  character signedness;
- with a profile: the facts of §4.3 (reproduced build or approximate), except
  as below;
- without a profile: every reserved name *unknown*;
- a non-reserved name that the user's code `#define`s anywhere: *undefined*
  until its first definition on the path (A3). A profile that predefines or
  `defines` such a name is a conflict with A3: resolution is disabled with an
  error naming it;
- any other non-reserved name: *undefined* with a profile (A5), *unknown*
  otherwise.

L1c header facts (§4.3.3) are never initial macro facts. Its separate default
library Boolean starts from the command restrictions there.

States reached later from `#define`/`#undef` in the source are *derived*;
they are not compared with any compiler probe (R4-C).

So include guards and library switches the user defines resolve with or
without a profile; `#ifdef LOCAL` (tested, never defined) resolves only with a
profile.

**Transitions:**

The L1c default-library Boolean and feature-macro exception are specified in
§4.3.3 (implemented in part B). The other transitions below remain
unchanged.

- `#define`/`#undef` in an active region set the state.
- An include of a header on the **standard-header list** (C and C++ standard
  headers, `<bits/stdc++.h>`, `<ext/pb_ds/…>`, `<ext/rope>`): every name in
  the *may-define set* becomes *unknown*; user macros and compiler-predefined
  macros keep their state (A2 (a), R4-A). Also (user, 2026-11-18), known
  external facts for covered compiler/target identity names keep their state,
  including known-undefined facts from reproduced-profile absence (A4) or
  the conditional approximate allow-list (§4.3), or explicit profile `-U`.
  The identity registry supplies no initial facts:
  approximate-profile unknowns and no-profile unknowns stay unknown. A source
  definition or undefinition of an identity name loses this protection,
  including the positive compiler-predefine exemption, even after an
  equal-valued join with an external fact. Earlier header/pragma invalidation
  is never undone. The may-define set = every
  reserved name without one of these external exemptions ∪ the macro names the C and
  C++ standards specify (one embedded list, the same one A1 refers to) ∪ the
  extension list for the library (with a profile, its `library`; without, the
  union of all lists). An include never makes a macro *defined*, only
  *unknown* (R3-1), except for the L1c transition in §4.3.3.
- An include of any other system header: every macro becomes *unknown*,
  including user macros (R3-2).
- `#pragma GCC target`, `optimize`, `push_options`, `pop_options`: feature
  macros (`__AVX2__`, `__OPTIMIZE__`, …) become *unknown*.
- **Unknown condition** (below): the block is kept with all its branches and
  directives. Each alternative (`#if`, each `#elif`, `#else`) is walked from
  the block's entry state, never from a preceding alternative's end state; a
  block without `#else` has an implicit empty alternative. Afterwards each
  macro's state is the join over all alternatives' end states, equal states
  staying known (R4-D). An `#elif` after an unknown condition is itself
  unknown. The block keeps every original directive and span; conditions
  nested inside its alternatives are still resolved, and `#line` markers are
  added where those removals need them (D2d).

**Extension lists** (A1) are data files in the repo, one per library
(`glibc`, `libstdc++`, `mingw-w64`, `macos-libc`), generated by a script that
collects non-reserved `#define` names from those libraries' headers across the
versions in the compatibility matrix, and reviewed by PR. They overapproximate:
a name in the list only costs a resolution.

**Identity registry** (A2(a), user, 2026-11-18) is a separate sorted embedded
table of reserved names and covered libraries. Unlike A1's overapproximation,
an incorrect entry can remove live code; entries need a header audit. The
extension CI scans the same reachable headers for identity `#define`s and `#undef`s,
including inactive branches, writes per-library reports, and fails both scanning
and merging if a covered name is written. Excluded names are reported too.
Computed include operands and unscanned versions remain limitations. This does
not permit arbitrary compiler-looking or library-feature macros to survive.

Satisfaction reruns use the observed configuration's supported target-family
library policy (Linux: glibc/libstdc++; MinGW/Cygwin: MinGW-w64/libstdc++;
Darwin: macOS libc), with the conservative intersection for other targets.
This is the supported-library assumption, not discovery of custom sysroots.
An empty-source probe and a resolver rerun do not independently test A2.
Actual raw/flat preprocessing comparison (§4.6) rejects a header violation that
changes user tokens or their locations in a checking configuration; an
unavailable judge still relies on A2. Local command `-D`/`-U` keep their existing
baseline/raw scope and do not become judge identity facts.

**Evaluating a condition** (R3 "expansion model"):

1. Compute the macro closure of the condition: identifiers in the condition,
   plus identifiers in the replacement lists of every *known* macro reached,
   transitively, including function-like macro bodies.
2. If the closure contains a macro whose state is *unknown*, or
   *defined, definition unknown* outside a `defined(…)` operand, or any
   replacement list in the closure uses `##` (pasting can create names outside
   the closure), or `__has_include`, `__has_builtin`, `__has_attribute`,
   `__has_cpp_attribute`, `__has_feature` appears: the condition is
   **unknown**.
3. Otherwise the value is computed by Clang's own preprocessor on a
   synthetic input in an **isolated environment** (R4-D): `-undef` and no
   predefined macros of Clang's own, the target triple's integer widths and
   character signedness (from the external requirements; unknown if they
   aren't known), then exactly the known definitions of the closure, then the
   `#if` with its condition. Names known *undefined* are absent; a name
   *defined, definition unknown* that appears only as a `defined` operand is
   given a placeholder definition; parameters of function-like macros are
   bound names, not dependencies; replacement lists of names used only under
   `defined` are not expanded. A preprocessor error makes the condition
   unknown.

Missing external requirements (D2d): without a known integer layout (no
profile), a condition resolves only if its whole closure stays in the
target-independent Boolean subset (identifiers, `defined`, `0`, `1`,
parentheses, `!`, `&&`, `||`); any other arithmetic, character literal or
alternative token is unknown. Without a known dialect, literals and
dialect-dependent tokens are unknown too. The compile command's dialect fixes
`__cplusplus` even without a profile. When no complete native dependency
model exists for the compiler version, the feature-macro pragmas above make
every reserved name unknown. The A3 conflict check uses the profile's
effective snapshot and command definedness even where an approximate profile
withholds the value from the resolver.

This makes the resolver's own logic small: the closure walk and the state
machine. Expansion, rescanning, variadics and arithmetic are Clang's.

**Known condition:** the dead branches and the `#if`/`#elif`/`#else`/`#endif`
lines are removed; the live branch stays. Include guards are ordinary
conditions: the first inclusion resolves true, later inclusions resolve false
and disappear, which is the only deduplication.

The report counts conditions resolved and kept per reason, so the effect on
the user's library is measured.

### 4.6 Validation configurations

A **configuration** is an object: compiler (path, family, version, triple),
dialect, ordered macro operations, include paths, options, recorded as the
exact argument vector, including any profile option it dropped or replaced
(P2-6). A configuration **satisfies** a resolution if rerunning the resolver with
the configuration's own external requirements (its probe in exactly that form:
`-dM -E`, the special-builtin probes, dialect, arithmetic,
character signedness) in place of the judge's makes the same decision for
every condition the resolution decided (R4-C), compared directionally (D2d):
the rerun must reproduce every true/false decision, or show the directive
unreachable in that configuration; unknown and dead entries impose nothing;
the directive inventory and locations must agree. Derived source states are
recomputed by that rerun, not compared. Builds of
`raw.cpp`, `flat.cpp` and the candidate run in a temporary directory without
the user's `-I`/`-iquote` paths, so a missed inline is a build error.

| Artifact | Configuration | Checks |
|---|---|---|
| baseline | local (compile command as given) | builds; runs samples |
| `raw` | local | preprocess check against the original; builds; runs equal the baseline |
| `flat` | the first configuration that satisfies the resolution: a `check` compiler from the profile, else the local compiler with the profile's macro operations replacing local `-D`/`-U` | preprocess check `raw` vs `flat` in that configuration; builds; runs equal the original built in the same configuration |
| `pruned` | same as `flat` | builds; static name invariant (§4.7); rendering invariant (§4.8); runs equal `flat`'s |

The **preprocess check** compares the two files' `-E` output in that
configuration *with* line markers: the sequence of tokens together with each
token's logical line, with file names mapped to the original files'
identities, and directive boundaries (`#pragma` lines) kept (R4-B). It is one
check, not a proof: it catches a resolver or inliner decision that differs
from what that configuration's preprocessor does, including branches that
differ only in their line, and violations of A1–A3 by that configuration's
headers. It can't detect a difference that the configuration doesn't
exhibit.

Both marked and unmarked comparisons use a lightweight mode of the same
scanner: token spellings borrow the input, file names are interned, and line
locations and marker membership use flat vectors. Splices and raw strings
requiring CRLF normalization use the owning parser instead. Both paths retain
the same marker parser, pragma boundary tokens, first-difference diagnostics
and left-before-right error precedence. File mappers still run once per
ordinary physical line, in order, and never for system-header lines.

Verification level of the written artifact: `target` if its configuration
has the judge's preprocessing environment: the profile is a reproduced build,
the configuration's compiler probes identically to the snapshot (macros and
special builtins) under the profile's full `flags`, and the command has no
host-dependent option (a local `-march=native` describes the local host,
P2-6); otherwise `local`. If no configuration satisfies the facts a
`flat` resolution used, each candidate in order is retried with
**demotion** (docs/reviews/2026-11-18-cross-host-demotion.md): the
directives whose true/false decision it contradicts are forced unknown and the
resolver re-runs from raw with the judge's facts, until the candidate
satisfies; a demoted block, including its nested conditionals, stays
verbatim, and each demotion is reported (`flat: demoted <file>:<line>
(#if): local configuration disagrees`). Only if that fails too are `flat`
and `pruned` not candidates and `raw` is written, with the reason in the
report. A build in a non-satisfying
configuration may be run as a diagnostic and is reported as such; it never
certifies anything.

Runtime checks need the binaries to run here; with a cross compiler for
another OS they are skipped and the status says so. A runtime difference
rejects that artifact and the next less transformed one is used; it is
reported as "differs on sample X (distill bug or nondeterministic program)",
never as a proven bug. If `raw` differs from the baseline, nothing is written
(exit 1) and the files are kept for a bug report.

No repair loop in the first version: a failed candidate falls back to `flat`.
One bounded exception (D3g/D3h/D3i/D3j): if a pruned candidate with
discarded-arm replacements, constructor removals, body stubs or guide removals
(§4.7) fails its build, a pruned check or a sample, the same pipeline renders
and fully checks the pruned candidate of a second retention computed without
A16, A18, A19 and D3j (all arms, constructors, bodies and guides kept,
otherwise the same policies) before falling back to `flat`. The ladder is
pruned → pruned without A16, A18, A19 and D3j → `flat`; the second candidate
gets every pruned check of its own and is reported as
`discarded-arms: candidate failed (<check>), retried without A16, A18, A19 and D3j`
(or `constrained-out: …` when constructor removals were present,
`stubbed-bodies: …` when body stubs were present, or `arity-dead-guides: …`
when only guide removals were present).
It is not a repair loop: no information from the failure is used except that
it occurred, and at most one extra candidate is built. `--verify=final`
step-back applies within each candidate's renderings; `--jobs` does not batch
the two candidates.

Clarifications from D2e (implementation, reviewed):

- **No profile.** Resolution uses source-derived facts, A3 and the command's
  effective dialect (including the compiler's probed default); it never
  acquires the local compiler's predefined macros or integer model. Only the
  satisfaction rerun uses the local configuration's observed facts.
- **Observed configurations** become resolver states by the same rules as
  snapshots (§4.3 "Facts", §4.5): a complete probe of a GCC version in the
  special-builtin registry is exhaustive *for that configuration*, which is
  not judge build provenance; unregistered versions use the approximate
  allow-list. A3 is checked against its effective definitions; A5's local
  counterpart is absence from its macro dump and special probes.
- **`flat` options.** Keep the other local compile options; remove local
  macro operations, dialect and user include paths; append the profile's
  `-std` and full `flags` in order. A `check` compiler gets the profile's
  `link`; the local fallback keeps local link options and reports the profile
  link options it omitted. Every probe, preprocess and build argument vector
  and cwd is recorded.
- **Check compilers** whose probed triple isn't compatible with the profile's
  are skipped and reported.
- **First satisfying configuration is authoritative:** if `flat`'s
  preprocess check or build fails there, `raw` is written; no further
  compiler is searched.
- **`target`** requires exact equality of ordinary macros and of every
  registered special probe, compatible identity, triple and dialect, the
  profile's full `flags` in order in the configuration, and no host-dependent
  option in the command or the configuration.
- **File identities** in the preprocess check: user files compare by
  filesystem identity (shown by one original spelling); system headers
  (marker flag 3) by spelled path.
- **Limits:** each step's deadline covers all of its child processes and
  evaluations, including every candidate configuration; production Clang
  evaluations run in a bounded worker process. Process output is capped at
  4 MiB per stream by default; each input file is read with a 64 MiB ceiling.
- **Work files** live in a private directory under the system temporary
  directory, never next to the sources; they are deleted unless `raw` fails.
- **Assumptions** reported are rule dependencies, conservatively, not a
  minimal set: `raw` reports the once-guard/recursion ones; `flat` adds the
  provenance of the external facts used (A3/A4/A5) and A1/A2 when standard
  headers take part; `target` adds A4.
- **`--strict`** exits 3 for every result until D3, since none is `pruned`.

### 4.7 Pruning

**Input:** the checked `flat` bytes and their D2 provenance: the line map,
which `#line` markers are generated, the directive inventory, the resolution
record and its disabling reasons, and the `// distill: keep` annotations
with the declarations they precede, extracted before any comment stripping
(D3-2-5). `unknownInUserCode` is authoritative (generated
`#pragma once` guards count as user code); a Clang parse that happens to
take one branch never clears it.

**Preconditions.** Pruning runs **only if no unknown conditional remains in
user code** (R4-H, R4-I, R4-J) **and no predefined macro is used as a value**
(R5-1, D3-1-3): if any macro expansion whose expansion location is in user
code outside `#if`/`#elif` conditions expands a macro that Clang's parse
environment or the judge configuration predefines, and the two definitions in
effect at that point disagree, or either is not known, pruning is disabled.
Expansions are recorded with Clang's preprocessor callbacks, so names
synthesized by `##` and found on rescanning (`CAT(__GNUC, __)`) count like
spelled ones; the judge's definition in effect is the resolver's state at
that point (so a user `#undef __clang__` is followed), from the snapshot or
the facts.

**Token pasting** (D3-2-1). A2 (b) doesn't make expanded user tokens equal:
a user macro can paste a system macro's value (`JOIN(pick, BUFSIZ)` gives
`pick8192` with glibc and `pick512` with MinGW). So a `##` in a user macro
expansion reached in the parse disables pruning if any of its operand tokens,
after argument expansion, comes from the expansion of a system-header macro
or of a predefined macro. Operands made only of tokens spelled in user code
and expanded from user macros are the same on the judge (no unknown
conditional remains in user code, and A2 protects user macros).

Without a profile, any compiler, platform or judge conditional
(`#ifdef __GNUC__`, `#ifndef ONLINE_JUDGE`) therefore leaves the result at
`flat`; with a profile snapshot such conditions resolve. Also disabled by an
include of a system header outside the standard-header list, by an include
of a GNU extension header (`ext/…`, `bits/extc++.h`) whose lookup surface
hasn't been audited (D3-2-3: `<ext/rope>` calls `copy_n` unqualified); D3
audits `ext/pb_ds/` and lists it as covered or not, by
non-standard libraries (§1.2), and by a parse error, an unsupported
construct or a limit anywhere: an error-recovery AST is never analysed.

**Native pruning gate (A21, PR 4 step 3).** A native option initially leaves a
pending pruning block. Only `-march=native` and/or `-mtune=native` can discharge
it; `-mcpu=native`, every other `-m*` except `-m64`, and every `--param` stay
blocked. Require a paired embedded native model and header inventory, the
inventory's ABI/dialect, and the already-probed satisfying profile check compiler
with the profile's exact GCC version and compatible target. The current pairs
are GCC 13.2.0 / x86-64 MinGW / ISO C++23 and GCC 15.2.0 / x86-64 GNU/Linux /
ISO C++23. GCC 14 has a model but no header inventory. A local fallback,
non-x86-64/TARGET_64BIT target, response file, compiler search environment,
unavailable compiler, malformed trace, timeout or output cap keeps the block.
This does not authenticate a local compiler installation as a reproduced judge
build; the profile's build/snapshot provenance and verification level keep their
existing meaning.

Scan user parts of the resolved flat TU as preprocessing tokens, including
macro definitions and any remaining directives. Reject every remaining-model
identifier, the CPU-derived glibc names `FP_FAST_FMA`, `FP_FAST_FMAF` and
`FP_FAST_FMAL` (below), target intrinsics and the reserved names the SSE3
intrinsic headers declare (`_mm*`, `_m_*`, `__m<digit>*`, `__mmask*`,
`__v<digit>*`, `_MM_*`, `_CMP_*`, `__DISABLE_*`, `*INTRIN_H_INCLUDED`,
`__x86_float_u`, `__x86_double_u`), `__builtin_ia32_*`, `__builtin_cpu_*`,
`__has_builtin`, inline assembly, the
`__atomic_always_lock_free`/`__atomic_is_lock_free` builtins (16-byte answers may follow CX16), `_Float16`, `__bf16`, `__float128`,
`_Float128`, `__fp16`, `__float80`, extended floating suffixes f16/bf16/q/w,
and `__generate`. Comments, string contents and identifier substrings do
not match.

**Attributes in context (revision 2, 2026-12-29).** `target`, `target_clones`,
`optimize`, `mode`, `vector_size` and `aligned`, each also in its `__x__`
spelling, are forbidden only as attribute names: elements of a
`__attribute__((...))`/`__attribute((...))` list, of `__declspec(...)`, and
of `[[...]]` with or without a `gnu::`/`__gnu__::` (or any) namespace or a
`using NS:` prefix (digraphs included). `aligned` is forbidden only bare or with
an empty argument list: with an argument the alignment is the argument's, fixed
by the target ABI; `aligned` and `aligned()` mean `__BIGGEST_ALIGNMENT__`. `mode` is forbidden with every argument (it can name a
vector mode). Identifiers elsewhere, such as `uint64 const target` or a member
`mode`, are not attributes and cannot change code generation; the Library
Checker sweep (GCC 15.2, run 52368494742) blocked 66 examples on them. The check
runs on the raw user token stream (across lines; macro definitions as their own
sequence) and again on the expanded user tokens of `-E -dD`, so attributes
supplied by user or system macros are caught where they are used. On MinGW
`__declspec(x)` is the predefined macro `__attribute__((x))`
(`timus-gcc13-cpp23-predefined.txt`), so its expansion is covered too; on other
targets the `__declspec(...)` context itself is checked. In the macro-dependency
closure a definition is dangerous for attributes only when its own tokens contain
such an attribute context; a fragment that becomes an attribute only after
substitution appears in the expanded tokens of its use. GCC target/optimize
pragmas are accepted by the ordinary pragma allowlist but explicitly forbidden
here: any `#pragma` naming one of the target/optimize attribute words, in user
source or in the expanded output (`_Pragma`), and any `_Pragma` whose string
mentions `target` or `optimize`. All user token-pasting stays blocked.

Run that same check compiler on the flat TU with its effective profile flags,
first `-E -dU`, then `-E -dD`, under the pipeline's process/deadline/output limits.
Line markers attribute consultation records and expanded tokens to their files;
check both the reported macro name and its replacement tokens, since an alias
to an undefined model name can be the only consultation record emitted.
GCC queues `-dU` records and prints them at the next text line or `#define`
(`gcc/c-family/c-ppoutput.cc`, `do_line_change`/`before_define`), so a record
can appear inside the header included next (`opt_random.h:33`'s `__SSE3__` is
printed at `pmmintrin.h:1`) or back in the includer. An audited name's own
record is therefore accepted when its audited site was active since the last
text line; the raw scan below establishes what those sites spell. Aliases (a
model name in the replacement) are never accepted.
Compiler-search system directories, including GCC-internal ones (`stddef.h`,
`float.h`, `limits.h`, intrinsics), excluding command include roots and known
user files, supply trusted system files; their expanded tokens are not scanned
as user tokens (the sweep blocked 58 examples on `max_align_t`'s
`__attribute__((__aligned__(__alignof__(long long))))`). Reject experimental/simd and
experimental/bits/simd*.h wherever they occur in either include trace, including
through another header. Direct bits/opt_random.h is excluded. Its only allowed
remaining-model consultation is `__SSE3__` inside installed bits/opt_random.h
with `<random>` in the include ancestry, as the two header inventories permit.
Baseline names are outside the remaining model. Other system consultations
block; existing nonstandard-system-header restrictions also remain in force.
Scan expanded user tokens from `-E -dD` for the same forbidden constructs, covering
macro-generated attributes, intrinsic names, member access and aliases.

**The SSE3 branch of `<random>` (revision 2).** `opt_random.h` includes
`<pmmintrin.h>` under `#ifdef __SSE3__`, which on GCC 13.2 and 15.2 includes
`emmintrin.h`, `xmmintrin.h`, `mmintrin.h`, `mwaitintrin.h` and `mm_malloc.h`;
`mm_malloc.h` includes `<stdlib.h>`. The audited installed copies are byte-equal
to upstream `releases/gcc-15.2.0` / `gcc-13.2.0` `gcc/config/i386/*` (GCC 13.2's
MinGW `mm_malloc.h` is `gmm_malloc.h`, GCC 15.2's Linux one `pmm_malloc.h`).
Apart from `pmmintrin.h`'s `#ifndef __SSE3__` (never taken there) they spell no
model name; their own conditions use baseline names and `__MWAIT__`, which GCC
15.2 never predefines. What the branch adds is declarations: reserved intrinsic
names (forbidden above) and, on GNU/Linux, the libstdc++ `<stdlib.h>` wrapper if
it was not included before. That wrapper's `using std::abs; using std::div;`
adds the C++ overloads (`abs(long)`, `abs(double)`, ..., `div(long,long)`,
`div(long long,long long)`) to the global namespace, so `::abs(2.5)`,
unqualified `abs` without `using namespace std`, ADL through global classes and
global redeclarations differ between an SSE3 and a non-SSE3 CPU; its other
using-declarations name the same C entities. In the MinGW `<bits/stdc++.h>`
trace the CRT `assert.h` already includes the wrapper before `<random>`.
Therefore: every intrinsic header (`*intrin.h`) in either
trace must be beneath `opt_random.h` under `<random>`; every file entered beneath
`opt_random.h` must be one of those six GCC-internal headers or the wrapper
beside `<random>`; if the wrapper is first entered there, any expanded user
`abs`/`div` not written `std::abs`/`std::div` or as member access blocks; and
when `opt_random.h` is entered but no `pmmintrin.h` follows (an analysis host
without SSE3), the gate blocks, because that host cannot show the branch.

**System-header raw scan (revision 2).** `-dU` omits undefined names tested in
`#if`/`#ifdef`. For libstdc++ the static header inventory covers this; for C/CRT
(glibc, MinGW-w64), GCC-internal and other system headers it did not, so a test
of a model name undefined on the analysis host went unseen while a judge CPU
with the feature took the other branch. After both runs, read every system file
named by a line marker of either trace (unreadable files block) and scan its
raw bytes, after line splicing, comments and inactive groups included, for
maximal identifier-character runs equal to a model or derived name. Each hit
must be an audited site, classified by a second tokenization: the counts of
identifier and comment hits must add up (a hit inside a literal, header name or
pp-number blocks). The audited sites, verified against the gcc:15.2 image
(digest in the Library Checker profile; glibc 2.41) and the WinLibs GCC 13.2.0
r4 archive (SHA-256 in the Timus profile) on 2026-12-29:

| Site (path suffix, directory) | Allowed hits | Evidence |
|---|---|---|
| `bits/opt_random.h`, trusted, `<random>` ancestry, inventory row present | up to two `#ifdef __SSE3__`; `__SSE3__` in comments | inventory revision 2; installed file byte-equal to upstream `libstdc++-v3/config/cpu/i486/opt/bits/opt_random.h` for both versions |
| `pmmintrin.h`, GCC-internal, beneath `opt_random.h` | one `#ifndef __SSE3__`; comment `__SSE3__` | byte-equal to upstream `gcc/config/i386/pmmintrin.h`; reached only when `__SSE3__` is defined |
| `bits/fp-fast.h` (glibc) | the whole comment-free token sequence must equal glibc's: `#ifdef __FP_FAST_FMA{,F,L}` each guarding only `#define FP_FAST_FMA{,F,L} 1` under `__USE_ISOC99` | installed file byte-equal to glibc 2.41 `bits/fp-fast.h` (GitHub mirror bminor/glibc tag `glibc-2.41`, tree `74f59e92`, and sourceware); x86 has no `sysdeps` override (only aarch64 and powerpc do) |
| `math.h` | `FP_FAST_FMA{,F,L}` in comments only | glibc 2.41 `math/math.h` byte-equal; the names occur only in its documentation comment |
| `float.h`, GCC-internal | `__FLT_EVAL_METHOD_TS_18661_3__` in comments and in one `#define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__` | byte-equal to upstream `gcc/ginclude/float.h` (MinGW appends `#include_next <float.h>`); selected only under `__STDC_WANT_IEC_60559_TYPES_EXT__`, see below |

The plain `<bits/stdc++.h>` traces contain no other hit (Linux GCC 15.2: 496
files without SSE3, 502 with; MinGW GCC 13.2: 366/370); MinGW-w64 CRT headers
spell no model name. These traces were emulated: a local GCC 15.2 run with
`-undef -nostdinc`, the profile snapshot's predefined macros, the judge's
search order over the extracted trees and either no, only SSE3 or every ISA
macro. The gate itself run on those emulated traces passes, and blocks a global
`abs` on GNU/Linux only. Every other hit blocks with its file and
line, as does any change to an audited file's hits. The derived names
`FP_FAST_FMA*` are CPU-dependent (defined iff GCC predefines the FMA macros);
no system file consults them (only `fp-fast.h` defines them and `math.h`
mentions them in a comment), user code cannot name them, and their `-dU`
record blocks wherever it appears, so their definedness is unobservable.
`fp-fast.h`'s own consultations are accepted by `-dU` for `__FP_FAST_FMA` and
`__FP_FAST_FMAF` (`__FP_FAST_FMAL` is baseline-fixed); the sweep blocked 43
examples there. Any `-dD` definition in a trusted system file whose replacement
contains a model name blocks: float.h's definition is only an inactive
alternative, and becomes a block once a user's
`__STDC_WANT_IEC_60559_TYPES_EXT__` selects it.

The raw scan is an additional layer: the libstdc++ inventory check (row
presence, ancestry, `-dU` records) stays. The inventory proves where libstdc++
upstream consults model names, including inactive code; the raw scan checks the
installed files actually included, so it also catches a different installed
copy and non-libstdc++ headers. A system header can also consult a model name
it does not spell, through a macro built elsewhere. If the macro's body spells
the name, the body is in some traced system file (raw scan) or on the command
line / in user code (its `-dU` record carries the name in its replacement, and
the dependency closure marks it for user uses). The only remaining way is to
generate the name: `##` pasting (stringizing cannot make identifiers), or a
builtin query. So the raw scan also tokenizes every traced system file and, in
each `#if`/`#elif`/`#include`/`#include_next` (inactive ones too; operands of
`defined` excluded), blocks any `__builtin_ia32_*`/`__builtin_cpu_*`, any macro whose `-dD`
definition or dependency closure names such a builtin (e.g.
`#if HAS(CPU_NAME)` with `CPU_NAME` → `__builtin_ia32_addps256`), and any
macro whose definition, or a definition in its dependency closure, has a
`##` group that could spell a model, derived or CPU-builtin name. Literal first
and last operands bound the result's prefix and suffix; parameter operands are
unknown. glibc's `__GLIBC_USE(F)` (`__GLIBC_USE_ ## F`) cannot spell one; no
directive of the audited traces uses a risky macro. `__has_builtin` with a
nonliteral libstdc++ argument resolves to literal generic builtins (inventory).

`-dU` is not a complete negative trace: GCC 15.2 locally omits an undefined
identifier in `#if __AVX2__` and does not report it through `#define ALIAS
__AVX2__` (only ALIAS is reported); token-pasted `__has_builtin` queries can
also disappear. Therefore any model-name token in user source is forbidden,
and **all user token-pasting is conservatively blocked** under this gate,
including unused macro definitions. In the `-dD` output, union all macro
definitions (including later undefined/redefined ones), mark those containing
pasting or forbidden tokens, and propagate that mark through replacement-token
identifiers to a fixpoint. Any user source or expanded identifier naming a
marked macro blocks. This also covers concatenation wrappers supplied by system
headers (e.g. `__CONCAT`), which can erase a builtin query before `-E` emits it.
Function-like parameter occurrences are conservatively included in this graph.
This is stronger than the ordinary pasting rule above; it closes generated
controlling expressions that neither output retains. The native header
inventory has no remaining forwarding surface other
than the excluded SIMD and the separately forbidden GNU bulk API.

Soundness uses A21, the [baseline source audit](reviews/2026-12-28-native-baseline-audit.md),
its [independent verification](reviews/2026-12-28-native-baseline-verification.md),
and the [revision-2 header audit](reviews/2026-12-28-native-header-audit.md#final-forbidden-construct-list-for-the-gate-a21-revision-2)
with its revision-3 note on C/CRT coverage.
Consider the first CPU-dependent consultation on any successful native CPU.
Before it, all controlling decisions and macro expansions depend on identical
non-CPU inputs, so it is reached identically on every CPU. Thus absence of a
forbidden consultation on the analysis host establishes absence on every CPU,
provided undefined controlling operands and generated queries are covered by
the conservative source checks: user files by the user token checks, system
files by the raw scan and its paste/builtin check. The sole admitted
consultations then are the SSE3 branch, whose difference is confined to the
forbidden `__generate` API, reserved intrinsic names and (GNU/Linux) the global
`abs`/`div` overloads handled above, and the derived FMA names, which nothing
consults. The audit establishes that ordinary scalar
`normal_distribution::operator()` and other admitted library surfaces do not
escape that branch's implementation difference. Direct semantic constructs
are excluded independently of preprocessing. This proves CPU independence of
pruning decisions within the existing library assumptions, not identical
machine code or CPU instructions.

Success reports `native gate: passed (A21; GCC <version> inventory)` and removes
only native pending reasons. Failure names the construct and source location,
or the failed scope/process requirement. All build argv, hostDependent(),
resolution facts, unrelated gates and verification levels remain unchanged.
In particular, old Timus/Library Checker snapshots still give retired names
unknown native provenance: a user `#if __GCC_ATOMIC_INT_LOCK_FREE == 2` remains
unresolved and independently blocks pruning even if this gate passes. Exact
CI recapture will supply ordinary compiler facts for retired names. For these
approximate profiles only allowlisted facts, e.g. `__SIZEOF_FLOAT80__`, then
become usable in resolution. Atomic lock-free defaults are outside the
approximate allowlist and remain unknown even after recapture; stronger build
provenance or a separately audited policy change would be needed. Remaining-model
names stay unknown. profiles.yml
already runs full snapshot.py captures for both acquisitions and uploads
predefined/probe-expected/library files plus the regenerated marker. Do not
infer new definitions from audit constants or locally recapture these profiles.

**What the preconditions give** (D3-1-4, D3-2-1). With them, the pasting
rule and A2 (b), the user code Clang analyses expands to the same identifiers
as the code the judge compiles; the values that system macros supply (such
as `BUFSIZ`) may differ. This is a statement about preprocessing only. It does not make the
library's declarations, layouts, overload resolution or template selection in
Clang's parse the judge's (the parse may use another target, §4.2, and other
headers). So the keep rules never treat a missing AST edge *from system code
into user code* as evidence that a user declaration is unused: such calls
are covered by A6 and the never-removed ADL names, member calls by A12 and
D3e's library/language inventory or whole-record fallback, and user specializations
of system templates by rule 3 and the roots. AST edges from system code are
positive evidence only.

**Parse configuration** (D3-1-1). Clang parses in a configuration derived
from the selected `flat` checking configuration (§4.6): its probed triple,
search lists (as §4.2) and dialect, its effective macro operations (the
profile's replacing local `-D`/`-U`, in order, after Clang's predefinitions),
and its semantic options translated to Clang's. Options without a Clang
translation are listed in the report; one without an audited semantics-inert
omission disables pruning. This semantic gate is independent of the profile's
preprocessing-only `inert` permission exemption: that list supplies no proof of
dependency-preserving omission. Modules, OpenMP and CPU options currently have
no supported translation and retain their semantic disables.
`-fconstexpr-depth=N` also remains untranslated. Under A7, the resource/cache
counterexamples in the
[step 2a audit](reviews/2026-11-17-atl-pruning-blockers.md#step-2a-depth-audit-why-translation-remains-disabled)
are excluded, so a resource-only depth translation is sound subject to the
existing error/refusal gates. Translation, numeric validation and pinned-worker
regressions are deferred; this policy change adds no parse-option support. See
[the A7 reassessment](reviews/2026-11-18-constexpr-inert-roots.md#under-a7-2026-11-18).
Without a profile, local checking facts do not become judge facts; unknown judge
conditions or predefined macro values still disable pruning. The report names the parse
configuration separately from the checking configuration. A `target` level
describes the checking configuration; it is not a claim that Clang's
semantics are the judge's.

**Data model:** *entities* (Clang declarations, user and system),
*retention families* (indivisible sets of user entities), *edit ranges*
(disjoint byte ranges in the immutable `flat.cpp` buffer, one or more per
family). Overlapping retention obligations are merged with union-find over
families; source ranges are never merged. Original and presumed (`#line`)
locations are for provenance and the report only, never for editing
(several physical copies can share an original location).

**Families and ownership** (D3-1-6). Every user token belongs to exactly one
family or to a structural shell; an unrecognized declaration is pinned with
its dependencies.

- a top-level declaration group (`int a, b;`, `struct S {…} s;`);
- a structural record family: non-function members, friends (including hidden
  friend definitions), nested declarations and out-of-line static data definitions;
  D3e function-member units below own their own declarations/definitions. Without
  member pruning the original whole-record family includes functions too. A
  non-inert static data member definition is a root (rule 1), keeping its record;
- an overload set: all non-member functions and function templates with the
  same name in the same namespace, with their redeclarations;
- a template family: primary, partial and explicit specializations,
  deduction guides; a user specialization of a system template (`std::hash`)
  is its own family;
- an enum; a typedef or alias declaration; a namespace alias; a
  using-declaration or using-directive; a concept; a variable with its
  redeclarations (a structured binding declaration is one variable family);
- roots by kind: a namespace-scope `static_assert`, an explicit instantiation
  declaration or definition.

Local declarations belong to their enclosing family, except separately extracted
function-member units of local records under D3e. Namespaces and linkage
specifications (`extern "C" { … }`) are *shells*: they don't root their
contents; an emptied shell goes only if its name no longer appears.

**Directives.** After resolution only conditionals in system headers remain,
so user code has none (pruning precondition). Source directives in user code
that remain (`#define`, `#undef`, `#pragma`, system `#include`) are never
removed; a family whose range crosses one is pinned (a function containing a
`#define` stays whole). Generated `#line` markers (D2 provenance, not their
spelling) are rendering metadata, not directives: they don't pin, and §4.8
recomputes them (D3-1-8).

Never removed: macro definitions, non-function members of a kept record
(function members use the D3e member-unit rules below), declarations produced by a macro
invocation (the whole invocation and everything it declares is pinned), **every user
non-member operator family** (R3-4), every namespace-scope
`using`-directive and `using`-declaration (lookup depends on them without
naming them, R4-I), every `extern "C"` function or variable definition
(the C library and other external code can call or reference them by name,
R4-K), every function/function-template family whose qualified name is a
mangled judge link bind (all overloads), every global-namespace variable
whose name is an unmangled judge link bind (reason: `never removed: judge link
library binds <name>`), every user specialization of a system template whose template
arguments name no user type, and **every user function, function template or
hidden friend whose name is in the ADL list** (A6, D3-1-2), whatever its
parameters.

**Indexed names** (for the name rule): the names a family declares at
namespace scope: record, enum, typedef/alias, function, variable, template,
concept and namespace-alias names, and unscoped enumerators. D3e also indexes
function-member names in their own units; template parameter names and other
local/member names are not indexed.

**Member units (policy D3e, A12).** Functions and function templates with one
name in one record form a unit, including overloads, in-class declarations,
out-of-line definitions and specializations. Nested records have separate units.
Data/static data members, nested types, aliases, enums and friends stay with the
structural record family. A kept record no longer automatically keeps all methods.
A unit stays if any of these eight rules applies:

1. Constructors, destructors, conversions, operators, deduction guides, or any
   virtual member (including virtualness in known instantiations) are excluded.
2. Any user virtual member anywhere has the same name.
3. The name is reserved.
4. The name is an identifier token in the raw text of any included system header
   or any reachable header of a scanned library build (including libc),
   including transitive includes, inactive branches and macro definitions, or is
   produced by macro expansion of those headers in the full unpruned TU, or is
   a language lookup name (`begin`, `end`, `get`, coroutine protocol names).
5. The name is an identifier token in kept user text outside its own unit,
   including other units, macros and structural text.
6. Kept AST code references the member, or a kept template pattern has a matching
   dependent member/scope-reference name; this includes user-only pasted names.
7. It has a root/pin: non-inert local static/thread storage, interpreted
   attribute/assembly, keep annotation/flag, source directive or macro invocation.
8. Its record or class template is explicitly instantiated (declaration or definition).

Rule 4 uses the worker's include graph after parsing, then raw lexing with Clang
identifier normalization, excluding comments/string contents. It unions this with
identifiers from the full unpruned TU's preprocessor token stream whose expansion
originates in a system macro definition or system context, including pasted names
and user-supplied macro arguments. The worker unions the embedded global sorted
identifier inventory from every eligible L1c build (§4.3.3). Scanned token pasting
is report-only; actual worker expansion supplies pasted names for this TU.
This widening only keeps more members. Under A12 these inventories bound the
judge's; unexpanded worker macros produce no names in this TU. An unavailable
worker inventory disables member pruning with a reason. The existing generator-3
baseline has no scanned inventory: member pruning uses worker headers only and
reports `scanned-build inventory unavailable` until the CI data import.
Whole-family pruning continues under its existing gates.
`--no-assume=library-spelled-members` likewise keeps records whole.

Member units join the ordinary fixpoint and rule 6's reverse potential dependency
graph below as families. Forward member-to-owner retention keeps records; owner-to-blocked-member
edges model rules 1–4/8. Name-only matches wait for an owner to survive, so unrelated
spelling cannot resurrect a dead record. Roots, AST references and effect triggers
may retain it. Units statically retained with their owner (rules 1–4/8, including
every declaration of an aggregated unit) share the owner's effect component and
incoming system-dispatch analysis. D3d-7 already accounted for those members in
the whole record; splitting their edit/report rows adds no new library hook.
The synthetic ownership relationship is forward retention only for other units;
actual AST, lexical and dependent-name references remain potential effect edges.
Free hooks, uncertified hidden friends and system specializations still use the
existing unbounded-system-instantiation refusal. Missing inventories select whole-record
extraction and its existing effect rules. A11 and its opt-out apply to units too.

Edits own template headers, attributes, default arguments and terminators, leaving
access labels and record braces intact. Mixed function/data declarations are
pinned. Reports give one row per member unit and kept/removed counts. A12 is
reported whenever member pruning is enabled, even without a deletion, like A11.
See the [adopted member review](reviews/2026-11-20-member-pruning.md) for the
critical review and historical prototype measurements.

**Unspelled functions (policy D3f).** By default rule 3 does not keep an
eligible non-member function family merely because its signature or template
arguments name a kept user record or enum. Every declaration in the aggregated
family must be a user namespace-scope function or function template. Hidden
friends, members, local declarations, operators (including conversions and
literal operators), deduction guides, `main`, names with C language linkage,
and functions written directly inside an `extern "C"` block (including `static`
functions; the innermost linkage specification governs) are excluded. A function
whose type gets C linkage only through an `extern "C"` typedef is not excluded:
Clang and GCC do not model function-type language linkage, and the function is
still only reachable by its name. Explicit/partial specializations and explicit
instantiations are excluded too. So are A6 ADL-listed names, macro-produced
declarations, and declarations with special root/refusal attributes (`alias`,
`ifunc`, `weak`, `weakref`, `used`, `section`, `constructor`, `destructor`,
`visibility`, asm labels). The macro veto covers expansions anywhere
in the declaration before the body (return type, declarator, parameters and
default arguments, template head, trailing requires-clause, `noexcept`, and
trailing return type), even when existing boundary pinning does not apply.
For `= delete`, it stops at the suffix. Expansions confined to the body do not
veto D3f eligibility; ordinary macro pinning and name retention still apply.
One excluded declaration excludes its whole overload/redeclaration/template/shared-syntax
family. Shared declarations that introduce a record or enum remain aggregated
with that type, preserving both entities when either survives, including
`struct R* helper();`.

Roots/pins, rule 2's names in kept raw text (including macro bodies/arguments),
rule 4's AST edges, rule 5's dependent names (including pasted calls), and rule
6's potential effects continue unchanged. In particular, **all type-association
edges remain in the reverse potential-effect graph**, even for eligible helpers.

The soundness argument is that every lookup, including ADL and failed
constraint, `decltype` and `noexcept` probes, needs a name. Kept user spelling
and AST/dependent-name edges retain the entire matching family. Library and
language lookup are bounded by A6 names and operators, which are excluded.
Callbacks, using-declarations, friends and defaults retain their named targets
through the existing rules. The contract covers programs well-formed on the
judge. A failed probe still spells a name and preserves its entire family; the
worker's viability result never filters declarations. `__COUNTER__` and source-position cases
already have their independent transformation gates. A7 and A11 still apply;
D3f adds no exception to the effect rules.

`--no-assume=unspelled-functions` restores the previous rule 3 without changing
other policies. Enabled analyses report `D3f unspelled-functions` among their
assumptions, even without deletions, and `rule3-unkept: declarations=N bytes=B`.
These counts cover source declarations in removed eligible function families
that the legacy rule-3 fixpoint would have kept. Each written redeclaration
counts separately, including multiple source declarations owned by one family.
They do not include those families' transitive non-eligible dependencies (for
example, a variable used only by a removed function). Bytes are the eligible
declarations' disjoint owned source ranges, excluding surrounding trivia.

**Discarded arms (policy D3g, A16).** An arm of an `if constexpr` in user code is
*replaced* when it is dead at compile time for this program. This is the only
edit inside a function body; everything else in §4.7 edits whole declarations.
Eligibility is decided from the AST before retention and does not depend on it:

- *Instances.* The worker groups every `IfStmt` with `isConstexpr()` by the flat
  offset of its `if` token, over patterns and all instantiations (nested,
  member and partial-specialization templates, generic lambdas, lambdas
  re-transformed per instantiation). An instance has a value when its condition
  is a `ConstantExpr` (`IfStmt::getNondiscardedCase`); a dependent pattern has
  none. A then-arm is dead if at least one instance has a value and every
  valued instance is false (a non-template statement counts as one instance);
  an else-arm likewise for true. A location seen only as a pattern is never
  instantiated and keeps both arms: an empty instance set certifies nothing.
- *System use.* A different conforming library can make the judge instantiate
  user code the parse never instantiated, but only in two ways: by forming new
  specializations of user templates, or by instantiating members that exist
  but were not instantiated. A member body the parse has already instantiated
  for a given specialization is fixed, so calls to it from library code
  instantiate nothing new; library-dependent values inside it are covered by
  the argument rule. Certification therefore works on a set R and seeds
  S1–S4, all reviewed with Codex on 2026-12-02 (see the `-codex.md` review):
  - *R*: every user class, closure type and class-template specialization
    that system code references in any way: through a member, as a template
    argument of a system template, as an element type, or through an implicit
    call. R is closed under the types of bases (inherited members are
    reachable from a derived object), non-static and static data members,
    variant members, and member function signatures (return and parameter
    types, pointees and referents, aliases). Enclosing classes and other
    ADL-associated classes (including the classes of type template arguments)
    do *not* join R. A user type that system code references only as a
    template argument of an *opaque standard trait* does not join R either.
    The opaque traits are the registry rows with classifier `category`,
    `identity`, `base` or `transform`, plus `enable_if`, `conditional`,
    `type_identity` and their `_t`/`_v` forms, and the standard concepts
    `same_as`, `derived_from`, `integral`, `signed_integral`,
    `unsigned_integral` and `floating_point`. The standard specifies their
    results from type category, identity and derivation alone, so they never
    name or call members of their arguments. Concepts and traits that test
    expressions or operations (`constructible_from`, `invocable`,
    `is_nothrow_*`, ranges concepts) still put their arguments in R.
    Their friend functions (hidden friends and friend
    templates) are seeds under S1 or S2, because ADL on an object of a class
    in R can find them; their other members are reachable only through names
    already covered by these rules.
  - *S1*: every user function template, member function template,
    generic-lambda call operator, conversion-function template, constructor
    template and deduction guide that is a member of a class in R, or is
    referenced from system code. Functions found by ADL (namespace-scope
    functions in associated namespaces, and friends of the class or of its
    associated classes) are seeds only when their name is an operator or is
    on the A6 ADL list, since under A6 library code reaches user functions by
    ADL only through those names. All specializations of a seed count, at
    template level.
  - *S2*: every non-template member of a class in R that the parse did not
    instantiate, including implicitly declared or defaulted special members
    and hidden friends, and the default arguments, default member
    initializers and static data member initializers of classes in R that
    were not instantiated.
  - *S3*: every user class or variable template that system code names with
    arguments it computes, and every user template passed as a template
    template argument to a system template.
  - *S4*: user specializations of system class or variable templates
    (`std::hash<UserT>`, `tuple_size`, `enable_borrowed_range`, `formatter`).
    Their members and initializers are treated as in R (S1/S2), and their
    variable initializers are seeds.
  - *Not seeds*: non-template members of classes in R that the parse already
    instantiated, even when system code calls them.

  From every seed, reference edges are followed at template (pattern) level
  to a fixpoint. *Completed-body cutoff*: an edge stops at the body of an
  entity when the reference is non-dependent (it names that exact
  non-template function, or that non-template member of a specific class
  specialization) and the parse has completed instantiating that definition,
  checked after end-of-TU pending instantiations; a declaration, an attached
  pattern, or a started or queued instantiation does not count. The
  completed body is already covered, so no new instantiation can arise
  through it. Default arguments, default member initializers, static data
  member initializers, and `noexcept` and constraint specifications are
  separate nodes that are reached even when the body cutoff applies, because
  a new call site can require an unused default argument (Codex review).
  Dependent names in system templates are not resolved by name. The concrete
  references in instantiated system code are traversed, and what a different
  library could do with a user type is covered by R and the seeds, so
  resolving them by name adds only spurious seeds. For example, the dependent
  `value` in a library trait does not reach a user parameter named `value`. The edges include references in instantiated code,
  references in discarded or uninstantiated code of *user* templates
  (unresolved and dependent names resolved to every user declaration with
  that name, as in rule 5; a qualified dependent name `C<args>::name`, with
  `C` a namespace-scope user class template, resolves only to declarations
  nested in the primary, a partial or explicit specialization or an
  instantiation of `C`, when none of these has a base class or a
  using-declaration: qualified lookup cannot find friends or other
  same-named declarations, so for example a hidden friend forwarding to
  `detail::stream<T>::read` does not reach an unrelated `reader::read`),
  default arguments and default template arguments, constraints, `noexcept`
  and `explicit(bool)` specifications, and member types. An arm location is
  kept if its enclosing templated entity, or an enclosing template, is
  reached. The report gives the first seed: `system instantiation via
  <declaration> <file:line>`. Classification runs after Clang has drained its
  end-of-TU pending instantiations. For diagnostics, `DISTILL_D3G_TRACE=1`
  adds a system-use trace to the report: each R class's first reference kind,
  system declaration and file:line, closure parent, the R class responsible
  for each S1/S2 seed, and the first-discovery paths from seeds. R ids are
  local to the report. This trace changes no analysis decision or source output.
- *Virtual members.* Whether an otherwise unused virtual member function of a
  class template specialization is instantiated is unspecified
  ([temp.inst]), so a judge compiler may instantiate one the parse did not.
  Arms inside virtual member functions of templated classes are kept.
- *Portable conditions.* A positive whitelist over the pattern condition,
  recursive with taint propagation: integer/bool literals, user enumerators
  whose own initializer and every earlier enumerator's in the same enum are
  portable, `nullptr`, `sizeof...`; user `constexpr`/`inline constexpr` variables and static
  data members with portable initializers. A qualified reference into a user
  class-template specialization is permitted when every instance resolves to
  a user static constexpr data member, the specialization's definition was
  instantiated from the primary template, and the class template has no partial
  or explicit specializations declared anywhere in the translation unit. This
  also applies to enclosing instances of member class templates and to
  specializations reached through member aliases. The initializer must be
  recursively portable (with cycle detection), and the qualifier's arguments
  must satisfy the argument rule. Only this member lookup may defer from the
  pattern to the instances;
  enumerators, library members, non-constexpr members and functions get no such
  exception. Every deferred resolution must pass the specialization-selection
  check above.
  Also admitted: user concepts with portable constraint expressions;
  *user variable templates* named with dependent arguments (in a pattern or a
  concept's constraint; 2026-12-05,
  [`reviews/2026-12-05-typedef-identity.md`](reviews/2026-12-05-typedef-identity.md)),
  certified like user concepts: written arguments and defaults, no partial or
  explicit specialization and no associated constraints, a `constexpr`
  pattern of `bool` or builtin integer type with a portable initializer (no
  member deferral); valued instances of a direct use are still checked on the
  specialization. *Constraint contexts* (a user concept's constraint
  expression, a D3h conjunct): naming a specialization of a user class, alias
  or variable template that has associated constraints taints
  (`constrained template in a constraint`), because substitution failure
  there makes the constraint false instead of ill-formed, so the template's
  own constraints would decide the value (Codex, 2026-12-05);
  *trivial accessors*: a call to a `constexpr` (not `consteval`) user
  function, either a static member function or a namespace-scope function,
  whose body is exactly `return E;` with E portable. The call must name a
  single declaration (no overload set, no using-declaration, no ADL candidate)
  without constraints, default arguments or default template arguments, and
  with portable arguments. The parameter and return types must be `bool` or
  builtin integer types (under the argument rule), and the only conversions
  must be built-in integral ones;
  *pure constexpr functions* (user, 2026-12-02, for conditions such as
  `static_is_prime<M>()`): a call to a `constexpr` or `consteval` user
  function or function-template specialization. It obeys the call rules for
  trivial accessors, except that a function template may be named with
  explicit portable template arguments when its primary is the only
  declaration with that name. Its body may contain only:
  - local variables of `bool` or builtin integer types (under the argument
    rule), with no `static`/`thread_local`;
  - built-in integer and logical operators, assignments, `++`/`--`;
  - `if`, `if constexpr`, `for`, `while`, `do`, `switch`, `break`,
    `continue` and `return`;
  - portable atoms, and calls to other pure constexpr functions under the
    same rules, checked recursively with cycle detection.
  Pointers, references other than to its own locals, casts other than
  built-in integral conversions, library calls outside the registry,
  lambdas, `asm`, `goto` and `try` taint. A pure function is a
  deterministic integer computation whose value the standard fixes once
  the widths are fixed; constant evaluation rejects undefined behaviour on
  both compilers. Evaluation limits (`-fconstexpr-steps`) only make the
  original condition itself fail on the judge, independently of D3g.
  Widths of `long`, `std::size_t` and the other target-dependent integer
  types are stable only under target-equal facts; in strict mode, such
  functions qualify only with `int`, `unsigned`, `long long`,
  `unsigned long long`, `bool` and `char8_t`/`char16_t`/`char32_t`; template
  parameters, subject to the argument rule; built-in logical, comparison,
  integer arithmetic and bitwise operators and casts to integer types, when
  widths are stable; and the rows of the portable-trait registry
  (`data/names/portable-traits.txt`, versioned per audited dialect with the
  normative clause per row: `is_same`/`same_as`, primary and composite type
  categories, cv/reference/pointer/array traits, `is_base_of`/`derived_from` on
  user classes whose base-specifier lists, transitively, are themselves portable
  type expressions (a base spelled through `conditional_t` on a tainted
  condition taints), `integral`, `signed_integral`, `unsigned_integral`,
  `floating_point` and their `is_*` forms, `remove_cvref_t`,
  `remove_reference_t`, `remove_cv_t`, `decay_t`, and `conditional_t` with a
  portable condition). Everything else taints and keeps the arm, with the
  reason reported: `sizeof`/`alignof` of class, library or extended types (of
  builtin types too unless target-equal), `std::numeric_limits`, `std::endian`,
  any system-macro token, `__int128`, `__float128`, `_Float*`, `long double`,
  `char`/`wchar_t` signedness, intrinsics, library traits and concepts outside
  the registry, requires-expressions, lambdas, other calls,
  `std::is_constant_evaluated()`, floating-point arithmetic, dependent
  member access into argument types except the static constexpr case above,
  and `alignof` of any type. The registry follows the A6 rule: an
  unverified row never justifies a replacement.
- *Argument rule.* For each valued instance, every template argument the
  condition depends on must be stable: built from user records and enums
  (including user templates over stable arguments), `bool`, `char8_t`,
  `char16_t`, `char32_t`, `float`, `double` and cv/ref/pointer/array/function
  types. Library class types are not stable: the standard leaves identities
  such as `set<T>::iterator` vs `const_iterator` and the chrono clocks open.
  One registry exception (user scope 2026-12-02, for atl's
  `series_coefficient_t<R> = std::ranges::range_value_t<R const>`): a
  specialization of a *registered standard container template* (`vector`,
  `deque`, `array`, `span`; rows with classifier `container`) whose written
  arguments are stable, with the default allocator, and cv-qualified or not,
  is stable as an opaque argument. The only properties of it that a condition
  may use are the registry rows with classifier `element`:
  `std::ranges::range_value_t<R>`, `std::iter_value_t<std::ranges::iterator_t<R>>`
  and `typename R::value_type`. The standard fixes each of these to the
  element type ([sequence.reqmts], [container.reqmts], [range.prim]).
  Everything else about such a type (`sizeof`, iterator identity,
  `size_type`, concepts) stays tainted.
  Stability is checked by *provenance*, not by the resulting type or value. The
  argument as written at each instantiation site (explicit argument, default
  argument, or the written expression it was deduced from) must classify as
  portable under the same rules. This is traced up through enclosing instances
  to non-template code, with aliases, packs and defaults inheriting the taint of
  their written form. A non-type argument with a stable type but a tainted
  written value (`f<sizeof(long)>()`) is tainted. Category atoms (`signed_integral<T>`) also admit standard
  integer types other than `char`/`wchar_t`, since target renaming of
  `std::int64_t` (`long` vs `long long`) preserves category and signedness.
  Identity atoms admit builtin integer types only when target-equal.
- *Identity operands* (2026-12-05,
  [`reviews/2026-12-05-typedef-identity.md`](reviews/2026-12-05-typedef-identity.md)).
  The type arguments of an `identity` registry row (`is_same`, `is_same_v`,
  `same_as`) are checked in *identity mode*, kept through cv-qualifiers,
  references, pointers, arrays, function types, user typedefs (not member
  typedefs) and the arguments of user class template specializations, and
  cleared by every expression, every other registry row, alias templates,
  member lookups and qualifiers. Identity mode additionally admits plain
  `char` (distinct from `signed char` and `unsigned char` on every
  implementation, [basic.fundamental]; its signedness stays tainted) and
  `std::string`: the typedef `string` of namespace `std` whose canonical type
  is `basic_string<char, char_traits<char>, allocator<char>>` of namespace
  `std` (inline namespaces such as `__cxx11` looked through), or that record
  type itself. [string.syn] fixes that specialization; the libstdc++ dual ABI
  only selects which class it is, consistently within a TU, so identity with
  any other admitted type cannot observe it. Spelled `basic_string<…>`,
  `wstring`, `pmr::string`, `string::value_type` and `std::string` outside
  identity mode (`sizeof`, category traits, members) stay tainted; `wchar_t`
  stays tainted. A parameter recorded only in identity mode (pattern and all
  valued instances) has its written sites certified in identity mode; any
  other recording uses the full rule.
- *Per-member argument dependence* (2026-12-05,
  [`reviews/2026-12-05-per-member-portability.md`](reviews/2026-12-05-per-member-portability.md)).
  "Depends on" is per template parameter. The classifier records every
  parameter it meets; a cached proof replays its own record; a user class,
  enum or enumerator declared inside a templated entity records every
  parameter of every enclosing template, and a template-template parameter
  used as a template name records itself. A class template is
  *restrictable* when it is a user template at namespace scope without
  parameter packs or template-template parameters, with no partial or
  explicit specialization and no explicit specialization of any member
  anywhere in the TU. Then: (1) `S::M`, `M` a static constexpr data member of a
  restrictable `S = C<a…>` declared in the primary with an in-class
  initializer and no out-of-class redeclaration, certifies the qualifier
  (directly or through user member aliases) only at `dep(M)`, the positions
  of `C`'s parameters that `M`'s pattern type and initializer record (any other
  record: all positions); the instance member's own record must stay within
  `dep(M)`, and a dependent `Q::M` in a pattern is deferred to that member;
  (2) an instance's contexts are certified at the positions of the recorded
  parameters when every recorded parameter is attributed to a context, a
  restrictable class specialization at exactly its positions, every other
  context in full; otherwise all in full; (3) a written site is certified at
  the needed positions (a used default must be closed), and the parameters
  its arguments record are attributed to the site's contexts the same way;
  alias-template sites and pack expansions use the full rule; (4) a
  CTAD-formed restrictable specialization is certified at the needed
  positions only if every user guide accepting the attempt's count (used or
  not) yields, at each needed position, a closed portable argument equal to
  the deduced one, or a guide type parameter taken by value (`T`/`const T`)
  from exactly one source whose decayed type is the deduced one, that source
  being certified; copy, aggregate, implicit-constructor and hypothetical
  `C()` candidates of that count, braced attempts and the inherited-guide gate
  value `formed by checking compiler` use the full rule. Report reasons are
  unchanged.
- *CTAD provenance* (user, 2026-12-04, Stage 1 of
  [`reviews/2026-12-05-ctad-provenance.md`](reviews/2026-12-05-ctad-provenance.md)).
  A specialization formed by class template argument deduction is certified
  through every attempt in the TU that deduced it: variable declarations
  (parenthesized, braced, copy or none), functional casts, temporary objects,
  dependent constructions and `new`, each with its *source* arguments (never
  the selected constructor's arguments after default insertion). Every
  placeholder must belong to such an attempt, otherwise its specialization
  (or template) has no provenance (`CTAD: unaccounted placeholder`). Clang
  does not record the selected guide, so every used guide specialization
  returning the specialization that accepts the attempt's argument count is
  certified: a *user guide* (not from a macro) has its parameters bound to the
  source arguments as for a function template call (qualified dependent names
  supply nothing, aliases are looked through, packs and anything else fail),
  each source certified as a deduction source and the written return type
  certified with the deduced values substituted (so `range_value_t<R>` needs a
  registered container); an *implicit guide* of a constructor of the primary
  template binds the class parameters from the constructor's written
  parameters or the class template's written defaults; the *copy deduction
  candidate* certifies its argument. Braced attempts are certified only for
  the element phase (no `std::initializer_list` parameter). Out, with the
  reason reported: alias templates and aggregate deduction (`CTAD: alias
  template`, `CTAD: aggregate deduction`), range-for declarations (deduced from
  `*begin`, no written argument: `CTAD: range-for declaration`), pack
  expansions, designated initializers, array `new` and attempts in system
  code. Enclosing instances are traced as for written sites. Deduction
  sources additionally admit a *lambda-expression*, directly or through an
  `auto` local (or a copy of one): its closure type is a unique class whose
  identity and category the language fixes, and everything an implementation
  may vary is observable only through tainted traits. Not admitted: a
  capture-default, or a lambda in a default argument, default member
  initializer, template head or requires-clause, alias template, or
  unevaluated operand (`decltype`, `sizeof`, `noexcept`, `typeid`,
  requires-expressions, concept-ids). Closure identity is the
  lambda-expression in its enclosing specialization; captured values never
  gain provenance. Library types stay unstable (`std::plus<>`,
  `std::vector<T>` outside the element rows).
  *Inherited-guide gate* (risk control): with C++23 P2582, GCC ≥ 14 forms
  guides from inherited constructors and base guides; the parse's Clang does
  not (Clang ≤ 22.1.8 measured; the LLVM 23.1.5 AST has no inherited guide
  kind). An attempt on a class that inherits constructors is certified only if
  (a) the judge forms none (`inherited-CTAD gate: absent on judge`: GCC ≤ 13,
  or GCC in a dialect before C++23, or Clang ≤ 22), (b) the checking compiler
  forms them (`formed by checking compiler`: GCC ≥ 14 with `__cplusplus` ≥
  202302L), or (c) every inherited candidate (each base constructor, each
  base guide, and arities 0 and 1 for the base's copy and default candidates;
  no inheritance chains) is arity-dead at the attempt; otherwise
  `CTAD: inherited-guide gate`. The gate uses the profile's compiler major and
  dialect, not `__cpp_deduction_guides`, whose recorded value (201907L for the
  shipped GCC 14.2 and 15.2 profiles) does not track P2582 (2026-12-04 probes:
  GCC 13.5 none; GCC 14.4, 15.3, 16.2 in C++23 only). Treating a compiler as
  forming them only withholds provenance. The gate is part of the serialized
  worker input (protocol 20) and reported as `inherited-CTAD gate: <value>`.
  Only attempts in the parse are certified; widened A6 (§1.3) is what
  excludes judge-only system headers that perform CTAD on a user template by
  name. D3j's R-reachability quarantine (below) relies on it too.
- *Target-equal facts.* With a profile snapshot, the worker compares Clang's
  parse predefines with the judge's initial facts for
  `__SIZEOF_{SHORT,INT,LONG,LONG_LONG,POINTER,SIZE_T,WCHAR_T,FLOAT,DOUBLE,LONG_DOUBLE}__`, `__CHAR_BIT__`,
  `__{SIZE,PTRDIFF,INTMAX,INT8,UINT8,INT16,UINT16,INT32,UINT32,INT64,UINT64,WCHAR,CHAR16,CHAR32}_TYPE__`,
  `__CHAR_UNSIGNED__`, `__SIZEOF_INT128__`, `__BYTE_ORDER__` and the `__LDBL_*`
  format macros. If all are equal and known, `sizeof` of exactly those builtin
  types (not `bool`, not alignment), builtin integer identity and integer
  widths are portable, and so are `std::numeric_limits<T>::{min,max,digits,
  is_signed}` for those builtin integer T (registry rows marked
  target-equal); otherwise the strict rules
  above apply. Under target-equal facts the library typedefs `int8_t`,
  `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`,
  `uint64_t`, `size_t`, `ptrdiff_t` and `intmax_t` declared at global scope or
  in `std` *by a standard header* are their builtin type (Codex reviews of
  `bfd8c31` and `ec1db66`): every redeclaration lies in a file that header
  search found through one of the compiler's own system directories
  (protocol 22's `compilerSystemDirectories`; the search entry is the file's
  name minus the spelled include, a quoted include may also resolve beside a
  validated includer, never by containing-directory prefix), whose real path
  is under no command `-I`/`-isystem`/`-iquote` root, reached only through such
  files from an `#include <H>` with H on the standard-header list. A command
  root equal to, inside or containing a compiler directory (real paths)
  disables the rule for the run, and so does any user-command or profile
  argument outside a positive allowlist (`-std=`, `-O*`, `-g*`, `-W*`, `-w`,
  `-pedantic*`, `-pipe`, `-fno-exceptions`, `-fno-rtti`, the harmless link
  options, `-D`/`-U` of non-reserved names, and `-I`/`-iquote`/`-isystem`
  with literal paths, which are never compiler directories), a response file,
  or a search-path environment variable (`CPATH`, `C_INCLUDE_PATH`,
  `CPLUS_INCLUDE_PATH`, `GCC_EXEC_PREFIX`, `COMPILER_PATH`, …); the compiler
  directories then come only from a probe of an allowlisted command. Beneath
  the embedded Clang resource directory only the shipped embedded headers,
  found through that entry, qualify, and a command root overlapping it
  disables the rule too. User
  redeclarations, vendor headers and symlinks into command roots never
  qualify. The same provenance gates `std::string` below and the existing
  category relaxation for `intN_t`. The builtin must be exactly the type the
  parse's own predefine spells (`__UINT32_TYPE__` for `uint32_t`, …); the
  compared facts make that the judge's predefine. That the judge's
  `<cstdint>`/`<cstddef>` typedefs equal its compiler's predefines is an
  implementation fact (GCC defines these macros as the typedefs' underlying
  types; its testsuite checks the system `<stdint.h>` against them), already
  relied on before 2026-12-05 for `int64_t`, `int32_t` and `size_t`; a
  violation fails at a tripwire. Library-computed typedefs
  (`std::uint_fast32_t`, `uintmax_t`, iterator difference types,
  `make_unsigned_t`) and typedefs of other namespaces stay tainted either
  way. Without a profile, strict.
- *Vetoes* (the arm is kept): the condition is a declaration
  (`if constexpr (constexpr bool b = …)`); the arm or the condition crosses a
  macro invocation or contains a source directive; the arm contains a
  lambda-expression (closure type numbering, and so `typeid(…).name()` of later
  closures, can change); the enclosing function is a coroutine (a discarded
  `co_return` still makes it one, so removal would change semantics; coroutines
  already disable pruning, D3a); the arm lies inside a lambda with a capture-default (implicit capture is decided
  syntactically, including in discarded statements: removal changes closure
  layout and copy side effects; GCC and Clang even disagree on non-template
  arms); before C++23, a non-dependent arm encloses a `static`/`thread_local` or
  non-literal variable definition, `goto`, `try` or `asm` (implicit
  `constexpr` of lambdas and hence constant vs dynamic initialization changes;
  measured with Clang `-std=c++20`); the arm contains an immediate invocation or
  a reference to a `consteval` function, including implicit constructor and
  conversion calls (immediate escalation, P2564); in a non-template context,
  the arm contains a `return` in a function that returns a class type by
  value (NRVO candidate analysis may consider discarded returns, which makes
  copy elision observable); `--no-assume=instantiation-effects` is set and the
  arm's non-dependent constructs name a template specialization (removal
  drops an implicit instantiation; under A11 and A7 that is harmless).
- *Well-formedness gate (CWG2518).* A tripwire with a value-dependent
  condition (then-arm or else-arm) is reachable only when its assertion fails, so before the CWG2518
  resolution (which folded in P2593R1 and was accepted as a DR in February
  2023) the substatement admits no valid specialization and is formally
  ill-formed, no diagnostic required. Replacements are made only when both the
  profile's judge compiler and the selected checking compiler are listed as
  applying CWG2518 in the profile's dialect. The rows (verified 2026-12-02):
  Clang ≥ 17 — Clang 17 release notes ("Implemented CWG2518 which allows
  `static_assert(false)` to not be ill-formed when its condition is evaluated
  in the context of a template definition") and Clang's DR status page
  (2518: Clang 17); all dialects is Clang's stated DR policy, not a statement
  for this issue. GCC ≥ 13 — GCC 13.1.0 `gcc/cp/ChangeLog`, 2023-02-18, Jason Merrill,
  "DR 2518 … * semantics.cc (finish_static_assert): Don't diagnose in template
  context." The entry has no dialect check, and it is absent from the 12.1.0
  ChangeLog. Locally GCC 15.2, GCC 16 and Clang 22.1.8 accept
  `static_assert(false)` in a dependent discarded arm with
  `-std=c++17/20/23 -pedantic`. All shipped profiles (GCC 13–16) qualify. Non-template and non-dependent tripwires are unaffected (their
  assertion holds by the removal's premise) but follow the same gate for
  simplicity. Without a profile, or with an unknown compiler version, D3g
  makes no replacement.

The replacement keeps `if constexpr (C)` (an init-statement stays and is not
copied into the tripwire; its names are in scope in both arms) and the live
arm. A dead then-arm becomes `static_assert(!static_cast<bool>(C));`, a dead
else-arm (or a whole dead `else if constexpr …` chain after `else`) becomes
`static_assert(static_cast<bool>(C));`, where C is a byte copy of the condition.
`static_cast<bool>` is the condition's own contextual conversion. A bare `!(C)`
could select a user `operator!` (for example on an enum), which could negate
wrongly and silently, or assert falsely in a non-template arm. Replacement
ranges are disjoint: a replaced arm subsumes every decision nested in it (those
are dropped, not counted), and a dead `else`-chain is one range. A discarded substatement is not
instantiated ([stmt.if]); discarded `return`s do not deduce ([dcl.spec.auto]);
odr-use in a discarded statement requires no definition; labels in it are local.
So for every instance the parse saw, the replacement changes nothing, and if
any compiler instantiates a replaced arm its assertion fails at compile time
(function bodies are never an immediate context). Hence the pruned build in
the checking configuration (§4.6) proves, for that compiler, library and
target, that no replaced arm is selected; A16 covers only the gap to the judge.
Unwrapping a live arm and bare deletion are not used: both are silent if A16
fails.

Retention runs as if replaced arm text were absent: rule 2 skips identifier
tokens in replaced arm ranges (like generated markers), and rules 4–6 and D3e
rules 5–6 skip AST subtrees and dependent names in them. Tripwire text names
only what the surviving condition names. Removing arms only removes text and
instantiation triggers, so decisions made on `flat` remain valid for the
output. After the fixpoint, the arms whose tripwire is not shorter than the
arm are restore candidates. Retention is recomputed once with all candidates
restored. If the kept set is identical, they are restored; otherwise none is.
Several removed arms can jointly hold every reference to a family, so no
per-arm "last reference" test is used.

`--no-assume=discarded-arms` keeps every arm, makes no D3g analysis visible in
retention, and gives byte-identical output to the policy without D3g. The
setting is part of the serialized worker input (protocol 14), like A11, A12 and
D3f. Enabled analyses report `A16 discarded-arms` and the counts of §4.9 even
without a replacement.

**Constrained-out constructors (policy D3h, A18).** A constructor or
constructor template of a user class template (primary, partial specialization
or member class of one), other than a default, copy or move constructor, is
*removed* together with its out-of-line definitions (by Clang declaration
identity) when a top-level `&&` operand C of its requires-clause (trailing or
on its own template head; parentheses are looked through, concept-ids and
type-constraints are not opened) depends only on the enclosing class
templates' parameters, is portable under the D3g condition and argument rules
(including target-equal facts), has a value in at least one specialization,
and is unsatisfied in every specialization of that class definition the parse
forms (instantiated or only declared; one that cannot be evaluated keeps the
constructor). It is kept, with the reason reported, unless all of these hold:

1. *Closed specialization set* (risk control): the class template is not an S3
   seed, and no entity reachable from the D3g seeds names it with arguments
   other than those of the current specialization.
2. At least one user-declared constructor remains in the class definition.
3. If a removed constructor is `constexpr`, a `constexpr` constructor or
   constructor template that is not a copy or move constructor remains
   (literal-type status).
4. *Inheriting constructors* (amended 2026-12-03). The class has no
   using-declaration for its bases' constructors. For every user class D that
   inherits this class's constructors (`using X::X`, resolved per
   specialization; an unresolvable dependent using-declarator keeps the
   constructor): the constructor's inherited guide is *arity-dead* at every
   class template argument deduction attempt on D (including alias CTAD;
   rule below, amended 2026-12-04); after removal the class
   keeps a constructor that is not a default, copy or move constructor, so D
   still has inherited constructors; if a removed constructor is `constexpr`,
   D declares no constructor of its own (none can hide a surviving inherited
   one) and the class keeps a `constexpr` inheritable constructor, or D
   declares its own `constexpr` constructor that is not a copy or move
   constructor; no user class inherits D's constructors in turn; and the base
   specialization D derives from is one of the class's formed
   specializations. An inherited constructor keeps the base constructor's
   constraints, so it is non-viable in D exactly where it is in the class
   (measured: a hidden inherited `constexpr` constructor changes D's
   literal-type status on Clang 22, hence the no-own-constructor rule).
5. The implicit guide formed from the constructor (for the primary
   template) is *arity-dead* at every class template argument deduction
   attempt on the class, including alias-template deduction (amended
   2026-12-04, replacing "no CTAD"). An implicit or inherited guide has the
   constructor's function parameters, so a guide that cannot accept an
   attempt's argument count is never viable there, on any compiler, with or
   without P2582. The accepted counts are a conservative superset: a guide
   accepts its required parameters (after defaults on any redeclaration) up
   to all; a constructor with a function parameter pack or `...` is never
   arity-dead; an attempt counts its source arguments, a braced initializer
   both its element count and 1. Attempts are counted everywhere in the TU
   (uninstantiated, discarded and unevaluated code included); every
   placeholder must belong to a recognized attempt, and a pack expansion,
   designated initializer, range-for declaration, class-type non-type
   template parameter, array `new`, attempt in system code, guide
   specialization without a recognized attempt, or template-template
   parameter placeholder (all templates passed as template-template arguments)
   makes the target's arity unknown (`class template argument deduction:
   unknown arity`). Reasons: `class template argument deduction: arity N`,
   `… parameter pack or ellipsis`, `inheriting constructors: CTAD on D (…)`.
   Attempts only a judge-side system header would make are excluded by
   widened A6 (§1.3; Codex counterexample: a judge header spelling
   `X x(static_cast<int*>(nullptr), 0);` would need the removed
   `X(T*, int)`), and D3j's R-reachability quarantine relies on it too.
6. The constructor has no explicit specialization or explicit instantiation,
   and no friend declaration names it.
7. The declaration and C cross no macro invocation and contain no source
   directive; the declaration contains no lambda-expression outside the
   constructor's function body and ctor-initializer (default arguments,
   template parameters, constraints, parameter types). Closures in the body
   and ctor-initializer are numbered within the constructor's own mangling
   context (Itanium ABI), so removing the whole constructor renames no other
   closure type (measured with GCC 15.2 and Clang 22: unchanged `typeid`
   names for class-scope, member-initializer and namespace-scope lambdas).
8. C names neither the class nor its injected-class-name and needs no complete
   class: only template parameters and static constexpr data members whose
   initializers obey the same rule.

For each class definition with removals and each distinct C, the tripwire
`static_assert(!requires { requires (C); });` is inserted before the
definition's closing brace; it tests satisfaction exactly as the constraint
does and runs whenever that definition is instantiated, which every use of a
constructor requires. A constructor that is non-viable in every
specialization is never selected and, unlike an ordinary member function, has
no name an expression can use as an overload set; conditions 2–6 cover the
remaining observations (implicit members, aggregates, literal types,
inheriting constructors, CTAD). Removal drops only text and instantiation
triggers (A7, A11). Retention skips removed ranges as for replaced D3g arms.
The fallback ladder's second rung is "pruned without A16 and A18".
`--no-assume=constrained-out-members` gives byte-identical output to the
policy without D3h. Ordinary member functions are out of scope: their names
denote overload sets observable through `decltype`, address-of and deduction
(review findings with GCC and Clang repros).

**Never-instantiated bodies (policy D3i, A19).** The source-written body (a
compound-statement or function-try-block; never `= default`, `= delete` or an
implicit member; a ctor-initializer stays) of a user function template, member
function of a class template or of a member class of one, or constructor or
destructor of such a class, is *stubbed* to `{static_assert(false);throw;}`
when its pattern has a definition and no instantiated definition exists after
Clang has drained its end-of-TU pending instantiations. Out-of-line
definitions are the same entity. The body is kept, with the reason reported,
unless all of these hold:

1. The entity is not reached from the D3g seeds (R, S1–S4, completed-body
   cutoff) — risk control, as for D3h.
2. It has no deduced return type (`auto`, `decltype(auto)`, placeholder
   trailing return).
3. It is not virtual, not a coroutine, not a lambda call operator (generic or
   not; implicit captures are decided from the body), not a member of a local
   class, not a friend defined in a class.
4. Neither it nor an enclosing class is explicitly instantiated, and it has no
   explicit specialization.
5. If it is `constexpr` or `consteval`, the judge's dialect is C++23 or later
   (before P2448 a constexpr template whose every specialization cannot be
   constant-evaluated is ill-formed, no diagnostic required).
6. The body crosses no macro invocation and contains no source directive.
7. The CWG2518 gate holds for the judge and the checking compiler, as for D3g.

Bodies whose stub is not shorter are restore candidates, decided as for D3g
arms: after the fixpoint they are restored together if restoring them leaves
the kept set unchanged, so a short body stays stubbed only when that frees
declarations. Retention skips the replaced
statement as it skips replaced D3g arms; ctor-initializers, default
arguments, exception specifications, constraints, `explicit(bool)`,
attributes and default member initializers keep their references. Removing a
body removes only text and the implicit instantiations its non-dependent
constructs triggered, whose effects A7 and A11 exclude. The fallback ladder's
second rung becomes "pruned without A16, A18 and A19" (with D3j below,
"… A19 and D3j").
`--no-assume=uninstantiated-bodies` gives byte-identical output to the policy
without D3i.

**Arity-dead deduction guides (policy D3j)** (user, 2026-12-04, "All,
staged", Stage 2 of
[`reviews/2026-12-05-ctad-provenance.md`](reviews/2026-12-05-ctad-provenance.md)
Part B, §7 and §8). A written user deduction guide G of a class template C
(a declaration in user code, not from a macro, not in a system header) is
*removed*, as text, when no class template argument deduction attempt that
could consider G exists. A guide that cannot accept an attempt's argument
count is not viable there ([over.match.viable]/2; deduction fails first);
overload resolution only compares viable candidates, so removing it changes no
outcome, successful or failed, evaluated or not, on any compiler. Unlike the
shelved A13 ("unselected" declarations), the evidence is a universal fact
about all attempts, not the absence of a reference. **There is no tripwire**:
a removed guide that a judge-side attempt would have selected is a silent
change, so the analysis must be complete or fail closed. G is kept, with the
reason reported, unless all of these hold:

1. *Every attempt is counted.* The attempt accounting of D3h conditions 4/5
   (same visitor): every CTAD attempt in the TU (variable declarations with
   or without initializer, copy-list and braced initialization, functional
   casts, temporaries, dependent constructions, `new`), in any context
   (uninstantiated templates, discarded statements, `decltype`, `sizeof` and
   other unevaluated operands, requires-expressions, default and template
   arguments). Each attempt counts its *source* arguments; a braced
   initializer counts both its element count and 1; the targets are C itself,
   alias templates resolving to C, and every class inheriting C's
   constructors, transitively (P2582 forms the derived class's guides from
   C's guides with the same function parameters). Every placeholder must be
   the placeholder of an understood initialization. Unknown arity (all of C's
   guides kept: `class template argument deduction: unknown arity`): a range-for
   declaration (deduced from `*begin`), a class-type non-type template
   parameter (`template<C x>`), a pack expansion, a designated initializer,
   array `new`, an attempt in system code, an alias-template attempt, an
   unmatched placeholder or guide specialization, and a template-template
   parameter placeholder (every template passed as a template-template
   argument). An unresolvable placeholder target or inheriting
   using-declaration keeps every guide in the TU (`unresolved target`,
   `inheriting constructors: unresolved`).
2. *Arity.* G accepts a conservative superset of counts: required parameters
   (after default arguments) up to all, a function parameter pack possibly
   empty, `...` unbounded. G is arity-dead if no counted attempt's count is
   accepted (`class template argument deduction: arity N [(CTAD on D)]`).
3. *R-reachability quarantine* (Codex finding 1; made conservative by
   construction after the Codex review of the first implementation, which
   found three escapes: a template parameter default, an unused partial
   specialization and a callback body). C is kept whole if C, a class or
   class template enclosing C, or a class inheriting C's constructors is
   *reachable*. Seeds are everything passed to system code: the classes of
   R (§4.7 D3g system use) and their ADL-associated classes, every argument
   of a system class, function, variable or alias template specialization or
   concept-id (written or deduced, also in dependent code), the argument and
   callee types of every call whose callee is not a resolved user function
   (system functions, function pointers, callable parameters, dependent
   calls) and of every system or dependent construction, the templates passed
   as template-template arguments (S3), and the S1/S2 seeds. No trait is
   exempt: R exempts category-only standard traits (`is_same`) because D3g
   has a tripwire, D3j has none. A reachable declaration is traversed whole,
   as written (patterns, also never instantiated): template parameter lists
   and defaults, constraints, bases, all members including nested classes and
   friends, every member function body whatever its return type, out-of-line
   definitions, default arguments, default member initializers and exception
   specifications; a reachable member brings its whole class. Any reachable
   template (class, function, variable, member templates of each), member
   function, static data member or member class brings every partial and
   explicit specialization of it declared anywhere in the TU, each traversed
   as an independent declaration with its own signature, initializer, body
   and deduced return type; normalizing a specialization or instantiation to
   its pattern only adds the pattern, never replaces the specialization
   (Codex round 2: `template<> auto hidden<API>(API) { return H<int>(0); }`,
   `template<> inline auto hidden<API> = H<int>(0);`). A reachable class
   template also brings all its user deduction guides (template heads,
   defaults, constraints, signature and return type: `K(int) -> K<H<int>>`).
   Roots additionally include every user partial or explicit specialization
   of a system template or system member (`std::hash<API>`,
   `std::tuple_element<0, API>`, `formatter`, `tuple_size`, iterator
   traits), selected by system customization lookup, and every user
   declaration placed in a system namespace (Codex round 3). Concepts,
   using-declarations, `using enum`, friends and namespace-scope variables
   with their initializers are traversed when reached. Traversal model
   (Codex round 4, after four rounds of "one declaration chosen where the
   language allows several"): a reached or traversed declaration brings
   all its redeclarations (each template head with its parameters, defaults
   and constraints, every definition in or out of class), its described
   template and that template's redeclarations; templates are traversed
   with every instantiation and specialization Clang formed as well as the
   pattern, never one in place of the other; a declaration nested in a
   function (local class, lambda closure, static local) brings both its
   pattern and its instantiated form and the template arguments of every
   enclosing function or class specialization. The enclosing function's
   body is not reached: system code given a local class or closure can name
   only its members (traversed, captures included), and reaching `main`
   whenever any lambda in it is passed to `std::sort` would quarantine
   every template used in `main` (measured: all atl gains lost)
   (`make<H<int>>()` returning a local class with `using value_type = T`;
   `template<class T, class U = H<int>> U API::value = U(0);`).
   Every user declaration, type and template referenced anywhere in that text
   becomes reachable, to a fixpoint; a dependent name (`T::x`, `t.f()`,
   `typename T::type`, `T::template X`, unresolved calls) reaches every user
   declaration with that name. A name that cannot be resolved this way
   quarantines every guide in the TU (`system reachability unresolved`).
   Reasons: `system-reachable class template`, `member of a system-reachable
   class`. The quarantine is sufficient only because of widened A6 (§1.3):
   judge headers refer to user templates only through what is passed to them
   and never spell a user name, so a judge-only attempt is either visible in
   the parse or made on a template reachable from what was passed.
4. *Aggregate deduction.* The aggregate deduction candidate exists only while
   C has no user guide. C is kept whole unless the primary template's
   definition declares a constructor or inherits constructors (C++20
   aggregates; dependent bases cannot change that; constructors are never
   removed below D3h's survivor rule and are not D3e units), so an undefined
   C keeps its guides (`aggregate deduction possible`).
5. G crosses no macro invocation, contains no source directive and no
   lambda-expression (closure numbering), and spans exactly its declaration
   through the terminating `;`. Under `--no-assume=instantiation-effects` a
   non-template guide, or one whose signature names a non-dependent template
   specialization, is kept: removing it drops the instantiations its
   declaration triggers (A7/A11 otherwise).

Implicit guides and the copy deduction candidate are not source text and are
never affected. A removed guide keeps its family union with C (retention is
unchanged for C); dependency extraction and rule 2 skip its text as for
removed constructors, so names spelled only in removed guides (return-type
traits, helper templates) can be removed too. Removals add no text and are
never restoration candidates. The decision runs on the final AST before
dependency extraction; it needs no constraint probe, so both D3h passes
compute it identically. The setting is part of the serialized worker input
(protocol 21; 22 adds the compiler system directories, §4.7 target-equal facts). `--no-assume=arity-dead-guides` gives byte-identical output to
the policy without D3j. Enabled analyses report `D3j arity-dead-guides`
among their policies, and `A6` whenever a guide is removed. The fallback
ladder's second rung, "pruned without A16, A18, A19 and D3j", also disables
D3j: a build failure there indicates an accounting bug, not an assumption
violation.

**Keep rules**, to a fixpoint:

1. **Roots:** `main`; `// distill: keep`; `--keep`; anything referenced from
   `asm` or by `alias`, `section`, `used`, `constructor`, `destructor`, `weak`,
   `visibility` attributes (an `asm` or attribute form `distill` can't
   interpret disables pruning); replacement `operator new`/`delete`; pinned and
   never-removed families; the root kinds above; **every variable with static
   or thread storage duration** (namespace scope, static data member, or function-local
   `static`/`thread_local`, the last through its enclosing function) **not on the
   inert whitelist** (R3-3). The whitelist is positive: a variable of scalar
   type (arithmetic, enum, pointer) or array of scalars, whose initializer is
   absent (zero-initialization) or a constant expression built only from
   literals, enumerators, other whitelisted `const`/`constexpr` variables,
   `sizeof`/`alignof`, and built-in arithmetic, comparison, logical, bitwise,
   conditional and cast operators — no function calls of any kind (not even
   `constexpr`), no `++`/`--`, no assignment, no lambdas, no temporaries, and
   no macro from a system header other than the numeric-limit and constant
   macros of `<climits>`, `<cstdint>`, `<cfloat>` and `<cstdio>`'s `EOF`
   (their judge replacement lists can't be seen, R4-H). The type must be
   spelled with builtin type keywords, or be a *syntactic* alias chain: each
   link a user `typedef`/`using` whose right-hand side is spelled with builtin
   type keywords or names the next link directly — no templates, `decltype`,
   dependent or member types anywhere in the chain (R5-2) — or `std::size_t`,
   `std::ptrdiff_t` or a standard C/C++ integer/size typedef. Imported scalar
   typedefs represented by `UsingType` are followed too; written type-qualified
   member selections remain conservative even when locally scalar.
   Policy **D3d-3**, under A7, additionally exempts defining `constexpr`
   variables with static storage, no thread storage, volatile/reference type or
   variable attributes, when `safeSystemMacros` holds and either:
   (a) their expanded, as-written type is builtin arithmetic, ignoring cv
   qualification only, even with a value-dependent initializer; or
   (b) their written type directly names a complete, named, non-local,
   non-template, non-dependent user class, not a union or specialization, with
   no bases, non-static data members, user-declared special members, virtual
   functions or attributes, a trivial destructor and an empty list initializer
   (`{}` or `= {}`). Classes nested in templates/specializations are excluded.
   This added exemption rejects aliases, `auto`, `decltype`, parameter-typed
   members, pointers, arrays and enums; the original whitelist still applies
   independently. Implicit instantiations use the pattern's written type;
   explicit specializations are classified from their own declarations.
   Neither exemption erases attribute roots or skips ordinary dependency
   traversal. Everything else remains a root, including `constinit` or thread
   storage outside the original whitelist. See the
   [soundness review under A7](reviews/2026-11-18-constexpr-inert-roots.md#under-a7-2026-11-18).
   A function-local variable without static storage is never a root by itself.
2. **Name rule:** a family is kept if one of its indexed names appears as an
   identifier token in the kept text outside the family itself (kept
   families, macro definitions, unparsed branches, all never-removed text).
   Literal suffixes count as the name of their `operator""`. Comments and
   string literals don't count. The rule reads source tokens; names that
   only pasting produces are found by rule 4 in the parse, and pasting that
   involves predefined macros is excluded by the preconditions.
3. **Association rule:** a non-member function or specialization family is
   kept if its signature or template arguments name a kept user record or
   enum, except eligible namespace-scope function families under D3f above.
   This exception narrows only forward retention, never rule 6's potential
   type-association edges.
4. **AST edges:** every declaration referenced from the AST of a kept
   family. Covered constructs are enumerated and tested (D3-1-5):
   expressions, types, base classes, default arguments and default template
   arguments, constraints and requires-expressions, implicit special members,
   constructors, destructors and conversions called implicitly, template
   patterns and their known instantiations (instantiations map to their
   primary; user specializations keep their own identity), and the instantiated
   bodies of system templates traversed for references back to user
   entities. Callbacks follow from these edges (a function passed as a
   value is referenced where it is passed).
5. **Dependent names** (D3-2-4): for every unqualified dependent call name
   in a kept user template pattern (including names produced by user-only
   pasting, from the AST), every user non-member family with that name
   anywhere in the translation unit is kept, hidden friends and later
   declarations included, without filtering by Clang's viability or the
   instantiations it saw. A construct the traversal doesn't support
   pins its family; if its dependencies can't be bounded, pruning is disabled.
6. **Instantiation effects** (policy **D3d-7**): preserving a template's
   definition does not preserve the code that instantiates it. Effect sources
   are static/thread storage definitions in template contexts outside rule 1's
   inert exemptions and the additional storage proofs below, interpreted
   attribute roots in template contexts, and
   template entities referenced by interpreted assembly/alias symbols
   (retaining their patterns alone need not emit the referenced specializations).
   Rule 1's roots are unchanged. Under A11, constexpr variables of any scope
   or type and all block-scope static/thread variables are not storage effect
   sources. Constant initialization has no independent runtime effect;
   dynamic initialization of block storage requires control to reach its
   declaration, preserved through ordinary dependencies. A11 excludes constexpr
   destruction (including lifetime-extended temporaries) and destruction of
   block storage whose declaration is never reached. This block exemption is
   an assumption, not a language guarantee inferred from compiler behavior.
   Other static/thread storage is exempt only with an all-target proof of
   constant initialization, no possible non-trivial destruction of its own
   type, and **no lifetime-extended temporary in its initializer**, including
   through aggregate reference members and default member initializers.
   The additional proof uses the existing syntactic constant initializer proof
   and a written, target-stable non-reference scalar/array type or a provably
   trivially destructible user class. User aliases are inspected as written;
   classes must be non-template and all their bases/fields must have provably
   trivial destruction. References are allowed as fields only; their
   initializers still must pass the syntactic proof, which rejects materialized
   temporaries and default member/default argument expressions outright.
   Dependent types/initializers, deduced types, template-selected member types
   and system class selections do not pass this additional proof. Implicit
   specializations use their pattern; explicit specializations are checked
   independently. The original positive inert exemptions remain in force.
   This includes member and nested templates, partial specializations,
   variable and function templates,
   generic lambdas, and out-of-line members. Keep effect sources and every
   family that can reach one in the potential dependency graph of **all**
   families, including otherwise unused declarations and template patterns.
   Edges are identifier-token references to indexed names, AST references,
   dependent-call name matches, type associations, family unions and positive
   system-entity edges. Reverse transitive closure covers aliases, default
   arguments, unevaluated operands, constraints, constant evaluation and
   default member initializers; ordinary forward closure still runs afterward.
   Report these as `instantiation effect: ...`, with the effect source as cause.
   Clang's observed instantiations are positive evidence, never a filter on
   possible triggers. If the reverse closure reaches a user specialization of
   a system template or a free ADL/operator hook, pruning is disabled with
   `unbounded system instantiation effects through ...`: A6 bounds hook names,
   not their incoming library instantiations on another target. Hidden friends
   in record families instead have bounded carrier/association paths only when
   every non-member callable in the family has a direct parameter carrying that
   same record family (optionally through pointers/references; aliases and type
   substitutions do not certify this). This certificate remains necessary when
   a hidden hook reaches a remaining storage or attribute effect, even though
   the friend declaration itself is no longer an effect source. The graph has a
   four-million-edge limit; exceeding it disables pruning. See the
   [instantiation-effects review](reviews/2026-11-20-instantiation-effects.md).

**Under A11 (user, 2026-11-20).** Function friend declarations in templates,
potential class-valued non-type template parameter objects, constexpr variables
and block-scope static/thread variables no longer seed rule 6. Their ordinary
name, type, value and AST dependencies still participate in forward closure.
Non-constexpr static/thread storage outside blocks can still introduce dynamic
initialization or destruction independently of control reaching a declaration;
it remains a source unless positively proven harmless as above. Templated
attribute/symbol roots also remain sources. Reverse closure preserves their
potential triggers, including dormant patterns and target-dependent paths;
unbounded incoming library hooks still refuse. Every enabled pruned artifact
reports `A11 instantiation-effects` alongside A7, even when no family is deleted
(unless disabled by the flag below).

**Without `instantiation-effects` (user, 2026-11-20).**
`--no-assume=instantiation-effects` keeps policy D3e and pruning enabled but
restores D3d-5's function-friend declarations in template contexts and potential
template parameter objects as rule-6 effect sources. The pre-A11 NTTP proofs
remain valid: written scalar/enum/pointer/reference/member-pointer types,
recognized scalar aliases and recursively proven trivial non-template user
classes do not introduce parameter-object destruction. Unknown placeholders,
dependent bindings, system class selections and template-qualified member
types remain conservative, including locally scalar or trivial selections.
All non-inert template static/thread storage, including constexpr and block
storage, is again a source unless the constant-initialization, trivial-type and
no-extended-temporary proof above succeeds. Necessarily-dynamic block locals
are conservatively retained as sources; the optional dynamic-initialization
proof is not used. Rule-1 exemptions, forward/reverse closure, attribute/symbol
sources and refusal gates still apply. This mode needs A1–A7 and A9 where
applicable, plus A12 when member pruning is enabled, but does not need A11. Reports say
`policy: D3e-1, without instantiation-effects`, explicitly record that the flag
disabled `A11 instantiation-effects`, and omit it from relied-on assumptions.
The setting is part of serialized worker protocol version 13 and checked as
immutable input on return. The opt-in exact worker cache (§4.7.1) keys the
complete serialized model; model and policy identity distinguish A11, A12, A14, A15, shorten-names,
idempotent-standard-headers and D3f flag combinations.

**Static invariant:** rule 2 on the final rendered text: no removed family's
indexed name appears as an identifier token. For member units this additional
check applies to individually removed units of kept owners; members removed
with a whole record may share names with retained records. It catches range and editing
bugs without a compiler; it is not an equivalence proof, and it can't see
pasted names.
D3g adds an arm invariant on the final text: every replaced arm range is
absent, and each tripwire consists of the wrapper tokens for its polarity
(`static_assert ( ! static_cast < bool > (` … `) ) ;` or the same without `!`)
around a token sequence equal to its condition's (after shortening, under the
same mapping).

**Measure before refining:** the report gives kept bytes per rule; D3 runs on
the user's library before any rule is made finer, measuring separately the
retention caused by operator roots, using-declarations, class-type globals,
the ADL names, name collisions (`using namespace std` makes `size`, `get`
and `data` common), association, and whole-family aggregation, unique bytes
and transitive causes apart (D3-1-7). Retaining most of a library is an
acceptable first result; rules are weakened only with a soundness argument.

Clarifications from D3a (implementation, reviewed):

- **Dependent member and qualified lookup** (`x.f()`, `x.template f<T>()`,
  `M::op`, `T::value`, `typename Tr::type`) don't disable pruning. D3e's
  lexical/AST/dependent member-name rules preserve function units, including
  out-of-line definitions and specializations; non-function members remain
  with their record. The record or enum carrying lookup is reached through
  type carriers (template arguments spelled in kept text, AST edges of seen
  instantiations, return and alias chains, kept bases). With member pruning
  disabled, the prior whole-record closure applies. A system trait's selection
  (`std::conditional_t<sizeof(long) == 4, A, B>`) names every candidate in
  kept text. Template arguments can't name a namespace.
- **Pragmas:** source pragmas stay and pin a family they cross; only the
  audited ones allow pruning: `GCC optimize`, `GCC target`,
  `GCC push_options`/`pop_options`/`reset_options`, `GCC diagnostic`,
  `clang diagnostic`, `pack`, `message`, `warning`, bare `once`. They change
  code generation, diagnostics or layout, never which declarations lookup
  needs. Any other pragma, and any `_Pragma`-generated one, disables pruning.
- **Supported forms are versioned:** the pruning-policy version documents the
  supported attributes, AST forms and semantic options; an unsupported one
  disables the whole analysis (e.g. symbol-bearing attributes, `asm`,
  `va_arg`, GNU statement expressions, computed goto, coroutines).
- **`no_unique_address` (policy D3d-2):** only the standard, argument-free
  `[[no_unique_address]]` spelling is supported, on a non-static, non-bit-field
  `FieldDecl` with verified ownership by its enclosing record. Both empty and
  nonempty member types are allowed, including template and nested records and
  macro-produced attributes. D3e preserves the structural record, all data
  members and excluded special members; the attribute does not root an unused
  record. Ordinary traversal still retains dependencies of member types,
  initializers, constructors and destructors. Expanded tokens and the parsed
  attribute class/context must agree: discarded attributes, arguments (even
  `()`), other declaration/statement contexts, `msvc::no_unique_address` and
  other scoped/vendor spellings disable pruning with `unsupported attribute`.
  The pinned frontend headers/AttrDocs are absent from this source tree, so the
  unaudited `__no_unique_address__` spelling remains unsupported. Safety follows
  from preserving layout-relevant declarations and their dependency closure,
  without assuming equal Clang/GCC layouts or selecting a particular
  `sizeof`/trait branch. Removable nonvirtual function members cannot affect layout.
- **Function code-generation attributes (policy D3e-1, 2026-12-25):**
  `noinline` (`NoInlineAttr`), `cold` (`ColdAttr`), `flatten` (`FlattenAttr`)
  and GCC's argument-free `malloc` (`RestrictAttr`, GNU or `gnu::` spelling),
  in every `[[gnu::...]]`/`__attribute__((...))` spelling, on a function
  declaration. They affect only code generation of the declaration they are
  attached to: they reference no other declaration, root and retain nothing,
  and are kept or removed together with their declaration. Statement contexts
  stay unsupported (GCC has no statement form; Clang's statement
  `[[clang::noinline]]` disables). GCC's `malloc(deallocator[, index])` names
  another function, which pruning could remove, so it disables pruning with
  `unsupported attribute`: in LLVM 23 it is a `RestrictAttr` with a
  deallocator, but Clang discards some forms after a warning (empty `()`, a
  non-pointer return type), so the expanded-token audit also refuses any
  parenthesized `malloc`/`__malloc__` attribute spelling. Only outer attribute
  names are audited, so an attribute construct nested inside another
  attribute's tokens (a `__attribute__` or `__declspec` keyword, or two
  consecutive `[` tokens, which C++ reserves for attribute specifiers;
  subscripts never form them) disables pruning for every attribute. `hot` is
  not audited and still disables.
- **Paste provenance** may be over-approximated by the whole enclosing macro
  invocation; uncertainty disables pruning.
- **Inertness:** the whitelist is an upper bound; the implementation
  recognizes a positive syntactic subset (no constant evaluator) and reports
  the rest as not inert.
- **Ownership:** a shared syntactic unit has one physical owner and several
  unioned retention obligations; bytes are counted once.
- **Keep requests** bind to physical declaration occurrences; a request that
  can't be bound disables pruning, never drops the request.
- **Attribution:** family-owned and structural bytes are reported apart; the
  primary cause is a deterministic policy attribution, not a minimal proof.
- **Registry:** an unverified row is kept conservatively with its
  verification status; it never justifies removing a same-named user hook.
- **Parse:** the extractor uses Clang's cc1 directly; it sets the driver's
  parsing defaults explicitly (`-fgnuc-version=4.2.1`, exceptions, math
  errno, deprecated macros) and registers builtins before parsing.

Clarifications from D3c and D3d (implementation and first measurement, reviewed):

- **Registry editions:** the A6 registry audits C++11, C++14, C++17, C++20 and
  C++23 (N3337, N4140, N4659, N4861, N4950), GNU spellings normalized to their
  edition; other editions (e.g. `c++2c`) disable pruning until audited.
- **Attribute roots:** an interpreted attribute (`constructor`, `destructor`,
  `used`, `section`, `weak`, `visibility`, asm labels) roots its declaration's
  family; `alias` also roots its resolved user target. `asm` operands and
  symbols that resolve to user families are roots; uninterpretable forms or
  unresolved symbols disable pruning.
- **Parameters and expression-local declarations** (requires-expression and
  lambda parameters, init-captures) belong to their lexically enclosing family
  and add no indexed names.
- **Checker tests** probe each named check independently; a case may be caught
  by more than one. A `none` case passes both invariants, the build and the
  requested sample runs, and documents a limit.
- **Measurement** attributes unique family bytes to the immediate retaining
  rule, structural bytes apart, and records attempted candidate sizes even
  when the written artifact fell back.

### 4.7.1 Exact worker analysis cache (opt-in, PR J)

`--cache-dir <dir>` selects persistent analysis reuse; a nonempty
`DISTILL_CACHE_DIR` is its default, and `--no-cache` overrides either selection
in any order. Off by default. The parent resolves the directory to an absolute
path and adds `--cache-dir <dir>` to `--internal-prune <input>`. Both executable
entry points use the same implementation. Only the worker reads or writes the
persistent cache. A sibling `input.cache-status` carries the report status back
to the parent, outside stdout/stderr and the unchanged model protocol. A request
that never reaches analysis reports `not stored: analysis not run`; an attempted
worker without a usable status reports `miss`. A successful miss reports
`stored`, or `not stored: <reason>`; a hit reports `hit`. Unselected caching
reports `disabled`. This applies to shortening's analysis requests as well;
the report records the last consumed worker request's status.

**Identity and environment.** The key is SHA-256 of length-framed schema
`cpp-distill-prune-cache-2`, SHA-256 of the executing worker file's exact bytes,
the loaded-code identity described below, the complete input bytes, and sorted
environment name/presence/value triples. Version 1 entries are not reused.
Linux hashes `/proc/self/exe`, retaining the executing inode even if its pathname
was unlinked/replaced; other hosts use the OS-reported executable path. The file
is hashed once per worker invocation. Embedded Clang resource headers, name,
profile and library registries, policy and protocol code are linked into that
executable, so its digest identifies them too. On hosts without an executing-inode
handle, executable replacement must be quiescent during the invocation, as must
other filesystem inputs during an ordinary parse. Failure to identify the
executable prevents lookup/storage. Cache and verification selection variables
are excluded: they cannot change the extraction's result.

The environment audit covers `src/clang` and the pinned cc1 construction path,
not the compiler driver. `constexpr_arms.cpp` reads `DISTILL_D3G_TRACE`; value
`1` prevents caching (trace output can contain process-local pointers). LLVM
23.1.5 `CompilerInvocation.cpp` reads `NO_COLOR` when parsing diagnostic options.
LLVM's Unix `current_path` may use `PWD` after comparing it with `.`; that
initialization is represented by later VFS query results and `PWD` is keyed too.
Diagnostic terminal helpers read `TERM` and `COLUMNS`.
`InitPreprocessor.cpp` and `Preprocessor.cpp` add no environment search inputs;
`PPMacroExpansion.cpp` reads the clock/local timezone for date/time expansion,
and file modification time/timezone for timestamp expansion. `SOURCE_DATE_EPOCH`
is a driver-to-cc1 *argument*, not an environment read by `CreateFromArgs`; cc1
also does not import the driver's CPATH family. The key conservatively includes
all of those values, temporary-directory candidates and locale/diagnostic
settings: `DISTILL_D3G_TRACE`, `SOURCE_DATE_EPOCH`, `TMPDIR`, `TMP`, `TEMP`, `TEMPDIR`,
`PWD`, `NO_COLOR`, `CLANG_FORCE_COLOR_DIAGNOSTICS`, `TERM`, `COLORTERM`, `COLUMNS`, `LANG`,
`LANGUAGE`, `LC_ALL`, `LC_CTYPE`, `LC_MESSAGES`, `LC_TIME`, `TZ`, `TZDIR`,
`CPATH`, `C_INCLUDE_PATH`, `CPLUS_INCLUDE_PATH`, `OBJC_INCLUDE_PATH`,
`OBJCPLUS_INCLUDE_PATH`, `SDKROOT`, `MACOSX_DEPLOYMENT_TARGET`, and
`CLANG_MODULE_CACHE_PATH`. Loader selection is also keyed: `LD_PRELOAD`,
`LD_LIBRARY_PATH`, `DYLD_INSERT_LIBRARIES`, `DYLD_LIBRARY_PATH`, and
`DYLD_FRAMEWORK_PATH`. Unset differs from set-to-empty. Raw environment
values are neither persisted nor reported. The standalone worker consults no
environment default for its cache directory; the CLI always selects explicitly.

A positive allowlist restricts cacheable cc1 arguments to the currently emitted
C++ syntax-only configuration, explicit target triple, dialect, ordered macro
operations, include/resource paths, optimization, character, exception, RTTI and
pthread settings. The no-default-includes syntax-only skeleton and embedded
resource directory are required, and include/resource roots must be absolute,
so driver-style tilde/home and host-default search discovery are outside this
boundary. A new/unknown option makes extraction uncacheable, without
changing the actual invocation. PCH/modules, plugins, native CPU discovery,
VFS remaps, code generation, diagnostic logs, statistics and profile inputs
therefore cannot silently add dependencies. Native probing remains in its
existing bounded parent path; its certified result is serialized input. The
HeaderSearch direct `readlink` path is guarded by a known module-map header;
module-map loading/building is outside this allowlist. Literal pragmas also
use a positive cache allowlist (once, pack, message, GCC/Clang diagnostic,
system_header, dependency and poison, plus GCC visibility/option-stack/target/optimization
and warning/error pragmas). Unknown or operator-generated pragmas in any file
refuse storage. This explicitly covers `#pragma clang module build/load`, which
can invoke ModuleLoader even without `-fmodules`. CompilerInstance's
module temporaries/cache, diagnostic-log and stats output paths are likewise
unreachable here. No driver, FrontendAction or code generator is run. The audit
must be renewed when changing that boundary or the LLVM pin (currently 23.1.5;
the VFS interface was also checked in 22.1.0).

**Filesystem recording.** `extractPass` wraps the existing resource-over-real
OverlayFileSystem in a ProxyFileSystem, on *both* constructor-analysis passes.
The recording is one order-independent set of operation/path/argument/result
observations across both passes; repeated inconsistent results fail the later
revalidation rather than choosing an ordering. Successful results and error
category/code are recorded, including missing directories and missing candidate
headers. The LLVM 22/23 virtual-method inventory is:

| Method | Observation or fail-closed behavior |
| --- | --- |
| `status` | Error or full returned name, type, size, permissions, uid/gid, modification time, physical device/inode identity, external-VFS-name flag. |
| `openFileForRead`, `openFileForReadBinary` | Text/binary mode and success/error; successful opens must name a regular file and record its status. The returned File is wrapped. |
| `File::status`, `getName`, `getBuffer`, `close` | All results; buffers record SHA-256 of the **actual returned bytes**, identifier, requested name/size, null-terminator and volatility flags. Revalidation reopens and rehashes. `File::setPath` forwards but refuses storage. |
| `dir_begin` and iterator increments | Full listing of returned path/type pairs, original enumeration order, initial and increment errors. A replay iterator gives Clang those same results. |
| `getRealPath`, `exists`, `isLocal`, `makeAbsolute`, `getCurrentWorkingDirectory` | Inputs and exact returned results/errors, including output buffers. Working-directory queries are never normalized across different temporary directories. |
| `setCurrentWorkingDirectory` | Forwarded, but makes the run uncacheable because it changes the context of other observations. |
| `visitChildFileSystems`, `printImpl` | Forwarded, but makes the run uncacheable; visitation exposes an unwrapped filesystem. |
| Destructor / RTTI anchor | Lifetime/type bookkeeping; no parse observation. |

Nonvirtual `getBufferForFile`, `equivalent`, `visit`, and recursive directory
iteration dispatch through the covered methods; they cannot bypass recording.
Embedded-tree inode numbers are allocated afresh by InMemoryFileSystem. Only
these IDs are compared modulo renaming to the immutable tree's path identity;
its no-hard-link/no-symlink tree and contents are fixed by the executable key,
so every equality relation Clang can observe is preserved. Physical file IDs
remain exact, preserving hard-link/pragma-once identity. Resource observations
are evaluated on the same freshly constructed overlay, not on the host's
similarly named paths. All metadata and all content observations must match;
restoring a header's size and mtime cannot hide changed contents.

The `src/clang` direct-access audit found one parse-side OS filesystem call:
`constexpr_arms.cpp`'s `llvm::sys::fs::real_path`. It now delegates through a
recording helper, retaining its original *physical* real-path semantics rather
than replacing it with resource-overlay canonicalization. The same native call,
including negative results, is reevaluated at lookup. The environment trace
read is covered above. Path separator/dot operations are lexical, resources
are immutable memory, and the worker's input read is the already-keyed byte
string. There are no other direct std::filesystem/fs reads, clock/random/pid,
locale changes or analysis threads in the extraction sources. Worker entry
path conversion and cache/input/status I/O are protocol plumbing, not hidden
parse inputs. Any future direct observation must join this audit and recorder
or explicitly refuse storage.

**Refusals and protocol.** MacroExpands observes time-macro expansions before
user/system filtering, including macro arguments and pasted/rescanned builtin
names. Expansion of any `__DATE__`, `__TIME__` or `__TIMESTAMP__` refuses storage,
even with a fixed date epoch or a command-line redefinition. Clang diagnostics
of every emitted level, errors in invocation/target/parse, debug pragmas
(which may print directly or include process-local pointers), active tracing,
non-regular opened files, unaudited/generated pragmas, observation/listing limits
and the unrecorded operations
above also refuse. An extraction/serialization failure, process limit or failed
stdout write never stores. Refusing caching does not change the pruning model
or invoke different semantic checks. Only successful, silent analyses can be
stored, so a hit has the exact stdout, empty stderr and zero worker exit status
of its miss. Warnings are conservatively uncacheable to preserve stderr without
serializing/replaying diagnostics. The diagnostic printer still forwards every
message exactly as before. Cache status never enters the model or stderr.

**Lookup, persistence and soundness.** A cache entry contains its key, abstract
observations and exact stdout bytes, with SHA-256 integrity over the complete
length-framed payload. The core component has no LLVM dependency: a worker-supplied
evaluator supplies current observation results. Unknown operations, evaluation
errors/exceptions, unreadable entries, wrong schema/key/filename, malformed
framing and integrity failures are misses. Every matching candidate re-evaluates
all recorded observations; read buffers are rehashed rather than trusting
metadata. Several candidates may exist for one key. After a successful miss,
the worker revalidates its own observations again before storage; inconsistent
observations and filesystem changes detected during analysis prevent storage.
As with parsing directly, correctness requires filesystem inputs to be stable
while observed: this is not a filesystem snapshot or a defense against an
adversary mutating files between individual queries. It does support concurrent
cache writers; they do not mutate analysis inputs.

`src/core/prune/cache_runtime.{h,cpp}` enumerates the worker's loaded code
objects before lookup and again before storage. ELF uses `dl_iterate_phdr`,
macOS uses `_dyld_image_count`/`_dyld_get_image_name`, and Windows uses
`EnumProcessModules`/`GetModuleFileNameW`. The main executable is covered by its
separate digest. Every other object must pass an explicit platform allowlist:

- ELF: exact SONAMEs `libc.so.6`, `libm.so.6`, `libpthread.so.0`, `libdl.so.2`,
  `librt.so.1`, `libgcc_s.so.1`, `ld-linux.so.2`, `ld64.so.1`, `ld64.so.2`,
  or a versioned `ld-linux-*.so.*` loader; the kernel objects
  `linux-vdso.so.1`/`linux-gate.so.1` are handled separately. Both loader paths
  and resolved file paths must be under `/lib/` or `/usr/lib/` (also their
  `32`, `64`, and `x32` variants, including multiarch subdirectories). A familiar
  basename in an arbitrary preload directory is insufficient. Unfamiliar ELF
  runtimes or nonstandard installations conservatively refuse caching.
- macOS: direct `lib*.dylib` children of `/usr/lib/system/`, the OS
  `/usr/lib/libSystem{,.B}.dylib`, `/usr/lib/libc++.1.dylib`,
  `/usr/lib/libc++abi{,.1}.dylib`, `/usr/lib/libobjc.A.dylib` (the OS exception
  runtime used by libc++abi), and `/usr/lib/dyld`.
- Windows: DLLs whose canonical paths are under the canonical Windows system
  directory, with a directory-boundary check and case-insensitive comparison.

Shared LLVM/Clang, non-OS C++ runtimes (including `libstdc++.so.6`), plugins,
and other preloaded/inserted libraries refuse caching with the object's path
in the status reason. Failure to enumerate or identify any object also refuses
caching. This keeps statically linked release builds eligible while making
unexpected dynamic dependencies visible.

The loaded-code identity length-frames each object's path and SHA-256 of its
file bytes in loader order (order can affect symbol interposition). Each file
is hashed at most once per worker process; the second enumeration reuses its
digest and checks size/mtime for changes. Aliases share a canonical-path digest.
Linux's fileless vDSO is identified by `uname` kernel release/version/machine.
macOS always keys `sysctlbyname("kern.osversion")` and the dyld shared-cache
UUID when `_dyld_get_shared_cache_uuid` is available. Images whose actual
mapped headers lie in `_dyld_get_shared_cache_range` use that build/cache
identity instead of hashing unrelated or nonexistent filesystem stubs. If cache
membership cannot be determined, file hashing is required; absent files refuse caching. Checking
mapped addresses avoids mistaking an on-disk override for a cached image.
Other macOS images are file-hashed too. The UUID's unavailability is explicitly
keyed. OS updates and shared-cache changes therefore invalidate reuse.

A changed image list/identity prevents storage. A candidate hit is checked
again after observation revalidation, which could initialize lazy runtime
facilities; changed or forbidden objects discard that candidate and run
extraction without caching. VERIFY recomputation also rechecks loaded code
before accepting its comparison. Runtime library files, including their symlinks,
must remain quiescent from process loading through worker completion, just
like the executable and other parse inputs. Metadata checks are an additional
change detector, not a snapshot of executable mappings or a defense against
concurrent replacement with restored metadata. Neither dlopen plugins nor
transient arbitrary code loading are audited cacheable extraction paths.

For a fixed executable/loaded-code/input/environment, a deterministic parse can
first diverge from its earlier execution only at an external observation. The recorded
result of that query must differ, invalidating the hit. This includes negative
searches before a later successful header: creating a shadowing header changes
an earlier observation. There is no unobserved clock expansion or allowed
side-effecting/nondeterministic subsystem on a stored path. The induction
therefore preserves the parse's control flow and all model bytes. A match permits
returning the earlier stdout; all parent protocol/model validation, retention,
rendering invariants, artifact selection, deadlines and verification builds
still execute unchanged. No pruning assumption is added by this cache.

The layout is `<dir>/cpp-distill-prune-cache-2/<key>/<entry-sha256>.entry`.
Files are published by writing a private `.tmp-*` directory's `entry` file under
the key directory, closing it, then renaming it to the content-derived final
name on the same filesystem. Concurrent identical writers either replace the
same identical bytes or observe that those bytes already exist (Windows);
different header states have different filenames. Readers ignore staging
names and incomplete/corrupt entries. Interrupted writers may leave ignored
staging directories. There is no eviction; the entire directory is disposable
and can be deleted at any time. Cache errors never reject an otherwise valid
analysis. Use a private directory: integrity detects accidental corruption,
not a malicious writer with access to source-derived models and paths.

`DISTILL_CACHE_VERIFY=1` recomputes every hit within the same bounded worker,
compares exact stdout before writing it, and exits nonzero with
`pruning analysis cache VERIFY MISMATCH` on a difference (or `VERIFY FAILED`
if recomputation becomes uncacheable). It does not create another cache key.
LLVM-free tests cover all platform allowlists, loaded object paths/digests/order,
kernel/OS-build/shared-cache identity and loader environment presence, as well
as framing/key identity, binary output, schema/integrity,
corrupt/truncated entries, restored-size/mtime content changes, negative lookups,
unknown/failed evaluators, multiple states and concurrent publication. The
Clang CI harness compares uncached/miss/hit protocol bytes, tests changed and
shadowing headers, all three time macros in system headers, successful and
forced-failing cross-checks, corrupt entries, parent worker integration, and
the real CLI's `--no-cache` precedence. With non-system dynamic dependencies,
that harness instead checks repeated refusal, VERIFY refusal, protocol
equivalence to an uncached run, and absence of cache writes.

### 4.8 Rendering

- Edit ranges are byte ranges in the immutable `flat.cpp` buffer, covering
  complete syntactic declarations with their template prefixes, attributes,
  declarators and terminators (D3-1-9). A range that begins or ends inside a
  macro invocation, shares one with retained text, or touches a retained token
  or source directive, pins every family it touches.
- The output is rendered in one pass from `flat.cpp` plus the deletions.
  Deletions may leave other tokens on a line; a line is removed only if a
  deletion covers all its tokens; a comment is removed only if it lies
  inside a deleted range.
- **Preprocessor trimming** (user, 2026-11-24) runs in the pruned renderer,
  after declaration and empty-shell deletion, in immutable flat coordinates.
  Existing declaration/shell deletions are first checked against all source
  directives, before trimming grants any directive-deletion exemption.
  `idempotent-standard-headers` is a policy justified by C++20
  [using.headers]/2 (16.4.2.3). Keep the first eligible angle include in place
  and remove later occurrences of that exact C++ library-header spelling:
  `<cxxx>` wrappers and headers such as `<vector>` and `<type_traits>`, except
  `<cassert>`, which rechecks NDEBUG. C `.h` headers are never eligible:
  `<stddef.h>` and `<stdarg.h>` can implement `__need_*` partial inclusion.
  The broader A1 header list's GNU extensions (`bits/stdc++.h`, `ext/...`),
  other system headers and user headers are also ineligible. Never hoist headers.
  Disable this policy for the whole surviving artifact if any `#define` or
  `#undef` names a reserved identifier containing `__` or beginning with `_`
  followed by an uppercase letter, or if it contains `#pragma push_macro`,
  `#pragma pop_macro` or an identifier token `_Pragma` (including replacement
  lists). Both includes must be outside every family range. The previous
  surviving non-directive token must end a complete family range before the
  include, or close a namespace or `extern "C"`/`extern "C++"` block whose
  opening brace was at depth zero outside every family range. A stack of block
  kinds tracks these closes, including unnamed, inline and nested-name
  namespaces. Alternatively, only directives/trivia may precede the include.
  Lexical brace/parenthesis/bracket nesting is an additional veto, never proof
  that a declaration has ended. This uses declaration ownership rather than
  guessing function bodies from prefixes containing `)` or `class`.
  Both occurrences must be outside namespaces, linkage blocks (including
  `extern "C++"`), declarations and surviving conditionals. A surviving
  conditional prevents proving the scope of later includes. A retained
  non-directive macro expansion preserves this scope evidence only when its
  definition is known in both populated worker parse/judge facts; an unknown
  side is uncertain and cannot be rescued by a fallback. When neither fact is
  populated, use the sequential output definition or initial judge fact.
  Every replacement must balance `()`, `[]` and `{}` (including digraphs),
  and contain none of `#`, `##`, `%:` or `%:%:`: stringification and pasting
  cannot certify source nesting. For each function-like expansion, determine
  its invocation extent from source tokens, possibly across logical lines.
  Split arguments at commas outside nested parentheses and require each
  argument, and the entire name-through-closing-`)` source span, to balance
  all three delimiter kinds. A missing or unprovable extent is uncertain.
  Balanced replacement text alone cannot prove that substituted or discarded
  arguments preserve nesting. Apply every check to all nested/rescanned
  expansions, including those sharing an invocation offset. Uncertainty
  persists for later includes. Record a first occurrence only after the same
  certainty, zero-depth and family-boundary checks required for deletion;
  an ineligible include neither disappears nor seeds duplicate detection.
  `--no-assume=idempotent-standard-headers` disables this policy.
  Under A14 remove a provenance-confirmed generated empty
  `#define DISTILL_ONCE_<hash>` only when its name is the sole surviving
  identifier token with that spelling, counting directives and macro replacement
  lists after declaration deletion, plus surviving worker-observed macro
  expansions (which can synthesize a guard name with token pasting).
  User-written lookalikes stay. Disable guard trimming for the whole artifact
  if any conditional directive (`#if`, `#ifdef`, `#ifndef`, `#elif`, `#elifdef`,
  `#elifndef`) survives, or if any of the macro pragmas/operators above survives.
  These barriers cover macro-generated `defined` operands constructed with
  token pasting (the GCC `PRESENT(a,b)` extension) and macro observation through
  pragma strings. Conditional groups also permit skipped markers that cannot
  repair positions in later conditional expressions. Raw/flat rendering never
  applies either rule. Both rules retain the normal marker-emitting path and
  its location invariant; marker omission still requires the existing position
  gate. No forbidden marker-free line edit bypasses that gate. Reports print
  `idempotent-includes-removed: lines=N bytes=B` and
  `guard-defines-removed: lines=N bytes=B`, counting unique deleted input
  physical lines and bytes separately from family ownership. Enabled/disabled
  policy and A14 names are reported alongside A11/A12/D3f.
- **Arm replacements** (D3g, §4.7): a
  byte range (the dead arm, or `else`-chain after `else`) replaced by
  `static_assert(!static_cast<bool>(` C `));` or
  `static_assert(static_cast<bool>(` C `));`, C copied from the
  condition's flat bytes. The renderer's existing per-line `Edit { range,
  replacement }` carries them. A replacement range obeys the edit-range rules
  above (no macro invocation boundary, no retained directive, no generated
  marker left inside); inserted tokens take the logical file and line of the
  arm's first token. Compaction treats them like other text; `--shorten-names`
  maps both copies of C by spelling.
- **Constructor removals and tripwires** (D3h, §4.7): all recorded declaration
  ranges are deleted; each distinct class/conjunct tripwire is inserted just
  before the class definition's closing brace. Constructor removals subsume
  enclosed arm replacements. Inserted tokens take the closing brace's location;
  copied conjunct newlines advance it, and a generated marker restores the
  closing brace's original location afterward.
- **Body stubs** (D3i, §4.7): recorded body ranges are replaced by exactly
  `{static_assert(false);throw;}`. For a constructor function-try-block the
  `try` token is deleted separately and the compound-statement and handlers
  are replaced, preserving the intervening ctor-initializer. Constructor
  removals subsume body stubs, and body stubs subsume enclosed arm replacements.
  Stub tokens take the replaced statement's first token location.
- `#line` markers (§4.4) are recomputed from the D2 provenance after deletion
  and inserted only at line starts outside directives, comments and raw
  strings, in the short form `#line N` where §4.4 allows it.
- **Rendering invariant** (D3-1-11): the output is lexed again; every
  surviving token must have its intended logical file and line, and the
  retained source directives must keep their token sequence and order.
  Failure rejects the candidate.
  With D3g/D3h/D3i the expected token sequence is the input minus deletions
  (including constructor declarations and stubbed bodies) plus tripwire and
  stub tokens at their replacement or insertion positions, each with its
  assigned line.
- **Marker-free output** (`--no-line-markers`, §4.4): derived only from a
  `pruned` artifact that passed every check, by deleting exactly the
  renderer's generated marker lines (each a whole `#line` line). An
  independent re-lex must find the same tokens, kinds and directive
  boundaries as the marked output minus its `#line` lines and no line
  directive; `-E` of both in the `flat` configuration must give the same
  tokens and `#pragma` boundaries, with tokens of the same presumed file
  (system headers) on the same line; the result builds and its runs equal
  `flat`'s. A failure keeps the marked `pruned` bytes. The rendering
  invariant with line provenance applies to the marked output; the proof
  that positions are unobserved replaces it for the marker-free one.
  Under `--verify=final`, its build/run and preprocessing check can be deferred
  when compaction or shortening follows; the position gate and re-lex remain.
- **Compact whitespace** (`--compact-whitespace`, opt-in, user 2026-11-22):
  implies `--no-line-markers`; only the marker-free `pruned` artifact is
  eligible, checked first under `--verify=all` or invariant-checked with its
  full check deferred under `--verify=final`. The §4.4 proof already covers
  column observations through
  `__builtin_COLUMN`, whole-TU source-location expressions (including system
  defaults), and `std::source_location` values/types/member calls such as
  `column()`. No extra assumption is made. Remove leading horizontal whitespace,
  trailing whitespace and empty physical lines, except inside literals/comments
  and whole logical lines containing a backslash-newline (including CRLF/GCC
  whitespace splices), whose bytes stay intact. Keep nonempty lines separate,
  preserving directive start/end boundaries and `#` line-start semantics.
  Re-lex and require equal tokens/kinds/directive boundaries; compare `-E`
  tokens/pragma boundaries with the marker-free artifact (also verifying
  stringized multi-line macro arguments); build and compare samples on the
  exact compact bytes. A failed compact check falls back to unmarked bytes
  that have passed their full check (checking them on step-back under
  `--verify=final`), else the checked pruned bytes. A failed gate or
  marker-free check leaves its artifact unchanged.
  Report `whitespace compacted: ...` or `whitespace kept: <why>`. Renderer
  annotations/provenance are consumed before this final transformation.
- **Readable shortening** (`--shorten-names`, opt-in): implies `--strip-comments`,
  `--no-line-markers` and `--compact-whitespace`. Only a compact pruned
  artifact, after preprocessor trimming and the position-observation gate, is
  eligible. Its full check can be deferred under `--verify=final`; refusal
  checks deferred predecessors before selecting a fallback and reports
  `shorten-names: kept: <why>`.
  Identifiers are substituted simultaneously by spelling across code and ordinary
  user macro replacements. The compact layout stays exact: existing statement
  line breaks, punctuation spacing and literal bytes are retained, with no indentation.
  Names of at most four characters stay unchanged. Words split at underscores,
  camelCase and acronym boundaries; any word containing a digit stays unchanged
  (`uint32`, `float64`, `uint128`). The embedded dictionary in
  `data/names/abbreviations.txt` supplies conventional abbreviations; other words
  retain their first letter, drop following vowels and cap at four letters.
  Case and underscores are preserved, and a word changes only if it saves at
  least two characters (`Graph` stays `Graph`, `Value` can become `Val`).
  For example, `read_stream_magnitude` becomes `rd_strm_mgnt` and
  `isUnsignedIntegral` becomes `isUnsgIntg` when those names are available.
  Allocation proceeds by descending token frequency, then original spelling.
  Every original spelling remains reserved, including names scheduled to change.
  Collisions lengthen original word prefixes in left-to-right rounds; a prefix
  saving only one character restores that word entirely. If no lengthening fits,
  decimal digits are appended to the readable base. A candidate must still save
  at least two bytes; otherwise the original spelling is kept. Generated names
  are injective and avoid excluded names, keywords and reserved identifiers.

  Both original and generated names exclude the explicit compiler-protocol
  registry in `data/names/standard-protocols.txt`: coroutine promise/await hooks,
  tuple-like structured bindings, range access, comparison categories,
  initializer lists, allocation types and contract handling.
  `data/names/standard-compiler.txt` additionally blocks ordinary GCC/Clang target
  predefines and a conservative GCC builtin inventory, independently of A15.
  The allocator blocks every name in the judge's initial macro inventory and
  the worker's registered builtin identifiers, even when absent from user text.
  Exclusions also include the A6 registry, `main`, library spellings, reserved and
  preprocessing names, macro names and parameters, stringizing/pasting bodies
  and invocation arguments (including system macros, forwarding and misnested
  invocations), pasted identifier results, literal text and UDL suffixes,
  attribute names/namespaces, C-linkage names, asm/attribute strings, pragma
  names and asm goto labels. Identifiers containing physical splices are kept.

  `typeid`, `__func__`, `__FUNCTION__`, `__PRETTY_FUNCTION__`, `source_location`
  or `__builtin_FUNCTION` refuses renaming because names may be observable.
  An AST audit also refuses renaming for user expressions/declarations whose
  canonical type involves `std::type_info`, `std::type_index`,
  `std::source_location` or stacktrace types, including pointer/reference/array/
  function types and template arguments. Semantic declaration contexts identify
  `type_info::name`, `std::function::target_type`, `std::any::type`, and every
  entity in namespace `abi`/`__cxxabiv1`. Aliases, deduced types and macros cannot
  hide these uses; same-named user declarations outside those namespaces do not
  trigger the semantic guard. A second worker extraction audits the exact compact
  artifact. Stringizing/pasting argument exclusions use worker facts plus a
  conservative raw scan for inactive invocations.

  Every candidate is independently re-lexed against the compact artifact under
  the rename map, including directive membership/end boundaries, macro definition
  adjacency, literal suffix adjacency and exact literal bytes. It is then built
  and compared on the configured samples. An invariant, build or sample failure
  falls back to compact bytes that pass their full check, else an earlier
  checked rendering. Successful shortening reports
  `shorten-names: renamed=N spellings saved=B bytes`; refusal reports
  `shorten-names: kept: <why>`. A15 is reported only when spellings change.
  `--no-assume=library-spelled-names` retains names and the compact layout.
  Worker protocol 13 includes the shorten-names/A15 switches and both trimming
  switches, including the second extraction of the exact compact artifact.
- `--strip-comments` (D3-1-10) is part of rendering every artifact (`raw`,
  `flat`, `pruned`) and keeps token spellings, directive boundaries and
  logical lines: a comment outside a directive becomes one space, or its
  newlines for a multi-line comment; a comment inside a directive's logical
  line (including one spanning lines) becomes one space, and the following
  line is resynchronised with a marker. Where that isn't possible the comment
  stays.
- All checks run on the exact bytes that are written (D3-1-12): every
  transformation, comment stripping and markers included, finishes before an
  artifact is checked; a fallback is written only in its own checked form.
  `-o` writes a temporary file and renames it after the checks; stdout gets
  nothing before the checks finish.

Clarifications from D3b (implementation, reviewed):

- **Directives in the rendering invariant:** a retained source directive
  keeps its token sequence, boundaries, order and logical starting line; its
  internal physical lines may contract when a multi-line comment becomes a
  space. Other surviving tokens keep their exact logical file and line.
- **Comments in conditional directives:** a multi-line comment inside a
  conditional directive stays as is, since a resynchronizing marker after a
  skipped group can't restore `__LINE__` for a later `#elif`.
- **`__LINE__` and `__FILE__`** are location facts, certified by the
  rendering invariant, not predefined values: their use doesn't trigger the
  predefined-macro precondition (§1.1 already excludes `__FILE__`'s text).
  Explicit `#define`/`#undef` of them stays an ordinary binding fact; pasting
  them from system macros still disables pruning. No other builtin is exempt.
- **Byte accounting** measures unique input source bytes per rule, family
  ownership and structural text apart; it is not the output size.
- **`--keep`** matches the unqualified namespace-scope index spelling, all
  occurrences; a name with no indexed declaration is an error (exit 1), also
  with `--no-prune`, and a keep request that can't be checked fails rather
  than being ignored.
- **Samples** (internal API until D4): ordered named stdin files; each checked
  build's runs are cached; execution is skipped when the build's target can't
  run on this host. `-Ofast` disables pruning (cc1 doesn't imply the driver's
  fast-math options).

### 4.9 Report

Every successful requested probe retains all five process records in serial
consumption order, including cache hits under the step that requested them. A hit is marked
`process <step> reused probe cwd="..." argv: ...`; ordinary process records
retain `process <step> cwd="..." argv: ...`. Reused records describe the current
request's temporary operands and budget, and do not represent new child processes.

Header: result (artifact, verification level, runtime status), the
configuration used per artifact and the facts it satisfied, profile and its
date, option classes, the assumptions (A1–A7, A11, A12 for member pruning, A14 for guard trimming, A15 for identifier shortening, A16 for discarded arms, A18 for constrained-out constructors, A19 for stubbed bodies, and A9 for L1c) the output relied on. Then one
line per conditional directive (`#if`/`#elif`/`#else`/`#endif`:
`resolved false (ONLINE_JUDGE: profile)`, `kept (unknown: __has_include)`,
`dead region` for directives inside removed text; `#else` reports
reachability, `#endif` whether its block was resolved or kept; generated
`#pragma once` guards have no original location but count as user code), one line per family with fate and reason (`root: not inert
(class type)`, `name "lcm" at main.cpp:12`, `associated with Mint`,
`never removed: operator`, `never removed: ADL name (A6)`, `referenced by …`,
`pinned: …`, `removed: outside the retention closure`), kept bytes per rule
(primary cause and transitive bytes apart), locations in the original files.
The header also names the parse configuration, every pruning-disable
reason, the pruning-policy version, the ADL registry version and the dialect
and extension coverage used (D3-2-7); A6 is listed whenever a family was
removed, an arm replaced or a constructor removed; a failed candidate's analysis is reported but certifies nothing
about the artifact written. With `--no-line-markers` the report (and
stderr) has `line markers omitted: …` and a `pruned without line markers`
check, or one `line markers kept: <reason>` line per reason (at most ten).
With D3g enabled the header lists `A16 discarded-arms` and
`discarded-arms facts: target-equal|strict`,
`discarded-arms gate: <compiler> <version> CWG2518 applied|not listed|unverified`,
`inherited-CTAD gate: absent on judge|formed by checking compiler|possible`,
and `discarded-arms: replaced=N bytes=B tripwire-bytes=T restored=R kept=K`
(bytes are the replaced arms' disjoint flat ranges; T the inserted bytes).
One line per decided location: `arm <file>:<line> then|else: replaced
(discarded in K instances)`, or `arm <file>:<line>: kept (<reason>)` with reasons
such as `both values`, `never instantiated`, `system instantiation`,
`not portable: sizeof`, `not portable: library trait sized_range`,
`capture-default lambda`, `implicit constexpr before C++23`, `consteval
reference`, `macro`, `restored (no gain)`, `gate`. A fallback adds
`discarded-arms: candidate failed (<check>), retried without A16, A18, A19 and D3j` (§4.6).
With D3h enabled the header lists `A18 constrained-out-members` and
`constrained-out: removed=N bytes=B tripwires=T tripwire-bytes=TB restored=R kept=K`.
B counts removed declaration bytes, T distinct class/conjunct tripwires, TB
inserted bytes, and R restored constructors. Per-constructor lines read
`ctor <file>:<line> <class>: removed (dead C in K specializations; <reasons>)`
or `kept (<reason>)`, retaining conjunct reasons and `restored (no gain)`.
A fallback involving constructor removals adds
`constrained-out: candidate failed (<check>), retried without A16, A18, A19 and D3j`.

With D3i enabled the header lists `A19 uninstantiated-bodies` and
`stubbed-bodies: stubbed=N bytes=B stub-bytes=S restored=R kept=K`.
B counts the stubbed bodies' disjoint flat ranges, S inserted stub bytes, and
R bodies restored for no gain. Per-body lines read
`body <file>:<line> <entity>: stubbed (<reason>)` or `kept (<reason>)`.
A fallback involving stubs adds
`stubbed-bodies: candidate failed (<check>), retried without A16, A18, A19 and D3j`.

With D3j enabled the report lists `arity-dead-guides: removed=N bytes=B kept=K`
(B counts the removed guide declarations' flat bytes) and one line per written
user guide: `guide <file>:<line> <class>: removed (arity-dead)` (or
`removed (arity-dead: no CTAD attempt)`), `removed with its family` when
retention removed the class template anyway, or `kept (<reason>)` with
reasons such as `class template argument deduction: arity N (CTAD on D)`,
`class template argument deduction: unknown arity`, `system-reachable class
template`, `member of a system-reachable class`, `aggregate deduction
possible`, `macro or source directive`, `lambda-expression` and
`instantiation-effects disabled`. The assumption list includes
`D3j arity-dead-guides` (a policy, listed like D3f); a removal adds `A6`. `--no-assume=arity-dead-guides`
prints `pruning policy disabled: D3j arity-dead-guides`. A fallback with only
guide removals adds
`arity-dead-guides: candidate failed (<check>), retried without A16, A18, A19 and D3j`.

D2e: the report keeps the resolution's own provenance separate from the
facts each configuration's rerun observed (matching decisions need not use
equal values); an unreachable `#else` may report `dead region`; a rejected
`flat` keeps its decisions in the report beside the rejection, and they
certify nothing about the `raw` that was written.

## 5. Build and release

### 5.1 Code layout and language

```
src/
  core/   command/, probe/, profile/, inline/, resolve/, prune/, render/, validate/, process/, report/
  cli/    main.cpp
data/     judges/*.toml, extensions/*.txt   (embedded in the binary)
tests/    cases/<name>/  runner/
ci/       build, audit and list-generation scripts
.github/workflows/
```

C++20, CMake ≥ 3.24, exactly one pinned LLVM version, no compatibility layer.

### 5.2 LLVM

- Pin an exact release, chosen in D1: the newest stable (23.1.5 at the time of
  writing) if it parses current libstdc++ on every platform.
- D1 audits the official archives (static libraries, headers, CMake exports,
  CRT, deployment target, glibc baseline). Official 23.1.5 archives exist for
  Linux x86_64 and arm64, macOS arm64 and Windows x86_64, none for macOS
  x86_64. Where they fit, use them; elsewhere build from source.
- Source builds: `clang` only, Release, no LTO, no debug info, no tests,
  native target only, bounded link parallelism, optional dependencies off.
  The installed SDK is published as a release asset on `llvm-<version>-<n>`,
  split if over 2 GiB, keyed by revision, toolchain, architecture, CRT and
  deployment target, with the matching `llvm-project` source archive.
- Linux: LLVM and `distill` are built inside `manylinux_2_28`.

### 5.3 Self-contained binary

- Clang's resource headers are embedded, served through an in-memory VFS
  installed before driver and frontend setup, resource directory set
  explicitly.
- Linux: static libstdc++ and libgcc, glibc ≥ 2.28. macOS: the deployment
  target is the oldest macOS the release is actually run on in CI (R3-14):
  `macos-14` today, so 14.0. Windows: MSVC, `/MT`.
- CI audits every binary's dynamic dependencies against an allow-list.

### 5.4 CI and release

- **Smoke test on every platform** with a real GCC, binary moved away from the
  build tree: Linux system g++, macOS Homebrew GCC, Windows MSYS2 MinGW g++;
  Windows adds paths with spaces and non-ASCII characters.
- **Minimum-platform runs** before each release: the Linux binary in
  `almalinux:8` (glibc 2.28) with its own g++; macOS on `macos-14`.
- PR workflow: full suite on Linux x86_64 with g++ and with
  `x86_64-w64-mingw32-g++` (Codeforces profile, build checks only); smoke
  tests elsewhere. Required checks join the `main` ruleset once the workflow
  exists. Claude merges green PRs.
- Release on a `v*` tag: build, audit, smoke-test, publish binaries with
  checksums, `LICENSE` (GPL-3.0), LLVM's license and notices, the LLVM
  revision; corresponding source: the tag's source archive and the
  `llvm-project` source archive with the SDK, linked from each release.
- Runners: `ubuntu-24.04`, `ubuntu-24.04-arm`, `macos-15` and `macos-14`
  (arm64), `macos-15-intel` (x86_64; announced until August 2027; afterwards
  cross-compiled on arm64 and smoke-tested under Rosetta 2), `windows-2025`.

## 6. Testing

- **Adversarial cases first**, one per counterexample in R1–R3, each
  asserting the right result even where every candidate compiles (R1:
  compiler-branch overloads, `V __GNUC__`, `MODE`, headers in compiler
  branches, `NDEBUG` + `<cassert>`, X-macros, `__COUNTER__`, virtual members,
  SFINAE fallbacks, ADL operators, `std::hash`; R2: `__has_include` of a user
  header, re-included guards after `#undef`, `__LINE__` after deletion,
  `sizeof(long)` initializers, generic `operator+` with `requires`,
  `ONLINE_JUDGE` main; R3: `#ifdef assert` after `<cstddef>`, `M_PI` after
  `<math.h>`, `MODE` after a vendor header, `int unused = ++count`,
  implicit-constructor and `constinit`-destructor globals, generic
  `operator+` on `std::pair`, `CAT(chosen, 1)`, computed system includes,
  `__builtin_LINE`, `_WIN32` main with a Linux compiler, a cross compiler with
  the wrong GCC version, `-Wp,-include`).
  R4: a standard header redefining `__GNUC__` (fixture), `__builtin_LINE`
  in both branches, guards included twice, `#undef __clang__`, an omitted
  non-reserved predefined macro, recursive `pop_macro`, a system default
  argument with `__builtin_LINE` after a splice, compiler-dependent type alias
  and `INIT` macro for a global, a `using namespace` needed by an unparsed
  `requires`, a system macro calling a user function, a weak library hook;
  R5: `JOIN(pick, __GNUC__)` in a `requires`, `Select<__GNUC__>::type`
  global, a standard-header fixture macro calling a user function.
- **D3 pruning cases** (D3-1-13), each asserting retention or refusal, not
  only a passing build: the LP64/LLP64 `iter_swap` ADL case, a pasted
  predefined name (`CAT(__GNUC, __)`), a multi-line comment inside a
  `#define` under `--strip-comments`, a generated `#line` inside a removable
  function, a `#define` inside a removable-looking function, function-local
  vs static-storage variables, concepts, hidden friends, explicit
  instantiations, specializations of system templates, `__LINE__` after a
  deletion on a shared line, and forced bad removals that build and match
  samples (documented checker limits); `JOIN(pick, BUFSIZ)`; a dependent
  call found by ADL on a later declaration; structured-binding `get`,
  comparison, error-code, `from_stream` and valarray hooks; specialization
  customization (`hash`, `formatter`, `tuple_size`, variable templates); a GNU
  extension header (refused or covered); `--strip-comments` with
  `// distill: keep`. Cross-target cases assert retention or refusal
  directly. Fixtures that violate an assumption
  are labelled as such.
- **Resolution cases:** `#if` tables with no profile and with each profile;
  the preprocess check (§4.6) runs on all of them.
- **Equivalence:** every case built and run per §4.6; a baseline that doesn't
  build fails the test.
- **Checker tests:** a testing hook forces a bad removal; each case states
  which check must catch it, or that none can (a documented limit).
- **Port of caide's 81 cases** (the user's fork; measured since D3c), re-reviewed one by one.
- **Compatibility matrix:** bundled Clang × GCC versions on Linux, macOS
  (Homebrew GCC) and MinGW, parsing `<bits/stdc++.h>` in each dialect.
- **D3g discarded-arm cases**, each with GCC/Clang runtime oracles, opt-out
  byte identity and monotonicity: capture-default generic lambda in a template
  and non-template `[=]` lambda naming a copied local only in a dead arm (kept);
  a `[=]` lambda returned from a function template whose dead else-arm returns
  `x.value()` (kept); a C++20 lambda with a `static` local in a dead
  non-dependent arm initializing a global (kept in C++20, replaced in C++23); a
  `consteval` reference (kept); `is_same_v<T, long long>` with
  `T = std::int64_t` (kept without target-equal facts and in an LP64/LLP64 cross
  parse); `sizeof(long) == 8` (kept strict, replaced target-equal);
  `is_signed_v<char>`, `__int128`, `long double`, `sized_range`,
  requires-expression and `is_constant_evaluated()` conditions (kept); a
  generic lambda with an arm passed to `std::sort` (system instantiation, kept);
  a template instantiated with both values and one never instantiated (kept);
  `decltype(f<double>())` forcing return-type deduction of an otherwise unused
  specialization whose instance selects the arm (the deduction instance counts,
  so the arm is kept); an `auto`
  function whose arms return different types (replaced, type unchanged);
  init-statement conditions; an `else if constexpr` chain with a live middle
  arm; arms with a `#define`, inside a macro, or with `__LINE__` on a shared
  line; a dead arm that is the only spelling of a helper (helper removed,
  static and arm invariants pass); `--no-assume=instantiation-effects` with a
  non-dependent class template specialization in the arm (kept); a profile
  compiler outside the CWG2518 gate (no replacement); from the 2026-12-02
  Codex amendment review: a coroutine whose only `co_return` is in a dead arm
  (pruning disabled, output unchanged); an unscoped enum condition with a user
  `operator!` (the tripwire uses the built-in conversion), and the same in a
  non-template arm (no false assertion); a condition declaration (kept); a
  lambda-expression in a dead arm followed by a live lambda whose
  `typeid(...).name()` is printed (kept); a non-template dead arm returning a
  different local in a function returning a class with a noisy copy
  constructor (kept); an enumerator initialized from `sizeof(long) == 8`, and a
  user class whose base is chosen by `conditional_t` on `sizeof`, in
  `is_base_of` (both kept strict); `f<sizeof(long)>()` and an alias/default
  argument carrying `sizeof` (kept strict); a library-type identity
  (`is_same_v<set<int>::iterator, set<int>::const_iterator>`, kept); a
  specialization first instantiated from user code and then used by a system
  template (kept); constraint checking, `noexcept` specification and default
  argument instantiations, and a nested generic lambda specialized by an outer
  instance; transitive immediate escalation through an implicit `consteval`
  constructor (kept); nested dead arms inside a dead arm, and two removed arms
  that jointly hold every reference to one helper with tripwires longer than
  the arms (all-or-none restore); cross-target (ARM64 parse, x86_64 judge) and
  cross-library builds; and a testing-hook forced
  replacement of a live arm, which must fail the checking build through its
  tripwire and fall back to pruned without A16, not to `flat`.
- **D3j arity-dead guide cases** (`arity_dead_guides`, worker decisions, and
  `arity_dead_guides_pipeline`, GCC/Clang `-std=c++23` runtime oracles, opt-out
  byte identity, a forged removal falling back to the second rung): an
  atl-like `top_tree` with 18 guides and one arity used (17 removed) and the
  same built through an alias without CTAD (18 removed); defaults, packs,
  ellipsis, braced and copy-list initialization; attempts in uninstantiated
  templates, `decltype`, requires-expressions, template default arguments and
  discarded arms (counted); range-for, class-type NTTP, template-template
  placeholder, pack expansion and alias-template CTAD (unknown arity, kept);
  Codex finding 1 (`API::Item` reachable from `sys::probe<API>()`), a member
  alias template, a template-template argument to a system template, a
  specialization or template argument passed to `std::vector`, a derived
  class in R, an `auto` return, a dependent system call, a category trait
  argument, a body reference from a class in R, a variable-template partial
  specialization, an explicit member specialization, and the ten Codex
  review counterexamples (round 1: template parameter default, unused
  partial specialization, callback body; round 2: explicit function-template
  and variable-template specializations; round 3: a reachable template's
  guide return type, `std::tuple_element<0, API>`, plus a `std::hash<API>`
  case; round 4: a local class of a function-template specialization and an
  out-of-class member variable-template head (analysis only: GCC 15.2
  rejects that judge program), plus six own `adv-*` cases of the same
  family; each compiled with GCC against its
  judge-only header, original and pruned exit statuses compared)
  (quarantined); aggregate-capable, undefined and dependent-base
  classes (kept); macro, macro-argument and lambda guides (kept); a system
  header guide (no candidate); explicit and non-template guides (removed, kept
  under `--no-assume=instantiation-effects`); P2582 inherited guides under
  GCC 15 C++23 and a two-level inheritance chain (counted on the derived
  class); member class template guides.
- **Corpus:** the user's library and solved problems, from D3 on.
- Every test runs under a hard timeout.

The compiler-heavy option, jobs and final-verification tests in `unit`,
`unit_jobs` and `unit_verify_final` keep representative opt-outs, scheduling,
report/progress equivalence, rollback, deadlines and rendering fallbacks on
every platform. Exhaustive source/fault/option/job-count combinations run in the
`unit (linux)` and `unit (linux, fork)` jobs in `.github/workflows/ci.yml`.
`DISTILL_TEST_EXHAUSTIVE_EQUIVALENCE` defaults to `ON` on Linux and `OFF`
elsewhere; configure with `-DDISTILL_TEST_EXHAUSTIVE_EQUIVALENCE=OFF` on Linux
to measure the macOS/Windows selection locally, or `ON` elsewhere to run the
full matrices. The original pipeline case runner still runs on every platform.
The unit CI job runs at most two CTest suites concurrently (`-j2`), using their
private fixture directories to overlap compiler/linker latency.
Concurrency rendezvous release when participants arrive, with a bounded timeout
only as a scheduler escape. Deadline tests use an already-expired phase, and
the descendant-kill test checks release of an OS file lock instead of sleeping
to wait for a survival marker. Explicit process-timeout, descendant-grace and
rendezvous-timeout tests retain their intentional waits.

## 7. Milestones

| M | Work |
|---|---|
| D0 | This design: Codex round 4, user approval |
| D1 | Distribution spike (approved, running): official-archive audit; LLVM builds on all five runners with measurements; relocated stub parsing `<bits/stdc++.h>` with embedded resource headers against real GCC; dependency audit |
| D2 | Command model, probe, process containment and limits, profiles (researched), extension lists, text inliner, resolver, validation configurations with the preprocess check, test runner, adversarial preprocessing cases; `--no-prune` usable |
| D3 | Pruning: data model, keep rules, ADL registry, rendering, static and rendering invariants, report; the D3 pruning cases and checker-limit tests of §6, with execution comparisons in the test runner (D3-2-6); corpus measurement of kept bytes per rule |
| D4 | `--verify-run` in the CLI, the remaining checker tests, caide case port, compatibility matrix |
| D5 | Fixes from the corpus; release workflow, README, licenses, first tagged release |
| D6 | §4.3.1: profile names and aliases, judge probe and check; new profiles for Library Checker, yukicoder, Luogu, Kattis, CSES, QOJ, Baekjoon, SPOJ and Timus |
| later | Repair loop; macro pruning; record member pruning; finer name matching; removing more operator families once a rule is proven |

## 8. Carried over and rejected

Carried over (caide §7): side-effecting globals are roots (now: every
variable not on the inert whitelist); records kept whole; no size threshold; a
real compiler checks every output; unused system includes stay;
`ONLINE_JUDGE` is a judge fact, now from profiles.

Rejected: Rust; USR-based equivalence; one generic "remove unreferenced
declaration" rule; modules or IR comparison; promising sub-second checks
(caide §8). New: several LLVM versions at once; a library API; resolving `#if`
with the local compiler's macros; preprocessor-based flattening; include
hoisting and arbitrary deduplication outside resolution (the restricted
pruned-renderer policy of §4.8 is permitted); several `.cpp` files; repair in
the first version; deciding roots with any constant evaluator; writing
unchecked files; accepting options by prefix; pruning with unknown
conditionals left in user code; line markers only on demand (omitting
them is opt-in and only when the parse proves no position is observed, §4.4).

## 9. Open questions

None for the user (Q1–Q5 answered 2026-11-15). D1 may raise more (official archives vs own builds); D3's measurements decide
whether the name rule and the never-removed rules need refining.
