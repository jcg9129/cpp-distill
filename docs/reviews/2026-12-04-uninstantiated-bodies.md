<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: stubbing never-instantiated template bodies (A19, policy D3i)

Date: 2026-12-04. Design proposal: no production code yet.
Base: cpp-distill main `dc0dfe5` (D3g with the provenance fixes of #146,
D3h part 1; D3h part 2 is #147). atl-cpp `3247925` (read-only), judge `cses`.
Read: [design](../design.md) §1.3 (A7, A11, A16, A18), §4.7 (keep rules,
D3g, D3h); [A16 proposal](2026-12-02-compile-time-dead-code.md) §2(d2), where
this mechanism was first sketched as the follow-up to D3g;
[A18 proposal](2026-12-03-constrained-out-members.md).

**Decision (user, 2026-12-03):** proceed after A18 ("Do as you want", after the
measurement below was presented with D3i as the next distill lever); the atl
owner asked for it the same day.

Labels: **measured** = compiled and run; **estimate** = method stated.

## Summary

- A function template, or a member function of a class template, whose body
  the program never instantiates is dead text, but distill keeps it whenever
  its name is spelled in kept code (rule 2, D3e rule 5), and everything its
  body names stays too. atl's large examples keep 3–15 KB of such bodies.
- Proposed: keep the declaration (so lookup, overload resolution, deduction,
  `decltype`, address-of and every trait see exactly the same declarations)
  and replace only the body by a tripwire, `{static_assert(false);throw;}`.
  If any compiler instantiates the definition, compilation fails: a function
  body is never an immediate context, so even a constant-evaluation probe in
  SFINAE becomes a hard error instead of a silent flip.
- New assumption **A19 `uninstantiated-bodies`**, opt-out
  `--no-assume=uninstantiated-bodies`.
- Direct gain (**measured**: Clang 22 AST of each nlm output, every
  never-instantiated pattern body stubbed, all 13 files compile with GCC 15 and
  Clang 22 and the GCC -O2 runs match the originals): see §5. Without the
  rule-2 cascade (names used only inside stubbed bodies), 1–9 KB short per
  example; top-tree, discrete-log, convolution and delaunay gain the most.

## 1. Language facts used

1. The definition of a function template specialization, or of a member
   function of a class template specialization, is implicitly instantiated
   only when it is needed: odr-used, or needed for constant evaluation, or a
   deduced return type must be determined ([temp.inst]/5, /8; [dcl.spec.auto]).
   Declarations are instantiated separately and are unchanged by the stub.
2. A body is not an immediate context ([temp.deduct.general]/8): if a
   substitution or constant-evaluation probe instantiates the body, errors in
   it are hard errors.
3. `static_assert(false)` inside a templated entity is evaluated only on
   instantiation (CWG2518, a DR accepted February 2023; GCC ≥ 13, Clang ≥ 17,
   as verified for D3g).
4. A constexpr non-void function body that ends without `return` is rejected
   by GCC 14+ in templates (`-Wtemplate-body`, a permerror); `throw;` after the
   assertion avoids it. Measured: `{static_assert(false);throw;}` and
   `{static_assert(false);__builtin_unreachable();}` both compile on every
   large atl example with GCC 15.2 and Clang 22.1 (C++20 and C++23).

## 2. What is replaced

*Candidates.* In user code: the source-written body (a compound-statement or
function-try-block; never `= default`, `= delete` or an implicit member; for
constructors the ctor-initializer stays) of a function template, a member
function of a class template or of a member class of one, or a constructor or
destructor of such a class, whose pattern has a definition and of which no
instantiated definition exists after Clang has drained its end-of-TU pending
instantiations. Out-of-line definitions are the same entity. Lambda call
operators (generic or not) and members of local classes are never candidates:
a lambda's implicit captures are decided from its body even when the call
operator is never instantiated (review finding 1).

*Replacement.* `{static_assert(false);throw;}`. Retention treats the removed
body text like a replaced D3g arm (rule 2 and rules 4–6, D3e rules 5–6 skip
it), so declarations named only from stubbed bodies can go. Everything outside
the replaced statement keeps its references: ctor-initializers, default
arguments, exception specifications, constraints, `explicit(bool)`,
attributes and default member initializers. The stub itself names no user
declaration. A body whose stub is not shorter is left alone.

*Definition-time effects.* Non-dependent constructs in a never-instantiated
body are still checked when the template is defined, and can implicitly
instantiate class templates. Removing the body removes those instantiation
triggers. Their only observable effects are friend-definition injection
(stateful metaprogramming, CWG 2118) and evaluation caches, which A11 and A7
exclude, as for D3g arm removal (review finding 2; measured: the
friend-injection example changes 1→0 on Clang 22, GCC 15 rejects the
original).

## 3. Conditions (each failing one keeps the body, with the reason reported)

1. **System use.** The entity is not reached from the D3g seeds (R, S1–S4,
   with the completed-body cutoff). A different library could instantiate
   such a body on the judge; the tripwire would make that a compile error,
   which the contract allows, but certification keeps it unlikely.
2. **Deduced return type** (`auto`, `decltype(auto)`, trailing `auto` with a
   placeholder): kept, because naming the function in many contexts
   instantiates the body to deduce the type.
3. **Virtual functions** of class templates: kept, because whether an unused
   virtual member is instantiated with the class is unspecified ([temp.inst]).
4. **Coroutines**: kept (the body decides whether it is a coroutine).
5. **Explicit instantiation** of the function or of an enclosing class, and
   explicit specializations of the function: kept.
6. **Friends** defined in a class (hidden friends, friend templates): kept in
   this version (A11 covers friend-definition instantiation, but keeping them
   avoids reasoning about it).
7. **C++20 constexpr bodies.** Before C++23 (P2448), a constexpr function
   template for which no specialization could appear in a constant
   expression is ill-formed, no diagnostic required, and the stub has that
   property. `constexpr` and `consteval` bodies are therefore stubbed only when
   the judge's dialect is C++23 or later; otherwise they are kept (review
   finding 3). A compiler that instantiates a constexpr body earlier than the
   parse did (when it is merely named in a potentially-constant-evaluated
   context) fails to compile, which the contract allows; the checking build
   then falls back.
