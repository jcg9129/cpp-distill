<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: CTAD argument provenance (D3g/D3h) and arity-dead deduction guides (D3j)

Date: 2026-12-05 (written 2026-12-04). Design proposal and analysis only: no
code changed. **Revised 2026-12-04 (§7):** user decision "All, staged";
Stage 1 (Part A and the D3h arity rule) implemented; **Stage 2 (Part B,
policy D3j) implemented 2026-12-05 (§8).**
Base: cpp-distill main `853d726` (v0.2.0 + #154–#156). atl-cpp `5f3ca87`
(read-only), judge `cses` (GCC 13.3, `-std=c++23`, check compiler `g++-13`).
Evidence: CI sweep decisions and breakdown for
`problems/dynamic-tree-vertex-set-path-composite`
(`~/.persist/handoff/problems-6c27913/vertex-set-path-composite.top_tree_engine.{decisions,breakdown}.txt`).
Read: [design](../design.md) §1.3 (A7, A11, A16, A18, A19), §4.6 (fallback
ladder), §4.7 (D3e rule 1, D3g argument rule, D3h conditions 1–8);
[A16 proposal](2026-12-02-compile-time-dead-code.md) §3.3–3.4;
[A18 proposal](2026-12-03-constrained-out-members.md);
[A13 shelving record](2026-11-23-unreferenced-overloads.md);
[`progress.md`](../progress.md) "A13 unreferenced-overloads: shelved".

Labels: **measured** = compiled and run in this VM (GCC 15.2.0, Clang 22.1.8,
`-std=c++23`); **estimate** = method stated; **code** = `src/clang/constexpr_arms.cpp`
at `853d726` unless another file is named.

## Summary

- atl builds `top_tree`, `link_cut_tree` and the segment trees by CTAD from
  lambdas. D3g and D3h reject every argument of a CTAD-formed specialization
  ("CTAD-deduced argument has no written provenance"), and the rejection is
  inherited by every specialization formed inside it (`top_pool`,
  `top_tree_impl`). On the measured program that is the only reason for 31
  kept arms and the first reason for 8 of 12 kept constructors.
- **Part A (recommend, narrowed).** Give a CTAD site provenance when its
  selected guide is a user guide, an implicit guide of the class's own
  constructors or the copy deduction candidate, and every argument it deduces
  from has provenance, with **closure types accepted as opaque user records**
  (lambdas without a capture-default, outside default arguments, unevaluated
  operands and template heads). Soundness is carried by the existing
  tripwires, exactly as for function-template call sites today; provenance
  only keeps A16/A18 (compile success on the judge) likely. A risk-control
  **inherited-CTAD gate** is needed: GCC ≥ 14 in C++23 forms guides from
  inherited constructors (P2582) and Clang 22 does not, so Clang's guide
  selection can differ from the judge's (**measured**, §2.4). No new
  assumption; A16/A18 wording unchanged, but their practical scope widens:
  **user decision**.
- **D3h needs one more step.** Even with provenance, all 12 `top_tree_impl`
  constructors stay kept by condition 4 ("inheriting constructors: CTAD on
  `atl::top_tree`"). Proposed: replace the blanket CTAD clause of conditions 4
  and 5 by an **arity** test (the removed constructor's guide, implicit or
  inherited, has a parameter count incompatible with every CTAD site). This is
  compiler- and library-independent.
- **Part B (recommend, new policy D3j).** Remove a user deduction guide when it
  is **arity-dead**: no CTAD attempt anywhere in the TU (evaluated or not,
  instantiated or not, on the class, its aliases, or a class inheriting its
  constructors) has an argument count it can accept. A non-viable candidate
  never affects overload resolution, so the A13 holes (ambiguity flips, failed
  checks, SFINAE) cannot occur. "Unselected but viable" guides stay out: their
  removal cannot be tripwired and could change a judge-only selection
  silently. No new assumption; revisits the shelved A13: **user decision**.
- **Effect on this program** (short, estimate): guides −6.4 KB (17 of 18;
  compiler-independent, also on GCC ≥ 14 judges), constructors −4.0 KB (6 of
  12, needs Part A + arity relaxation and, for GCC ≥ 14 judges, the gate),
  arms −0.5 to −2 KB. About −11 to −12 KB of 84.8 KB. Removing the 6
  constructors and 17 guides from the header was **measured** to build and
  reproduce the sample output with GCC 15.2 and Clang 22.1.8, with the same
  deduced type. Part B alone also removes all 18 guides (≈6.7 KB) from every
  example that names `top_tree` only through its ready-made aliases.

## 1. Why written provenance exists, and why CTAD fails it

### 1.1 What it protects

D3g replaces a discarded `if constexpr` arm by `static_assert(!static_cast<bool>(C));`
and D3h removes a constrained-out constructor and inserts
`static_assert(!requires { requires (C); });` into the class. Both tripwires
make any compiler that selects the removed text fail to compile: a function
body is never an immediate context, and a class-scope assertion runs whenever
the class definition is instantiated. Hence, on *any* compiler, the pruned
program either behaves as the original does on that compiler or does not
compile (design §4.7, A16 proposal §3.4). Written provenance is **not** what
prevents silent behaviour changes; the tripwires are.

What provenance protects is the *compile* half of the contract, which A16 and
A18 assume: that the judge's compiler forms no specialization in which a
removed arm or constructor is selected. The parse only shows the
specializations the worker's Clang formed, with the worker's library and
target. The rules that make "the judge forms the same set" a reasonable
assumption are:

1. **Condition portability**: the condition's value follows from the
   standard and the program text (registry of verified traits, no `sizeof` of
   class types, no library typedefs, no floating point, …).
2. **Argument rule with written provenance** (design §4.7): every template
   argument the condition depends on is stable, *and* it is stable as
   written: "Stability is checked by provenance, not by the resulting type or
   value." A Clang-side `long` reached through `std::int64_t`,
   `decltype(v.size())` or a library iterator typedef is correct on the
   worker and different on another library or target; checking the written
   spelling (explicit argument, default argument, or the written expression
   a function argument was deduced from) is what rules that out. It is traced
   through enclosing instances up to non-template code.
3. **Target-equal facts**: builtin integer identity is admitted only when the
   worker's and the judge's integer model agree.
4. **Gates**: the CWG2518 gate makes the tripwire itself well-formed on the
   judge and on the checking compiler (before CWG2518, a dependent
   `static_assert` that can never hold is IFNDR).
5. **Risk controls**: no instance triggered from system code (S1–S4); D3h
   condition 1 (closed specialization set).

Compiler disagreement on overload resolution or deduction is explicitly *not*
excluded by these rules (A16 proposal §3.4 item 3): the checking build proves
the checking compiler agrees, and the remaining judge gap is A16/A18, a
compile error if violated. Function-template calls already rely on this:
`site()` (code L790) records the call arguments each deduced parameter came
from, and `provenance()` certifies them with `deduction()`, trusting Clang's
choice of overload.

### 1.2 Why a CTAD-formed specialization fails today

- `VisitCXXDeductionGuideDecl` (L1011–1018) inserts the return record of every
  *used* guide specialization into `a.classDeductions`.
- `provenance(d)` (L1975) fails at once for such a record (L1985):
  `argument provenance unavailable: CTAD-deduced argument has no written
  provenance`. No per-argument analysis is attempted, so arguments the
  condition does not even depend on (here the four closure types) block it.
- The failure propagates: `top_tree_impl<…>` and `top_pool<…>` are formed from
  written arguments inside `atl::top_tree<…>` (the base-specifier and
  `using pool_type = top_pool<…>`), and `provenance()` follows `site.contexts`
  up to the enclosing `top_tree<…>` specialization (L2012), which is in
  `classDeductions`. Arms (L2201) and D3h conjuncts (L2581) both call it.
- Even without the blanket check, the closure arguments would fail:
  `deduction()` (L1943) reaches `compress` through `sourceAuto` (L1934) to the
  `LambdaExpr`, and `expr()` rejects lambdas (L1911). Closure *types* are
  already accepted by `type()` as user records (L1670); only the deduction
  source is missing.
- Separately, D3h's constructor pass treats any CTAD on the class as a veto
  (condition 5, L2541 `class template argument deduction`) and any CTAD on a
  class inheriting its constructors as a veto (condition 4, L2667
  `inheriting constructors: CTAD on …`). The decisions file shows "no dead
  conjunct" only because the conjunct reason is recorded first; once the
  conjuncts pass, condition 4 keeps all 12 `top_tree_impl` constructors,
  because `atl::top_tree` declares `using base::base;` and is the CTAD target.

For the measured program, the selected guide is
`top_tree(R &&, Path, Point, Compress, Rake, AddVertex, AddEdge) -> top_tree<std::ranges::range_value_t<R>, Path, Point, Compress, Rake, AddVertex, AddEdge>`
(atl `top_tree_engine.hpp:2054`), with `R = std::vector<affine>&` (a variable
with a written type), `Path = affine` and `Point = point` (functional casts
`affine{}`, `point{}`), four closure types (`auto` locals initialized by
captureless lambdas), and `Reverse … ValuePlacement = void` (written class
defaults). `range_value_t` over a registered container is an existing
`element` row. Every argument would have provenance under Part A.

## 2. Part A: CTAD argument provenance

### 2.1 What a CTAD site decides

A deduction guide has no body. Class template argument deduction performs
overload resolution over the guides, takes the selected specialization's
return type as the variable's type, and then initializes normally
([over.match.class.deduct]). So the whole observable result of a CTAD site
is one class type. Part A asks: can that type's arguments be traced to
written text whose meaning the standard fixes? The guide's return type is
written (user guide) or is the class's own parameter list (implicit guide),
and its template parameters are deduced from the initializer arguments
exactly like a function template call. CTAD is therefore the function-call
case of `site()` plus one extra written hop (the guide's return type), with
two new questions: which guide was selected, and are the deduction sources
(often lambdas) stable.

### 2.2 Soundness argument (applies to every category below)

If the judge selects a different guide or deduces different arguments, it
forms a different specialization S′ in the original program too. In S′ a
replaced arm is either discarded (the replacement is unobservable) or selected
(its tripwire fails to compile); a removed constructor's dead conjunct is
either unsatisfied in S′ (the constructor is non-viable there, design §4.7
D3h) or satisfied (the class tripwire fires). The pruned program therefore
behaves like the original on the judge or fails to compile, independently of
how S′ came about. Part A changes only how likely a judge compile error is,
which is A16/A18's scope as written ("the judge's compiler instantiates no
specialization … that selects the arm"; "… in which the removed constructor's
dead conjunct is satisfied").

### 2.3 Categories

| Category | Verdict | Check | Why |
|---|---|---|---|
| User-written guide (not from a macro) | **in** | bind the guide's template parameters to the site's arguments (`site()`'s `collect` over the guide's parameter types); certify each source with `deduction()`; certify the return type's written arguments with `sourceLoc()` under those bindings; guide parameters left undeduced use their written defaults (`written()`), class parameters omitted from the return type use the class defaults (`defaults()`) | The return type is user text; the mapping from arguments to class arguments is language-defined deduction |
| Implicit guide from the class template's own constructor (primary template or partial specialization's primary) | **in** | same, over the constructor's parameter `TypeLoc`s; class defaults via `defaults()`; non-deducible positions (`std::type_identity_t<…>`, qualified names) supply nothing | Same; the constructor signature is user text |
| Copy deduction candidate (`C b(a)`, `C b = a`) | **in** | the class arguments are those of `a`'s type: `deduction(a)`, recursing into `a`'s own CTAD site | No guide text involved |
| Aggregate deduction candidate (C++20) | **out** (v1) | reason `CTAD: aggregate deduction` | Support arrived late and unevenly (Clang 17, GCC 11; paren-aggregate forms later); rare in atl |
| Alias template CTAD (C++20, P1814) | **out** (v1) | reason `CTAD: alias template` | Clang 19+ only, with fixes since; the derived guides are synthesized, not written |
| Inherited-constructor CTAD (C++23, P2582) | **out** | reason `CTAD: inherited constructors` | Not implemented by Clang 22.1.8, implemented by GCC 15.2 (**measured**); see §2.4 |
| Site with explicit arguments (`C<int> x(…)`) | n/a | already a written site | C++ has no partial CTAD: written arguments disable deduction entirely. The idiom for "some fixed, some deduced" is an alias template, i.e. alias CTAD (out) |

Deduction sources, i.e. what `deduction()` accepts for an argument
expression:

| Source | Verdict | Soundness |
|---|---|---|
| Variable with a written type, `T{…}`, `T(…)`, functional cast, init list, copy of such (existing) | in | existing rule |
| **Lambda-expression**, directly or through an `auto` local initialized by one (or a copy of such a local) | **in, new**, with restrictions below | [expr.prim.lambda.closure]/1: the closure type is "a unique, unnamed non-union class type". Its identity (distinct from every other type, equal for the same expression and enclosing specialization) and its category (`is_class`, not a union, not an aggregate…) are language-defined. What /2 lets implementations vary (size, alignment, trivial copyability, standard layout) is visible only through `sizeof` of class types or unregistered traits, which already taint. Invocability and return type are visible only through library traits (`std::invocable`, `invoke_result_t`, also inside user concepts such as atl's `binary_operation`), requires-expressions or `decltype`, which taint. So no portable condition can observe anything implementation-defined about a closure |
| Lambda with a capture-default (`[=]`, `[&]`) | out | Implicit captures are decided by odr-use analysis; GCC and Clang disagree even outside templates (design §4.7 vetoes). Capturing vs captureless changes default-constructibility and assignability (C++20), which guide constraints can test |
| Lambda in a default argument, default member initializer, template parameter default, alias template, `decltype`/`sizeof`/`requires` operand | out | Closure identity in these contexts has a history of GCC/Clang divergence (lambdas in unevaluated operands, P0315; default-argument closures per use) |
| Lambda produced by or crossing a macro | out | existing macro rule |
| Generic lambda | in | its closure type is still one non-template class; the call-operator template only matters through tainted traits |
| User class types (`affine{}`, user functors) | in | existing rule |
| Registered containers with stable written arguments (`std::vector<affine> values(n)`) | in | existing `container` rule; `range_value_t<R>` for `R = vector&` needs the element rows to see through the reference (implementation check) |
| Other library types (`std::plus<>{}`, `std::negate<>{}`, `std::array{…}` from library CTAD) | out | existing rule: library class types are not stable. Registering `std::plus<void>`-style transparent functors as opaque identity rows would be a separate registry decision (§6, item 6) |
| Literals | existing rules | `true`, `1.0`, `nullptr` stable; integer literals are builtin integer identities (unsuffixed large literals even change type with the target): category atoms always, identity only with target-equal facts; `'a'`, string literals (`const char*`) taint as character types |
| Calls (`atl::io::read_n<long long>(n)`) | out (v1) | possible later via the callee's written return type; the callee's overload choice is the §1.1 compiler gap already accepted for calls |

### 2.4 Guide selection on the judge: the inherited-CTAD gate

Guide selection is ordinary overload resolution over function templates.
GCC and Clang agree on it for user guides and constructor guides in all cases
atl uses, but not on the **candidate set** when the class inherits
constructors. P2582R1 (C++23) adds guides formed from the base's constructors
and guides. **Measured** (this VM):

```cpp
template<class T> struct B { B(T, int) {} };
template<class T> struct D : B<T> { using B<T>::B; };
template<class T> D(T, long) -> D<int>;
D d(1.5, 2);   // GCC 15.2 -std=c++23: D<double> (inherited guide, exact match)
               // GCC 15.2 -std=c++20 and Clang 22.1.8 -std=c++23: D<int>
```

The original program itself means different things on the two compilers,
and Clang's parse is not evidence for the judge. Every shipped profile is
C++23; every judge except `cses` and `timus` (GCC 13) runs GCC ≥ 14.
`atl::top_tree` and `atl::link_cut_tree` both declare `using base::base;`.

By §2.2 a divergence is still a compile error at worst, but it is a
systematic one, so a risk-control gate (like D3h condition 1) is proposed:

> A CTAD site whose target class inherits constructors gets provenance only if
> (a) the judge compiler does not implement P2582 in the profile's dialect, or
> (b) the checking compiler does (so the checking build exercises the judge's
> candidate set), or (c) every inherited candidate (base constructor or base
> guide) is arity-dead at the site (§3.3).

Rows, verified the CWG2518 way before use: GCC ≥ 14 with `-std=c++23`/
`gnu++23` implements P2582 (GCC 15.2 **measured**; GCC 14 from GCC's C++23
status page, to verify in its ChangeLog); GCC 13 does not (to verify); Clang
≤ 22.1.8 does not (22.1.8 **measured**: `D d(1.5, 2)` without the user guide is
rejected in C++23). The CI sweep (judge `cses` GCC 13, check `g++-13`) passes
(a). For `top_tree` on a GCC ≥ 14 judge, (c) fails at the measured site
(arity 7): the inherited guides of `top_tree_impl(std::size_t, Value, Path,
Point, Compress = {}, …)` (arity 4–8), of the range constructor (3–7) and of
the two pack-forwarding constructors are arity-live. They are not viable
there (a vector does not convert to `std::size_t`; `type_identity_t` blocks
deduction of `Path`), but proving that needs conversion and deducibility
reasoning that this proposal does not include. So on GCC ≥ 14 judges, Part A
gains nothing for `top_tree` unless the checking compiler is also GCC ≥ 14
(b). The local checker is often such a GCC; a Clang checker is not.

### 2.5 Identifying the selected guide

Clang does not store the selected guide in the initializer's AST; it marks
the selected guide specialization used (which is what `classDeductions`
relies on). Proposed: for a site X with deduced type S, the candidates are the
guide templates of S's class template that have a used specialization
returning S **and** accept X's argument count (§3.3). Each candidate must
certify; if none exists, fail closed (`CTAD: selected guide unknown`). If two
guides could both produce S at X, both are certified, so the result does not
depend on which one Clang chose. Each used specialization's template
arguments must equal the bindings computed from X (a cross-check against a
wrong match). A replay of Clang's guide overload resolution through
`Sema` is the alternative if this matching proves fragile in the spike.

### 2.6 Is a CTAD-site tripwire needed?

A site-level tripwire such as
`static_assert(std::is_same_v<decltype(tree), atl::top_tree<affine, affine, point, decltype(compress), decltype(rake), decltype(add_vertex), decltype(add_edge)>>);`
is spellable when every closure comes from a named variable (it compiles on
both compilers, **measured**), but not for a lambda written inline in the
initializer: a second lambda-expression is a different type. It is not needed
for Part A (§2.2: the arm and class tripwires already turn a different judge
deduction into a compile error), and it would not make Part B's "unselected
guide" variant sound either (§3.4). Not proposed.

### 2.7 D3h: conditions 4 and 5 by arity

Condition 5 (no CTAD on the class uses its implicit guides) and condition 4's
first clause (D, which inherits the constructors, is not a CTAD target) exist
because removing a constructor removes a guide: the class's implicit guide,
and with P2582 also D's inherited guide. With a dead conjunct, the removed
constructor's guide is non-viable for every *formed* specialization, but
during CTAD a guide's constraints are checked with the arguments that guide
deduces, which may describe a specialization the parse never formed. So the
blanket clause is needed, unless the guide never takes part at all.

Proposed replacement for both clauses: the constructor's implicit guide (and,
for each D inheriting it, the inherited guide) is **arity-dead** at every
CTAD site on the class, on D, and on aliases of either (§3.3 rules). An
arity-dead guide is never viable, so no deduction outcome or check depends on
it, on any compiler, with or without P2582. A constructor with a function
parameter pack or C varargs is never arity-dead. The rest of condition 4
(inheritable and `constexpr` survivors, no chains, formed base) stays.

For `top_tree_impl`, with Part A, the 8 constructors with a dead conjunct are
1311, 1325, 1337, 1367, 1379, 1395, 1442, 1447 (`has_reverse_callable`,
`has_tags`, `is_commutative`, `has_edge_values` are false for the formed
specialization). Against the only site (`top_tree`, arity 7): 1311 (9),
1325 (9–13), 1337 (10–14), 1367 (8), 1379 (8–12), 1395 (9–13) are arity-dead;
1442 and 1447 (`(tag, Args&&...)`) are not. Two tripwires result:
`static_assert(!requires{requires(has_reverse_callable);});` and the same for
`has_tags`.

### 2.8 Assumption status

No new assumption and no change to the A16/A18 texts: a judge-only CTAD
divergence becomes a compile error, as any judge-only overload divergence
already does. The user approved A16/A18 together with the argument rule as
it stands, and Part A widens the set of programs they are relied on for (CTAD
sites, closure types, and on GCC ≥ 14 judges a P2582 candidate set that the
worker cannot see, under gate (b)). **Needs user decision** (§6, items 1–3).
The arity relaxation of D3h conditions 4/5 introduces no new reliance.

## 3. Part B: deduction guides that can never be candidates

### 3.1 Why A13 was shelved

A13 removed constructors, operators and guides that no reference selected. Five
review rounds found that an *unselected* declaration still takes part in
lookup and overload resolution and changes failed checks that leave no
reference: ambiguity inside requires-expressions and traits, aggregate and
literal status, inherited-constructor hiding, deleted implicit members,
aggregate-deduction suppression by guides, ambiguous guides and a constrained
non-viable guide in checks (round 4), and CTAD through template-template
parameters. The sound remainder was "guides of templates with no CTAD attempt
anywhere", 32 guides / 11.5 KB / −0.26% at atl `5b14f2d`, judged not worth
another review cycle. The record's advice: if revisited, start from guides
only, with evidence that no CTAD is attempted for the template.

### 3.2 Why arity is different from "unselected"

All A13 holes need the removed declaration to be **viable** in some
resolution. Overload resolution compares viable candidates pairwise
([over.match.best]); a non-viable candidate is never compared, never makes a
resolution ambiguous, never wins, and its removal cannot change any outcome,
successful or failed, evaluated or unevaluated, on any compiler. A guide that
cannot accept the argument count of an attempt is not viable for it
([over.match.viable]/2; deduction fails first). The count is syntax, so it is
the same on every compiler and library, and it is known even for attempts in
uninstantiated templates, discarded statements, `requires`/`decltype`
operands and constraint checks: the attempt does not need to be evaluated to
be counted.

Set-level effects of a guide's mere existence, checked against
[over.match.class.deduct] (C++23):

- *Aggregate deduction candidate*: added only if the class has **no**
  user-declared guides (A13 round 4 item 1). Keep at least one user guide when
  the class could be an aggregate (C++20 definition, dependent bases assumed
  non-virtual); `top_tree` and `link_cut_tree` inherit constructors and are not.
- *Implicit `C()` guide*: depends on constructors, not guides.
- *Alias CTAD* derives guides from the underlying template's guides with the
  same function parameters; *P2582* derives D's guides from B's constructors
  and guides with the same function parameters. Arity is preserved, so
  attempts on aliases and on inheriting classes count for the base's guides.
- *Copy deduction candidate*: implicit, never removed.
- *Definition-time effects*: a non-template guide such as
  `link_cut_tree() -> link_cut_tree<>;` forms its return type when declared,
  which checks the class template's constraints and can instantiate templates.
  Removing it removes those triggers; their only observable effects are
  covered by A7 and A11, as for every other removal.

### 3.3 Proposed rule (policy D3j `arity-dead-guides`)

A user deduction guide of class template T is removed when all hold, else it
is kept with the reason:

1. **Every attempt is counted.** Collect every CTAD attempt in the TU whose
   target can draw guides from T: T itself, alias templates of T, and classes
   inheriting T's constructors (using-declaration resolved; unresolved keeps
   all): variable declarations (with or without initializer), functional
   casts, `new`, static data members, init-captures, in any context including
   uninstantiated and unevaluated code. Every `DeducedTemplateSpecializationType`
   naming such a target must be matched to a collected attempt; an unmatched
   one, or one with a dependent or template-template-parameter name, keeps all
   of T's guides (`CTAD: unaccounted placeholder`).
2. **No attempt with unknown arity.** A site with a pack expansion among its
   arguments, a designated initializer list, a class-type NTTP placeholder
   (`template<T x>`), or T (or an alias) passed as a template template
   argument anywhere (user or system code: `std::ranges::to<T>`, A13's open
   hole) keeps all guides (`CTAD: unknown arity`).
3. **Arity.** For each site, the accepted counts: parenthesized or `=` with
   k arguments → k; `T x;` and `T()` → 0; braced with k elements → k, and 1
   (initializer-list phase). A guide's range is [required parameters, all
   parameters] (guides accept default arguments: **measured** on both
   compilers), unbounded with a function parameter pack or `...`. The guide is
   arity-dead if no site's accepted count is in its range.
