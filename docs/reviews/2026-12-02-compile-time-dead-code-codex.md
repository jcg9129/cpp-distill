<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Codex review of the compile-time dead code proposal (2026-12-02)

Reviewed: [2026-12-02-compile-time-dead-code.md](2026-12-02-compile-time-dead-code.md).
Reviewer: `codex-run ask`. The Codex session could not read the repository, so its
review is conditional: it worked from the request summary, not from the proposal
text. Its counterexamples were not compiler-tested. Claude (Opus) mapped each finding
to the proposal below.

## Findings and status

| # | Codex finding (severity) | Status in the proposal | Action |
| --- | --- | --- | --- |
| 1 | Removing a discarded arm changes implicit lambda captures (`[=]` copies `x` named only in the dead arm) (critical) | Already covered: §3.5, two local repros, veto of arms inside capture-default lambdas | None. Codex's example adds a third fixture shape (`return x.value()` in the dead else-arm of a lambda returned from a function template) |
| 2 | The tripwire makes a violation loud, but does not by itself satisfy the build half of the invariant; `is_same_v<T, unsigned long>` with `T = std::size_t` flips between LP64 and LLP64 (critical) | Agreed and already stated: A16 is still required (§3.4). The `size_t` case is caught by the argument rule (§3.3: builtin integer arguments stable only under target-equal facts) | Keep §8's open point (A16 only under `target` verification or target-equal facts) as an explicit user decision |
| 3 | Tripwire well-formedness: before CWG2518/P2593, a template substatement that admits no valid specialization is ill-formed NDR. A dependent condition alone does not avoid this (critical) | **Gap.** §4 argues only that a dependent `static_assert(!(C))` is not checked at definition time. Under the pre-CWG2518 rule ([temp.res]/8 in C++17/20), the then-arm tripwire `static_assert(!(C))` is reached only when C is true, so no valid specialization of that substatement exists: formally IFNDR in pre-resolution compilers, even if no compiler diagnoses it. The non-template case is fine: the asserted expression is true by the removal's premise, so Codex's `static_assert(false)` example does not apply to this form | Add to §4: the tripwire is emitted only for profiles whose compiler implements CWG2518 in the profile's dialect (GCC ≥ 13, Clang ≥ 17, from release notes recalled from memory; verify before adoption). Otherwise keep the arm or use the bare-deletion fallback (not proposed). All current shipped profiles use GCC 13–16 |
| 4 | Instantiations demanded only by deduction (`decltype(f<double>())`), constraints, `noexcept`, default arguments, etc. must be in the observed set; a tripwire reached in return-type deduction inside a requires-expression is a hard error (high) | Covered: §3.4 item 6 and §3.1 fact 2; the instance visitor walks all Clang specializations, which include unevaluated demands. The hard-error case is the intended loud failure | Add Codex's `decltype(f<double>())` example as a fixture |
| 5 | Overload pruning: an ambiguous requirement (`pick(long)` vs `pick(unsigned long)` with `int`) flips when either unselected overload is removed (high) | Agrees with keeping (c) shelved (A13 review) | None |
| 6 | Implicit constexpr of lambdas, namespace-scope initialization, ODR, `__LINE__` (high/conditional) | Covered: §3.5 (implicit constexpr repro and veto), §3.1 fact 3, §3.5 `__LINE__` via marker regeneration. Namespace-scope objects are outside arm removal | None |

## Assessment

No finding invalidates the recommendation. One real gap: the tripwire's formal
well-formedness relies on CWG2518. The proposal needs a compiler/dialect gate, which
the profiles can supply. Codex's overall verdict ("observed instantiations plus a
tripwire support a speculative optimization, not the stated hard invariant") restates
why A16 is an assumption that needs the user's approval. It is not a new hole.
A follow-up Codex review with file access, once the §4 gate is written, is advisable
before any implementation.

## Second review: the design.md amendment (2026-12-02)

Reviewer: `codex-run ask`, with the full `git diff docs/design.md` of the D3g
amendment pasted in, so not conditional this time. Its examples were not
compiler-tested. Verdict: "I find blockers". Each finding is listed below with
the change now made in design.md §4.7 D3g, §4.8 and §6. The proposal's §4 still
shows the earlier `static_assert(!(C))` form; design.md is normative.

