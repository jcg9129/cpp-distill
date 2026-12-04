<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: removing constrained-out members (A18, policy D3h)

Date: 2026-12-03. Design proposal: no production code yet.
Base: cpp-distill main `6b5454d`, Release run 47067535685, atl-cpp `3247925`
(read-only), judge `cses`. Read for this proposal: [design](../design.md) §1.3
(A1–A16), §4.6 (fallback ladder), §4.7 (families, keep rules, D3e, D3g);
[A16 proposal](2026-12-02-compile-time-dead-code.md) and its
[Codex review](2026-12-02-compile-time-dead-code-codex.md).

**Decision (user, 2026-12-03):** proceed ("Do as you want", after the
measurement below was presented as a decision); the atl owner asked for it in
the atl session the same day.

Labels: **measured** = compiled and run; **estimate** = extrapolation, with the
method stated.

## Summary

- A member function of a class template whose constraint can never be
  satisfied for this program is dead text: in every specialization the
  program forms it is not a viable candidate in any context. atl's
  `top_tree_impl` has 13 constructors that differ only in trailing
  requires-clauses on class-level flags (`has_tags`, `has_reverse_callable`,
  `has_edge_values`, `is_commutative`), plus same-name member overloads selected
  the same way (`at`, `link`, `cut`, `apply`). Today they are all kept: as one
  overload unit ("family aggregation") or by name (D3e rule 5).
- Proposed: remove a **constructor or constructor template** when one top-level
  conjunct of its constraint is *dead*, that is false in every specialization
  of the class, under the conditions of §3. Ordinary member functions are out
  of scope for the first version (§7: the Codex review found that a name
  denoting an overload set is observable without overload resolution). Each class with removals gets one tripwire per distinct
  dead conjunct, `static_assert(!static_cast<bool>(C));`, at the end of the
  class body. The class body is instantiated with every specialization, so a
  judge that forms a specialization where C holds fails to compile instead of
  misbehaving.
- New assumption **A18 `constrained-out-members`**, opt-out
  `--no-assume=constrained-out-members`.
