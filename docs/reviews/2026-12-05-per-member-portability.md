<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: per-member argument dependence in the D3g/D3h argument rule

Date: 2026-12-05. Design proposal; implementation follows only if the
independent soundness check finds no hole that cannot be closed (§8).
Base: cpp-distill main `2ca5fd3` (#159). atl-cpp `5f3ca87` (read-only), judge
`cses` (GCC 13.3, `-std=c++23`; inherited-CTAD gate `absent on judge`).
Evidence: `~/.persist/handoff/problems-5f3ca87/dynamic-tree-vertex-add-{path,subtree}-sum.{decisions,breakdown}.txt`.
Read: [design](../design.md) §4.7 (D3g portable conditions, argument rule,
CTAD provenance, target-equal facts, CWG2518 gate; D3h conditions 1–8);
[CTAD proposal](2026-12-05-ctad-provenance.md) §2;
[A18 proposal](2026-12-03-constrained-out-members.md).

Labels: **code** = `src/clang/constexpr_arms.cpp` at `2ca5fd3`;
**measured** = run in this VM.

## Summary

- The design's argument rule already says "every template argument *the
  condition depends on* must be stable". The implementation over-approximates
  "depends on" as *every* argument of *every* enclosing specialization, and of
  every specialization whose static member the condition reads. One unstable
  argument anywhere (atl: `Op = std::plus<>`, deduced from `std::plus<>{}`)
  therefore taints every condition in `link_cut_store` and
  `link_cut_tree_impl`, although none of them reads `Op`.
- Proposed: make "depends on" per template parameter, with an accounting that
  falls back to today's all-arguments check whenever a dependence cannot be
  attributed. Four narrowings, each gated: (N1) the qualifier `C<a…>` of a
  static constexpr member `M` contributes only the arguments at the positions
  `M` depends on; (N2) an enclosing class specialization contributes only the
  positions whose parameters the condition records; (N3) written sites are
  certified only at needed positions, recursively; (N4) a CTAD-formed
  specialization is certified at needed positions only when *every* deduction
  candidate that accepts the attempt's argument count yields the same,
  stable value there.
- Gates (fall back to all positions): the class template is not at namespace
  scope, has a parameter pack, has a partial or explicit specialization, or
  has an *explicit specialization of any member* anywhere in the TU (new
  collection); `M` is not an in-class-initialized static constexpr data member
  declared directly in the primary, or has an out-of-class redeclaration; a
  dependence cannot be attributed to a position; the qualifier is not a
  (member-alias chain to a) template-id of `M`'s class template; alias-template
  sites; CTAD with copy, aggregate, implicit-constructor or inherited
  candidates of that arity, braced attempts, or a needed value that is not a
  closed written type or a single by-value guide parameter.
- No assumption changes. A16 and A18 keep their wording; the change widens the
  instances they cover, like the CTAD stage did. Soundness is still carried by
  the tripwires; provenance keeps A16/A18 likely, and the per-position version
  keeps exactly the same property for the condition's value (§4).
- Expected effect on the two atl examples: the 15 `link_cut_tree_impl`
  constructors at :855–:978 become candidates (11 of them dead in the only
  specialization) and the `link_cut_store` arms at :178/:187/:196 (and the
  other `is_*`/`has_*` arms) become replaceable. Measured numbers: §9.

## 1. What the argument rule protects

The arm and constructor tripwires make a wrong decision loud on the checking
compiler (§4.7: "the pruned build in the checking configuration proves, for
that compiler, library and target, that no replaced arm is selected"). What
remains is the gap to the judge: the judge's library may give a library type a
different identity (the standard leaves `set<T>::iterator` vs
`const_iterator`, the chrono clocks, and similar open), so a condition that
depends on such a type could take a different value on the judge, and the
tripwire would fail there (a compile error, A16/A18). Written provenance
excludes that: an argument the condition depends on must be spelled, at every
site, from stable parts.

The relevant property is therefore: *for every instance the judge forms, the
condition's value equals the value the parse computed for the corresponding
instance.* The value is a function of the template arguments bound to the
parameters the condition reads (through its own spelling, the members and
aliases it reads, and their initializers). Arguments at other positions do not
enter the value, provided that (a) the same *definitions* are selected (class
template, member, function body), and (b) the arguments at the read positions
are the same.

## 2. Code paths today (verified)

- **D3g** (`analyzeArms`, code ~L2698–L2715): pattern check with
  `deferMembers`, then each valued instance's condition (`resolved`), then
  `portable.provenance(d)` for *every* context `d` of every instance as soon
  as `portable.parameters` is non-empty.
- **D3h** (code ~L3134–L3172): pattern check of each conjunct, then
  `arguments.provenance(r)` for the instance and every enclosing record, then
  the Sema-substituted conjunct (`substituted.expr(converted)`).
- `provenance(d)` (~L2480) certifies *all* written arguments at every site of
  `d` (and defaults, deduced sources), then recurses into *all* enclosing
  contexts of each site; for a CTAD-formed `d` it certifies every source of
  every used guide (`ctadCheck`, ~L2270).
- A qualified static member `S::M` resolved in an instance (~L2083): the
  qualifier goes through `sourceQualifier` → `sourceLoc` → member typedef →
  `type()` of the specialization, which checks every argument
  (`RecordType` branch ~L1916–L1920, and the `TemplateSpecializationType`
  branch ~L1858); the static member proof calls `provenance(owner)` on all of
  `S`'s arguments ("member argument provenance").
- A dependent `Q::name` in a pattern (~L2140) is deferred: only the qualifier
  is certified (all of its arguments), and every instance must resolve it to a
  user static constexpr data member.

atl: `link_cut_tree tree(atl::commutative_fold, read_n<long long>(n), 0LL,
std::plus<>{})` forms `link_cut_tree<long long, std::plus<>, void, void, void,
commutative_fold_t, void>` by CTAD; its base is
`link_cut_tree_impl<splay_engine, splay_layout_interleaved, true, false,
long long, std::plus<>, void, …>`, whose `store_type` is
`link_cut_store<splay_layout_interleaved, true, long long, std::plus<>, void, …>`.
`has_tags = store_type::has_tags` (`= !std::is_void_v<Tag>`),
`is_commutative = std::same_as<FoldOrder, commutative_fold_t>`,
`has_edge_values = std::same_as<ValuePlacement, edge_values_t>`,
`is_interleaved = std::same_as<Layout, splay_layout_interleaved>`: each reads
one parameter, bound to `void`, an atl tag or `long long`. All fail on
`std::plus<>`, through the qualifier/member path (N1), the enclosing context
(N2/N3), and the CTAD source `std::plus<>{}` (N4). Note also that
`read_n<long long>(n)` (a library-typed call) is the source of guide parameter
`R`, which no class argument depends on; today it fails too.

## 3. Proposed rule

Terms. A class template `C` is *position-restrictable* when it is a user
class template declared at namespace scope (not a member template, not
instantiated from one), has no template parameter pack, has no partial or
explicit specialization anywhere in the TU (the existing
`specializedClasses`), and *no explicit specialization of any member* anywhere
in the TU (new: any explicitly specialized variable, function, class, enum or
member template whose semantic context is a specialization of `C`, including
`template<> constexpr bool C<X>::m = …;`). A specialization `S = C<args>` is
restrictable when `C` is and `S`'s definition (if any) was instantiated from
the primary.

Parameter records. The classifier already records every template parameter it
meets (`TemplateTypeParmType`, `SubstTemplateTypeParmType`, non-type
parameters, `sizeof...`). Successful declaration proofs are cached; the cache
will also replay the parameters a proof recorded, so a record is exact even
when a proof is reused (today it does not matter because the set is only
tested for emptiness). A recorded parameter is *attributed* to position `i` of
a specialization `S` when it is parameter `i` of some redeclaration of `S`'s
template (or, for a function template specialization, of its primary).

**N1. Member dependence.** For a static data member `M` of `S = C<args>` with
`C` restrictable, `dep(M)` is defined when the pattern `M₀` (the member of the
primary definition `M` is instantiated from) is `static constexpr`, has its
initializer in the class, has no out-of-class redeclaration, and the existing
classifier certifies `M₀`'s declared type and initializer in the pattern (with
deferred members, recursively). `dep(M)` is the set of `C`'s positions of the
parameters recorded by that certification. If any recorded parameter is not
one of `C`'s own, or the certification fails, or a cycle is met, `dep(M)` is
undefined. When defined:
- a qualifier spelling `S` (directly, or through a chain of user member
  typedefs/alias-declarations whose contexts pass the existing
  specialization-selection check) as a template-id of `C` is certified only at
  `dep(M)`: those written arguments (or their declared defaults, which must
  then be closed) must be portable, and *only their* parameters are recorded.
  The other arguments are not looked at. Any other qualifier form (a template
  parameter, a typedef to a non-template-id, a pack expansion among the
  arguments) falls back to today's full check;
- the member proof certifies `provenance(S)` at `dep(M)` only (N3);
- the parameters recorded while certifying the instance member `M` itself are
  checked to be `C`'s parameters at positions in `dep(M)` (belt and braces
  against a dependence the pattern did not show), and are *not* added to the
  condition's records (they are accounted by the qualifier).