| # | Finding | Assessment | Change |
| --- | --- | --- | --- |
| 1 | A dead `co_return` makes the function a coroutine; removal turns it into an ordinary function and changes behaviour (blocker) | Correct in principle. Already prevented: the worker disables pruning on any `CoroutineBodyStmt` (`src/clang/prune_extract.cpp:1206`), which a discarded `co_return` still creates | Explicit veto text and a fixture |
| 2 | `!(C)` can select a user `operator!` (an unscoped enum with `constexpr bool operator!(E)`). The tripwire then neither fails nor negates correctly, and a non-template arm can assert falsely (blocker) | Correct | Tripwires use `static_cast<bool>(C)`, the condition's own contextual conversion; invariant and renderer text updated; fixtures |
| 3 | Removing a lambda in a dead arm can renumber later closure types (`typeid(...).name()`) (possible blocker) | Plausible; not compiler-tested | Veto: arms containing a lambda-expression |
| 4 | Classifier gaps: enumerator initializers, user bases via `conditional_t`, library type identities, provenance of non-type arguments, accessor call resolution, incomplete target facts, `alignof` | Correct; mostly compile-failure risks once 2 is fixed, but the whitelist must be explicit | Enumerator initializer taint; transitive base-specifier rule for `is_base_of`; library class types not stable; argument rule by written provenance through enclosing instances; strict accessor call rules (single declaration, no defaults, no constraints, builtin integer types, not `consteval`); `__SIZEOF_FLOAT__/DOUBLE__`, `__CHAR_BIT__` added, `sizeof(bool)` and all `alignof` tainted |
| 5 | A point of instantiation does not identify every use: a specialization first instantiated from user code can later be used by system code | Correct | "System use" certification by use provenance: any reference from system code to any specialization of the entity or an enclosing template, or use as a system template argument, uncertifies |
| 6 | Condition declarations, restoration ("last retaining reference" is ambiguous when several arms jointly reference a helper), the invariant (the whole tripwire cannot equal the condition) and nested ranges | Correct | Condition declarations vetoed; all-or-none restoration with one retention rerun; invariant checks wrapper and operand separately; nested decisions subsumed by the outer range |
| 7 | Additional: discarded returns may affect NRVO in non-template functions; transitive immediate escalation through implicit `consteval` calls | Plausible | Vetoes: immediate invocations including implicit ones; non-template arms with `return` in functions returning a class by value |

Codex agreed with the CWG2518 gate (GCC 13 / Clang 17) and the bounded
fallback ladder. It noted that the gate's reasoning applies to dependent
else-arm tripwires too; the gate text now says so.

Assessment: no finding changes the recommendation. Finding 2 was a real hole in
the fail-closed claim. The vetoes reduce the estimated gain slightly; the lambda
veto matters most for `ds/` code. A third review on the implementation diff is
planned before merge.

## System-use certification (three `codex-run ask` rounds, 2026-12-02)

The first implementation, measured on atl (x86_64 CI run 46971352640),
removed nothing. Most kept arms were "system instantiation": `std::vector<mod_int>`
and lambdas passed to library code tainted every reachable entity. Three rounds
of Codex review then shaped the rule now in design.md §4.7 D3g "*System use.*".

1. **Narrowing to "system code chooses template arguments", at specialization
   granularity: unsound.** A conforming `std::reduce` may call a user class's
   member template `operator()<int,int>` instead of its non-template overload,
   which forms new specializations downstream. Dormant dependencies inside
   discarded or uninstantiated code (`callback<long>` reaching `leaf<long>`)
   need propagation at template level. Both counterexamples became fixtures.
2. **R plus seeds S1–S4, with already-instantiated non-template members as
   non-seeds: accepted after fixes.** Codex's other counterexamples:
   - `f<sizeof(std::string)>()` is already caught by the argument rule.
   - An iterator proxy reachable only through `operator++(int)`'s return type
     led to R closing over member signatures.
   - Whether unused virtual members of class templates are instantiated is
     unspecified, so arms inside them are kept.
   - Variable-template specializations were added to S4, and constraint,
     `noexcept` and `explicit(bool)` dependencies to the edges.
