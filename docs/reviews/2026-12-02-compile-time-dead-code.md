<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: removing compile-time dead code (`if constexpr` arms first)

Date: 2026-12-02. Design proposal only: no production code, no policy change.
Base: cpp-distill main `6eecff5`, Release run 45506554063, atl-cpp `05625cc`
(read-only), judge `cses`. Read for this proposal: [design](../design.md) §1.3
(A1–A15), §4.6 (checking configurations), §4.7 (families, keep rules 1–6, D3e,
D3f, rule 6/A11), §4.8 (rendering), §8 (rejected: "deciding roots with any
constant evaluator"); [progress](../progress.md) (A13, D3f);
[A13 shelving review](2026-11-23-unreferenced-overloads.md);
[translation validation](2026-11-18-translation-validation.md) (proposed A8,
never adopted); [caide gap analysis](2026-11-24-caide-gap-analysis.md) (name
row); `src/clang/prune_extract.cpp`, `src/core/prune/{prune.h,prune.cpp}`,
`src/core/render/render.cpp`.

**Decision (user, 2026-12-02):** adopt the recommendation: (a) with tripwire as
A16 `discarded-arms`, target-equal facts and trivial accessors, default on with
`--no-assume=discarded-arms`. (b) and (c) stay shelved; (d2) is a later separate
proposal.

Labels: **measured** = CI sweep or a compiled-and-run local check;
**estimate** = prototype scan or extrapolation, with the method stated.

## Summary

- Recommended: mechanism (a) only, **discarded `if constexpr` arms with a
  tripwire**. A dead arm is replaced by `static_assert(!(C));` (then-arm) or
  `static_assert((C));` (else-arm), keeping `if constexpr (C)` and the live arm
  unchanged. If any compiler ever instantiates a removed arm, the output fails to
  compile instead of misbehaving. The existing checking build (§4.6) then
  proves, for the checking configuration, that no removed arm is selected.
- New assumption **A16 `discarded-arms`**, opt-out
  `--no-assume=discarded-arms`. It covers only what the checking build cannot
  see: the judge instantiates no removed arm. Arms are removed only when every
  observed instantiation discards them **and** the condition is in a portable
  whitelist (taint from target, library and compiler facts keeps the arm).
- Measured on the six densest `if constexpr` users (CI, same release and atl
  SHA): tripwire **−3.42% compact / −3.34% short**; bare deletion (no tripwire,
  not recommended) −4.93% / −4.84%. All 60 rows pruned, all sample runs ok.
- Corpus estimate (129 examples): **≈25 KB** compact with the strict
  classifier, **≈50 KB (≈1.3%)** with target-equal profile facts, at most ≈80 KB
  if every observed-dead arm were removable. Most gain is in `ds/` (link-cut,
  top tree, splay/treap sequences: 1–3.5 KB each, 4–10% of their output).
- (b) unselected specializations: sound in principle, small gain. (c) unselected
  overloads: A13's holes apply unchanged; do not retry. (d) instantiation-based
  reachability: the large lever (caide's gap), but only a loud variant
  ("body stubbing" of never-instantiated non-constexpr template bodies) is
  defensible; separate proposal.

## 1. What keeps compile-time-dead code today

- **Rule 2** reads identifier tokens of kept text, including discarded arms and
  never-instantiated bodies. A family named only inside an arm that no
  instantiation selects stays.
- **Rule 4** walks template patterns plus known instantiations; pattern edges
  out of a discarded arm count.
- **Rule 5** and D3e rule 5/6 keep every same-name family for dependent names in
  kept patterns, including in dead arms.
- No rule edits inside a family: §4.7 "local declarations belong to their
  enclosing family", §4.8 edit ranges cover complete declarations. The only
  sub-declaration carving is D3e's member units of records.

Motivating case (measured by the caller in runs 46921904194 / 46924274743):
`series_compositional_inverse` dispatches between
`detail::composition_inverse_lagrange` and `composition_inverse_newton`; with
the Newton call removed, inverse-only shrinks 74,875 → 61,635 B (short,
`--shorten-names`, cses), −17.7%. The arm itself is 70 bytes; the gain is the
Newton/Kinoshita–Li closure freed by rule 2. The dispatch is a runtime
`length <= Coefficient::mod()` today. A compile-time version, e.g.
`if constexpr (Coefficient::mod() >= maximum_series_length)`, would be
portable under §3.3 given the accessor rule: `mod()` is
`static constexpr T mod() { return Mod; }` and `maximum_series_length` is
`std::size_t{1} << 22`.

## 2. Candidate mechanisms

### (a) Discarded `if constexpr` arms

Remove the tokens of an arm when, in this TU, every instantiation of the
enclosing templated entity discards it. For non-templates, the condition is
false (then-arm) or true (else-arm). Clang already computes this:
`IfStmt::getNondiscardedCase(ASTContext&)` on each instantiated `IfStmt`, and
in instantiated bodies the discarded substatement is replaced by an empty statement (an empty `CompoundStmt` in the Clang 22.1.8 dump). The
translation-validation review lists "selected `if constexpr` branch" among
Clang's computed decisions. Instantiated statements keep the pattern's source
locations, so the worker groups instances by the `if` token's flat offset. This
includes nested templates, member templates of class templates, generic lambdas
and lambdas re-transformed per instantiation.

A location decides only when (i) at least one instantiation, or the
non-template statement itself, has a constant condition, (ii) all instances
agree, and (iii) the condition and its arguments classify as portable (§3.3).
A location seen only as a dependent pattern is never instantiated and is kept.
"Vacuously dead" is not evidence (§3.4).

### (b) Unselected class/variable template specializations

A partial or explicit specialization of a user template that no formed
specialization selects. Today it belongs to the template family (§4.7
families), so the primary's name keeps it. Evidence: for every
`ClassTemplateSpecializationDecl` or `VarTemplateSpecializationDecl` Clang
formed, complete or not, including failed and SFINAE attempts, run partial-spec
matching (`Sema::DeduceTemplateArguments` for the partial spec against the
argument list). Keep every spec that **matches** any formed argument list, not
only the selected one, so the candidate set and any ambiguity are unchanged.
Remove only specs that match nothing.

- Holes: none of A13's (below). The residual risk is the same instantiation-set
  completeness as (a), plus target renaming of builtin argument types
  (`X<std::int64_t>` is `X<long>` on LP64 and `X<long long>` on LLP64). An
  explicit spec `X<long long>` is unselected on Linux and selected on Windows.
  Treat builtin integer types in spec patterns or formed argument lists as
  tainted unless the target-equal facts of §3.3 hold.
- Tripwire analogue: keep the declaration and drop only the definition
  (`template<class T> struct X<T*>;`). Matching and ordering stay identical. A
  judge-only selection is a compile error when completeness is required, but a
  **completeness probe in SFINAE** (`requires { sizeof(X<T>); }`) silently
  flips. So (b)'s tripwire is not fully loud; it is weaker than (a)'s.
- Gain (estimate, by inspection, not measured): atl has 77 partial/explicit
  class specializations and 24 `template<>` lines. They are mostly small:
  `utils/hash_core.hpp` `hash<...>`, `dp/detail/wide.hpp`, and
  `composition_strategy<horner|schoolbook>` next to the series dispatch, each
  ≤ 0.5 KB. Most matched by some example are selected. Expect ≤0.3% corpus-wide.
  Not worth a second mechanism now.

### (c) Unselected same-name overloads

This is A13's ground: per-declaration removal of overloads, constructors,
operators or guides that are never selected. Its review lists the holes:
reversed/synthesized comparisons, ambiguity in requires-expressions and traits
(including via aggregate members, bases and conversions), aggregate and literal
status, inherited-constructor hiding, deleted implicit special members, operands
reached through computed types, and CTAD. All stem from one fact: **an unselected
candidate still takes part in lookup and overload resolution**, and its removal
changes failed checks that leave no reference. Instantiation evidence does not
help, because a losing candidate is often instantiated only as a declaration
(deduction) or not at all. Do not retry. The A13 review's advice stands: guides
only, with CTAD-attempt evidence.

Do A13's holes apply to (a) and (b)?

| A13 hole | (a) discarded arm | (b) unselected spec |
| --- | --- | --- |
| Reversed/implicit `==`, ambiguity in checks, hiding | No: a statement is not a lookup candidate; names declared in an arm are block-scope and invisible outside it | No for non-matching specs; matching specs are always kept, so ambiguity cannot change |
| Aggregate/literal status, deleted specials, inherited ctors | No: bodies do not affect class properties | No: the specs that remain are the same for every formed argument list |
| Computed operand types, generic lambdas | Only through deduced return types: discarded `return`s do not deduce (§3.5) | No |
| CTAD and guides | No | No: CTAD uses the primary's constructors/guides, not partial specs |
| *New, not in A13:* implicit lambda capture, implicit `constexpr` of lambdas, immediate escalation | **Yes**, see §3.5 (two measured repros); vetoed | No |

### (d) Instantiation-based reachability instead of rule 2

Keep a template only if it is instantiated, instead of whenever spelled. Two
variants:

- **(d1) remove declarations named only in uninstantiated code.** Unsound
  without (c)'s machinery. Non-dependent names in an uninstantiated body must
  still resolve at definition time (two-phase lookup; the caide gap analysis
  shows `mod_int::operator>>` spelling `read_stream_magnitude`). Dependent
  names reach overload sets, which is (c).
- **(d2) body stubbing**: replace the body of a never-instantiated,
  non-`constexpr`, non-`auto`-returning function template or class-template
  member with `;`. This removes the spellings, and rule 2 then frees what only
  those bodies named. If the judge does instantiate it, the result is an
  undefined-symbol link error or a compile error: loud. `constexpr`/`consteval`
  are excluded because an undefined constexpr function in a SFINAE constant
  expression is a silent substitution failure. Deduced return types are
  excluded because they need the body. Same A16-style assumption and checking
  build as (a).
  Estimate on the six baseline nlm outputs (Clang AST dump of distill's
  output, heuristic, before cascades): never-instantiated non-constexpr
  templated bodies are 3,189 B (splay), 3,395 (treap), 3,345 (persistent
  treap), 400 (link-cut), 495 (top tree) and 0 (euler tour). Never-instantiated
  constexpr bodies add 4,010 (link-cut), 6,197 (top tree), 388 (euler) and 374
  (persistent treap), but are not eligible. This reaches the caide name-row
  pool (342,626 B, "names in retained uninstantiated bodies count"). It is a
  bigger and riskier step than (a): every member function is a candidate, not
  just 657 marked branches. Recommended as the follow-up once (a)'s
  infrastructure (sub-declaration edits, instantiation grouping, tripwire
  fallback) exists.

## 3. Soundness

### 3.1 Invariant and language facts used

The output must build and behave like the original on every judge and compiler
the profile covers (§1, §1.1). Facts about discarded statements
(C++17 onward):

1. [stmt.if]/2: during instantiation of an enclosing templated entity, a
   discarded substatement whose condition is not value-dependent after
   instantiation is **not instantiated**. In a non-template it is fully
   checked but never executed.
2. [dcl.spec.auto]: `return` statements in a discarded statement do not take
   part in return-type deduction. So removing an arm that is discarded in an
   instantiation cannot change that instantiation's deduced type. It changes
   deduction only in an instantiation that would *not* discard it, which is the
   completeness question of §3.4.
3. [basic.def.odr]: odr-use inside a discarded statement needs no definition. No
   definition, static-data instantiation or vtable is required by arm text.
4. [stmt.if]/2: a `case`/`default` label in the arm belongs to a switch in the
   same arm. A label declared in a substatement is referable only from the same
   substatement. Removal cannot orphan a jump.
5. A discarded arm in a non-template, and the non-dependent parts of one in a
   template, are still parsed and semantically analysed. Non-dependent names
   must resolve; class templates required complete are implicitly
   instantiated; deduced-return functions are instantiated for deduction.
   Consequences: (i) removing the arm is fine for name resolution, since it
   removes text and never adds lookups; (ii) declarations that only arm tokens
   name need not survive once the arm is gone, which is the whole gain;
   (iii) conversely, if the arm is kept, rule 2 must keep what it names, as
   today; (iv) the class/function instantiations that arm text triggered
   disappear. Their only effects are friend injection (A11), evaluation
   caches/limits (A7) and diagnostics of ill-formed programs (out of contract).
   With `--no-assume=instantiation-effects`, an arm whose non-dependent
   constructs name a template specialization is kept.

### 3.2 Two separate questions

Removing arm X of `if constexpr (C)` in templated entity E is correct on judge J
iff **every instantiation of E that J performs discards X**. That splits into:

- **Q1, value:** for each instantiation Clang observed, J computes the same
  value of C. This is a property of C and of the argument list (§3.3).
- **Q2, completeness:** J performs no instantiation of E that Clang did not
  observe, up to target renaming of argument types (§3.4).

The parse is not the judge (§4.7 "What the preconditions give"). It may use
another triple (the checking configuration's, e.g. local ARM64 for an x86_64
judge), other library headers (local libstdc++ version) and another compiler
(Clang, not GCC). Q1 and Q2 must survive all three.

### 3.3 Q1: classifying conditions

The classifier is a positive whitelist over the **pattern's** condition AST.
It does not evaluate anything itself; values come from Clang's per-instance
`ConstantExpr` results. This does not contradict §8's rejection of "deciding
roots with any constant evaluator": the whitelist decides only whether
Clang's already-computed value can be trusted to equal the judge's. It is
evaluated recursively with taint propagation.

**Portable atoms** (value fixed by the C++ standard and the program text):

- bool/integer literals; enumerators of user enums; `nullptr`; `sizeof...(pack)`;
- user `constexpr` variables, static data members and `inline constexpr`
  variables whose initializer is itself portable. Recursive, depth-bounded and
  cycle-safe, e.g. atl's `has_tags = !std::is_void_v<F>`,
  `is_interleaved = std::same_as<Layout, splay_layout_interleaved>`;
- user concepts whose constraint expression is portable, conjunctions and
  disjunctions included. Requires-expressions are tainted (they probe overload
  resolution, i.e. (c)'s territory);
- calls to **trivial user accessors**: a `constexpr`/`consteval` user function
  whose body is exactly `return E;` with E portable (`mod()` above). Any other
  call is tainted;
- non-type template parameters and type template parameters, subject to the
  argument rule below;
- registry traits/concepts whose result the standard fully specifies from type
  identity or category: `is_same(_v)`, `same_as`, `is_void`, `is_class`,
  `is_enum`, `is_union`, `is_reference` and the other reference/pointer/array/
  const/volatile category traits, `is_base_of`/`derived_from` on user classes,
  `integral`, `signed_integral`, `unsigned_integral`, `floating_point` and their
  `is_*` forms, plus the type transformations `remove_cvref_t`,
  `remove_reference_t`, `remove_cv_t`, `decay_t` and `conditional_t` with a
  portable condition. The registry is a versioned data file per dialect,
  like A6's (`data/names/portable-traits.txt`, normative clause per row);
- built-in `! && || == != < <= > >= ?: + - * / % & | ^ << >>` and casts to
  portable integer types, when the arithmetic is width-stable (next item).

**Tainted** (the arm is kept), with the reason reported:

- `sizeof`/`alignof` of any class, library or extended type; of builtin types
  unless the target-equal facts hold. `std::numeric_limits`, `std::endian`,
  `CHAR_BIT`-style macros, any system-macro token in the condition, and
  `__cpp_*`/`__cpp_lib_*` (also caught by the preconditions);
- `__int128`, `__float128`, `_Float*`, `long double`, `char`/`wchar_t`
  signedness, any `__builtin_*`/`__is_*` intrinsic outside the registry;
- library concepts/traits outside the registry (`sized_range`,
  `contiguous_range`, `borrowed_range`, `enable_view`, `equality_comparable`,
  `is_trivially_*`, `is_nothrow_*`, constructibility/convertibility,
  invocability). Their results depend on library implementation details and on
  overload resolution;
- `std::is_constant_evaluated()` and `if consteval` (always true in a manifestly
  constant-evaluated condition, but tainted to keep the whitelist simple);
- floating-point arithmetic (excess precision, `FLT_EVAL_METHOD`);
- requires-expressions, lambdas, user calls other than trivial accessors,
  dependent member access into argument types (`Graph::traits::x`), and
  anything else not listed.

**Argument rule.** For each observed instance, every template argument the
condition depends on (through substitution, `SubstTemplateTypeParmType`) must
be **stable**: built from user records/enums (including user templates over
stable arguments), `bool`, `char8_t`, `char16_t`, `char32_t`, `float`, `double`,
cv/ref/pointer/array/function types, and library class types used only as
opaque identities in `is_same`/`same_as`. Builtin integer types other than
`bool` are stable only under the target-equal facts. Without them, `T = long`
observed on Linux may be `long long` on Windows (`std::int64_t`), and
`is_same_v<T, long long>` flips. Category atoms (`signed_integral<T>`) are
invariant under that renaming, which preserves signedness and category, so they
admit any standard integer type except `char`/`wchar_t`. Integral non-type
arguments are stable values. Their provenance (a `sizeof` elsewhere) is not
tracked, which is a Q2 matter.

**Target-equal facts.** With a profile snapshot, the worker compares Clang's
parse predefines with the judge facts: `__SIZEOF_{SHORT,INT,LONG,LONG_LONG,POINTER,SIZE_T,WCHAR_T,LONG_DOUBLE}__`,
`__{SIZE,PTRDIFF,INTMAX,INT64,UINT64,INT32,WCHAR,CHAR16,CHAR32}_TYPE__`,
`__CHAR_UNSIGNED__`, `__SIZEOF_INT128__`, `__BYTE_ORDER__` and the `__LDBL_*`
format macros. If all are equal, `sizeof` of builtin types, identity of
standard integer typedefs and integer arithmetic widths are portable.
`LiteralWidths` (`prune.h`) already carries part of this from Clang's
`TargetInfo`. No profile, or any difference, means the strict mode.
Library-computed typedefs (`std::uint_fast32_t`, iterator `difference_type`,
`iota_view` difference types) stay tainted even then, because they are
implementation-defined.

**Taint propagation from system declarations.** Any atom whose declaration is in
a system header and is not in the registry taints. A user constant initialized
from a tainted expression is tainted. A user concept or accessor that
transitively reaches a tainted atom is tainted. This is the same positive,
syntactic style as rule 1's inert whitelist and D3d-3. When unsure, keep.

Prototype classification (estimate; a text-level approximation of these
rules over atl `include/`, 656 of 657 occurrences parsed): **419 portable,
237 tainted** in strict mode. Of the tainted, sizeof 46, library range
concepts ~40, requires-expressions 26, user calls (`mod()`) 15,
`equality_comparable` 13, integer identity 12, `numeric_limits` 8, other
library traits ~20, unresolved dependent access (`graph`, `traits`) ~40.

### 3.4 Q2: completeness of the instantiation set

Clang's observed instances are complete only if the judge instantiates nothing
else. Sources of divergence and their treatment:

1. **Target**: a selection elsewhere, such as
   `if constexpr (sizeof(long) == 8) g<A>(); else g<B>();`, or overload
   resolution on `std::int64_t`, produces `g<B>` only on the judge. Tainted
   selections are kept, but an untainted `g`'s arms see only `g<A>`. Not fully
   decidable from the parse.
2. **Library**: a library path that instantiates a user template differently on
   the judge's library version (comparators, hashes, callbacks, `ranges`
   adaptors). A user template with **any instance whose point of instantiation
   lies in a system header, or in a pattern itself tainted this way** (fixpoint
   over patterns) is not certified, and its arms are kept. This mirrors §4.7:
   "AST edges from system code are positive evidence only".
3. **Compiler**: GCC and Clang may disagree on overload resolution or deduction,
   and hence on which specializations exist. This is translation validation's
   proposed A8, which was never adopted.
4. **Other judge configurations**: without a profile, or with an approximate
   snapshot, any target or library is possible. Strict mode applies.
5. **Never-instantiated patterns**: "every instantiation discards" is vacuously
   true but certifies nothing. Kept.
6. **Unevaluated-only uses**: a function named only in `decltype`/`sizeof`/
   `requires` is not instantiated unless it has a deduced return type. If it
   is, its arms are observed (and discarded `return`s do not deduce, §3.1).
   Otherwise the location is pattern-only and kept.

Items 1–3 cannot be closed by analysis. The **tripwire** makes them loud:

- The dead arm becomes `static_assert(!(C));` (then-arm) or `static_assert((C));`
  (else-arm). In a discarded arm the declaration is not instantiated
  ([stmt.if]/2). If C is value-dependent, nothing is checked at definition
  time. If C is non-dependent (non-template, or a non-dependent condition in a
  template), it is evaluated once and holds by the removal's own premise.
- If any compiler instantiates the arm, C has the opposite value there and the
  assertion fails. Function bodies are never the immediate context, so this is
  a hard error even under SFINAE or a requires-expression that forces
  return-type deduction.
- The pruned artifact is built in the checking configuration with exactly the
  output bytes (§4.6). A passing build therefore **proves, for the checking
  compiler, library and target, that no removed arm is selected**. Item 3 is
  closed for that compiler by a check rather than an assumption.
- Measured confirmation: the CI tripwire run (§5) built all six outputs with
  the runner's GCC on x86_64, whereas the arms were chosen from Clang 22 on
  ARM64 with GCC 15 headers. No tripwire fired.
- What remains is the gap between the checking configuration and the judge:
  the definition of `local` vs `target` verification. Under `target` (a
  reproduced build probed identical to the snapshot) the residue is A4. Under
  `local` it is A16. In both cases a violation is a compile error on the judge,
  never a wrong answer.

A16 is still needed because a compile error on the judge breaks the "builds"
half of the contract:

> **A16 (`discarded-arms`)**: for every `if constexpr` arm distill removes, the
> judge's compiler instantiates no specialization of the enclosing templated
> entity (and evaluates no non-template condition) that selects that arm.
> distill removes an arm only when every instance in its parse discards it, the
> condition and its arguments are portable (§3.3) and no instance is
> instantiated from system code; the removed arm is replaced by a static
> assertion that fails if this assumption is violated.

Bare deletion (no tripwire) would need A16 *plus* an A8-style GCC/Clang
agreement, and a violation would be silent: an emptied `return` arm flows off
the end of a non-void function. It is not proposed. Its extra gain is about
1.5 points on the measured set (§5).

### 3.5 Constructs that need a veto or care

- **Lambdas with a capture-default**: implicit capture is determined
  syntactically, including in discarded statements (C++20
  [expr.prim.lambda.capture] note: `if constexpr (B && sizeof(a) > 4) { (void)n; }`
  "captures n regardless of the value of B"). Removing such an arm changes
  closure layout and copy side effects. **Measured** (local repro,
  `Noisy` captured by `[=]`):
  - Generic lambda in a template, `if constexpr (B && sizeof(a) > 4) { (void)n; }`
    with `B = false`: GCC 15.2 and Clang 22.1.8 both print `copy`, closure size
    32. With the arm emptied: no copy, size 1.
  - Non-template `[=]`, `if constexpr (false) { (void)n; }`: GCC captures (copy,
    32), Clang does not (size 1). The compilers disagree, one more reason not to
    trust Clang's view here.

  Veto: keep an arm that lies inside any lambda with a capture-default (between
  the arm and the variable's scope) and that names a local entity declared
  outside the arm, or `this` (explicitly, or implicitly through member access).
  Conservative v1: keep every arm inside a capture-default lambda.
  Init-captures and explicit captures are unaffected.
- **Implicit `constexpr` (pre-C++23)**: in C++17/20 a lambda is implicitly
  constexpr only if its body "encloses" no `static`/`thread_local`/non-literal
  variable definition, `goto`, `try` or `asm`, and discarded statements count.
  **Measured**: a namespace-scope lambda with
  `if constexpr (false) { static int x = 0; }` initializes `int g = l();`
  dynamically under Clang `-std=c++20` (`h = g + 1` prints `1`). With the arm
  removed, `g` is constant-initialized and prints `2`. GCC prints `2` both ways;
  C++23 (P2242/P2647) removes the rule. Veto in dialects before C++23:
  non-dependent arms containing any of those constructs. Explicitly
  `constexpr` functions are unaffected; there the original would be ill-formed.
- **Immediate escalation (C++23 P2564)**: a potentially-evaluated reference to a
  consteval function in a non-template arm can make a lambda or a constexpr
  template specialization immediate. Veto arms that reference consteval
  functions.
- **Generic lambdas**: their call operator is a template. Instances are grouped
  by location like any other; an outer instantiation that leaves the condition
  dependent yields more pattern-like instances (no value), so the location stays
  undecided unless every instance has a value.
- **Deduced return types** (`auto`, `decltype(auto)`): safe by §3.1 fact 2 for
  observed instances. A judge-only instance would hit the tripwire. Fixture: a
  then-arm returning `int` and an else-arm returning `double`.
- **Init-statements** (`if constexpr (init; C)`): keep the init-statement. The
  tripwire repeats only C, and init names are in scope in both arms.
- **Arms crossing a macro invocation or containing a source directive**: kept,
  as with §4.8 edit ranges. A generated `#line` marker inside an arm is
  metadata and is recomputed. Conditions spelled through macros are kept, since
  their tokens are not certifiable text.
- **Coroutines** (`co_await` in an arm makes the function a coroutine): already
  an unsupported form that disables pruning (§4.7 D3a clarifications).
- **`__LINE__`/position uses** inside a removed arm disappear with it. Later
  positions are preserved by marker regeneration, as for any deletion.
- **`static`/`thread_local` locals in an arm**: never initialized in a discarded
  arm. Destruction is not reached, which is A11's block-static exemption.

### 3.6 Names and the other keep rules

The arm decision depends only on the AST, not on retention. So arms are decided
first, and the rest of pruning runs as if their text were absent:

- **Rule 2**: identifier tokens inside removed arm ranges are skipped, just as
  `generatedMarkers` are skipped in `computeRetention`
  (`src/core/prune/prune.cpp`, the token loop after "Byte ownership").
  Tripwire text is a copy of C, whose names are kept anyway by the surviving
  `if constexpr (C)`.
- **Rule 4/5 and D3e rules 5/6**: `Dependencies` and `MemberUnits` in
  `prune_extract.cpp` skip subtrees whose source range is a removed arm, in
  patterns and in instances (instances contain only an empty statement there anyway).
- **Rule 6** (instantiation effects): edges from arm text are dropped too.
  Effects from a discarded arm cannot occur at runtime (§3.1 facts 1 and 3).
  The instantiations its non-dependent text triggered fall under A7/A11 (§3.1
  fact 5).
- **Monotonicity**: removing arms only removes text and instantiation triggers,
  so the judge's instance set for the output is a subset of the original's.
  Arms decided on the original stay decided on the output.
- **Static name invariant** (§4.7) still applies on final text. Add an arm
  invariant: every removed arm range is absent from the output, and each
  tripwire's token sequence equals the condition's.

## 4. The function-body exception

Smallest controlled exception to "edits are whole declarations": one edit kind,
**arm replacement**. It applies to an `IfStmt` with `isConstexpr()`, written in
user code, not inside a macro expansion, whose condition is not inside a
macro. Forms (C is the condition text, copied byte-for-byte from flat):

| Shape | Edit |
| --- | --- |
| then-arm dead, any statement `S` | `if constexpr (C) static_assert(!(C)); else …` (S replaced; a compound `{…}` loses its braces too) |
| else-arm dead | `if constexpr (C) T else static_assert((C));` |
| else-chain `else if constexpr (D) … else …` dead | the whole chain after `else` becomes `static_assert((C));` |
| middle arm of a chain dead | handled at that inner `if` (its own location) |
| arm shorter than its tripwire and freeing nothing | keep (decided after retention, below) |

Alternatives considered:

- **Unwrapping** (`if constexpr (C) A else B` → `A`): saves the condition, but
  changes which statement is discarded if C ever differs. It loses the tripwire
  and changes scopes. Rejected.
- **Emptying to `{}`/`;`**: this is bare deletion; it saves 19+|C| bytes per arm
  more but is silent on violation (§3.4).
- **Deleting `else …` entirely** for a dead else-arm: same objection.

**Well-formedness gate (from the Codex review).** A then-arm tripwire with a
dependent C is reached only when C is true, so before CWG2518 (P2593) that
substatement admits no valid specialization. That made it ill-formed, no
diagnostic required, under [temp.res]/8 in C++17/20 as originally specified,
even though compilers did not diagnose dependent conditions. Emit tripwires only
when the profile's compiler applies CWG2518 in the profile's dialect: GCC ≥ 13
and Clang ≥ 17. These versions are recalled from release notes; verify them
before adoption. Every shipped profile uses GCC 13–16. Otherwise keep the arm. A
non-template or non-dependent tripwire is unaffected: its expression is true by
the removal's premise. See
[the Codex review](2026-12-02-compile-time-dead-code-codex.md).

`static_assert` without a message needs C++17, which `if constexpr` already
implies. A `static_assert` declaration is a valid substatement. Surrounding
`else`/indentation trivia follow the existing deletion rendering. Shortening
(A15) maps C's identifiers in both copies identically, because it works by
spelling over the final text.

**After retention**: compute retention with all decided arms replaced. Then
restore any arm whose replacement is longer than the arm and whose text names
no family that its removal freed. A family is freed when its last retaining
spelling, AST edge or dependent name lies in replaced arms. Restoring such arms
cannot change retention. This avoids the measured euler-tour case, where the
tripwire variant grew by 2–6 bytes. Report both counts.

**Checking** (all existing; nothing new is skipped):

- The rendering invariant (§4.8) is extended with insertions: re-lexed output
  equals the input minus deletions plus the tripwire tokens, the latter tagged
  with the logical line of the arm's first token. `render.cpp` already carries
  `Edit { EditRange range; std::string replacement; }`, so the replacement is a
  new source of edits, not a new mechanism.
- Static name invariant plus the arm invariant (§3.6).
- Build of the exact pruned bytes in the selected flat configuration, the
  tripwire proof (§3.4), and sample runs equal to flat's (§4.6). `--verify=final`
  changes nothing here: arm edits are part of the pruned stage, which always
  gets its full checks.
- **Fallback**: today a failed pruned candidate falls back to flat (§4.6, "no
  repair loop"). A tripwire failure would then lose all pruning. Add one bounded
  step: if the pruned candidate with arm edits fails its build or a sample, render
  and check the same retention without A16 (arms kept, conservative fixpoint).
  This is a second candidate in the same ladder as `--verify=final`'s step-back,
  not a repair loop. Report `discarded-arms: candidate failed (<check>),
  retried without A16`.

## 5. Measurements and estimates

### 5.1 Prototype method

1. **Scan (local)**: `clang++ -std=c++23 -Iinclude -fsyntax-only -Xclang -ast-dump`
   per example (Clang 22.1.8, aarch64-linux, GCC 15 libstdc++ headers). A
   streaming parser follows the dumper's location elision. For each
   `IfStmt … constexpr` in `atl/include` it records the condition value of each
   instance (`ConstantExpr` `value: Int`), or "dependent" for patterns.
   Locations with exactly one constant value are dead in that example.
2. **Edits**: a token-level scanner finds the arms (compound, simple and
   `if`/`for`/`while`/`do` statements, `else` chains). Two variants: *bare*
   (compound emptied, simple statement reduced to `;`, dead `else …` deleted)
   and *tripwire* (as §4). In the tripwire variant, the 40 of 106 arms that
   were not longer than their tripwire were left unchanged.
3. **CI**: the edits for the union of six examples were applied to atl as
   `ci/atl-sweep/extra.patch` on throwaway branches. distill then ran unchanged
   (Release 45506554063), so rule 2/4/5 freed whatever only the arms named,
   exactly as the proposal would. No classifier was applied: the measured gain
   is the upper bound for these examples. All arms were observed on ARM64 and
   then built and sample-checked by CI on x86_64. Both patched trees were also
   compiled and run locally (GCC 15.2, all 12 ok).

Branches `measure/arms-bare` and `measure/arms-trip` were deleted after the runs;
the scan/edit scripts were scratch-only and are not in the repo.

### 5.2 CI result (measured)

Baseline 46926811288 (main, unpatched), bare 46927940764, tripwire 46927946607;
atl `05625cc`, judge cses, same release. All 90 rows: pruned, run ok.

| Example | short base | bare | tripwire | compact base | bare | tripwire |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| link-cut-tree-basic | 40,792 | 38,081 | 38,912 | 45,091 | 41,992 | 42,912 |
| top-tree-basic | 74,292 | 71,385 | 72,646 | 82,115 | 78,822 | 80,231 |
| splay-sequence-quick-start | 33,621 | 31,496 | 32,140 | 37,061 | 34,684 | 35,423 |
| persistent-treap-sequence-basic | 30,280 | 27,640 | 27,902 | 32,681 | 29,855 | 30,129 |
| treap-sequence-quick-start | 25,383 | 24,570 | 24,966 | 27,759 | 26,857 | 27,269 |
| euler-tour-tree-basic | 28,795 | 28,700 | 28,801 | 30,876 | 30,773 | 30,878 |
| **Total** | 233,163 | 221,872 (−4.84%) | 225,367 (−3.34%) | 255,583 | 242,983 (−4.93%) | 246,842 (−3.42%) |

nlm: 289,033 → 274,778 (−4.93%) bare, 278,706 (−3.57%) tripwire. The patch
edited 106 arms in 9 files (bare) and 66 arms in 6 files (tripwire).
Freed-family amplification: the solo owned arm bytes of these six examples
(whitespace-normalized) are 10,058 bare and 5,941 tripwire-net. The measured
compact gains are 12,600 and 8,741, i.e. ×1.25 and ×1.47. persistent-treap is
the extreme: 964 owned bytes, 2,826 measured.

### 5.3 Corpus (estimate)

The scan of all 129 example files took 2.5 min on 4 cores. Seven files have
no atl `if constexpr` in their TU on this target. Of 657 occurrences, 632 are
in some example's TU, 454 are instantiated (or non-template) in at least one,
and 431 have a constant condition in at least one. Summed over examples: 853
dead arms in 113 examples, owned (whitespace-normalized) 87,304 B bare and
54,891 B tripwire-net.

| Tier | Owned tripwire-net | × 1.47 → compact (estimate) |
| --- | ---: | ---: |
| Strict classifier (no target facts) | 17,316 | ≈25 KB (≈0.7%) |
| + target-equal facts (`sizeof` of builtins, integer identity; upper bound, since the text classifier cannot separate `sizeof` of class types) | 35,618 | ≈52 KB (≈1.4%) |
| + trivial accessors (`mod()`) | 39,145 | ≈57 KB |
| Every observed-dead arm (no classifier) | 54,891 | ≈80 KB (≈2.1%) |

Percentages are against ≈3.8 MB compact (the 126-example D3f sweep
45350133687 at atl `5b14f2d`; no full sweep exists at `05625cc`), so they are
rough. The remaining tainted bytes are mostly requires-expressions
(3.7 KB), dependent member access (8.9 KB) and library range concepts (≈2 KB).

Who gains (strict tier unless noted): the `ds/` examples dominate. Link-cut
(basic, subtree), top tree (basic/diameter/path/subtree), splay/treap
sequences and persistent treap have 0.5–1.8 KB owned each; measured tripwire
gains were 0.5–2.6 KB compact each, euler-tour ≈0.
Graph-family examples (graph-quick, graph-components-*, bipartite-matching-*)
have 1.0–1.7 KB owned bare, but mostly `sized_range`/`requires` taint, so
≈0.1 KB pass. polynomial-gcd, coordinate-compression, power-series,
polynomial-points and bitwise-convolution have 1.2–2 KB owned bare, almost all
`sizeof`/library-tainted, so they gain only with target-equal facts or not at
all. In the strict tier 105 of 129 examples have under 200 B owned (59 even if
every observed-dead arm were removable).

The motivating series case needs the library change first. Once the choice is
`if constexpr` on `Coefficient::mod()` it falls in the accessor tier. The
expected gain is the measured 13,240 B (short), minus a ≈70 B tripwire.

## 6. Cost, risk, recommendation

| Option | Gain (atl) | Soundness exposure | Cost |
| --- | --- | --- | --- |
| (a) tripwire, strict | ≈0.7% (est.), 3.4% on ds-heavy (meas., upper bound) | A16 only; loud on violation; checking build proves the checking config | medium: ~600–800 lines worker+core+render, ~25 fixtures |
| (a) tripwire + target-equal facts | ≈1.4% (est.) | as above, plus facts comparison | +~100 lines |
| (a) bare | ≈+1.5 pp over tripwire | A16 + GCC/Clang agreement; **silent** on violation | less |
| (b) spec pruning | ≤0.3% (est.) | completeness probes flip silently | medium |
| (c) overloads | A13: 0.26% after fixes | known holes | rejected |
| (d2) body stubbing | per example 0–3.4 KB nlm before cascades (est.); large corpus pool | A16-like; loud except constexpr (excluded) | high: every member, plus a per-function fallback ladder |

**Recommendation**: implement (a) with tripwire, strict classifier, target-equal
facts and trivial accessors, as A16 `discarded-arms`, default on like A11/A12,
with `--no-assume=discarded-arms`. Ask the user before adopting A16 (as for
A11/A12). Get a Codex `ask` review of §3 first, especially the capture,
implicit-constexpr and escalation vetoes and the Q2 argument. Revisit (d2)
afterwards, reusing the instance grouping, sub-declaration edits and the
fallback step. Keep (b) and (c) shelved.

Risks:

- The empty replacement of discarded arms and `getNondiscardedCase` are existing Clang API
  in LLVM 23. Location grouping across lambdas in templates needs fixtures.
- The tripwire costs |C|+19 bytes per arm; the after-retention restore keeps
  it net-negative.
- Worker protocol bump (13 → 14), model size: one record per decided arm.
- The parse may observe fewer instances than the judge (Q2). This is the residual
  of A16, made loud by the tripwire and the one-step fallback.

## 7. Implementation plan

1. **Design amendment** (§1.3 A16 text; §4.7 "Discarded arms (policy D3g)";
   §4.8 replacement edits and invariants; §4.9 report lines; §6 fixtures). Codex
   `ask` review, then user approval of A16.
2. **Registry**: `data/names/portable-traits.txt` (versioned per dialect, clause
   per row, embedded like the A6 registry), with generator/validation tests.
3. **Worker** (`src/clang/prune_extract.cpp`): a `ConstexprArms` visitor
   (`shouldVisitTemplateInstantiations`) groups `IfStmt::isConstexpr()` by the
   flat offset of the `if` token. It records per instance the condition value,
   or dependent, and the point of instantiation of the enclosing specialization
   (system-header POI → uncertified, fixpoint over patterns). It classifies the
   pattern condition (§3.3) with taint reasons, applies the §3.5 vetoes and
   emits `PruneArm { EditRange arm, EditRange condition, kind (then|else|chain),
   instances, reason }` into `PruningModel`. `Dependencies`, `MemberUnits` and
   `NameExpressions` skip removed-arm subtrees. Protocol 14; the setting is part
   of the immutable worker input like A11/A12/D3f.
4. **Target-equal facts**: compare parse predefines with `judgeInitial` for the
   macro list in §3.3; record `discarded-arms facts: target-equal|strict`.
5. **Core** (`src/core/prune/prune.cpp`): exclude arm ranges from rule-2 token
   ownership (as for `generatedMarkers`); post-fixpoint restore of
   non-beneficial arms; counts for the report.
6. **Renderer** (`src/core/render/render.cpp`): arm replacements as `Edit`s
   with tripwire text from the condition bytes; extend `renderingInvariant` and
   the static name invariant (§3.6); confirm compaction and shortening
   interplay.
7. **Pipeline** (`src/core/pipeline/pipeline.cpp`): the one-step fallback
   (pruned with A16 → pruned without A16 → flat), with `--jobs` and
   `--verify=final` equivalence tests.
8. **Options/report**: `--no-assume=discarded-arms` in
   `src/core/command/options.cpp` (switchable-name lists, conflict line).
   Assumption label `A16 discarded-arms` in `assumptionLabel`. Report lines:
   `discarded-arms: removed=N bytes=B tripwires=T restored=R kept=K`;
   per arm `arm <file>:<line> then|else: removed (discarded in K instances)`
   or `arm …: kept (<reason>: sizeof | library trait sized_range | capture-default lambda | system instantiation | never instantiated | …)`;
   `A16 discarded-arms` listed whenever the analysis ran, even without removals
   (as A11/A12).
9. **Fixtures** (extraction expectations plus GCC/Clang runtime oracles,
   opt-out byte identity, monotonicity):
   - capture-default generic lambda and non-template `[=]` (§3.5 repro): kept;
   - C++20 implicit-constexpr lambda with a `static` local in a dead arm (§3.5
     repro): kept in C++20, removable in C++23;
   - consteval reference in a non-template arm: kept;
   - `is_same_v<T, long long>` with `T = std::int64_t`: kept without
     target-equal facts, and with an ARM64/x86_64 or LP64/LLP64 cross parse;
   - `sizeof(long) == 8`: kept strict, removed target-equal;
   - `std::is_signed_v<char>`, `__int128`, `long double`, `sized_range`,
     requires-expression, `std::is_constant_evaluated()`: kept;
   - generic lambda with `if constexpr` passed to `std::sort` (system POI): kept;
   - template instantiated with both values: kept; never instantiated: kept;
   - `auto` return with differently typed arms: removed, output type unchanged;
   - init-statement condition; `else if constexpr` chain with a middle live arm;
     arm with `#define` or in a macro: kept;
   - dead arm that is the only spelling of a helper: helper removed (static name
     invariant);
   - `__LINE__` after a removed arm on a shared line;
   - `--no-assume=instantiation-effects` with a non-dependent class template
     specialization in the arm: kept;
   - **forced bad removal** (testing hook) of a live arm: the tripwire fails the
     checking build, and the pipeline falls back to pruned-without-A16, not flat;
   - opt-out: byte-identical to today's output.
10. **Measurement**: full atl sweep against a main baseline at the same atl SHA;
    the report's `discarded-arms` counts per example; the caide comparison
    re-run.

## 8. Open points

- Whether the judge-only-instance risk (Q2, items 1–3) deserves a stricter
  default, e.g. A16 only under `target` verification or with target-equal
  facts. The tripwire makes violations loud either way; the user decides.
- The registry boundary: admitting standard-mandated results of range concepts
  on standard containers (`sized_range<std::vector<T>>`) would recover ≈2 KB.
  It needs a library-conformance clause in A16, similar to A6.
- The prototype observed instances on ARM64 with GCC 15 headers, while the
  sweep judge is x86_64 GCC 13. Per-example numbers on x86_64 may differ
  slightly; the six measured examples were rechecked on x86_64 by CI.
- The text classifier in §3.3/§5.3 approximates the AST classifier. The real
  portable share can be lower (unknown identifiers resolved as template
  parameters) or higher (`sizeof` of fixed-width user aliases).

## Appendix A: atl written for rule (a) (measured 2026-12-02)

atl branch `proto-constexpr-dispatch`, commit `9f65371` (on `05625cc`, four
files): the Newton arm of `series_compositional_inverse` moves under
`if constexpr (Coefficient::mod() >= maximum_series_length)`; the FFT arm of
`convolution` (convolution_mod.hpp:182) under
`… && !(detail::ntt_modulus<Z> && (Z::mod() - 1) % 2^19 == 0)`; the small-prime
fallbacks of `points_shift_factorial` and `series_power` under
`if constexpr (Coefficient::mod() < maximum_series_length)`.

**Method.** As §5.1: Clang 22.1.8 AST scan on ARM64 per example, union of dead
arms over the run's examples, tripwire edits (arms not longer than their
tripwire left unchanged), applied as `ci/atl-sweep/extra.patch` to the same atl
SHA used by the run; distill unchanged. All patched trees were also compiled
and run locally (GCC 15.2, 19/19 ok). Release 45506554063, judge cses,
`--shorten-names` (short variant). Runs, all on throwaway `measure/proto-*`
branches since deleted:

- baseline: full sweep 46926739811 (main, atl `05625cc`, today's distill);
- (C) 46934227376: atl `9f65371`, no edits (effect of the atl change alone);
- (A) 46934224549: atl `9f65371` + every observed-dead arm (no classifier);
- (A′) 46952298349: atl `9f65371` + only the arms the current §4.7 D3g rules
  admit (below), assuming target-equal facts (the cses parse uses
  `x86_64-linux-gnu`, the judge's triple);
- (B) 46934225852: atl `05625cc` + every observed-dead arm, plus top-tree-basic,
  top-tree-subtree and flat-hash-basic.

Every row of every run (baseline included): pruned, sample run ok. Short bytes;
Δ against the baseline.

| Example | baseline 05625cc | (C) 9f65371 | Δ | (A) 9f65371 + all dead arms | Δ | (A′) 9f65371 + portable arms | Δ | (B) 05625cc + all dead arms | Δ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| convolution-quick | 58,695 | 58,775 | +80 | 55,748 | −2,947 | 58,637 | −58 | 58,169 | −526 |
| flat-hash-basic | 33,153 | — | | — | | — | | 32,962 | −191 |
| linear-recurrence-quick | 52,273 | 52,353 | +80 | 48,484 | −3,789 | 52,215 | −58 | 51,748 | −525 |
| polynomial-points-quick | 63,413 | 63,458 | +45 | 61,448 | −1,965 | 61,922 | −1,491 | 62,801 | −612 |
| polynomial-points-sampling | 51,674 | 51,674 | +0 | 51,148 | −526 | 51,536 | −138 | 51,148 | −526 |
| power-series-powers-and-roots | 60,750 | 60,795 | +45 | 59,574 | −1,176 | 59,962 | −788 | 60,107 | −643 |
| power-series-prime-field-helpers | 30,861 | 30,861 | +0 | 30,335 | −526 | 30,723 | −138 | 30,335 | −526 |
| power-series-quick | 48,453 | 48,453 | +0 | 47,927 | −526 | 48,315 | −138 | 47,927 | −526 |
| series-composition-quick | 77,146 | 77,341 | +195 | 72,717 | −4,429 | 73,105 | −4,041 | 76,620 | −526 |
| top-tree-basic | 74,292 | — | | — | | — | | 72,646 | −1,646 |
| top-tree-subtree | 68,129 | — | | — | | — | | 66,573 | −1,556 |
| **Total (rows present)** | | 443,710 | +445 (+0.10%) | 427,381 | −15,884 (−3.58%) | 436,415 | −6,850 (−1.55%) | 611,036 | −7,803 (−1.26%) |

Reading: the atl change alone costs 0–195 B per example (the new conditions
and the duplicated Lagrange call stay; nothing is freed, rule 2 still sees the
dead arms). With rule (a) on the rewritten atl, the eight NT examples lose
15.9 KB (all dead arms) or 6.9 KB (classifier-admitted arms only), against
−4.2 KB for rule (a) on unchanged atl (B restricted to the same eight: −4,410).
series-composition-quick gains −4.4 KB, not the −13.2 KB of the inverse-only
example, because `quick` also calls `series_composition`, which keeps most of
the Kinoshita–Li closure the Newton arm shares. The FFT arm (convolution,
linear-recurrence: −2.9 and −3.8 KB) is the largest single gain and is lost
under the classifier.

**Dead arms in the 9f65371 scan** (union over the eight examples; condition
line; class under the current §4.7 rules with target-equal facts):

| Arm | Condition | Class |
| --- | --- | --- |
| convolution_mod.hpp:182 then (FFT) | `Z::mod() <= (decltype(Z::mod())(1) << 30) && !(detail::ntt_modulus<Z> && (Z::mod() - 1) % (… << 19) == 0)` | **tainted** |
| polynomial_points_native_base.hpp:146 then | `Coefficient::mod() < maximum_series_length` | portable (accessor; `std::size_t` widths need target-equal) |
| power_series_ntt.hpp:146 then | same | portable (same) |
| series_composition_ntt.hpp:102 else (Newton) | `Coefficient::mod() >= maximum_series_length` | portable (same) |
| power_series_extensions_native_base.hpp:243 then | `Coefficient::mod() == 2` | portable |
| static_modulus.hpp:159 then | `is_mersenne` (`Mod > 1 && value_type(Mod + 1) != 0 && …`, `value_type` = `uint32` here) | portable |
| polynomial_points_native_base.hpp:422 else | `points_transform_coefficient<Coefficient>` (= `ntt_modulus` + `has_widen_mul_v`) | tainted |
| linear_recurrence_native.hpp:45 else | `static_mod_int<T>` | tainted (requires-expression) |
| static_modulus.hpp:54 else | `mod <= (std::numeric_limits<value_type>::max)() / 2` | tainted (`numeric_limits`) |
| static_modulus.hpp:96 then, :103 else | `traits::has_widen_mul_v<value_type> && sizeof(value_type) == 8 && !is_mersenne` / `has_widen_mul_v` | tainted (`sizeof` of a class-template-selected type) |

(B) on 05625cc additionally replaced 19 `top_tree_engine.hpp` arms
(`has_tags`, `has_edge_values`, `has_edge_leaves`, … user flags, portable),
one `hash_table_core.hpp:300` else-arm and one `hash_core.hpp:111` then-arm.

**`ntt_modulus` / `static_is_prime`.** Tainted under the current rules, and not
only because of the call. `ntt_modulus<Z>` is `static_mod_int<Z>` (a concept
built on `modular_integer`, whose `std::regular`, `constructible_from` and
requires-expressions taint), `sizeof(decltype(Z::mod()))` (portable only under
target-equal facts), `traits::has_widen_mul_v` (`sizeof(widen_mul_type_t<T>)`, a
partial-specialization-selected type), `std::numeric_limits<…>::max()` and
`static_is_prime<Z::mod()>()`. The pure-constexpr-function rule does not admit
`static_is_prime` either: its body has a `using` alias through
`std::conditional_t` on `std::numeric_limits`, a lambda, and a call to
`is_prime_impl` with a class-type `modulus_engine` object. To make the FFT arm
removable, atl would have to spell the condition as plain arithmetic on the
accessor (e.g. `(Z::mod() - 1) % (1 << 19) == 0` and a literal primality
precondition), or distill would need registry rows for those concepts, which
§3.3 deliberately excludes.

## Appendix B: guidance for libraries written for rule (a) (2026-12-02)

Answers to the atl session's design questions (Claude Opus), consistent with
design.md §4.7 D3g as merged in #139 (including the second Codex review's fixes
and the user-approved pure constexpr function tier).

- **The whitelist as a contract.** It is normative in design.md and versioned
  through `data/names/portable-traits.txt`. Every kept arm is reported with its
  reason (`arm file:line then|else: kept (<reason>)`), so a library's sweep can
  assert that its intended dispatch sites are reported as removed. Conditions to
  use: non-type template parameters; user `constexpr` variables and
  `static constexpr` members with portable initializers; trivial accessors
  (`Coefficient::mod()`); pure constexpr functions (integer locals, loops and
  integer arithmetic only); user concepts built from these; registry traits
  (`std::integral`, `same_as`, `is_void`, `floating_point`, …); integer arithmetic.
  Under target-equal facts, `sizeof` and `numeric_limits` of builtin integer
  types are allowed too.
- **What to avoid in conditions:** `sizeof`/`alignof` of class types; library
  range concepts; requires-expressions (including concepts defined through them,
  such as atl's `static_mod_int`); `std::is_constant_evaluated`/`if consteval`;
  `__int128`, floating point and `long double`; macros; library typedef identity;
  `conditional_t` on tainted conditions; calls through overload sets or with
  default arguments.
- **What to avoid at dispatch sites:**
  - an arm inside a `[=]`/`[&]` capture-default lambda, or an arm containing a
    lambda-expression;
  - `static` locals in an arm before C++23;
  - `consteval` calls in an arm;
  - in non-templates, a `return` in an arm of a function returning a class by
    value;
  - a runtime tail after `if constexpr { … }` (write `if constexpr … else …`);
  - dispatch inside templates that standard library code uses or instantiates
    (comparators, hashers).
- **Default on.** Yes (user decision). Removal needs a judge profile: the CWG2518
  gate needs a known compiler, so without `--judge` nothing is removed. A failed
  tripwire falls back to pruning without A16, which gives larger output without
  an error. Documented sizes should therefore name the profile, and sweeps should
  check the report's `discarded-arms` line, not only byte counts.
- **Effect on scope.**
  - (a) is worth more when the library targets it.
  - (b) becomes less important: converting specializations to `if constexpr`
    chains in the library (hash extensions, exact predicates, halfplane
    arithmetic) is preferable to teaching distill specializations, whose
    tripwire is weaker.
  - (d2) is unchanged: it remains the general lever for code not written for
    distill.
  - Do not fold narrow headers back until A16 ships in a release and a full
    sweep confirms the sizes.
- **Users without distill.** Compile time is equal or better, because discarded
  arms are not instantiated while runtime dispatch instantiated both paths. A
  folded header adds parse time per include. Diagnostics are unchanged.
  Correctness rests on each dispatch: the else-arm must keep the full runtime
  path, and the compile-time cutoff must match the asserted precondition.

Appendix A shows that `ntt_modulus`, and with it the convolution FFT arm (the
largest single gain), stays tainted even with the pure-function tier:
`static_mod_int` is requires-based, and `static_is_prime`'s body uses a
`conditional_t`/`numeric_limits` alias, a lambda and a class-type call. A
library dispatch condition written as plain arithmetic
(`(Z::mod() - 1) % (std::size_t{1} << 19) != 0`) qualifies under target-equal
facts.

### B.1 System-use findings (2026-12-03)

After the R/S1–S4 system-use rule (design.md §4.7 "*System use.*") and an
upper-bound measurement of exempting standard traits named in user code
(A17, dropped; see the `-codex.md` review), atl's top-tree and
series-composition examples still remove nothing. What keeps them, and how a
library can be written so that dispatch survives the analysis:

- **Arms in member templates of library-visible classes are always kept.** A
  class joins R when standard library code references it in any way: as a
  `std::vector`/`std::array` element (vector destruction evaluates
  `is_trivially_destructible<T>`), as a callable passed to an algorithm, or as
  an argument of an expression-testing standard concept or trait, including
  one the library's *own* requires-clause names
  (`requires std::constructible_from<top_tree_impl, Args...>`). Every member
  template of a class in R (constructor templates, `has_tags`,
  `mod_int::unchecked`) is then a seed, and its arms are kept. Put dispatch in
  one of these places instead:
  - a free function template or a class template that the standard library
    never sees (an implementation-detail engine owned by value, not stored in
    containers, not passed to algorithms);
  - a non-template member of such a class whose specializations the program
    instantiates (already-instantiated non-template members are not seeds);
  - for value types such as `mod_int`, which necessarily live in vectors:
    namespace-scope helpers that take the modulus as a template argument,
    not member templates of the value type.
- **Use user concepts, not expression-testing standard concepts, on the
  constructors of engine classes.** `std::constructible_from`,
  `std::invocable`, `is_nothrow_*` and the ranges concepts put their arguments
  in R. Category concepts (`same_as`, `derived_from`, `integral`,
  `floating_point`) do not.
- **Even with R cleared, top-tree's conditions are not portable.** In the
  best case the arms were kept for builtin integer type identity (14; this
  needs target-equal facts, i.e. an x86_64 build against the judge profile),
  unavailable type provenance (18), dependent member access into argument
  types (3), requires-expressions (2) and library traits (4). Dispatch on
  `bool`/enum non-type template parameters or user tag types passed
  explicitly, not on `Value`'s identity or `T::member`.