- Upper bound (**measured**, hand edit of the distilled output, g++ -O2 build
  and run, identical output): top-tree-subtree −5.2 KB (68 129 → ≈62 900 B
  short), top-tree-path −4.6 KB (61 907 → ≈57 300), top-tree-diameter −5.6 KB
  (60 525 → ≈55 000). top-tree-basic: 0 (it forms two `top_tree_impl`
  specializations and every flag differs between them); after atl split it
  into one tree per example (atl PR #42), the same −5.2 KB as subtree.
  These numbers include member functions; constructors alone (the scope after
  review) are ≈5.8 KB of the 6.9 KB strip bytes on top-tree-subtree, about
  −4.4 KB short (estimate: share of the measured cut).

## 1. Language facts used

1. A function whose constraints are not satisfied is not viable
   ([over.match.viable]/3); for a function template, constraint checking is
   part of deduction ([temp.deduct.general]/5) and failure is a deduction
   failure. Address-of-overload-set ([over.over]/5) and inherited and implicit
   calls go through the same rules. So for a specialization where the
   constraint is false, the member never wins and never makes a call
   ambiguous: removing it leaves every overload resolution result, every
   trait and concept answer (`is_constructible`, `constructible_from`,
   `invocable` …) and every SFINAE outcome unchanged, **provided name lookup
   still finds the same set minus that member** (§3, conditions 3–5).
2. A trailing requires-clause on a non-template member of a class template,
   and the requires-clause of a member template, are not instantiated with the
   class ([temp.inst]/17): the constraint is checked only when the member is a
   candidate. A class-level conjunct (one that names only the class's template
   parameters and members) has one value per specialization.
3. A constraint's normal form splits `&&` at the top level, through
   parentheses and concept-ids ([temp.constr.normal]); if any conjunct is
   unsatisfied, the constraint is unsatisfied. Disjunctions are not split.
4. Functions do not affect layout, triviality is decided by eligible special
   members only ([special]/6), and virtual functions cannot have a trailing
   requires-clause ([class.virtual]/6).

## 2. What is removed and what is inserted

*Candidates.* In user code: a constructor or constructor template, declared in
the definition of a class template (primary or partial specialization) or of a
member class of one, with a requires-clause (trailing, or on the constructor's
own template head), that is not a default, copy or move constructor. Its
out-of-line definitions are part of the same removal, identified by Clang's
declaration identity, not textually. Constructors have no name that an
expression can use as an overload set: they cannot be named in `decltype`,
have their address taken or be passed as an argument, so the declaration-set
observations of §7 findings 1 and 2 cannot reach them. Every use goes through
overload resolution (initialization, `is_constructible`/`constructible_from`,
list-initialization phases, which select by viability) or through CTAD and
inheriting constructors, handled by conditions 4 and 6.

*Dead conjunct.* A top-level conjunct C of the requires-clause (only the
clause's own `&&` operands, through parentheses; type-constraints and
concept-ids are not opened) that
- depends only on the enclosing class templates' parameters, not on the
  member template's own parameters;
- is portable under the D3g condition rules (whitelist, argument rule with
  provenance, target-equal facts) in the class specialization's arguments;
- has a value in at least one specialization, and is false in every
  specialization of the class template that the parse forms (instantiated or
  only declared; see §3 condition 1).

*Tripwire.* For each class definition with removals and each distinct dead
conjunct text C, insert `static_assert(!requires { requires (C); });`
immediately before that class definition's closing brace. The nested
requirement tests constraint satisfaction of C exactly as the constructor's
constraint does (normal form, no overloaded `&&`/`||`, no conversion to
`bool`), not the ordinary value of the expression (second review). Every name C uses is declared by
then. The assertion runs whenever *this definition* is implicitly instantiated
for a specialization (measured with GCC 15.2 in the upper-bound experiment).
Naming a specialization without instantiating its definition does not run it,
and a partial or explicit specialization with its own definition is guarded
only by its own assertions; any use of a constructor needs the definition, so
this is the guarantee A18 needs. The class is still incomplete at that point
(a static_assert is not a complete-class context), so C must not name the
class itself, its injected-class-name or anything whose evaluation needs the
class complete (`is_base_of_v<Base, X>`): C may use only template parameters
and static constexpr data members of the class whose initializers obey the
same rule, under the D3g whitelist. A tripwire that is still ill-formed fails
the checking build and falls back (§4). Unlike an arm tripwire, a false value
is valid for the specializations the program uses, so there is no
no-valid-specialization issue ([temp.res.general]/6) and no CWG2518 gate is
needed. It adds one instantiation trigger: evaluating C at class
instantiation. C is portable and evaluated anyway for every viable-candidate
check; A7 and A11 cover the rest.

*Retention.* Removed member text is treated like a replaced D3g arm: rule 2,
rules 4–6 and D3e rules 5–6 skip it, so families only it referenced become
removable (for example `values_source` and `make_pool` overloads).

## 3. Soundness conditions (all required, else the member is kept with a reason)

1. **Closed specialization set (risk control, not soundness).** A judge
   specialization whose definition is instantiated with C true fails to
   compile at the tripwire, which the contract accepts; with conditions 2–9
   the removal is otherwise invisible. To keep that failure unlikely, the same
   certification as D3g applies at class level: the class template must not
   be an S3 seed, and no seed-reachable entity may name it with arguments
   other than those of the *current specialization* (the injected-class-name
   or the class's own parameters unchanged; `X<N + 1>` inside `X<N>` counts).
   Specializations the parse only declares are evaluated too; if C cannot be
   evaluated for one, keep.
2. **Not special.** Default, copy and move constructors are never removed
   (constructor templates are never copy or move constructors and stay
   eligible). A user-declared but ineligible copy or move constructor still
   suppresses implicit declarations ([class.copy.ctor]/6, /8), and a default
   constructor decides value-initialization ([dcl.init.general]).
3. **A user-declared constructor survives.** At least one user-declared
   constructor remains in the class definition; otherwise the implicit default
   constructor appears or the class becomes an aggregate.
3a. **Literal type is preserved** (Codex P0, measured: `__is_literal_type`
   flips on GCC 15 and Clang 22). If a removed constructor is `constexpr`, at
   least one `constexpr` constructor or constructor template that is not a
   copy or move constructor remains ([basic.types.general]/10).
4. **No using-declaration names it.** No using-declaration (including an
   inheriting-constructor `using B::B` in any user class) brings or hides a
   member of that name, and the class has no using-declaration for it.
   Removal could otherwise un-hide an inherited member with the same
   signature.
5. **No non-dependent reference** (relevant for constructors only through
   delegating or explicit `X(args)` forms in non-template code; kept for v2). No kept code outside removed ranges
   (including D3g-replaced arms, which do not count) refers to the member by
   a non-dependent name that Clang resolved to it or to an overload set
   containing it. Two-phase lookup binds such names at definition, and
   removal makes the template ill-formed. Measured: atl's `raise_edge_leaf`,
   `pull_edge_leaf`, `check_edge` and `raise_path` are called this way inside
   `if constexpr` arms on the same flag, and must stay. Dependent references
   are fine: at instantiation the member is non-viable, and condition 3
   keeps the lookup result otherwise unchanged.
6. **No CTAD through the class.** If any class template argument deduction
   (including alias-template deduction and guides from inheriting
   constructors) uses the implicit guides formed from this definition's
   constructors, those constructors are kept: removing a guide-generating
   constructor can change which specialization CTAD forms, before any class
   definition is instantiated. Constructors of a partial specialization's own
   definition generate no guides of the primary.
7. **No specializations of the member.** The member has no explicit
   specialization or explicit instantiation, is not a friend of another
   class, and is not named in a friend declaration.
8. **Friends excluded.** Hidden friends and friend function templates are not
   candidates in this version.
9. **Vetoes shared with D3g.** The declaration or its conjunct crosses a macro
   invocation or contains a source directive; the removed declaration
   contains a lambda-expression anywhere (return type, parameters, default
   arguments, constraint operands or body: removing it can renumber later
   closure types, as for A16).

## 4. Fallback and reporting

The ladder becomes pruned (A16 + A18) → pruned without A16 and A18 → `flat`,
with the second rung reported as for D3g. Enabled analyses report
`A18 constrained-out-members` (even without removals, as for A16) and one line
per candidate: `member <file:line> <name>: removed (dead <C> in N
specializations)` or `kept (<reason>)`. `--no-assume=constrained-out-members`
gives byte-identical output to the policy without D3h.

## 5. Plan (after review)

1. Codex soundness review of this proposal; amend.
2. Part 1, report only: candidate enumeration, dead-conjunct evaluation per
   specialization (Sema substitution of C with the specialization's argument
   list), conditions 1–9, report lines. Sweep atl.
3. Part 2: removal, retention skipping, tripwires, render invariant, fallback
   rung, tests (fixtures for each condition, GCC and Clang oracles).

## 6. Codex review (2026-12-03) and disposition

Review of the first draft (all members), by `codex-run ask`. P0 examples
checked locally with GCC 15.2 and Clang 22.1 (original / member removed):

| Finding | Severity | Measured | Disposition |
|---|---|---|---|
| 1. `decltype(T::f)` on an overload set changes when an unusable overload goes | P0 | GCC 0→1; Clang already 1 (accepts both) | Member functions out of scope; constructors cannot be named this way |
| 2. A constrained-out function template in an overload-set argument changes deduction of an enclosing call (`pick(T::f, 0)`) | P0 | GCC and Clang 2→1 | Same |
| 3. Removing an unusable `constexpr` constructor changes literal-type status | P0 | GCC and Clang 1→0 | Condition 3a |
| 4. Tripwire evaluated in incomplete-class context (`is_base_of_v<Base, X>`) | P1 | not run | Tripwire rule: C may not name the class or need it complete |
| 5. Lambdas anywhere in the removed declaration can renumber closures | P1 | not run | Veto extended to the whole declaration (condition 9) |
| 6. Deallocation functions have their own selection rules | P1 | not run | Out of scope (constructors only) |
| 7. The tripwire guards instantiation of the edited definition, not every named specialization | P2 | — | Wording fixed (§2 Tripwire) |
| 8. Condition 1 is risk control, not soundness; self-reference exemption must be the current specialization only; keep CTAD | P1 | — | Condition 1 rewritten; condition 6 kept |
| 9. Constraint subsumption: no extra counterexample; rewritten comparisons need the C++23 correspondence rules | P2 | — | Operators out of scope |
| 10. Conditions 4, 6, 7 and the consteval/coroutine vetoes are stricter than needed | P2 | — | Partial-specialization CTAD relaxed; the rest kept for v1 simplicity |
| 11. Assumption boundary (examples reasoned, not run) | P2 | — | P0s run above |

Member functions (v2, not planned yet): sound only if every reference to the
name, in user code and dependent or not, is the callee of a call with
arguments (no `decltype`, address-of, argument or template-argument use of the
name), the name is not library-spelled (A12, D3e rule 4), plus deallocation
and operator exclusions. Measured gain on top of constructors is small:
`at`, `link`, `cut`, `apply` and the edge-weighted build are ≈1.1 KB strip of
the 6.9 KB on top-tree-subtree.

Second round (constructors only, 2026-12-03):

| Finding | Severity | Disposition |
|---|---|---|
| Instantiating a non-viable constructor's declaration instantiates its parameter types; removal can drop a friend injection (`stamp(Tag<T>)` example) | P0 unless excluded | Covered by A11 (friend-definition instantiation, CWG 2118) and A7, as for D3g: removal only drops instantiation triggers. The report lists A11 for every pruned artifact |
| Tripwire must test constraint satisfaction, not the expression's value (overloaded `\|\|` in a disjunct) | P1 | Tripwire is now `static_assert(!requires { requires (C); });`. The D3g whitelist already admits only built-in operators on `bool`/integer atoms; the new form makes the guard independent of that |

Third round (2026-12-03), after part 1 certified none of atl's top-tree
constructors (all kept for "lambda-expression" or "inheriting constructors"):
the lambda veto was narrowed to lambdas outside the constructor body and
ctor-initializer, and the inheriting-constructor veto was replaced by
per-derived-class checks (design §4.7 D3h condition 4). Codex review:

| Finding | Severity | Disposition |
|---|---|---|
| A retained inherited `constexpr` constructor can be hidden by a constructor D declares, so removing the constrained-out one changes D's literal-type status | P1 (P0 on Clang) | Measured: Clang 22 0→1, GCC 15 unchanged. Rule: with a removed `constexpr` constructor, D declares no constructor of its own, or declares its own `constexpr` one |
| The lambda argument is ABI closure numbering within the function's context, not the local-name discriminator; Clang's `$_N` and default-member-initializer numbering need their own treatment | P2 | Wording fixed; default member initializers are never part of removed text; `$_N` only names lambdas with no mangling context, which a constructor of a class template is not |
| Removal must preserve observable source coordinates (`__builtin_LINE`, Clang lambda type names) | P1, pre-existing | Already handled for every edit by the location-builtin rules of design §4.4 |

## 7. Open points

- Whether condition 1 (closed set) blocks `top_tree_impl`, whose constructor
  templates are S1 seeds today. Part 1's report answers this.
- top-tree-basic needs a different lever: the atl session is splitting it into
  one example per tree.
