<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: operation-bounded system-use seeds ("trait-only R", D3g/D3i)

Date: 2026-12-05. Design proposal and analysis only: no code changed.
Base: cpp-distill `ce598e6` (branch `typedef-identity`, = main + #156–#160).
atl-cpp `5f3ca87` (read-only). Request: atl session, approved by the user
2026-12-05 ("when every edge by which a class enters R is a type-trait
instantiation, seed only the members those traits can touch").
Evidence: CI sweep `~/.persist/handoff/problems-5f3ca87/{convolution-mod-1000000007,exp-of-formal-power-series,composition-of-formal-power-series}.{seeds,decisions,breakdown}.txt`.
Read: [design](../design.md) §1.3 (A6 as widened 2026-12-05, A7, A11, A12,
A16, A19), §4.6 (fallback ladder), §4.7 (D3g *System use*, D3h condition 1,
D3i condition 1, D3j quarantine); [A16 proposal](2026-12-02-compile-time-dead-code.md)
and its [Codex review](2026-12-02-compile-time-dead-code-codex.md) (origin of R/S1–S4).

Labels: **code** = `src/clang/constexpr_arms.cpp` at `ce598e6`;
**measured** = run in this VM (Clang 22.1.8, `-std=c++23`, libstdc++ 16 and
15 headers, aarch64; the CI parse uses libstdc++ 13, so library internals
differ, which is itself one of the findings); **estimate** = method stated.

## Summary

- **Item 1: yes, non-trait edges exist, and the requested class-level rule
  would never fire for atl.** `std::__type_identity` is only the *first* edge
  the trace prints, because the visitor reaches that specialization at
  `type_traits:139`, before anything else. The same programs put `mod_int`
  into R through `std::vector<mod_int>`, `std::allocator`,
  `std::allocator_traits`, `std::span`, `std::initializer_list`,
  `std::optional`, the iterator adaptors and the `ranges` algorithms, and
  through direct calls from instantiated library bodies to its constructors,
  destructor and assignment. A rule of the form "only trait edges" therefore
  releases nothing. The release has to be **per operation**: what may the
  judge's library do to C, given how the user hands C to it?
- **What std code actually does with `mod_int` (measured, all three
  programs):** default construction (`vector(n)`, `resize`), copy and move
  construction (`uninitialized_copy`, relocation, `construct_at`),
  destruction (`destroy_at`), copy assignment (`ranges::copy`, `ranges::fill`),
  and `ranges::swap` on elements from `ranges::reverse` (an ADL `swap` probe,
  then move construction and assignment). `operator==` is only *tested*,
  unevaluated, by `std::regular` in atl's own `modular_integer`
  concept. That is also where `is_error_code_enum<mod_int>` comes from. **No** std
  code applies `+`, `<`, `++`, `>>`, `<<`, `std::hash` or any named member of
  `mod_int`.
- **No sound narrowing without a new assumption pays off.** Widened A6 lets
  library code call *any operator function* of a type passed to it. A12 lets
  it name any member whose identifier is library-spelled, and `unchecked`,
  `power`, `value`, `add` and `sub` are library-spelled (breakdown "D3e rule 4").
  An A12-only filter would release `mod_int::inverse` and the
  `static_modulus` statics, but the kept operators (`/=` calls `inverse`, `++`
  calls `incr`) reach the same bodies again, so the gain is about 0.
- **Recommended rule (needs new assumption A20, "requirement-bounded library
  operations"):** keep R exactly as today. Restrict the *body* seeds (S1/S2)
  of a class C in R to an operation set O(C) = core set K (all constructors,
  destructor, all `operator=`, conversion functions, unary `&`, comma, the
  A6-ADL-named functions) ∪ the operations that a fail-closed registry assigns
  to each **user-side root**, meaning the public standard entity through which user code hands C to
  the library (vector element → K only; `ranges::sort` without comparator →
  relational operators; `std::regular` → `==`/`!=`; `istream_iterator<C>` →
  `>>`; …). Specification seeds, default arguments, default member
  initializers and static member initializers stay seeded as today. Any
  unregistered root, non-element role, polymorphic class, class with a user
  S4 specialization, closure type or class not complete in the parse gets
  full seeding, as now. Library-internal (reserved-name) edges and the traits
  the parse's library happened to instantiate are deliberately **not** used.
  They differ between library versions (measured: libstdc++ 15 vs 16 instantiate
  different trait sets on `mod_int`), so seeding keyed on them is not sound.
- **Scope:** the narrowed seeds feed D3g (arms) and D3i (bodies), whose
  replacements are `static_assert(false)` tripwires. A violation of A20 is
  therefore a compile error on the judge, never a behaviour change. D3h and
  D3j keep the full seed set (D3j has no tripwire).
- **Estimated effect (upper bound, from the decisions/breakdown files):**
  every one of the 29/26/25 "system instantiation" bodies and 4/6/7 arms in
  the three programs comes from a `mod_int` or `static_modulus` seed that
  the rule releases. Compacted body text minus stubs is ≈1.1 KB
  (convolution-mod-1e9+7), ≈2.9 KB (exp-of-fps) and ≈3.0 KB (composition-of-fps), before
  the restore-if-not-shorter pass and before any whole-family removals this
  unlocks. This is consistent with the requested 1–3 KB per number-theory program.
- **Recommendation: proceed, narrowed and staged.** Stage 0 is a
  trace/diagnostic only (all R reasons, the would-be O(C), the would-be
  released seeds) to confirm the bytes on the CI sweep. Stage 1 adds the
  element/test/callable registry under A20 with the parse-side tripwire.
  Needs the user's decision on A20 (§7). Codex review: see §9.

## 1. Item 1: how `mod_int` enters R, and the "first reason" trace

### 1.1 What the trace records (code)

`Analysis::record()` adds a class to `records` once and emits the `R …` trace
line only on that first insertion. `traceReasons.emplace(d,root)` keeps the
first origin. Later edges to the same class are not recorded anywhere.
The trace *kind* is also sticky: `ConstexprArms::trace()` never overwrites
an origin kind that is already "type trait instantiation" or "concept
satisfaction check". It assigns "type trait instantiation" by a heuristic: the
enclosing system declaration's file contains `type_traits`, or its name starts
with `std::is_`/`std::__is_`. So `common_reference`, `enable_if`,
`__cv_selector` and `__detected_or` are also labelled "type trait". The trace is
diagnostic only. No decision reads the kind.

Why `__type_identity` wins: `ConstexprArms` traverses the whole TU in
declaration order with `shouldVisitTemplateInstantiations()`, so a class
template's implicit specializations are visited at the template's own
position. `std::__type_identity` is defined at libstdc++ 13
`type_traits:139`, before `<vector>`, `<span>` and every atl header. Its
specialization `__type_identity<mod_int<…>>` comes from the completeness checks
`static_assert(std::__is_complete_or_unbounded(__type_identity<_Tp>{}))` in
the `is_nothrow_*`/`is_constructible` family, which `vector` uses. That
specialization goes through `VisitClassTemplateSpecializationDecl`.
`__type_identity` is not opaque: the opaque list has the public
`type_identity`, not the reserved helper. So `argumentSystem` puts `mod_int` into R
first. Adding `__type_identity` to the opaque list would change only the
printed reason.

### 1.2 The other edges (code + measured)

Each of these puts `mod_int` into R independently (code paths in brackets):

- `std::vector<mod_int>` as written in atl (`std::vector<Coefficient>`,
  198 spellings in the included headers) [`VisitTemplateSpecializationTypeLoc`
  → `argumentSystem`], and the system specializations it instantiates:
  `_Vector_base`, `allocator`, `__new_allocator`, `allocator_traits`,
  `__alloc_traits`, `__normal_iterator<mod_int*,…>`, `reverse_iterator`,
  `basic_const_iterator`, `iterator_traits`, `pointer_traits`,
  `initializer_list`, `_UninitDestroyGuard`, `allocation_result`
  [`VisitClassTemplateSpecializationDecl`].
- `std::span<mod_int>`/`std::span<mod_int const>` (90 spellings), `std::optional<mod_int>`
  (`square_root_mod`), `std::optional<std::vector<…>>`, `ranges::in_out_result`.
- Direct calls from instantiated system bodies to `mod_int` special members
  [`VisitCXXConstructExpr`/`VisitMemberExpr` in system context →
  `systemReference` → `record` of the owner]. Measured, listed per library
  function (libstdc++ 16; scanner over `clang++ -Xclang -ast-dump`):

| library function (instantiated with `mod_int`) | operation on `mod_int` | programs |
|---|---|---|
| `construct_at` via `__uninitialized_default_n` (`vector(n)`, `resize`) | default constructor `mod_int()` | all 3 |
| `construct_at` via `uninitialized_copy`/`uninitialized_fill_n` (vector copy/fill) | copy constructor (implicit) | exp, comp |
| `construct_at` via `__relocate_a`/`emplace` | move constructor (implicit) | all 3 |
| `destroy_at` (`_Destroy`, vector destructor) | `~mod_int` (implicit, trivial) | all 3 |
| `ranges::copy` → `__copy_or_move` → `__assign_one`; `ranges::fill` | copy assignment (implicit) | exp, comp |
| `ranges::reverse` → `ranges::iter_swap` → `ranges::swap::operator()` | ADL `swap` probe in `_S_noexcept` (finds nothing in `atl`), then move construction + move assignment | comp (probe in all 3) |
| `std::regular<Z>` in atl `types/concepts.hpp:48` (`equality_comparable`) | `t == u`, `t != u` *tested*, unevaluated; overload resolution inside `std` also tests `std::operator==(error_code…)` → `is_error_code_enum<mod_int>` | all 3 |
| `std::constructible_from<Z, int64>`/`<Z, uint64>` (same concept) | constructor template `mod_int(I)` *tested* | all 3 |
| type traits (`is_nothrow_move_constructible`, `is_copy_assignable`, `__is_bitwise_relocatable`, `common_reference`, `__is_tuple_like`, …) | tests only, no evaluation | all 3 |

- Not found anywhere: `vector ==`/`<`, `std::sort`/`min`/`max` on `mod_int`,
  `std::accumulate`, `std::hash<mod_int>`, `istream_iterator`/`ostream_iterator`,
  `std::cin >> z` from std code. atl reads and writes `mod_int` through its own
  `atl::io` code (user code). `std::min`/`std::max` are applied to `size_t`
  and `uint64`. `std::invoke(operation, …)` passes user callables, not `mod_int`.
- Library internals differ between versions (measured, exp-of-fps):
  libstdc++ 15 instantiates `__is_destructible_safe`,
  `__is_nt_destructible_safe`, `is_function`, `is_reference`, `remove_all_extents` on
  `mod_int`. Version 16 instead instantiates `is_nothrow_move_constructible`,
  `is_nothrow_move_assignable`, `is_object` and `allocation_result`. The CI
  parse (13) differs again (`__type_identity` reached through
  `is_nothrow_*`). This is why the parse's trait set cannot be used.

### 1.3 Consequence

There is no atl program in which `mod_int` enters R only through traits.
`vector<mod_int>` alone gives a dozen non-trait edges. The class-level rule
from the request would never fire. Item 1's alternative, "per-edge tracking
with operation-level seeding", is the only version with any gain, and
§2–§3 develop it.

## 2. What is sound under the existing assumptions

S1/S2 seed *every* member of a class in R because library code could call any
of them. The existing assumptions bound the library like this:

- **widened A6**: library code refers to user classes only through types passed
  to it (with bases and member types reached from those). It calls user
  functions only under ADL-list names **or as an operator function**.
- **A12**: library code calls or names a member only through a library-spelled
  identifier (worker headers, their macro expansions, scanned builds), or as an
  operator, conversion, constructor or destructor.

So under A6 + A12 the most that can be dropped is the set of named,
non-operator members whose identifier is not library-spelled. For `mod_int`
that is `inverse`, `from_stored` and `mod`. For `static_modulus` it is
`incr`, `decr`, `inverse` and `neg`. `unchecked`, `power`, `value`, `add`,
`sub`, `mul`, `reduce` and `one` are library-spelled (breakdown reason "D3e rule 4").
Every operator stays (A6). The kept operators reach the released bodies again:
`operator/=` calls `inverse()`, `operator++` calls `mod_ops::incr`, and the
`unchecked` template (still a seed) reaches `montgomery::*`. **Estimated gain ≈ 0**
on these programs. The variant is still sound and cheap, but it is not worth a
separate stage. It reappears as one ingredient of the rule below. (D3g would
then also rely on A12 and report it.)

**Honest conclusion:** releasing operators (`++`, `--`, `+`, `>>`) and
library-spelled named members (`unchecked`, `power`) on a type that *is*
passed to the library needs a new assumption. No combination of A6, A7, A11 and A12
bounds *which* operators a conforming library applies to a type passed to a
given entry point.

## 3. Proposed rule: operation-bounded seeds

### 3.1 The assumption (new, switchable)

**A20 (`requirement-bounded-operations`)** proposed wording:
*When a program passes a user type T to a standard library entity E (as a
template argument, a deduced argument type, an element, value or key type
of a type passed, or an argument), the judge's standard library headers
evaluate or test on T, and on the types reached from T, only: T's
constructors, destructor, assignment operators, conversion functions, unary
`operator&` and `operator,`, the functions A6 lets library code find by ADL
under ADL-list names, and the operations that the C++ standard's
specification of E (its Constraints, Mandates, Preconditions, Effects and
"equivalent to" clauses, and the named requirements they reference) applies
to T. The judge's headers name members of T only as those specifications
name them.*

It strengthens A6 (which permits any operator function) and A12 (which
permits any library-spelled member name) **per entity**. It is a statement
about library implementations that one would expect to hold. A library cannot
apply an operation that the requirements do not list without breaking a
conforming T that lacks it. The residual risk is a library that *detects*
an optional operation (`if constexpr (requires { a + b; })`) and uses it.
I know of no such use on element types in libstdc++, libc++ or MSVC STL.
Detection of `std::hash`, `formatter`, `tuple_size` and `enable_borrowed_range`
goes through specializations, which S4 already covers. The failure mode is a
compile error (§3.6), not wrong output.

### 3.2 Seeds under A20

R, its closure and S3/S4 are unchanged. For each class C in R:

- **Specification seeds** (`Node{…, true}`) of every member, default arguments,
  default member initializers and static data member initializers: unchanged
  (today's `memberSeed` and `closeRecords`). Every test a trait or concept
  performs instantiates only declarations, constraints, `noexcept`
  specifications, default arguments and default member initializers, and these
  nodes already reach them.
- **Body seeds** (S1 template-level and S2) only for members and ADL-associated
  friends in O(C). Today every non-completed member body is seeded.

O(C) = K ∪ ⋃ over roots r of C of ops(r), with:

- **K** (always): all constructors (including templates and inherited ones),
  the destructor, all `operator=` overloads, all conversion functions, unary
  `operator&`, `operator,`, and the ADL-associated functions the existing rules
  seed (operator-named friends are *not* in K; A6-list names such as `swap`,
  `get`, `begin`, `iter_swap` are). All constructors are included, not only
  copy/move: an allocator-aware entity constructs T from forwarded arguments
  whose value category is the library's choice.
- **ops(r)** from the registry (§3.3).

**Fail closed (O(C) = all members, as today)** when any of these holds:
C or a base has a virtual function (a vtable may odr-use every virtual; the
instantiation of unused virtual members is unspecified); C is a closure type;
C is not complete in the parse (`unformed`); a user specialization of a
system template names C (S4: `hash<C>`, `tuple_size<C>`, `formatter<C>`, …);
C has a root that is not in the registry, or a role other than element, test,
or callable argument (§3.3); or C is in R but has **no** root and is not
explained by closure (§3.4).

### 3.3 Roots and the registry (item 2)

A *root* is a user-code (non-system-context) AST node that hands C to a
standard entity E: a `TypeLoc` naming a std template specialization with C
in its arguments (nested: `vector<C>`, `span<C const>`,
`optional<vector<C>>`); a `DeclRefExpr`/`MemberExpr`/`CallExpr` whose callee
is a std function, function template or CPO object with C in its explicit or
deduced template arguments, argument types or object type; a
`CXXConstructExpr` of a std class type (including implicit conversions such
as `vector<C>` → `span<C>`, and CTAD); an operator call resolving to a std
function; a `ConceptReference` to a std concept; the implicit forms
`CXXStdInitializerListExpr`, range-`for` over a std type, structured bindings
of a std type. Every root has a *role* for C: **element** (C is the
value/element/key type of a std container, view, iterator, `optional`, `pair`,
`tuple`, `allocator`, or an algorithm's iterator value type), **test** (C is
an argument of a std trait or concept), **callable** (C is invoked:
predicate, comparator, projection, `invoke`, `function`, `visit`), or other
(iterator, range, allocator, traits class, deleter, hasher; fail closed in
the first version).

Library-internal edges (reserved names such as `__type_identity`,
`_Vector_base`, `__normal_iterator`, `__copy_fn`) and the public traits a
library uses internally (`is_nothrow_move_constructible` inside `vector`)
are **not** roots. A20 bounds them by the user's root. Using them would make
the result depend on the parse's library version (§1.2).

Constraint satisfaction leaves no instantiated AST. A std concept or trait
named with dependent arguments in a *user template pattern* (requires-clause,
`requires`-expression, `if constexpr`, `static_assert`) therefore counts as a
test root **for every class in R** (global extras). In atl that adds
`==`/`!=` (`std::regular`) and `operator()` (`std::invocable`) to every
O(C). `std::convertible_to`, `constructible_from` and the range concepts add
only K or members that `mod_int` lacks.

Registry rows (`data/names/library-operations.txt`, versioned per dialect,
normative clause per row as in `adl.txt`; first version shown, unknown rows
fail closed):

| entity / family | role of C | ops(r) beyond K |
|---|---|---|
| `type_identity`, `__type_identity`-like completeness, `is_class`, `is_empty`, `is_aggregate`, `is_polymorphic`, `is_final`, `is_trivially_copyable`, `is_standard_layout`, `has_unique_object_representations`, `has_virtual_destructor`, `is_abstract`, `alignment_of` | test | none (completeness only; partly opaque already) |
| `is_(nothrow_\|trivially_)constructible`/`default_`/`copy_`/`move_`, `is_*assignable`, `is_*destructible`, `is_(nothrow_)convertible`, `is_(nothrow_)swappable(_with)`, `common_type`, `common_reference` (+ `basic_common_reference`: S4), concepts `destructible`, `constructible_from`, `default_initializable`, `move_constructible`, `copy_constructible`, `assignable_from`, `swappable(_with)`, `convertible_to`, `common_reference_with`, `common_with`, `movable`, `copyable`, `semiregular` | test | none (⊆ K; swap via A6) |
| `equality_comparable(_with)`, `regular`, `std::equal_to<>`/`ranges::equal_to` | test | all `operator==`/`operator!=` (member, friend, ADL; rewritten candidates) |
| `totally_ordered(_with)`, `std::less<>`/`ranges::less` and the other comparison functors | test | `==`, `!=`, `<`, `>`, `<=`, `>=`, `<=>` |
| `three_way_comparable(_with)`, `compare_three_way(_result)` | test | `<=>`, `==`, `!=`, `<`, `>`, `<=`, `>=` |
| `is_(nothrow_)invocable(_r)`, `invoke_result`, `invocable`, `regular_invocable`, `predicate`, `relation`, `equivalence_relation`, `strict_weak_order`, `std::invoke`, `std::function`, `bind`, `visit`, `apply` | callable (C invoked) / element (C an argument) | callable: all `operator()` and conversion functions (surrogate calls); argument: none |
| `tuple_size`, `tuple_element`, `variant_size`, `is_error_code_enum`, `is_error_condition_enum`, `is_placeholder`, `is_bind_expression`, `enable_borrowed_range`, `enable_view`, `disable_sized_range`, `numeric_limits` (primary) | test | none (a user specialization is S4 → fail closed) |
| `vector`, `deque`, `list`, `forward_list`, `array`, `span`, `initializer_list`, `optional`, `variant`, `any`, `pair`, `tuple`, `unique_ptr`, `shared_ptr`, `make_unique`/`make_shared`, `allocator`, `allocator_traits<allocator<C>>`, `reverse_iterator`/`move_iterator`/`basic_const_iterator`/`iterator_traits` over iterators of these, `ranges::in_out_result` etc., `std::move`/`forward`/`as_const`/`addressof`/`exchange`/`swap`/`declval` | element | none, **plus** the comparison ops of C when user code calls a comparison of the containing type (`vector==` → `==`; `vector<`/`<=>` → `<`, `<=>`; `optional`/`pair`/`tuple` comparisons likewise) and `==` for `std::erase`, `list::remove/unique`; `<` for `list::sort/merge` |
| `ranges::`/std `copy(_n,_backward,_if)`, `move(_backward)`, `fill(_n)`, `generate(_n)`, `swap_ranges`, `reverse`, `rotate`, `shuffle`, `iter_swap`, `uninitialized_*`, `destroy*`, `construct_at` | element | none (callables per callable row) |
| `find`, `count`, `equal`, `mismatch`, `search`, `remove`, `replace`, `unique`, `adjacent_find`, `is_permutation`, `contains` (no predicate) | element | `==`, `!=` |
| `sort`, `stable_sort`, `partial_sort`, `nth_element`, `lower_bound`, `upper_bound`, `equal_range`, `binary_search`, `merge`, `inplace_merge`, set operations, `includes`, heap operations, `min`, `max`, `minmax`, `clamp`, `*_element`, `is_sorted`, `lexicographical_compare`, `next/prev_permutation`, `set`/`map`/`multi*` keys (no comparator) | element | `<` (std::); `ranges::` default `ranges::less` → totally_ordered row |
| `lexicographical_compare_three_way` | element | `<=>` |
| `accumulate`, `reduce`, `transform_reduce`, `inner_product`, `partial_sum`, `inclusive/exclusive_scan`, `adjacent_difference` (no op) | element | `+`, `*`, `-` (and `=`) |
| `iota` | element | prefix `++` |
| `unordered_*` keys (default hasher/equality) | element | `==` (+ `hash<C>`: S4 → fail closed) |
| `istream_iterator<C>`, `ostream_iterator<C>`, `operator>>`/`operator<<` of std streams reached from std code, `print`/`format` | element | `>>` resp. `<<` (formatter: S4) |
| `valarray`, `complex<C>`, `gcd`/`lcm`, `std::abs` etc. on C, anything else | — | fail closed |

For atl: the roots of `mod_int` are element roots (`vector`, `span`,
`optional`, `ranges::copy`/`fill`/`reverse`, iterators), test roots
(`regular`, `constructible_from`, `convertible_to`, the traits), and the
global extras. O(`mod_int`) = K ∪ {`operator==`}. `mod_int` has no
conversion functions, `operator&`, comma or `swap`.

### 3.4 Closure classes

R's closure (bases, data members, member function signatures, member aliases)
is unchanged as a set, but a class D that is in R only through closure from C
gets O(D) = K ∪ (the operator kinds in O(C)). The kinds are propagated
because C's implicit and defaulted operations (copy, `==`, `<=>`) call D's.
User-written bodies of C's seeded operations reach D's other members through
the ordinary reference graph. For `static_modulus` (in R only via the alias
`mod_int::mod_ops`), O = K ∪ {`==`}. Its static functions `incr`, `decr`,
`inverse` and `sub` stop being seeds.

### 3.5 Parse-side tripwire

Every direct system-context reference into a member of C (today's
`systemReference` from instantiated library bodies) must target a member in
O(C) or a specification node. A miss means the registry is wrong *for the
parse's library*. Then O(C) = all, and the report prints `operation registry
miss: <library function> → <member>`. CI fails on any miss in the sweep. This
checks the registry against libstdc++ 13 (and any library the CI parses
with) on every run. It does not prove A20 for the judge.

### 3.6 Scope and failure mode

The narrowed seeds feed D3g (arm replacement) and D3i (body stubs) only.
Both replace code by `static_assert(false)`. If the judge's library
instantiates a released body anyway, compilation fails (A16/A19 style), and
the program does not misbehave. D3h's condition 1 and D3j's quarantine keep
using the full S1/S2 set. D3j has no tripwire. For D3h the gain would be
small and its removals change overload sets. `--no-assume=requirement-bounded-operations`
restores the full seeds and gives byte-identical output to the policy without
A20. The fallback ladder's second rung ("pruned without A16, A18, A19 and
D3j") already keeps every arm and body, so it needs no change. Its label gains
A20 for clarity.

## 4. Soundness (item 3)

The claim: under widened A6, A7, A11, A12 and A20, a body that the rule
releases is instantiated by the judge only if user code instantiates it, and
that case is already counted by the parse-side reference graph (the user code
is the same on the judge).

1. **Class completion instantiates member declarations.** Completing
   `mod_int<…>` instantiates every member *declaration*: signatures, member
   function template declarations, and (Clang and GCC, for `constexpr`/inline
   static members) static data member initializers. It does not instantiate
   bodies, default arguments or default member initializers. A specialization
   complete in the parse is the same specialization on the judge (same user
   arguments), so completion is not new. Declarations can evaluate constant
   expressions (array bounds, NTTP arguments, `explicit(bool)`, class-scope
   `static_assert`). Those evaluations already happened in the parse, and their
   specification nodes are seeds anyway. A class not complete in the parse fails
   closed (§3.2). New specializations computed by the library are S3,
   unchanged.
2. **Traits and concepts test, they do not evaluate.** `is_constructible`,
   `regular` and the rest form unevaluated expressions. These instantiate
   declarations, constraints (constexpr calls in constraints are evaluated),
   `noexcept` specifications (`is_nothrow_*`), default arguments of the
   selected call, and default member initializers (implicit constructor
   exception specifications). Specification seeds cover all of them. **Deduced
   return types** are the exception: testing a call to an `auto` function
   instantiates its body. A20 bounds *which* operations are tested, and every
   tested operation is in O(C), so its body is seeded anyway. GCC may
   instantiate a `constexpr` body named in an unevaluated operand more eagerly
   than Clang. That is again bounded by A20 to operations in O(C).
3. **Friend injection.** Hidden friends are seeded today only when
   operator-named or ADL-listed (A6). Under the rule, operator friends follow
   O(C) and ADL-listed friends stay in K. Whether a friend *definition* was
   instantiated has no observable effect (A11). A friend that the judge's
   library calls is an operator (bounded by A20) or an ADL-list name (K).
4. **Virtual functions.** A vtable odr-uses every virtual function, and
   whether unused virtual members of a template specialization are
   instantiated is unspecified. A polymorphic C (own or inherited virtuals)
   fails closed.
5. **Conversion operators** are in K. The library converts values through
   predicates, `common_reference`, conditional operators and `is_convertible`
   in any entity. Converting constructors are in K through "all constructors".
6. **Overloaded `operator&` and comma** are in K. Pre-C++11 idioms (`&*it`,
   `++i, ++j`) exist in older code and the cost is negligible.
7. **Class-scope `static_assert`**: evaluated at completion (point 1).
8. **Aggregate initialization**: `construct_at`/`allocator_traits::construct`
   use `::new T(args…)`, which since C++20 aggregate-initializes from a
   parenthesized list. That calls member constructors (K of the closure
   classes) and uses default member initializers (seeded).
9. **Structured bindings** are a language feature in user code (graph). The
   library's tuple protocol on C needs `tuple_size<C>`, a user S4
   specialization, so it fails closed.
10. **Checking Clang vs judge GCC, and judge-only trait uses.** The parse and
    the judge use different libraries (libstdc++ 13 vs GCC's own libstdc++,
    or 15/16), and they instantiate different internal traits (§1.2).
    **Per-trait seeding keyed on the traits the parse's library instantiates
    is not sound**: the judge's `vector` may call `is_nothrow_move_assignable`
    where the parse's called `__is_bitwise_relocatable`. The rule therefore
    keys only on user-side roots and the standard's specification of the root
    entity. The question "is it sound if the judge's library calls a different
    set of traits?" then becomes "do the judge's traits and internals stay
    inside the specification of the entity the user called?", and that is A20.
    As the request anticipated, it collapses to "special members (plus
    conversions, `&`, comma, ADL `swap`) plus the operations the standard
    requires of element types for that entity".
11. **Implicit language-generated roots** (initializer lists, range-`for`,
    structured bindings, coroutines through `coroutine_traits<R, Args…>`,
    comparison category types, `typeid`, exception objects) are recorded as
    roots where they pass C to a std entity. Coroutine traits fail closed. A
    class in R that no recorded root or closure explains fails closed, so a
    missed root form costs bytes, not soundness.
12. **Without A20** no narrowing beyond §2 is sound. A6 explicitly allows
    library code to call any operator function. The only assumption needed is
    A20. A7 and A11 are used unchanged. A12 is used only as in §2 for named
    members, and A20 subsumes it per entity.

## 5. Expected effect (item 4)

Every "system instantiation via" decision in the three programs names a
seed from `mod_int` (`unchecked`, `power`, `inverse`, `+=`, `-=`, `/=`,
unary `+`/`-`, `++`, `--`, friend `>>`) or `static_modulus` (`inverse`,
`sub`, `incr`, `decr`). None is in O(C). All of them are released if no
remaining seed reaches the same bodies. The remaining body seeds are the
default constructor, the `mod_int(I)` template (→ `reduce_mod`, `to_form`,
`mod`), the implicit special members and `operator==` (`value_ == rhs.value_`).
That assumption has to be confirmed by Stage 0.

| program | kept bodies via seeds | kept arms | unit bytes (breakdown (d), matched) | compacted body bytes | saving after stubs (estimate) |
|---|---|---|---|---|---|
| convolution-mod-1000000007 | 29 | 4 | 4039 | 1917 | ≈1.1 KB |
| exp-of-formal-power-series | 26 (4 unmatched) | 6 | 3069 + 4 overloads | 3626 | ≈2.9 KB |
| composition-of-formal-power-series | 25 (4 unmatched) | 7 | 2297 + 4 overloads | 3647 | ≈3.0 KB |

Method: decisions lines `body …: kept (system instantiation via …)`. Body text
was taken from atl `5f3ca87` with comments removed, whitespace collapsed and
punctuation spacing removed, minus the 29-byte stub, without identifier
shortening. The largest items are `power` (735 unit bytes), `extended_gcd` ×2,
`montgomery::add`, `mul_mod_binary`, and in exp/comp the `series_inverse`,
`series_polynomial` and `tonelli_shanks` overload bodies that `unchecked`
reaches through name-wide dependent lookup (the 1289-byte item). Caveats: an upper bound. Bodies
whose stub is not shorter are restored. Second-order gains (whole families
that become unreferenced once their caller is stubbed) are not counted.
Arms are not counted. The other ~10 number-theory programs use the same
`mod_int`, so the same seeds and similar bytes are expected.

## 6. Implementation plan, tests, risks (item 5)

**Stage 0: diagnostics only (no decision change).**
`DISTILL_D3G_TRACE=1` lists *all* R edges per class (deduplicated by system
owner, capped), not only the first. It drops the sticky kind and adds the
root list per class, O(C), and the seeds that A20 would release with their
held bodies. Run the CI atl sweep and confirm §5's bytes. Also run the
tripwire (§3.5) in report-only mode to see registry misses on libstdc++ 13.

**Stage 1: rule under A20 (element, test, callable roles).**

1. `data/names/library-operations.txt` plus an embedded registry with the
   same versioning and verification columns as `adl.txt`/portable traits.
   Rows as in §3.3, each with its normative clause.
2. Root collection in `ConstexprArms` (non-system contexts): the node kinds in
   §3.3, the nested-type walk to find C and its role, the CPO objects in
   `std::ranges`/`std::views`. `standardOwner` stops at non-inline nested
   namespaces today, so it needs a `ranges`-aware owner. Dependent std
   concept/trait references in user patterns become global extras.
3. `Analysis::operations(C)`: K plus registry ops, fail-closed conditions,
   closure propagation (§3.4).
4. Gate `memberSeed`'s body seed, `closeRecords`' `seed(t)` for member
   templates and the friend loop on O(C). Specification seeds are unchanged.
   Keep two seed sets: full (D3h, D3j) and narrowed (D3g, D3i). This needs
   two reachability fixpoints over the same graph.
5. Tripwire §3.5, report rows, the `A20 requirement-bounded-operations`
   report line, the `--no-assume` switch and the second-rung label.
6. design.md §1.3 (A20), §4.7 (*System use*: body seeds by O(C); D3i
   condition 1 wording), and switch table.

**Tests** (lit-style worker tests plus sweep):
- `vector<C>`, `span<C>`, `ranges::copy` with a never-instantiated `C::operator+`
  containing a dead arm: arm replaced, body stubbed.
- Same plus `std::accumulate(v.begin(), v.end(), C{})`: `operator+` kept.
- `std::sort(v)` without comparator: `operator<` kept. With a lambda comparator:
  `operator<` released and the lambda kept (closure: full).
- `ranges::reverse` with a hidden-friend `swap` containing a dead arm: kept (K).
- `istream_iterator<C>`: friend `>>` kept. Only `vector<C>`: released.
- Polymorphic C, C with `tuple_size<C>`, C passed to `valarray`, C named by a
  reserved std name in user code, C in R with no root: full seeding.
- `template<std::totally_ordered T>` user function instantiated with C:
  relational operators kept (global extras).
- Closure: `struct D { C c; bool operator==(const D&) const = default; }`
  with `ranges::find` on `vector<D>`: `C::operator==` kept, `C::operator+`
  released.
- Registry miss injected: fallback to full and the report row.
- `--no-assume=requirement-bounded-operations`: byte-identical to the
  current policy.
- Judge matrix on the atl sweep: compile every pruned output with GCC 13
  (cses) and the local GCC 15/16 libstdc++ (and Clang/libc++ where
  available). A failing build is an A20 counterexample.

**Risks.** (a) Registry breadth and maintenance. Unknown roots fail closed, so
the cost of a gap is bytes, not correctness. (b) Completeness of root
collection. The fail-closed "in R without a root" check catches a class with
*no* recorded root. It does not catch a class that has a recorded element root
and *also* a missed root with extra operations (for example a constraint on a
user template, handled by the global extras, or a std entity reached only
through an implicit language form not yet listed). That is the main
implementation risk. The tripwire catches it only when the parse's library
evaluates the missed operation. (c) A20 itself: detect-and-use in a judge
library (debug modes call the same comparator, so they are fine). A violation
gives a compile error on the judge, which the ladder cannot see because it
runs on the checking compiler. (d) Two fixpoints cost analysis time on large
TUs (measure in Stage 0).

## 7. Decisions needed from the user

1. **New assumption A20** (wording §3.1), switch name
   `requirement-bounded-operations`, reported on every enabled pruned artifact
   like A16/A19. Alternatively, drop the request: without A20 the gain is ≈0 (§2).
2. **Scope**: narrowed seeds for D3g and D3i only; D3h and D3j unchanged.
3. **Core set K** as listed (all constructors, destructor, `operator=`,
   conversions, `&`, comma, A6-listed ADL functions).
4. **First-version roles**: element, test and callable only. Iterator, range,
   allocator, traits-class, deleter and hasher roles fail closed.
5. **Global extras** for std concepts/traits named in user template patterns.
6. **Staging**: Stage 0 diagnostics and measurement before Stage 1.
7. Whether the §2 A12-only filter should also be applied (sound under existing
   assumptions, gain ≈0 here). Recommendation: no separate stage.

## 8. Request sent to Codex

Request file: the proposal above plus excerpts of `record`, `memberSeed`,
`closeRecords`, `systemReference`, `trace` (code) and design.md A6/A12 and
§4.7 *System use* S1–S4. Codex's answer is saved verbatim as
[`2026-12-05-trait-only-r-codex.md`](2026-12-05-trait-only-r-codex.md).

## 9. Addendum: Codex findings and revisions (2026-12-05)

Verdict (verbatim in the `-codex.md` file): **do not ship Stage 1 as written.**
Keep Stage 0. A much narrower opt-in experiment for the actual `mod_int`
shape is reasonable. Drop the claim of certification across arbitrary
conforming libraries. I accept the verdict. The answers below revise or
narrow the proposal. Where an answer conflicts with §3–§7, this section wins.

1. **Blocker: proxy result types (`Flag<Tag>` returned by `operator==`;
   BooleanTestable includes `!`).** Accepted. §3.4 propagated operator kinds
   only along bases, members and signatures. It did not consider the *result*
   of a seeded operation, which the library goes on to use (`!`, `&&`,
   `bool(…)`). **Revision:** every user class that is the return type (after
   references and cv are removed) of a member in O(C), or of a callable
   invoked by a root, gets **full seeding**. For `mod_int`, `==` returns
   `bool` and the constructors and `operator=` return `mod_int&`/nothing, so
   no change. A finer BooleanTestable model is deferred.
2. **Blocker: indirect dependent traits (`Check<std::is_invocable, C<int>>`
   through a template-template parameter).** Accepted. One known root must
   never discharge an unexplained exposure. **Revision:** (a) a std template
   used as a template-template argument anywhere in user code is a global
   extra with its registry row, and an unregistered one makes *every* class
   full-seeded. (b) A user concept, alias or class template whose pattern
   applies a template template parameter as a trait or concept
   (`Trait<Ts...>::value`, `Q<T>` with `Q` a parameter) is treated like an
   unregistered global root: full seeding for all classes in R. atl has no
   such pattern in the nt headers, so the gain is unaffected. A general
   provenance analysis through template-template substitution is out of
   scope.
3. **Major: registry gaps (INVOKE on member pointers needs `operator*` of
   the receiver; class-specific `operator new`/`delete`; synthesized
   `<=>` using subobject `==`/`<`).** Accepted, narrowed:
   - The callable role with a member-pointer callable, or any receiver
     argument, fails closed for the argument classes.
   - K gains class-specific `operator new`, `operator delete` and their
     array forms.
   - Closure propagation (§3.4): if any comparison operator is in O(C), *all*
     comparison operators (`==`, `!=`, `<`, `>`, `<=`, `>=`, `<=>`) of the
     closure classes are seeded. Full seeding of C propagates as full seeding
     to its closure classes. Propagating operator kinds only applies when C
     itself is narrowed.
4. **Major: A20 is an extra restriction, not a consequence of conformance.
   An optional probe `requires { +x; }` instantiates `operator+` if it has a
   deduced return type. "Entity E" is underspecified.** Accepted on wording.
   §3.1's sentence "a library cannot apply an operation …" was a plausibility
   argument, not a derivation. A20 is restated as an **opt-in restriction on
   the supported library implementations**, versioned with the registry.
   Two narrowings make it weaker and better aimed:
   - **K gains every member and ADL-associated friend with a deduced return
     type.** A probe of any other operation instantiates only declarations,
     constraints and `noexcept` specifications, which specification seeds
     already cover. A20 then needs to forbid only *evaluating* (odr-using)
     unrequired operations, not testing them. The residual gap is GCC
     instantiating a `constexpr` body named in an unevaluated operand.
     Stage 0 should probe it (GCC 13/15/16 on a fixture). If GCC does this,
     A20 keeps its "test" clause.
   - **Registry rows per member function or overload and role**, not per
     class template. Example: `vector<C>` construction, assignment and
     modifiers are one row (K), `operator==` is another row (`==`), and the
     `<`/`<=>` operators are a third. Projections and callback results follow
     findings 1 and 3.
5. **Major: validation must test library differences.** Accepted. §6's
   claim "a failing build is an A20 counterexample" is withdrawn. The judge
   matrix compiles the original and the pruned program on each target. It
   classifies a failure as a root, registry, graph, compiler or A20 failure.
   Paired adversarial fixtures are added: Boolean conversion vs overloaded
   `!` on a proxy result, an indirect trait through a template-template
   parameter, an INVOKE receiver, synthesized `<=>` over a subobject without
   `<=>`, class `operator new`, and a deduced-return `operator+` under an
   optional probe.
6. **Minor: the bytes are first-seed attribution, not a release measurement,
   and not an upper bound on total savings.** Accepted. §5's numbers are
   relabelled "attribution estimate". Stage 0 must recompute narrowed
   reachability, run the restore pass and compaction, and report the final
   marginal bytes per program. Only diagnostic output is capped. Provenance
   that feeds decisions is never truncated.

**Revised recommendation: narrow.**
- **Stage 0 (diagnostics, no decision change):** all R edges per class, the
  would-be O(C) with the revisions above, recomputed narrowed reachability
  and final marginal bytes on the atl sweep, and the GCC unevaluated-
  `constexpr` probe.
- **Stage 1 only if Stage 0 shows a useful gain, and only for the `mod_int`
  shape.** It is opt-in under A20, restated as above. Element rows: `vector`,
  `array`, `span`, `initializer_list`, `optional`, and `ranges::copy`/`fill`/
  `reverse`/`swap`. Test rows: the K-only traits and concepts, plus
  `regular`/`equality_comparable`. Every other root, role or pattern from
  findings 1–3 fails closed. Results returned by seeded operations get full
  seeding. Members with deduced return types and class allocation functions
  are in K.
- The broad registry in §3.3 and the cross-library certification claim are
  dropped for now.

## 10. Implementation and review record (2026-12-05)

User decision 2026-12-05: "Proceed with A20", on by default, opt-out
`--no-assume=requirement-bounded-operations`, scope as §3.6/§9. Implemented on
branch `a20-requirement-bounded` (design §1.3 A20, §4.7 *Requirement-bounded
seeds*, §4.9). Registry: `data/names/library-operations.txt` (version
`A20-1-n4861-n4950`, kinds container/iterator/algorithm/test, per-arity
argument roles, fail closed). Stage 0: every R edge is now logged per class
(`R-edge` trace lines, about 1,300 for convolution-mod-1000000007) and each
system edge's attribution is traced (`A20 edge … attribution=…`).

Differences from §3/§9 found while implementing:
- Per-edge attribution through the system use graph is incomplete (concept
  satisfaction and SFINAE-only instantiations such as `__declval<C>` and
  `__is_array_unknown_bounds<C>` have no predecessors). System edges are
  attributed at class level (a registered root of C or of a closure source);
  the graph decides only for classes without a root.
- Closure types do not propagate fullness to their captures (unnamed
  members); without this every `mod_int` captured by a lambda was full.
- An association made inside library code (libstdc++'s enum
  `__is_nonvolatile_trivially_copyable<C>::__value`) is bounded by the class's
  own O; otherwise every friend of `mod_int` stayed seeded.
- Global roots: dependent hand-offs in constraints or in code reachable from
  the narrowed seeds add their operations to every class; atl needed rows for
  `min`/`max`, `to_chars`/`from_chars`, `<bit>`, the range access CPOs and
  concepts, `invoke`, `numeric_limits`, `conjunction`/`disjunction` and the
  class transform traits.
- The main remaining limiter is outside A20: a converting constructor
  template (K) reaches its whole class through its self type (graph rule), so
  `mod_int(I)` keeps 13–17 bodies.

Codex review rounds (`codex-run review`, request = design excerpt, registry
and diff):
1. P1 `reverse_iterator<I>` gave the user iterator the element role; P2 a
   registered wrapper inside an unregistered one reset the role; P2 a global
   `::vector` in a system header matched the `std::vector` row. Fixed (iterator
   role, unknown stays unknown, `::` prefix), fixtures added.
2. P1 dependent calls ignored their arguments' roles; P1 a user allocator of
   `vector` was an element; P1 a comparison returning its own class escaped
   the proxy rule. Fixed (dependent calls walk arguments, dependent
   range/iterator arguments fail closed; container parameter role; results of
   comparisons and calls protected), fixtures added.
3. P1 dependent member calls (`values.assign(r.first, r.last)` in a dormant
   copy constructor of a class in R); P1 dependent template arguments in
   iterator/allocator positions; P1 `min(initializer_list, comp)` invokes the
   comparator. Fixed by failing closed (dependent member calls on anything but
   a registered wrapper without member templates; dependent types in
   non-element positions; `()` added to min/max), fixtures added.

**Stopped after round 3.** The round-3 fixes are sound but remove the whole
atl gain: atl's constraints and reachable templates contain dependent member
calls on objects of unknown type (`{ b.value() }` in `modular_integer`,
`static_modulus::mul`, `scalar_ntt::twiddles`) and dependent `ranges::size`,
`ranges::data`, `ranges::fill` and `range_value_t` uses, so a global root fails
closed and no class is narrowed. The underlying problem is the one §6 risk
(b) named: code the judge may instantiate anew (reachable dependent patterns
and constraints) can hand any class to any library entity, and only its
dependent spelling is visible. Bounding it needs either a provenance
analysis of which classes reach each dependent hand-off, or an assumption
that excludes judge-only instantiations of reachable patterns. Indicative
bytes (ARM64, `--judge cses --shorten-names`): before 51,742 / 55,026 /
72,266; after round 2 51,247 / 54,568 / 71,826 (8/5/4 bodies stubbed only
under A20, GCC 15 and Clang 22 build and match `.out`); after round 3
identical to before. `--no-assume=requirement-bounded-operations` is
byte-identical to origin/main.