4. **Aggregate rule.** If T could be an aggregate, keep its first guide.
5. The guide crosses no macro invocation and contains no source directive
   (existing rule).

Removal is per declaration, inside a retained family (guides are today kept
by family aggregation); retention skips removed ranges as for D3h
constructors. Opt-out `--no-assume=arity-dead-guides` gives byte-identical
output to the policy without D3j. No tripwire is possible or needed.

### 3.4 What stays out

- **Viable but unselected guides.** Their removal is sound on the compiler
  that selected (pairwise argument) only for successful resolutions, and
  across compilers it is not tripwire-protected: if the judge selects the
  removed guide G in the original (a different ranking, a P2582 candidate
  set, or a guide constraint such as `std::copyable<Value>` or
  `std::ranges::sized_range<R>` that is true on the judge's library and false
  on the worker's), after removal it picks another guide, possibly yielding
  the type Clang deduced, and the §2.6 site tripwire passes: a silent change
  from the judge's original. Only a new A8-style assumption ("the judge
  deduces the same type as Clang at every CTAD site") would cover that. Not
  proposed.
- **Conversion- or deducibility-dead guides** (a leading tag parameter that the
  argument cannot convert to; a template parameter without default that no
  deducible position mentions). Both are language-defined in principle, the
  latter cheaply. Deducibility would also settle the P2582 candidates of
  §2.4. Deferred: arity alone already covers 17 of 18 `top_tree` guides.

### 3.5 Verdict

In. Arity-dead guides differ from A13 in kind: the evidence is a universal
syntactic fact about all attempts, not the absence of a reference, and it
answers the A13 record's precondition ("evidence that no CTAD is attempted")
in the stronger form "no attempt could consider this guide".

## 4. Expected effect

### 4.1 This program (cses, short bytes; top_tree_engine.hpp ≈40.4 of 84.8 KB)

| Item | Requires | Removed | Bytes |
|---|---|---|---|
| Deduction guides | Part B | 17 of 18 (all but `2054`) | −6,445 B (breakdown sizes: 6,703 − 258) |
| Constructors 1311, 1325, 1337, 1367, 1379, 1395 | Part A + §2.7 (+ gate (a) or (b) on GCC ≥ 14 judges) | 6 of 12 | ≈ −4.0 KB (breakdown 402 + 600 + 642 + 605 + 884 + 952 = 4,085 B, bodies already stubbed by D3i, minus two tripwires ≈100 B) |
| Discarded arms | Part A | 31 candidates | ≈ −0.5 to −2 KB: compact arm text 1,858 B vs tripwires 1,521 B; only 13 arms are shorter than their tripwire (net ≈0.8 KB compact, before name shortening); the rest stay unless restoring them changes the kept set. Declarations named mainly from these arms (`raise_edge_leaf`, `raise_path`, `check_edge`, `pull_edge_leaf`, `rpush`) are the possible cascade |
| **Total** | A + B + §2.7 | | **≈ −11 to −12 KB (≈13–14%)**; B alone ≈ −6.4 KB; A without §2.7 ≈ −7 to −8.5 KB with B |

What stays and why:

- Constructors 1302 and 1356: satisfied (the forms the program uses).
- 1415 and 1435: their candidate conjuncts are library traits
  (`std::default_initializable`, `std::constructible_from`) and
  `top_clusters::is_ready_made`, which the analysis reports as a library trait;
  1435's `!has_edge_values` is satisfied. Unchanged by this proposal.
- 1442 and 1447: dead conjunct after Part A, but the pack-forwarding
  signature is never arity-dead (§2.7); their other conjunct
  `top_tree_constructible<top_tree_impl, Args...>` names the class. ≈0.2 KB.
- The default constructor is not a D3h candidate.
- 26 of the 57 arms are kept for other reasons (25 never instantiated, 1
  macro).

**Measured** sanity check (atl `5f3ca87` header, hand-edited the way D3h/D3j
would): the 6 constructors removed with the two tripwires, the 17 guides
removed; GCC 15.2 and Clang 22.1.8 `-std=c++23 -O2` build it and reproduce
`dynamic-tree-vertex-set-path-composite.out`, and
`decltype(tree)` is unchanged on both (GCC exercises its P2582 candidate set
here). This checks the example, not the rules.

### 4.2 Other atl structures (estimate, from atl `5f3ca87` sources)

- **Ready-made `top_tree` aliases** (`sum_top_tree`, `diameter_top_tree`,
  `extremes_top_tree`; `problems/dynamic-tree-diameter`,
  `dynamic-tree-subtree-add-subtree-sum`, `docs/examples/top-tree/*`): no CTAD
  attempt at all, so Part B removes all 18 guides (≈6.7 KB short each; not an
  aggregate). This is the largest single item of the proposal. Part A does
  not apply (the arguments are written).
- **`link_cut_tree`** (14 guides): arity-3 and arity-4 sites leave 2 and 3
  guides; ≈11–12 removed per example (≈2–3 KB). Part A is blocked by
  `std::plus<>{}`, `read_n` call results and `0LL` (identity needs
  target-equal facts).
- **`subtree_link_cut_tree`, segment trees, `dual_segment_tree`,
  `euler_tour_tree`**: 2–6 guides, mostly arity-distinct; small. Part A is
  blocked by `std::plus<>`/`std::negate<>`, `std::array{…}` (library CTAD),
  `commutative_tags` forms with library functors.
- So Part A, as scoped, helps programs that pass lambdas or user functors and
  user values or registered containers (the measured problem is the corpus
  example). Registering the transparent standard function objects would
  widen it (§6 item 6).

## 5. Implementation plan

**Part 0 (spike, report only).** Collect CTAD sites and guide arities; print
per-guide `guide <file:line> <class>: removable|kept (<reason>)` and per-site
Part A verdicts without changing output; sweep atl. Confirm the guide
matching of §2.5 on the corpus.

**Part A** (`src/clang/constexpr_arms.cpp`):

1. Site collection in `ConstexprArms`: `VarDecl` whose written type contains a
   `DeducedTemplateSpecializationType`, `CXXFunctionalCastExpr`,
   `CXXTemporaryObjectExpr`, `CXXUnresolvedConstructExpr`, `CXXNewExpr`; record
   target template (alias, inherited flags), argument expressions, braced
   flag, arity, contexts and the deduced specialization. Shared with Part B.
2. Replace the blanket L1985 check by `ctadProvenance(S)`: gate (§2.4),
   category (§2.3), guide matching (§2.5), parameter binding through a
   generalized `site()`/`collect` (L790) over the guide's parameters,
   `deduction()` for sources, `sourceLoc()`/`defaults()` for the return type.
   Keep `classDeductions` as the fallback when a site cannot be matched.
3. `deduction()` (L1943): closure sources with the §2.3 restrictions; check
   that `range_value_t<V&>` passes the element rows.
4. Constructors: replace L2541 and the CTAD clause at L2665–2667 by the arity
   test (§2.7), using the shared site list.
5. Gate rows: `src/core/prune/extract.cpp` next to `compilerGate` (L101), model
   field and protocol field like `discardedArmsGate`; report
   `inherited-CTAD gate: <judge> … <checking> …`.

**Part B** (policy D3j): model entries (`src/core/prune/prune.h`,
`protocol.cpp`, validation in `prune.cpp`; protocol version bump), worker
decision next to D3h, retention skipping removed ranges and per-declaration
guide removal inside a kept family (`src/clang/prune_extract.cpp`), rendering
(`src/core/render/render.cpp`), report counts and lines
(`src/core/report/prune.cpp`), opt-out (`src/core/command/options.cpp`). The
closed A13 branch `origin/unreferenced-overloads` has guide-identity and
CTAD-attempt code worth reading, not merging.

**Docs.** design.md §4.7 (argument rule CTAD paragraph; D3h conditions 4/5;
D3j), §4.9 report lines, §6 tests; §1.3 A16/A18 scope note if the user so
decides; progress.md.

**Tests** (runner style of `discarded_arms_tests.cpp`/`constrained_out_tests.cpp`,
GCC and Clang compile and runtime oracles, C++20 and C++23):

- Part A positive: the measured `top_tree` shape reduced to a fixture (user
  guide, `range_value_t` of a vector, `T{}` arguments, closures from `auto`
  locals and inline); implicit constructor guide with `type_identity_t`
  parameters and class defaults; copy deduction from a CTAD-declared
  variable; generic lambda; two lambdas with `is_same_v<F, G>` in a condition.
- Part A negative (arm kept, reason checked): the §2.4 P2582 program with a
  GCC ≥ 14 judge and a Clang checker, and the same accepted with a GCC 13
  judge; capture-default lambda; lambda in a default argument, in
  `decltype`, in an alias template; lambda from a macro; alias CTAD;
  aggregate CTAD; a closure observed through `std::is_empty_v` or
  `std::is_trivially_copyable_v` (taints); `std::plus<>{}`; an unsuffixed
  integer literal without target-equal facts; a guide returning
  `C<typename std::iterator_traits<It>::value_type>`; two guides producing
  the same type from different parameters (both certified or kept).
- D3h: base constructor arity-live at a derived CTAD site under GCC 15
  `-std=c++23` (kept); arity-dead (removed, runtime identical on GCC 15 where
  P2582 is active); pack-forwarding constructor (kept); default arguments
  (range); tripwire firing when a judge-like build forms the satisfied
  specialization.
- Part B: aggregate template with one guide-shaped CTAD, all guides
  arity-dead (one kept; removing all changes the result, as in A13 round 4);
  two arity-2 guides ambiguous inside `requires { C(a, b); }` (both kept);
  pack-expansion site; braced `C{a}` with an initializer-list guide; designated
  initializer; `T` passed to `std::ranges::to`; template-template CTAD in
  user code; alias CTAD site counting for the underlying guides; D inheriting
  B's guides under GCC 15 C++23; guide with default arguments; non-template
  guide on a constrained class; attempts only in an uninstantiated template,
  a discarded arm and a `decltype`; A13's `rule1_round4_*` guide fixtures as
  regressions; opt-out byte identity.

**CI.** atl sweep at `5f3ca87` with `cses`: 0 run failures, no example grows,
per-example D3j counts and D3g/D3h deltas against the v0.2.0 sweep. A second
sweep with a GCC 15 C++23 profile whose check list starts with `g++-15`
(`atcoder`, `kattis` or `qoj`) exercises gate (b) and P2582 on the checking
build.

**Order.** Spike → Codex soundness review of §2 and §3 → Part B (independent,
largest gain) → Part A with §2.7 → sweeps. Codex worktrees, VM build trees
and sweep artifacts are deleted after merge.

**Risks.**

- Part B has no tripwire: a missed CTAD form in site collection is a silent
  change. Mitigated by the placeholder accounting of §3.3 item 1 (fail closed)
  and the adversarial fixtures; this is the main review target.
- §2.5 guide matching relies on Clang's used flags; a wrong match is caught by
  the binding cross-check, and an unmatched site fails closed.
- Part A raises the judge compile-error risk slightly (A16/A18), mainly where
  gate (b) admits a P2582 judge that the worker cannot model; the fallback
  ladder covers only the checking compiler.
- The gate rows for GCC 13 and GCC 14 are from documentation until verified.
- The D3g gain on this program is small; most of Part A's value here is
  unlocking D3h, which in turn needs §2.7.

## 6. Decisions needed from the user

1. **Part A** (CTAD sites get provenance through user guides, constructor
   guides and copy deduction): adopt as a widening of the D3g/D3h argument
   rule, with A16/A18 wording unchanged? Recommended: yes.
2. **Closure types** as stable opaque arguments, with the §2.3 restrictions.
   Recommended: yes (part of item 1, listed because it is new ground).
3. **Inherited-CTAD gate**: (a) judge without P2582 *or* (b) checker with
   P2582 *or* (c) all inherited candidates arity-dead (recommended); stricter
   alternative: (a) or (c) only, which gives no `top_tree` gain on GCC ≥ 14
   judges even with a GCC ≥ 14 checker.
4. **D3h conditions 4 and 5** replaced by the arity test (§2.7). Recommended:
   yes; it adds no reliance.
5. **Part B, policy D3j `arity-dead-guides`**, revisiting the shelved A13 for
   guides only, no new assumption, opt-out `--no-assume=arity-dead-guides`.
   Recommended: yes, implemented first.
6. Separate, not required here: registry rows for transparent standard
   function objects (`std::plus<>`, `std::negate<>`, …) as opaque identities;
   deduction through a callee's written return type; deducibility-dead guides
   (would also settle the P2582 candidates of `top_tree`); alias and aggregate
   CTAD support.

## 7. Revision after Codex review and GCC probes (2026-12-04)

Inputs: Codex soundness review of §2–§3
([`2026-12-05-ctad-provenance-codex.md`](2026-12-05-ctad-provenance-codex.md),
verbatim) and a CI probe of the §2.4 program on the `gcc:13.5`, `gcc:14.4`,
`gcc:15.3` and `gcc:16.2` Docker images.

### 7.1 User decisions (2026-12-04): "All, staged"

- **Stage 1 (implemented with this revision):** Part A (CTAD argument
  provenance, closure types, inherited-guide gate (a) or (b) or (c)) and the
  §2.7 arity rule replacing the blanket CTAD clauses of D3h conditions 4 and
  5. Both are covered by the existing arm and class tripwires; no new
  assumption, A16/A18 wording unchanged (scope note in design §1.3).
- **Stage 2 (separate):** Part B, policy D3j `arity-dead-guides`. It has no
  tripwire, so it first needs the **R-reachability quarantine** (keep every
  guide of a template nested in, or reachable from, a class in R, i.e. used
  by system code, including member templates and member aliases reached
  through a user type passed to a system template: Codex finding 1) and the
  range-for fixture (Codex finding 3) for D3j itself.

### 7.2 Probe: P2582 by compiler version

The §2.4 program (`D d(1.5, 2)` with inherited `B(T, int)` and user guide
`D(T, long) -> D<int>`):

| Compiler | `-std=c++20` | `-std=c++23` / `gnu++23` | Without the user guide (C++23) | `__cpp_deduction_guides` (C++23) |
|---|---|---|---|---|
| GCC 13.5 | `D<int>` | `D<int>` | rejected (no inherited guides) | 201907L |
| GCC 14.4 | `D<int>` | `D<double>` (inherited guide) | accepted | 202207L |
| GCC 15.3 | `D<int>` | `D<double>` | accepted | 202207L |
| GCC 16.2 | `D<int>` | `D<double>` | accepted | 202207L |
| Clang 22.1.8 (§2.4) | `D<int>` | `D<int>` | rejected | — |

The shipped profiles record `__cpp_deduction_guides` 201907L for GCC 14.2
(`codeforces`) and GCC 15.2 (`atcoder`, `kattis`, `library-checker`, `qoj`),
although GCC 15.2 was measured forming inherited guides (§2.4). The macro is
therefore **not** a usable gate.

### 7.3 The gate as implemented

The gate uses the judge profile's compiler family and major (`__GNUC__`) and
its dialect (`__cplusplus`), computed in `preparePruning` and carried in the
worker input as `inheritedCtadGate` (protocol 20, reported as
`inherited-CTAD gate: …`):

- (a) `absent on judge`: GCC ≤ 13 (feature removals do not happen within a
  major, so 13.2/13.3 behave like the measured 13.5), GCC in a dialect before
  C++23, or Clang ≤ 22. The `cses` and `timus` profiles (GCC 13, `__cplusplus`
  202100L) pass.
- (b) `formed by checking compiler`: the checking compiler is GCC ≥ 14 with
  `__cplusplus` ≥ 202302L. Clang ≤ 22.1.8 never passes (b); an unknown or newer
  Clang counts as not forming them for (a) and (b) alike.
- otherwise `possible`, and (c) decides per attempt: every inherited candidate
  (each base constructor, each base guide, arities 0 and 1 for the base's
  default and copy candidates; no inheritance chains, no aggregate base) is
  arity-dead at the attempt.

Assuming GCC ≥ 14 C++23 forms inherited guides is conservative: it only
withholds provenance under (a). The worker's own Clang (LLVM 23.1.5) has no
inherited-guide kind in its AST (`SourceDeductionGuideKind` is `None` or
`Alias`), so the parse never selects such a guide.

### 7.4 How each Codex point is handled

1. *System code reaching templates through user types (D3j).* Stage 2 (R
   quarantine above). Stage 1 is unaffected: Part A only certifies
   provenance, and the D3h arity rule keeps conditions 1 and the S3/R exposure
   checks (a class nested in or reachable from R keeps its constructors);
   attempts located in system code count with unknown arity.
2. *Coroutines.* Already vetoed by D3g (design §4.7 vetoes,
   `constexpr_arms.cpp` `decide()`: an enclosing coroutine keeps every arm).
   Regression fixture `CTAD closure arm in a coroutine` (closure provenance
   would otherwise certify the condition).
3. *Range-for CTAD.* Fail closed: a range-for declaration with a placeholder
   is a recognized attempt with no source argument; it gives no provenance
   (`CTAD: range-for declaration`) and unknown arity (constructors kept).
   Fixtures in `discarded_arms` and `constrained_out`; the D3j fixture follows
   in Stage 2.
4. *A class assertion cannot rescue an accounting error.* Accepted: the
   arity rule is only as good as the attempt accounting, so the accounting
   fails closed. Every `DeducedTemplateSpecializationType` placeholder must be
   the placeholder of a recognized attempt (variable, functional cast,
   temporary object, dependent construction, `new`), else the target's arity
   is unknown; template-template placeholders keep every template passed as
   a template-template argument; class-type NTTP placeholders, pack
   expansions, designated initializers, array `new`, attempts in system code
   and guide specializations without any recognized attempt are unknown.
   Counted as a conservative superset: required parameters after defaults on
   any redeclaration up to all parameters; any constructor with a function
   parameter pack or `...` stays; braced initializers count k and 1; source
   arguments are counted, not the selected constructor's AST arguments after
   default insertion. Gate (b) is not used for D3h; the arity rule holds on
   every compiler with or without P2582.
- *Closures.* Identity is the lambda-expression node, which differs per
  enclosing specialization (an instantiated lambda is a distinct node, and
  enclosing instances are certified as for written sites). Only the closure
  type is a source; captured values never gain provenance. Kept out:
  capture-defaults, lambdas in default arguments, default member
  initializers, template heads and requires-clauses, alias templates and
  unevaluated operands.
- *Alias and aggregate CTAD* stay out (`CTAD: alias template`,
  `CTAD: aggregate deduction`). An alias-CTAD attempt also leaves the
  target's arity unknown in D3h (fixture `alias-ctad`: kept although its
  count alone would free the constructor).

