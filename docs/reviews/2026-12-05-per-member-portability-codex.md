**I would not approve the proposal as written.** The dependency-based approach is reasonable, but the supplied classifier has at least two gaps that undermine “records exactly the parameters the value depends on.” Narrowing enclosing-context checks makes those gaps consequential.

I have not compiled these examples or run cpp-distill. The C++ value differences below are standard-defined; acceptance by the proposed implementation is inferred from the supplied code. An omitted check that rejects these expressions or records the missing dependencies would change that assessment.

1. **High impact: enum arithmetic depends on an unrecorded underlying-type parameter.**

   ```cpp
   #include <chrono>
   #include <type_traits>

   template<bool B, class U>
   struct C {
       enum E : U { zero = 0 };

       static constexpr bool flag = B && (zero - 1 < 0);

       int run() {
           if constexpr (flag)
               return 1;
           else
               return 0;
       }
   };

   using Word = std::conditional_t<
       std::is_same_v<std::chrono::high_resolution_clock,
                      std::chrono::steady_clock>,
       long long,
       unsigned long long>;

   int main() {
       return C<true, Word>{}.run();
   }
   ```

   For `U = long long`, `zero - 1 < 0` is true. For `U = unsigned long long`, subtraction wraps and the comparison is false. Both cases are well-formed.

   The standard permits the clock alias to differ. In particular, libc++ commonly aliases `high_resolution_clock` to `steady_clock`, whereas libstdc++ aliases it to `system_clock`. This gives a realistic library-dependent switch.

   The recording gap is explicit in the excerpts:

   - `EnumConstantDecl` certification examines enumerator initializers, here only `0`.
   - `EnumType` certification checks whether the enum is user-declared.
   - Neither shown path certifies the enum’s fixed underlying-type spelling, `U`.

   Thus the recorded dependency can be just `B`, although the value also depends on `U` through integral promotions. N2 then checks `true` and skips `Word`. If N1 applies to `flag`, its inferred dependency set has the same defect. The instance-side check need not recover `U`: the instantiated arithmetic can contain ordinary builtin types after promotion.

   Including `B` is deliberate: it makes today’s nonempty-parameter trigger run the all-arguments provenance check, which rejects `Word`. This is therefore a counterexample to the proposed *refinement*, rather than merely an example where today’s empty-record handling might already fail.

   **Classification:** a real missing dependency under the supplied classifier. D3g is enough to demonstrate the problem. Whether this exact initializer also passes D3h’s separate name restriction is not established by the excerpts.

   **Required closure:** account for the fixed underlying-type spelling whenever enum semantics depend on it, including promotions. Conservatively falling back to full enclosing provenance for such enum uses would also close this refinement-specific gap. If the omitted operator classifier already does this, this finding becomes a regression-test requirement.

2. **High impact: template-template parameters used as template names are not recorded by the shown walker.**

   ```cpp
   #include <chrono>
   #include <type_traits>

   struct Token {};

   struct Yes {
       template<class>
       struct F {
           static constexpr bool value = true;
       };
   };

   struct No {
       template<class>
       struct F {
           static constexpr bool value = false;
       };
   };

   using Choice = std::conditional_t<
       std::is_same_v<std::chrono::high_resolution_clock,
                      std::chrono::steady_clock>,
       Yes, No>;

   template<template<class> class F, bool B>
   struct C {
       int run() {
           if constexpr (B && F<Token>::value)
               return 1;
           else
               return 0;
       }
   };

   int main() {
       return C<Choice::template F, true>{}.run();
   }
   ```

   Here the changing argument selects a different template definition, and therefore a different `value`.

   In the supplied `TemplateSpecializationType` path, the classifier obtains the template declaration and checks its arguments. It does **not** insert a `TemplateTemplateParmDecl` used as the template name into `parameters`. Consequently, checking the spelling `F<Token>` can record neither `F` nor any dependency from `Token`.

   The pattern’s deferred-member fallback does not itself fix that: it calls `sourceQualifier`, whose shown template-specialization traversal has the same omission. The condition can therefore record only `B`.

   The other gates do not obviously rescue it:

   - `C` is namespace-scoped, has no pack, and has no specializations.
   - `Yes::F<Token>` and `No::F<Token>` each instantiate their respective primary.
   - Neither member template has partial or explicit specializations.
   - Their `value` initializers are portable constants.
   - They have no bases.
   - N2 can skip `C`’s first argument, where the unstable selection is written.

   N1’s fallback for a template-parameter qualifier helps only if “full check” actually records or rejects the template-template parameter. The supplied full checker does not show that behavior.

   **Classification:** a real recording omission; the full admission path should be verified against the implementation’s instantiated `TemplateName` and site handling. Even without the library-switch construction, `C<Yes::F, true>` versus `C<No::F, true>` disproves the proposed dependency summary `{B}`.

   **Required closure:** record template-template parameters appearing as template names, including substituted template-name forms, or make those forms fail closed. Do not attribute them solely by the arguments inside `<…>`.

3. **Medium impact: proof-cache dependency replay needs a stronger implementation contract.**

   This is hardening, rather than another demonstrated counterexample to the written proposal.

   A cached proof’s dependency set cannot safely be computed as:

   ```text
   parameters_after − parameters_before
   ```

   A dependency might already have been present before the proof ran. Reusing that cached proof in a fresh dependency collection would then omit it.

   Collect each proof’s dependencies independently, including dependencies replayed by child proofs. Likewise, the new provenance memo must distinguish position sets, and reused proofs must preserve applicable deferred-resolution obligations and classification state.

   The planned tests should exercise overlapping dependencies and cache reuse, rather than only independent first-time proofs.

4. **N4’s guide-selection argument is sound in principle, subject to complete enumeration.**

   I do not see a separate counterexample to the stated narrow by-value rule. A genuinely deduced `T` from a parameter of type `T` or `const T` has the stated decay/top-level-cv behavior. Requiring every potentially applicable guide to agree at needed positions avoids predicting which constraints or overload ordering win.

   The implementation must enumerate declaration-level candidates, including unused guides; reusing `usedGuides` would not implement N4. Constructor templates, defaults across redeclarations, packs, ellipses, copy candidates and the inherited-guide policy must all participate in the conservative arity accounting.

   Those are hardening obligations already substantially recognized by the proposal. I would not count them as additional design holes.

The **“no assumption changes” claim needs qualification**. Keeping A16/A18’s wording unchanged is different from proving that the newly admitted cases preserve the same portability property. The two examples above challenge the latter claim directly.

Also, tripwires establish a property for the checking configuration. A judge-side tripwire failure is still a failed submission; it does not repair an incorrect cross-configuration portability certificate. “Soundness is carried by the tripwires” is therefore too strong unless soundness explicitly allows that failure under A16/A18.

I assume both original programs compile on both configurations, the relevant target-equal facts hold, and the compiler implementations conform for these constructs. I cannot verify the exact assumption contract because A16/A18’s full wording was not supplied. My answer would change with evidence that existing checks already reject or fully account for the enum and template-template cases, followed by regression tests demonstrating that the new positional checks retain those protections.