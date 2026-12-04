**I would not approve the witness rule as written.** Its central idea is sound, but the stated checks do not fully establish it. Form B has a particularly clear gap: the define/include pattern does not guarantee that the requested section executes.

I reviewed the supplied proposal and code, not the CI artifacts or installed headers. The counterexamples below are synthetic installed-header fixtures that test the proposed rule; **I have not established an actual misclassification of GCC’s `__cpp_lib_to_chars`.** Treat `H`, `K`, `C`, and `F` as headers inside the permitted library universe, not as additional user-supplied system headers.

### 1. High severity: form B permits an earlier entry to suppress the request

Let `K` be an ordinary guarded header that defines `_K_G` and does nothing else. Consider:

```cpp
// H
#if defined(_K_G)
# include <F>
#endif

#define __glibcxx_want_X
#include <F>
```

```cpp
// F
#ifndef _F_G
#define _F_G

#if defined(__glibcxx_want_X)
# define __cpp_lib_X 201611L
#endif

#endif
#undef __glibcxx_want_X
```

A fresh `#include <H>` defines `__cpp_lib_X` as `201611L`. But:

```cpp
#include <K>
#include <H>
// __cpp_lib_X is absent
```

The first inclusion of `F` sets its guard without a request. The later request inclusion skips the guarded body.

The stated form B checks admit this:

- The request site is reached unconditionally.
- Its define is immediately followed by the literal include.
- Every request define has that shape.
- `F` unconditionally undefines the request.
- The target has one literal writer, with only the exempted guard and request conditions.
- There are no condition-support macros needing completion and no target undef.

The existing all-path rule would retain `_K_G` from the earlier conditional inclusion; the witness removes precisely that protection.

Replacing the guard with `#pragma once` gives the same failure. The supplied parser ignores `#pragma once`, so it cannot currently establish that request processing remains possible.

**Repair:** Form B must prove that the requested section executes on the relevant request entry. For the actual `bits/version.h`, a conservative implementation could require a verified re-enterable structure, with no whole-file guard, `#pragma once`, or other mechanism suppressing that section.

There is a second protocol gap even for an unguarded file:

```cpp
// F
#if defined(_K_G)
# undef __glibcxx_want_X
#endif

#if defined(__glibcxx_want_X)
# define __cpp_lib_X 201611L
#endif

#undef __glibcxx_want_X
```

This still satisfies “F unconditionally undefines them,” but an earlier conditional undef consumes the request before the write. The textual protocol therefore needs **request lifetime and cleanup-order checks**, not just recognition of defines and a final unconditional undef.

### 2. High severity: an alias is not settled merely because its defining file completed

The settled-macro definition permits “integer/alias writes,” but constrains only their controlling conditions. An alias’s replacement dependencies also need proof.

For example:

```cpp
// D
#if defined(_K_G)
# define __glibcxx_X 0
#else
# define __glibcxx_X 1
#endif
```

```cpp
// C
#ifndef _C_G
#define _C_G
#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 __glibcxx_X
#endif
```

```cpp
// H
#include <D>
#include <C>

#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32
# define __cpp_lib_X 201611L
#else
# define __cpp_lib_X 202306L
#endif
```

A fresh `H` produces `201611L`; `K` followed by `H` produces `202306L`.

Under the written settledness definition, the IEEE candidate has one object-like alias writer, no undef, only its file guard as a condition, and a completed writer file before the test. Both target writes consequently appear to have settled conditions.

But macro aliases are expanded **when used**, not frozen when defined. Completing `C` does not settle `__glibcxx_X`.

**Repair:** Require recursive stability of replacement dependencies at the use point, including their definitions, undefs, conditions, and ordering. Initially restricting these new settled support macros to literal replacements would be simpler.

If “alias writes” was intended to incorporate that complete recursive proof, this counterexample is excluded—but the proposal should state it explicitly. The existing SCC result cannot simply be discarded without replacing its protection.

### 3. High severity under the literal definition: trusted does not mean true

A condition using only fixed inputs has a fixed truth value. That value can be false.

```cpp
// H
#if 0
# include <K>
# include <F>
#endif

#ifndef _K_G
# include <F>
#endif
```

```cpp
// F
#define __cpp_lib_X 201611L
```

The dead `H → F` edge has no untrusted identifiers. A fresh `H` nevertheless gets its observed value through the other edge. After `K`, neither inclusion executes and the macro is absent.

