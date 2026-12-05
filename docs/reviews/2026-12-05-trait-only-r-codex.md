<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Codex review: operation-bounded system-use seeds (2026-12-05)

Verbatim answer of `codex-run ask` to the proposal [`2026-12-05-trait-only-r.md`](2026-12-05-trait-only-r.md) plus code and design excerpts. The proposal's §9 answers each finding.

---

**Do not ship Stage 1 as written.** The operation registry and closure rule have holes even under A20. I would keep Stage 0 and consider a much narrower, opt-in experiment; I would drop the claim of certification across arbitrary conforming libraries.

I assume the excerpts accurately describe the reference graph and that the original program compiles on each target. I have not independently verified the reported measurements or compiler behavior.

1. **Blocker — comparison-result proxies defeat closure propagation.**

   This is a concrete counterexample to “propagate the same operator kinds”:

   ```cpp
   #include <algorithm>

   template<class Tag> struct Flag {
       bool value;
       operator bool() const { return value; }
       bool operator!() const { return !value; }
   };

   template<class Tag> struct C {
       int value;
       Flag<Tag> operator==(const C& rhs) const {
           return {value == rhs.value};
       }
   };

   int main() {
       C<void> a[] = {{1}};
       return std::find(a, a + 1, a[0]) == a + 1;
   }
   ```

   A library can implement the comparison through a predicate returning `bool(*it == value)`—as libstdc++ implementations do—or loop while `!(*it == value)`. Both behaviors work for this well-behaved BooleanTestable result.

   In the first implementation, `Flag<void>::operator!` need not be instantiated. Your closure rule gives `Flag` K plus equality operators, so D3i can stub `operator!`. The second implementation then fails to compile. This is **not merely optional arithmetic detection forbidden by A20**: BooleanTestable includes negation.

   **Fix:** compute operations on expression-result types, including BooleanTestable operations. Initially, fully seed user-defined comparison/predicate result types.

2. **Blocker — the global-extras rule does not cover indirect dependent traits.**

   ```cpp
   #include <type_traits>
   #include <vector>

   template<template<class...> class Trait, class... Ts>
   concept Check = Trait<Ts...>::value;

   template<class> struct C {
       constexpr bool operator()() const { return true; }
   };

   static_assert(Check<std::is_invocable, C<int>>);
   std::vector<C<int>> v;
   ```

   The dependent pattern names `Trait`, not a standard trait. The concrete concept reference names user concept `Check`. Passing `std::is_invocable` as a template-template argument is not one of the proposed concrete roots carrying `C<int>`. Meanwhile, the vector root prevents the “no root” fallback.

   Internal trait AST references might rescue this particular example, depending on compiler and library; that does not make the proposed root collection complete. This is a concrete missing-root form, not a demonstrated failure on your current toolchain.

   **Fix:** track template-template argument substitution through user constraints and aliases, or conservatively fall back when such provenance is unresolved. One known root must never discharge an unexplained exposure.

3. **Major — several other registry entries do not describe all required operations.**

   Examples:

   - `std::is_invocable_v<decltype(&X::f), Handle<X>>` can require `Handle<X>::operator*` through INVOKE’s member-pointer rules. “Argument: none” is incorrect.
   - `std::make_unique<C>()` can call class-specific `C::operator new`; destruction through `unique_ptr<C>` can call `C::operator delete`. These are outside K.
   - An explicitly typed defaulted `D::operator<=>`, such as one returning `std::strong_ordering`, can use a subobject’s `operator==` and `operator<` when that subobject lacks `<=>`. Propagating only `<=>` is insufficient.

   The parse-side tripwire may catch these and force full seeding. That limits immediate damage but does not validate the registry for another library.

   **Fix:** model INVOKE, allocation/deallocation, and synthesized comparisons explicitly—or exclude these cases initially. Full-seeding fallback should also propagate conservatively through closure; forwarding only operator kinds can lose inherited named-member operations.

4. **Major — A20 is an additional implementation restriction, not a consequence of conformance.**

   For example, a library could perform a harmless optional probe:

   ```cpp
   if constexpr (requires(T x) { +x; }) {
       // No change to the algorithm's result.
   }
   ```

   If `operator+` has a deduced return type, the probe can instantiate its body and helpers. That defeats pruning under ordinary conformance, while expressly violating A20. Thus “a library cannot apply an unrequired operation” is not a sufficient justification.

   I cannot substantiate a current libstdc++ element-type counterexample of this optional-probing kind from the supplied evidence. That uncertainty supports testing, not certification.

   A20 also leaves “entity E” underspecified: `vector<C>` alone does not distinguish construction from comparison, and overloads, projections, callback results and nested wrappers matter.

   **Fix:** define A20 against a versioned, explicit operation contract for each supported overload and role. Include transitive probes and result types. Describe it as an opt-in restriction on supported library implementations. It is not minimal: K intentionally over-retains, while the blanket prohibition on other probes is stronger than necessary.

5. **Major — validation must test library differences, not merely observed calls.**

   A tripwire sees only operations exposed by the parse. The proxy example can pass that check and fail elsewhere. A judge compilation error is still a correctness failure; the checking-compiler fallback does not repair it.

   **Fix:** add paired library-behavior fixtures, especially direct Boolean conversion versus overloaded negation, indirect trait roots, INVOKE receivers and synthesized comparisons. Compile both original and pruned programs on each matrix target. Classify failures separately as root, registry, graph, compiler or A20 failures; “a failing build is an A20 counterexample” is incorrect.

6. **Minor — the savings estimate is not yet a release measurement.**

   First-seed attribution does not establish that removing that seed releases the body. Multiple roots, specification edges and template-level unions can retain it. Excluding secondary removals also means the estimate is not an upper bound on total savings.

   **Fix:** Stage 0 should recompute narrowed reachability and report final marginal bytes after restoration and compaction. Cap diagnostic output only, never provenance used for decisions.

My recommendation would change after complete exposure accounting, fixes for operation-result closure, adversarial tests, and useful measured savings. A restricted experiment for the actual `mod_int` shape remains reasonable. The broad registry and cross-library soundness claim should be dropped in their current form.