### 7.5 Stage 1 implementation notes

- `src/clang/constexpr_arms.cpp`: shared attempt syntax (`CtadAttempt`,
  `ctadAttempt`, `arity`); `ConstexprArms` collects attempts, placeholders,
  used guides and admitted lambdas; `Portable::provenance` certifies a
  CTAD-formed specialization through all its attempts (`deducedClass`,
  `ctadCheck`, `certifyGuide`, `inheritedGate`); `deduction()` admits
  closures and CTAD-declared variables and temporaries; `Constructors`
  records per-target arities and `deductionReason` replaces the blanket
  conditions 4/5. Guide matching follows §2.5: every used guide
  specialization returning S that accepts the attempt's count is certified;
  none means `CTAD: selected guide unknown`.
- `src/core/prune/extract.cpp`, `prune.h`, `protocol.cpp` (protocol 20),
  `prune.cpp` (validation), `report/prune.cpp` (`inherited-CTAD gate:` line).
- Tests: `discarded_arms` (top_tree shape under gates (a), (b), (c) live and
  dead, with a GCC/Clang C++23 runtime oracle; closures, copy deduction,
  braced, class defaults; capture-default, default argument, default member
  initializer, `decltype`, alias, aggregate, range-for, coroutine,
  `std::plus<>`, `std::vector`, `iterator_traits` guide), `constrained_out`
  (arity-dead and arity-live attempts in every attempt form, defaults, packs,
  ellipsis, braced, range-for, pack expansion, an atl-like 8-constructor class
  under gates (a) and `possible`), unit tests for the gate per shipped profile
  and its immutability.