- in a pattern, a dependent `Q::name` whose qualifier is such a spelling of
  `C<…>` and whose name is found, in `C`'s primary definition itself, as a
  static data member `M₀` with `dep` defined, is deferred with the expected
  member recorded; every instance must resolve that location to an
  instantiation of `M₀` (else it fails, as a wrong resolution does today).

**N2. Contexts.** For an instance (D3g: its contexts; D3h: the specialization
and its enclosing records) and the condition's records `P`: if every
parameter in `P` is attributed to some context, then each restrictable class
specialization context is certified at the positions attributed to it (and
not at all if none); every other context with template parameters (function
template specializations, non-restrictable classes) is certified in full, as
today. If some parameter is not attributed, every context is certified in
full (today's behaviour).

**N3. Sites.** `provenance(S, N)` for a restrictable `S` and positions `N`:
every written site of `S` is certified at `N` only — the written argument, or
the declared default when the site omits it (a default must be closed:
records no parameter; otherwise full). An alias-template site, a pack
expansion among the site's arguments, or a site with an unavailable deduction
falls back to the full check of `S`. The parameters recorded by these
arguments are then attributed, as in N2, to the site's enclosing contexts,
which are certified at their own needed positions (full if unattributed).
Cycles fail as today ("certification cycle").

**N4. CTAD.** For a CTAD-formed restrictable `S` and needed positions `N`,
each attempt that deduced `S` passes today's gates (supported form, no macro,
not an alias template, no unaccounted placeholder, inherited-CTAD gate) and
additionally:
- not braced; the inherited-CTAD gate is not `formed by checking compiler`
  for a class that inherits constructors (the judge's inherited guides could
  be candidates);