The dead inclusion of `K` ensures its guard writer is lexically reachable independently of the live `H → F` edge, preventing the existing external-guard exemption from removing that dependency.

This satisfies A1 if “a chain whose edges are all trusted” is implemented literally. It does **not** satisfy a stronger requirement that the chain is proved executable.

**Repair:** Distinguish fixed conditions from satisfied conditions. The same distinction applies to “completion”: a lexically preceding, fixed-false include does not complete anything.

If A1’s parenthetical “so F is entered in every configuration” is intended as a separate semantic obligation, this is an implementation-specification ambiguity rather than a counterexample to that stronger obligation.

### Include order exposes a further scope boundary

All three examples use identical header text and compiler inputs between the fresh capture and the failing include sequence. The user performs no reserved-name writes.

More generally, proving that a support macro has no undef or competing writer **inside H’s closure** does not establish that an earlier permitted header cannot change it. For example:

```cpp
// K
#include <C>
#undef SUPPORT
#define SUPPORT 0
```

If `H` subsequently includes guarded `C`, its original definition will not be restored. A root-local audit can miss the mutation in `K`.

That is not necessarily a new witness regression; it is a boundary of the existing fresh-header model too. It requires either:

- protection against relevant writes across the permitted header universe;
- sequence-sensitive reasoning; or
- an explicit A9 assumption covering this compositional behavior.

The supplied material does not include the complete A9 wording or include-transition implementation, so I cannot determine which guarantee already exists. “No new assumption” needs to be justified against that exact contract.

### What is sound

The **restricted form A argument is sound** for a fresh root inclusion if all of the following really hold:

- An executable path ensures the target writer is processed.
- Every relevant condition has the same value at every possible execution.
- Support-macro completion is established through executable preceding includes.
- Replacement dependencies are stable as well as controlling conditions.
- All possible target writes are covered, with no destructive undef or unsupported write.
- Guard exemptions are valid, and the final value follows deterministically from those writes.

Under those conditions, alternative paths can change timing without changing the result. Requiring every alternative path condition to be trusted is then unnecessary.

The proposed reverse-reachability exclusion is a useful, conservative defense against **partially processed support files**: if a prospective support file can include the current file, it might still be on the stack. Rejecting that case avoids treating its unfinished contents as completed. This needs correct file identity and alias handling, not merely an assumption that different search-relative keys identify different physical files.

For ordinary guarded literal writers, a skipped re-entry is harmless once the earlier processing is known to produce the same result. **Request-dependent writers require the additional argument missing from form B.**

### Queries, agreement, and resolver behavior

- **`__has_builtin`:** Keeping it untrusted is appropriate. Dropping a builtin-dependent alternative edge is sound only after proving that edge cannot affect the final result through timing, requests, or other writes.
- **`__has_include`:** Existing context-sensitive agreement can support a witness. Its actual truth value must still enable the chosen path, and its trust requirement must survive into merge-time revocation.
- **Cross-build agreement:** CSES and Timus agreeing on fresh `<chrono>` snapshots is useful evidence, but does not repair a faulty independence proof. Both can agree while the same earlier-header sequence breaks both.
- **Sticky unknown:** This protects against uncertainty that was recorded. It cannot protect against a dependent pair incorrectly promoted to a known value.
- **Union rules:** In these fixtures, `K` can correctly report the target absent, while `H` incorrectly promises a definition. A normal include transition must allow a later header to introduce a previously absent macro; there need be no conflict or sticky unknown to stop the false inference.

For the reported GCC 13 case, the motivation is credible: IEEE literals determined by stable compiler inputs in a completed `c++config.h` should not inherit irrelevant conditions from every alternative route into that file. I would consider that narrow change separately from form B. I cannot confirm the reported paths or writer inventory from the supplied evidence alone.

### The wrapper whitespace fix

**Yes, the narrowly scoped whitespace fix is safe relative to the existing guard proof.** `#define G 1` and `#define G<TAB>1` have the same preprocessing tokens.

Require an exact macro-name match and either an empty replacement or the single token `1`, preserving all existing writer, undef, override, and guard-role checks. Do not broaden acceptance to additional replacement tokens or function-like definitions. This fix can be reviewed independently of witness semantics.

My answer would change with a revised specification that closes the executable-path, alias-stability, and request-lifetime gaps, plus explicit confirmation of the include-order guarantee supplied by A9. Until then, the general witness rule is insufficiently constrained, even though its GCC 13 motivation may support a sound narrower implementation.