8. **Macros and directives**: the body crosses no macro invocation and
   contains no source directive.
9. **Gate**: CWG2518 for the judge and the checking compiler, as for D3g.

## 4. Fallback and reporting

The ladder's second rung becomes "pruned without A16, A18 and A19". Enabled
analyses report `A19 uninstantiated-bodies` and `stubbed-bodies: stubbed=N
bytes=B stub-bytes=S kept=K` with per-entity lines `body <file:line> <name>:
stubbed|kept (<reason>)`. `--no-assume=uninstantiated-bodies` gives
byte-identical output to the policy without D3i.

## 5. Measured direct gain (atl 3247925, short, no cascade)

Lower bound: the cascade (rule 2 freeing names used only in stubbed bodies)
and certification (condition 1 keeps some) are not applied. Stub cost 29 B per
body.

| Example | Short | Bodies | D3i direct | After |
|---|---:|---:|---:|---:|
| top-tree-basic | 74,292 | 50 | 5.5 KB | 68.8K |
| top-tree-subtree | 68,129 | 68 | 8.6 KB | 59.5K |
| top-tree-path | 61,907 | 45 | 4.6 KB | 57.3K |
| top-tree-diameter | 60,525 | 53 | 5.0 KB | 55.5K |
| discrete-log-quick | 59,734 | 116 | 7.1 KB | 52.6K |
| convolution-quick | 58,695 | 69 | 4.8 KB | 53.8K |
| delaunay-quick | 55,079 | 80 | 5.8 KB | 49.3K |
| polynomial/series (6) | 57.7–63.4K | 23–27 | 0.9–1.2 KB | — |

## 6. Codex review (2026-12-04) and disposition

| Finding | Severity | Measured | Disposition |
|---|---|---|---|
| 1. Generic lambda: implicit captures come from the body even when the call operator is never instantiated | P0 | GCC 15, Clang 22: 1→0 | Lambda call operators and local-class members excluded |
| 2. A removed body's non-dependent constructs may have instantiated classes (friend injection) | P0 | Clang 22: 1→0; GCC rejects the original | Covered by A11 and A7, as for D3g; stated in §2 |
| 3. C++20: a constexpr template whose stub can never be constant-evaluated is IFNDR | P0 (C++20) | — | Constexpr/consteval bodies stubbed only for C++23+ judges (condition 7) |
| 4. Retention must keep references outside the replaced statement; only source-written bodies | P1 | — | Stated in §2 |
| 5. The former condition 7 (constant-evaluation latitude) is a compile-success heuristic, and its context list was incomplete | P2 | — | Dropped; an early instantiation is a compile error and the checking build falls back |
| 6. CWG2518 covers non-template members of class templates (template-definition context) | P2 | — | Wording |

## 7. Plan

1. Codex soundness review; amend.
2. Part 1, report only (candidates, conditions, would-stub counts); sweep atl.
3. Part 2: edits, retention, render invariant, fallback rung, tests with GCC
   and Clang runtime oracles.