- the deduction candidates of `C` that accept the attempt's argument count
  are *all user-declared guides*: no copy deduction candidate (count 1), no
  implicit guide from a constructor of the primary (or the hypothetical
  `C()` guide when it declares none) accepting the count, no possible
  aggregate deduction (the primary must declare or inherit a constructor);
- for every such guide `G` (used by the parse or not, since the judge may
  select a different one when unstable sources change overload resolution or
  constraint satisfaction) and every `i ∈ N`, `G`'s written return type
  `C<r…>` determines the value at `i` independently of unneeded sources:
  either `rᵢ` (or `C`'s declared default when `G` omits it) is *closed*
  (records no parameter), is portable, and equals `S`'s argument `i`; or `rᵢ`
  is exactly a guide type parameter `T` that appears in exactly one function
  parameter of `G`, of type `T` or `const T`, at index `j` with no function
  parameter pack at or before `j` and `j` < the attempt's count; then the
  attempt's source `j` is certified (deduction provenance, as today) and its
  decayed, cv-unqualified type equals `S`'s argument `i`.
Anything else falls back to today's full CTAD check. The parameters recorded
by the certified sources and closed arguments are attributed to the attempt's
enclosing contexts (N2).

Report wording is unchanged: a fallback reproduces today's reasons, and a
success is reported as today ("discarded in N instances", dead conjunct).

## 4. Soundness, case by case

The claim to preserve: whenever the old check would certify a value as
stable, or the new one does, the judge computes the same condition value in
every instance that corresponds to a parse instance. The tripwires are
unchanged and stay the soundness backstop.

1. **Definition selection.** The value of `M` in `C<args>` depends on more
   than `M₀`'s initializer only if a different definition of `C<args>` (partial
   or explicit specialization) or of `M` (explicit member specialization) is
   selected. Both are excluded for the whole TU: with no partial or explicit
   specialization of `C` and none of its members, every `C<args>` uses the
   primary definition and `M₀`'s initializer, whatever the unneeded arguments'
   identities. The same gate applies to restrictable *contexts* (N2): an
   explicit specialization of the member function holding an arm, selected on
   the parse but not on the judge, would expose the arm in an instance the
   parse never valued; the member-specialization gate excludes it.