### 7.6 Measured effect on the real program (indicative)

atl `5f3ca87`, `docs/examples/problems/dynamic-tree-vertex-set-path-composite.cpp`,
`--shorten-names --judge cses` (gate `absent on judge`), `DISTILL_D3G_TRACE=1`,
built and run in the ARM64 development VM (not target-equal with the x86_64
CI judge facts, so bytes are indicative only):

| Build | D3g arms replaced | D3h constructors removed | `short` bytes |
|---|---|---|---|
| base `853d726` (ARM64) | 0 | 0 | 84,503 |
| Stage 1 (ARM64) | 30 (all in `ds/top_tree_engine.hpp`; 2,234 B, tripwires 1,470 B) | 6 (`top_tree_impl` 1311, 1325, 1337, 1367, 1379, 1395; 5,327 B, 2 tripwires 112 B) | 79,319 |

−5,184 B (−6.1%) against the ARM64 base; the CI x86_64 base is 84,832.
1442 and 1447 stay (`inheriting constructors: CTAD on atl::top_tree
(parameter pack or ellipsis)`), as predicted in §2.7; 21 arms stay as never
instantiated. The pruned output builds with GCC 15.2 and Clang 22.1.8
(`-std=c++23 -O2`) and reproduces the example's `.out`.

### 7.7 Codex review of Stage 1 and widened A6 (2026-12-05)