3. **Enclosing classes contribute friends only, and propagation stops at
   completed bodies: accepted in a narrower form.**
   - Bases still close R, because inherited members are reachable from a
     derived object.
   - The cutoff applies only to definitions whose instantiation completed,
     checked after end-of-TU pending instantiations.
   - Default arguments, default member initializers and specifications are
     separate nodes. Counterexample: `f(int x = deferred_default<T>())`,
     already instantiated through `f(7)`, can still be called by new code as
     `f()`.

Assessment: the rule is now a closed-world argument over the parse's own
instantiations, plus every route by which a different conforming library can
add instantiations. Its residual risk is incompleteness in the implementation's
edge collection. That is mitigated by the tripwire and by the
pruned-without-A16 fallback.

## A17 `standard-trait-fidelity` draft (`codex-run ask`, 2026-12-03)

The user approved a new assumption so that expression-testing standard traits
named in user code (`requires std::constructible_from<top_tree_impl, Args...>`)
stop putting their arguments in R. Codex reviewed the draft text: "I would not
accept A17 as written." The draft was not committed.

1. **Equal results do not imply equal instantiations.** [temp.inst] makes it
   unspecified whether a class template is instantiated when overload
   resolution can pick the winner without it. Example: `Target(C<B>*)` and
   `Target(Base*)`, queried as `constructible_from<Target, C<B>*>`. One
   implementation completes `C<B>` to check the derived-to-base conversion,
   and a member `int m[extent<B>()]` then needs `extent<B>()`; the parse may
   not. Variants: dependent default arguments, `noexcept` specifications and
   constraints reached through completion. Unused virtual members are a
   second latitude. With all arguments stable, the draft still fails.
2. **Arguments.** Deduced packs need the argument rule's provenance (an
   argument deduced from `v.begin()` or `v[0]` on a `vector<bool>`
   is a library type). A registered container must stay opaque except for
   individually approved projections; the mutable `vector<bool>` reference is
   a library proxy; `const span<T>` has mutable references.
3. **Reachability.** Correct in principle, but exemptions must attach to use
   edges, not to specializations. Library-internal traits demanded only as a
   dependency of an exempt user query must be distinguished from the same
   trait reached on an ordinary library path. If recording semantic uses
   (cache hits, constraint satisfaction, rejected candidates) is impractical,
   unknown coverage must fall back to A16-only.
4. **Per-trait seed rules instead of a whole-query exemption.** For
   construction queries, seed the constructor and conversion candidates and
   class-completion dependencies (constraints, defaults, `explicit(bool)`,
   exception specifications) instead of every member template of the class.
   `invocable` can instantiate deduced-return-type bodies; `common_reference`,
   `enable_borrowed_range` and the `disable_sized_*` switches stay S4.

Assessment: agreed. A17 is being redesigned as per-trait seed rules. First,
an upper-bound measurement (exempting all user-named query traits) checks
whether atl gains enough to justify that work.

### Upper-bound measurement (2026-12-03)

Experiment switch `DISTILL_D3G_EXPERIMENT_QUERY_EXEMPT=1` (Codex, not
committed) exempted, generously and unsoundly, every reference made while
evaluating a standard trait or concept named in user code. Report:
`~/.cache/distill-build/d3g-query-ub/report.md` (VM-local).

- Top-tree: `top_tree_impl` leaves R and the 41 "system instantiation"
  decisions drop to 0, but every one of those arms is then kept by the
  portable-condition classifier: builtin integer identity 14 (strict facts on
  the ARM64 parse), type provenance unavailable 18, dependent member access 3,
  requires-expression 2, library traits 4. Would-remove: 0.
- Series: unchanged (10 system instantiation). `mod_int` joins R through
  `std::_Destroy` (vector destruction) → `is_trivially_destructible` →
  `__type_identity`, a library body: legitimate system use for any element
  type of a `std::vector`.

Decision: A17 is dropped. Even the unsound best case removes nothing on
atl; per-trait seed rules would not pay for their soundness argument.