2. **Own members** (static asserts, member types used in `M`'s type).
   `static_assert`s do not affect values. A member type used in `M`'s type or
   initializer is a typedef/alias proof, which records the parameters its
   written type uses; a member class/enum is a specialization of a member of
   `C<args>`, reached either through a qualified name (its own qualifier
   records) or an enumerator (whose initializers are classified and record).
   A dependent member type (`typename C::type` spelled through a parameter)
   fails today ("dependent member type") and still does.
3. **Explicit member specializations** fall back (gate, case 1).
4. **Out-of-class definitions.** A `constexpr` static data member must be
   initialized in the class; an out-of-class redeclaration cannot change the
   value. Still, any out-of-class redeclaration of `M₀` falls back
   (conservative, and it keeps the gate simple).
5. **Class completeness / injected-class-name.** `sizeof`/`alignof` of class
   types, `this`, and `typeid` are not portable today; an injected-class-name
   type fails the pattern classification ("type provenance InjectedClassName")
   — so `dep(M)` is undefined and the condition fails as today. A template-id
   of `C` written in `M` (`std::same_as<C<A,B>, …>`) records every parameter it
   spells.
6. **Dependent bases.** `M` must be found in the primary definition itself.
   A member reachable only through a (dependent) base is not found there →
   fallback. In an instance, the qualifier's template must be `M`'s class
   template and name `M`'s own class, else fallback.
7. **Aliases, nested templates, constraints, defaults.** Alias templates in
   the qualifier or at a site fall back. A member alias in the qualifier chain
   is followed, and its context passes the existing selection check. Class
   template constraints do not change values (they only make a
   specialization ill-formed, which the parse would have diagnosed).
   A default argument at a needed position must be closed. Recorded
   parameters of templates other than `C` (a nested member template, a called
   function template) make `dep(M)` undefined. In the instance, recorded
   parameters of `M`'s certification must be `C`'s at `dep(M)`.
8. **Instances that exist.** Which instances the judge forms is A16/A18's
   domain, unchanged: the closed-specialization and reachability rules (S1–S4,
   R, D3h condition 1) are unchanged. The judge may form `C<a', b'>` where the
   parse formed `C<a, b>` with `b` unneeded and `b'` a differently-identified
   library type: the needed arguments are equal, the selected definitions are
   equal (case 1), so the condition value is equal.
9. **CTAD.** The specialization the judge deduces depends on which guide wins
   overload resolution, which may depend on unneeded, unstable sources (here
   `std::plus<>{}` and `read_n(…)` through `binary_operation<Value, Op>` and
   `sized_range<R>`). N4 does not predict the winner: it requires every
   candidate that could win (every candidate accepting the count, used or not)
   to produce the same needed values. A closed written argument is a portable
   type, equal on the judge. A by-value guide parameter `T` deduced from one
   function parameter of type `T`/`const T` gets the decayed, cv-unqualified
   type of the corresponding source ([temp.deduct.call]/2,/4), whose
   provenance is certified. If no candidate wins on the judge the program is
   ill-formed there and the original fails to compile too.
10. **Target-equal facts.** Unchanged: needed positions are classified under
    the same strict or target-equal rules; unneeded positions are not
    classified at all, and their value does not reach the condition.
11. **CWG2518 gate.** Unchanged: it is about the tripwire's well-formedness,
    not about which conditions are portable.
12. **The atoms themselves.** `std::is_void_v<Tag>` with `Tag = void` and
    `std::same_as<FoldOrder, commutative_fold_t>` with an atl tag are
    classified portable today when the argument is portable (registry rows
    `is_void`, `same_as`; `void` and user records are stable). The existing
    fixture `alias default member alias base provenance` (`constrained_out`)
    removes exactly this pattern when every argument is a user type.

No assumption changes; A16/A18 wording unchanged.

## 5. What stays out

- Member class templates (`C` nested in another template), parameter packs,
  alias-template sites, function template contexts (kept in full: a call's
  overload resolution depends on all argument types, so a narrower rule would
  need the guide-style "all candidates agree" argument per call).
- Non-static members, enumerators of member enums as `M` (they keep today's
  rules), and members found through bases or using-declarations.
- CTAD through implicit/copy/aggregate/inherited candidates of the attempt's
  arity, and braced attempts.

## 6. Tests (planned)

`constrained_out` and `discarded_arms` (worker), positive and negative:
- positive: a link_cut-style chain `Pool<L,T>` / `Impl<L,V,Op,T>` /
  `Public<V,Op,T>` with `using pool_type = Pool<L,T…>`, `has_tags =
  pool_type::has_tags`, `is_commutative = std::same_as<F, commutative_t>`, and
  `Op = std::plus<>` written and deduced from `std::plus<>{}` by CTAD →
  constructors removed and arms replaced;
- negatives (kept, with today's reasons): `M` reads the library-typed
  parameter; an explicit member specialization; `M`'s type is a dependent
  member type; `M` found through a dependent base; an out-of-class
  redeclaration; a class with a partial specialization; a second guide of the
  same arity with a different needed value; a guide binding the needed
  parameter through a non-by-value parameter.
Pipeline suites: unchanged fixtures must keep passing.

## 7. Implementation outline

`Analysis::memberSpecialized` (collected in the visitor); `Portable`:
proof cache replays parameters; `memberPositions(M)`; `memberQualifier`;
`provenance(d, positions)` with a separate memo; `contexts(…)` accounting
helper used by D3g and D3h; `ctadAt(…)` for N4; `deferredPatterns` copied
alongside `deferredMembers`.

## 8. Independent check and addendum (2026-12-05)

Codex (`codex-run ask`, answer verbatim in
[`2026-12-05-per-member-portability-codex.md`](2026-12-05-per-member-portability-codex.md))
did not approve the proposal as written: two real recording gaps, one
hardening point on the proof cache, N4 sound subject to complete enumeration,
and a qualification of the "no assumption changes" wording. Each point and its
closure (all fail closed):

1. **Member enum with a dependent fixed underlying type** (real gap).
   `enum E : U { zero = 0 }; flag = B && (zero - 1 < 0)` records only `B`:
   enumerator certification looks at initializers, `EnumType` only at
   user-ness, and the instance's promoted arithmetic is in canonical builtin
   types. Narrowing contexts to `{B}` would skip a library-dependent `U`.
   *Closed generally:* a user class, enum or enumerator declared inside a
   templated entity is a distinct entity per enclosing specialization (its
   identity, a member enum's underlying type and hence its promotions), so the
   classifier now records **every parameter of every enclosing template**
   (class template, partial specialization, specialization, function template)
   whenever it certifies such a type or enumerator, in patterns and instances.
   This also covers member classes compared for identity across
   specializations and member templates' specializations (`C<X>::Inner<int>`).
   Fixture: Codex's program (`discarded_arms`, kept, "not portable").
2. **Template-template parameter used as a template name** (real recording
   omission). Closed twice: restrictable templates have no template-template
   parameter (so `C<F, B>` is always certified in full), and the classifier now
   records a template-template parameter used as a template name (pattern
   `TemplateTemplateParmDecl`, instance `SubstTemplateTemplateParm`/pack).
   In the instance, a `F<Token>::value` owner that is a member template
   (`Yes::F`) or reached through an alias template is not restrictable either.
   Fixtures: Codex's program and an alias-template variant (kept).
3. **Proof-cache replay** (hardening). Implemented as Codex recommends, not as
   a before/after difference: every declaration proof starts with an empty
   record and stores what it and its child proofs recorded; a reuse replays
   that set. The CTAD-attempt cache does the same. The new restricted-provenance
   memo is keyed by (specialization, position set, category mode, target-equal
   mode). Deferred-resolution obligations stay in the classifier object as
   before; the sub-classifier that computes `dep(M)` on the pattern may drop
   its own obligations because the instance member is always classified in
   full in the instance (and its records must stay within `dep(M)`).
   Fixture: overlapping reads of one member in one condition
   (`both || pool_type::has_tags`).
4. **N4 enumeration** (agreed; hardening). Implemented from declarations:
   every user guide found by lookup (used or not) accepting the count; every
   user-declared constructor or constructor template of the primary (arity
   with defaults on all redeclarations; a pack or ellipsis is unbounded) makes
   the restricted path fall back; count 1 (copy candidate), count 0 or no
   declared constructor without inherited ones (hypothetical `C()`, aggregate),
   braced attempts, and the inherited-guide gate value `formed by checking
   compiler` fall back. Fixtures: a competing same-arity guide that disagrees
   at the read position (kept) and agrees elsewhere (removed), a by-reference
   guide parameter (kept), the checking-compiler gate (kept).
5. **Wording.** "No assumption changes" means: A16/A18 keep their wording;
   their practical scope widens (as with CTAD Stage 1). The tripwires make a
   wrong decision loud on the checking compiler; on the judge a tripwire
   failure is a failed submission, i.e. an A16/A18 failure. Provenance is the
   risk control that keeps that unlikely, and the refinement must preserve its
   property per position: for every judge instance, the arguments at the
   positions the condition records are spelled from stable parts and the same
   definitions are selected. Items 1 and 2 were the two ways a position's
   dependence could escape the record; both are closed.

Changed existing fixtures. The `discarded_arms` provenance-chain fixtures put
the taint in `Pool`'s `T` while the arm read only `L`; they passed only
through the all-arguments over-approximation. The arm now reads `L` and `T`
(and the expanded-pack and `decltype` variants route the tainted argument to
`T`), so they still test alias, default and pack provenance; two new "unread"
variants show the refinement (`would-remove`). No `constrained_out` fixture
changed: its chain's conjunct already reads `T`.

Verdict: no unclosable hole; implemented (§9).

## 9. Measured effect

Indicative (ARM64 VM, not target-equal with the x86_64 CSES facts, so
`long long` identity stays strict; atl `5f3ca87`, `--judge cses
--shorten-names`, `short` bytes; before = `2ca5fd3`):

| Example | Before | After | Arms replaced | Constructors removed |
|---|---:|---:|---:|---:|
| `dynamic-tree-vertex-add-path-sum` | 49,047 | 48,610 (−437) | 0 → 25 (incl. :178/:187/:196) | 0 → 0 |
| `dynamic-tree-vertex-add-subtree-sum` | 53,573 | 53,323 (−250) | 0 → 24 | 0 → 0 |

All four outputs build with GCC 15.2 and Clang 22.1.8 (`-std=c++23 -O2`) and
reproduce the examples' `.out`.

Constructors: the per-member rule now certifies `has_tags`/`has_subtree` as
dead in every specialization (formerly "not portable: library type"), but
the 15 constructors stay kept for other reasons: D3h condition 4
("inheriting constructors: CTAD on atl::link_cut_tree (arity 4)": the
inherited guides of these constructors accept the 4-argument CTAD attempt),
`has_value` (`long long`, strict on ARM64; target-equal on x86_64), and
`is_commutative`/`has_edge_values`, whose substituted `std::same_as` conjunct
is reported "not portable: call" (pre-existing, outside this change). The
constructor gain therefore needs a separate D3h change (condition 4 for
judges that form no inherited guides), not this rule.