Codex's review of `6a8d274` found one P1: a judge-only system header can
spell a user class template and run a CTAD the parse never sees.

```cpp
template<class T> struct X {
  static constexpr bool on = std::is_integral_v<T>;
  X() {} X(void*, int) {} X(T*, int) requires(on) {}
};
X() -> X<void>;  X(void*, int) -> X<void>;
X seed;
#include <probe.hpp>   // checker: inline int probe() { return 0; }
                       // judge:   inline int probe() { X x(static_cast<int*>(nullptr), 0); return x.on; }
int main() { return probe(); }
```

The parse sees only the 0-argument attempt, so the arity rule removes
`X(T*, int)`; on the judge the original deduces `X<int>` through that
constructor's implicit guide (returns 1), the pruned program falls back to
`X<void>` (returns 0) and the class tripwire passes. The previous blanket
veto kept the constructor because of `X seed`.

**User decision (2026-12-05): "Widen A6".** The judge's standard library
headers refer to user-declared classes, class templates and alias templates
only through types and templates passed to them (template arguments, deduced
argument types, and base and member types reached from those) and the names
in the ADL list; they never spell a user-declared name (design §1.3). This
excludes the counterexample, and is what the D3h arity rule, Part A and
Stage 2's R-reachability quarantine rely on for judge-only system code. A6 is
now reported whenever an arm is replaced or a constructor removed, not only
when a family is removed. The counterexample is the `constrained_out` fixture
`a6-judge-only-system-ctad` (parse-visible program: removed, relying on
widened A6). No other code change.

## 8. Stage 2: arity-dead deduction guides (D3j, 2026-12-05)

Implemented as policy D3j (design §4.7 *Arity-dead deduction guides*,
§4.9 report lines, §4.6 ladder). No new assumption; the R-reachability
quarantine relies on widened A6 (§7.7). Changes against §3.3:

- *Every attempt is counted* reuses the D3h attempt accounting of Stage 1
  (§7.4 item 4), so D3h and D3j cannot disagree about which attempts exist.
  Range-for, class-type NTTPs, pack expansions, designated initializers,
  array `new`, system-code attempts, unmatched placeholders and guide
  specializations, template-template placeholders **and alias-template
  attempts** keep all guides of the target (`unknown arity`). §3.3 counted
  alias attempts by arity; Stage 1 already treats them as unknown, and D3j
  keeps that (fail closed). Attempts on classes inheriting the target's
  constructors count for its guides, transitively (P2582).
- *R-reachability quarantine* (Codex finding 1, §7.1): a class template is
  kept whole when it, an enclosing class, or a class inheriting its
  constructors is reachable from what system code is passed. Revised after
  Codex's review of `20793f2` (three P1 escapes: a template parameter
  default `template<class T = H<int>> using value_type = T;`, an unused
  partial specialization `API<T*>` naming `H<int>`, and a `void` callback
  body passing `H<int>*`): the closure is now conservative by construction.
  Every reachable declaration is traversed whole as written (template heads
  and defaults, constraints, all members and specializations, every body,
  default arguments and member initializers, friends, nested classes), every
  user declaration, type and template it references becomes reachable to a
  fixpoint, dependent names reach every same-named user declaration, and an
  unresolvable name quarantines all guides. The category-trait exemption of R
  is dropped for D3j (no tripwire). Fixtures `codex-template-default`,
  `codex-unused-partial-specialization` and `codex-callback-body` compile the
  original and pruned programs with GCC against Codex's judge-only headers
  (original returns 1) and require equal results; the guide is kept.
  Codex round 2 (on `c776ec0`/`e6b6502`) found the same family twice more:
  the closure normalized an explicit function-template specialization
  (`template<> auto hidden<API>(API) { return H<int>(0); }`) and a variable
  template's explicit or partial specialization to the primary, never
  traversing their own bodies, return types and initializers. Now every
  reachable template (class, function, variable, member templates), member
  function, static data member or member class brings all its partial and
  explicit specializations, wherever declared in the TU, as independent
  declarations; normalizing to a pattern only adds. Fixtures
  `codex-function-explicit-specialization` and
  `codex-variable-explicit-specialization` (same judge-header oracle), plus a
  variable-template partial specialization and an explicit member
  specialization. Codex round 3 (on `30ec11a`): a reachable class template's
  own guide (`K(int) -> K<H<int>>`) and user specializations of system
  templates reached by customization lookup (`std::tuple_element<0, API>`)
  were outside the closure. Now reaching a class template brings its guides,
  and every user specialization of a system template or member, and every
  user declaration in a system namespace, is a root. Fixtures
  `codex-guide-of-reachable-template`, `codex-system-template-specialization`
  and `std-hash-specialization`, with the judge-header oracle. Codex round 4
  (on `d21edef`): an instantiated local class normalized to its pattern lost
  the enclosing specialization's arguments, and an out-of-class member
  variable-template head with its own default was skipped. Rather than a
  fifth patch, the traversal model changed: every reached declaration brings
  all its redeclarations and its described template's, templates are
  traversed with all instantiations as well as patterns, and nested
  declarations bring their instantiated form and the template arguments of
  every enclosing specialization (not the enclosing body: reaching `main`
  through any lambda passed to `std::sort` removed every atl gain).
  Fixtures: Codex's two cases plus six own adversarial cases of the same
  family (`adv-*`: in-class friend template with a default, a default added
  in a later function-template redeclaration, an out-of-class member class
  template, a lambda in a default member initializer, a member template of
  an explicitly-instantiation-declared base, a local class inside a lambda).
- *Aggregate rule*: all of C's guides are kept unless the primary definition
  declares or inherits a constructor (an undefined C keeps them). §3.3 kept
  only the first guide; keeping all is simpler and only loses bytes on
  aggregate templates.
- *Spelling*: no macro, no source directive, no lambda-expression in the
  guide; under `--no-assume=instantiation-effects` non-template guides and
  guides naming non-dependent specializations are kept.
- *Retention*: removal deletes the declaration through its `;`; the guide's
  family stays united with C; dependency extraction and rule 2 skip the
  removed text. Removals are never restoration candidates. Protocol 21.
- *Ladder*: the second rung is "pruned without A16, A18, A19 and D3j".
  `--no-assume=arity-dead-guides` gives byte-identical output to the policy
  without D3j.

Tests: `arity_dead_guides` (worker, 46 cases, one per keep rule) and
`arity_dead_guides_pipeline` (GCC 15.2 and Clang 22.1.8, `-std=c++23`,
runtime oracles, opt-out byte identity, shortening, a forged removal that
fails the build and takes the second rung). Results and the indicative atl
effect: progress.md "Implementation notes (CTAD Stage 2, 2026-12-05)".
