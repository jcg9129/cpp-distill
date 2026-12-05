<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Proposal: typedef resolution and type identity in the D3g/D3h classifier

Date: 2026-12-05. Design proposal (user-approved request of 2026-12-05);
implementation follows only if the independent check (§7) finds no hole
that cannot be closed by failing closed.
Base: cpp-distill main `ce598e6` (#160). atl-cpp `5f3ca87` (read-only),
judge `cses` (GCC 13.3, `-std=c++23`, x86_64).
Evidence: `~/.persist/handoff/problems-5f3ca87/*.decisions.txt` (CI, x86_64,
target-equal) and local ARM64 runs (not target-equal with cses).
Read: [design](../design.md) §1.3 (A1, A4, A16, A18), §4.7 (D3g portable
conditions, argument rule, opaque standard traits, target-equal facts; D3h).

Labels: **code** = `src/clang/constexpr_arms.cpp` at `ce598e6`;
**measured** = run in this VM (ARM64, GCC 15.2, Clang 22.1.8).

## 1. Problem

`atl::io::reader::read_one<T>` (`io/reader.hpp:398`, about 0.6 KB in every
atl program) dispatches with an `if constexpr` chain:

```cpp
if constexpr (atl::unsigned_integral<T>) return read_uint<T>();
else if constexpr (atl::signed_integral<T>) return read_int<T>();
else if constexpr (std::is_same_v<T, bool>) return read_uint<uint32>() != 0;
else if constexpr (std::is_same_v<T, char>) { ... }
else if constexpr (std::is_same_v<T, std::string>) return read_token();
else if constexpr (atl::modular_integer<T>) return read_modular<T>();
else if constexpr (detail::charconv_floating<T>) return read_float<T>();
else static_assert(sizeof(T) == 0, "...");
```

Every arm is kept. Reasons in the CI report (cses, target-equal), e.g. for
`convolution-mod` (`T` = `std::size_t` and `atl::mod_int32<998244353>`):

| Line | Condition | Reason | Cause |
|---|---|---|---|
| 403 | `atl::signed_integral<T>` | `library trait is_signed_integral_v` | (d) |
| 405 | `std::is_same_v<T, bool>` | `library typedef uint32_t` | `T`'s provenance: `mod_int32<M>` is `mod_int<static_modulus<std::uint32_t, M>>` (via `atl::uint32`) |
| 406 | `std::is_same_v<T, char>` | `extended or character type` | the operand `char` |
| 411 | `std::is_same_v<T, std::string>` | `library typedef string` | the operand `std::string` |
| 414 (else) | `atl::modular_integer<T>` | `library trait regular` | `std::regular` (item e, stays) |

Locally (ARM64 parse against the x86_64 cses facts: `__CHAR_UNSIGNED__`
differs, so not target-equal) line 405 reads `builtin integer identity`
instead (measured). In `dynamic-tree-vertex-add-path-sum` (`T` ∈ {`uint32`,
`int`, `long long`}) the whole else-chain after line 403 is dead but kept
because of 403 alone.

`io/writer.hpp` has no identity dispatch of this kind: its only `if
constexpr` reached in these programs is `put_uint`'s `sizeof(U) >
sizeof(uint64)` (`writer.hpp:565`), kept for `sizeof` (strict),
`library typedef type` (`U` from `std::make_unsigned_t`) or `call`. Out of
scope here (it needs `make_unsigned` provenance, not identity).

## 2. Rules

### (a) Exact-width and standard integer typedefs

Today (code, `type()`, `TypedefType`): with target-equal facts the
non-user typedefs named `size_t`, `ptrdiff_t`, `intmax_t`, `int64_t`,
`uint64_t`, `int32_t` are their underlying builtin integer; any other
library typedef taints (`library typedef <name>`). The target-equal set
compares `__{SIZE,PTRDIFF,INTMAX,INT64,UINT64,INT32,…}_TYPE__` but not
`__INT8_TYPE__`, `__UINT8_TYPE__`, `__INT16_TYPE__`, `__UINT16_TYPE__`,
`__UINT32_TYPE__`.

Proposed:

1. Add those five macros to the compared target-equal facts (all nine
   shipped profile snapshots record them; Clang predefines them).
2. A library typedef is resolved to a builtin integer only when **all** hold:
   target-equal facts; its name is one of `int8_t`, `uint8_t`, `int16_t`,
   `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `size_t`,
   `ptrdiff_t`, `intmax_t`; it is declared at global scope or in namespace
   `std` (looking through inline namespaces and linkage specifications; a
   `std::` using-declaration is followed as today); and its canonical type is
   *the builtin integer type that the parse's own predefine*
   (`__UINT32_TYPE__` for `uint32_t`, `__SIZE_TYPE__` for `size_t`, …)
   *spells*, parsed from Clang's predefines buffer with the same specifier
   normalization as the target-equal comparison. The resolved builtin is then
   subject to the existing integer rules (`integer width`, identity under
   target-equal). The existing six names get the new context and
   predefine-match checks too (a tightening).
3. Everything else stays tainted: `uint_fast32_t`, `uint_least*`,
   `uintmax_t`, `intptr_t`, iterator `difference_type`, `std::make_*_t`, any
   typedef in another namespace (`__gnu_cxx`, user-like library namespaces).

### (b) Identity operands

Today the `identity` registry rows (`is_same`, `is_same_v`, `same_as`) check
their arguments like any other position: plain `char` taints (`extended or
character type`), builtin integers need target-equal (`builtin integer
identity`).

Proposed: an *identity mode*, set exactly for the type arguments of an
`identity` row (spelled or canonical), and kept while descending through
cv-qualifiers, references, pointers, arrays (the bound is an expression
and is checked by `expr`, outside the mode), function types, user typedefs
and the arguments of **user class template** specializations. It is
cleared on entering any expression, any other registry row (category,
transform, base, container, element), any **alias template** (user or
library), member-type lookups and proofs other than user typedefs; the
proof caches (`Proof`, `ctadSite`, `provenanceAt` keys) include it. In
identity mode two more types are stable:

- plain `char` (`Char_S`/`Char_U`), and
- `std::string` (item c).

Nothing else changes: other builtin integers still need target-equal for
identity, `wchar_t` stays `extended or character type`, `signed char` /
`unsigned char` still need target-equal, `char8_t`/`char16_t`/`char32_t`
remain stable as today. Each parameter recording notes whether it happened
in identity mode (`identityOnly`, analogous to `categoryOnly`); the written
sites of an instance are checked in identity mode only when every recording
of every parameter of the condition (pattern and all valued instances) was
in identity mode. A mix of category and identity recordings uses the full
rule (neither relaxation).

"Both operands builtin or resolved typedefs" needs nothing beyond (a) and
plain `char`: the compiler evaluates the condition; the classifier only
certifies that the judge's evaluation agrees.

### (c) `std::string` as an identity operand

In identity mode only, a type is stable when it is

- the library typedef `string` declared in namespace `std` (through inline
  namespaces) whose canonical type is
  `basic_string<char, char_traits<char>, allocator<char>>` with all three
  templates declared in namespace `std` (through inline namespaces such as
  `__cxx11` or `__1`), or
- that canonical record type itself (instance-level canonical arguments).

Spelling `std::basic_string<…>` directly, `std::pmr::string`, `wstring`,
`u8string`, `string_view`, `std::string::value_type` and every library
template-id stay tainted, and so does `std::string` outside identity mode
(`sizeof`, category traits, members, any non-identity trait).

### (d) `atl::traits::is_signed_integral_v`

It is a bug in the reason, not a soundness bug. `atl::signed_integral<T>` is
`concept signed_integral = traits::is_signed_integral_v<T>;`. A user concept
is certified on its constraint *pattern*, where a variable template-id with a
dependent argument is an `UnresolvedLookupExpr`. The classifier's
`UnresolvedLookupExpr` branch only knows registry rows and reports any other
declaration as `library trait <name>`, even a user variable template
(code, `expr()`). The same happens for a user variable template written
directly in a dependent condition (`if constexpr (small_v<T>)`): its pattern
taints before the instances are looked at.

Proposed fix: in that branch, a single **user** `VarTemplateDecl` with
explicit arguments is certified like a user concept: written arguments,
defaults, and a proof (new kind) that the variable template has no partial
or explicit specialization anywhere in the TU, its pattern is `constexpr`
with a `bool`/integer type certified like a user variable today, and its
pattern initializer is portable, with member deferral off. Its own
parameters are recorded, so the sites fall back to the full rule as for user
concepts. Valued instances of a direct use are still checked on the
specialization (existing `DeclRefExpr` path).

Effect on atl: none. `is_signed_integral_v<T>` is
`is_signed_integral<T>::value`, where `value` is inherited from
`std::bool_constant<is_one_of_v<…, int128> || …>`: a dependent member of a
library base, which stays tainted (`dependent member access`). Making it
portable would need library-base member values and `__int128` identity, a
separate proposal. The reason becomes accurate.

### (e) Library concepts

`std::regular` (and every concept not in the registry) stays tainted. It
tests default construction, copy, move and `==` of the argument, i.e.
members of a user type through library-defined requirements; the opaque-trait
exemption from R (§4.7) does not cover it, and there is no clear argument
that its value is library-independent for every user type.

## 3. Soundness

The question for every rule is whether the judge's compiler evaluates the
condition to the same value as the parse for every specialization the parse
formed. A violation still only fails to compile (the tripwire), never
changes behaviour, so the rules serve A16/A18's premise; they don't weaken
the tripwire.

**(a) typedefs.** Three equalities, each established:

1. *Parse typedef = parse macro*: checked per typedef against Clang's own
   predefines (canonical type comparison).
2. *Parse macro = judge macro*: the target-equal comparison, now including
   the five new names, against the profile snapshot (A4); command `-D`/`-U`
   of any compared name, or a fact with command-operation provenance,
   disables target-equal (existing code). The snapshot is taken with the
   profile's own flags, so an `-m32`-style flag in a profile changes the
   judge facts and either matches the parse or disables target-equal; no
   shipped profile has one. GCC 13–16 vs Clang 22 spell these types
   differently (`short unsigned int` vs `unsigned short`); the comparison
   normalizes specifiers and keeps `char` distinct (existing).
3. *Judge macro = judge `<cstdint>`/`<cstddef>` typedef*: GCC defines
   `__INT8_TYPE__` … `__UINT64_TYPE__`, `__SIZE_TYPE__`, `__PTRDIFF_TYPE__`,
   `__INTMAX_TYPE__` as the underlying types of those typedefs for the target
   (GCC manual, *Common Predefined Macros*; GCC's own `stdint-gcc.h` and
   `stddef.h` use them directly, and its testsuite checks agreement with the
   system `<stdint.h>`, `gcc.dg/c99-stdint-6.c`). This is the same basis the
   existing `int64_t`/`int32_t`/`size_t` rule already relies on; it is an
   ABI fact (a mismatch would change C++ mangling between GCC and the C
   library's own users). Measured locally: GCC 15.2 and Clang 22.1.8 on
   aarch64-linux-gnu, `-std=c++17/23`, with and without `-funsigned-char`
   and `_GLIBCXX_USE_CXX11_ABI=0`, `std::intN_t`/`uintN_t`, `size_t`,
   `ptrdiff_t`, `intmax_t` equal their macros.

   Not verified locally: x86_64 (cses, atcoder, …) and MinGW (codeforces:
   `int64_t` = `long long`, LLP64). The rule never assumes a particular
   type, only the equality with the compared macro.

**(b) plain `char`.** `char`, `signed char` and `unsigned char` are three
distinct types on every implementation ([basic.fundamental]/1), whatever
`char`'s signedness, `-funsigned-char`, target or dialect. A written `char`
is `char` everywhere. Identity mode admits only identity; signedness
(`is_signed_v<char>`, `signed_integral<char>`), width, arithmetic and
`sizeof` stay under today's rules because every one of them is checked
outside identity mode (category rows and expressions clear it; arithmetic and
`sizeof` are checked before the identity case). Alias templates clear it
because an alias body may use its parameter in an expression
(`template<class U> using A = S<(U(-1) < 0)>;` would otherwise let `A<char>`
through): alias arguments are checked in the full mode.

Provenance (A16's argument rule) is unchanged: a site that wrote `char`
certifies `char`; a deduced `char` must come from a written source (a
declared `char` variable) as today; library-computed character types
(`std::string::value_type`, `std::char_traits<char>::char_type`) stay
tainted as library typedefs.

`wchar_t` is out (fail closed; no use case). `char8_t` is unchanged
(stable; it exists only in the profiles' C++20/23 dialects, which the parse
uses). Expressions whose type depends on the dialect (`u8'a'` is `char`
before C++20 and `char8_t` after) are not admitted as provenance
(`decltype` and literals as deduction sources already taint).

**(c) `std::string`.** [string.syn] declares `using string =
basic_string<char>;` and [basic.string] gives `basic_string`'s defaults
`char_traits<charT>` and `allocator<charT>`. So on every conforming library
`std::string` names the specialization `basic_string<char, char_traits<char>,
allocator<char>>` of the class template `std::basic_string`, whatever inline
namespace holds it. The libstdc++ dual ABI (`_GLIBCXX_USE_CXX11_ABI`) only
selects which class template that is (`std::__cxx11::basic_string` or
`std::basic_string`), consistently in one TU; the parse and the judge may
disagree, but no identity test between `std::string` and another type the
classifier admits can observe it:

- `std::string` vs `std::string`: true on both;
- vs a user class, enum, closure, user template specialization, builtin,
  `char`, pointer, reference, array or function type: false on both (a class
  template specialization of a library class template is none of these);
- vs a registered container specialization: not admissible (containers are
  opaque outside the `element` rows);
- spellings that would name the other ABI's class or another
  specialization (`std::__cxx11::basic_string<char>`, a custom allocator)
  are library template-ids and taint.

Only identity is compared. Layout, `sizeof`, traits (`is_trivially_*`,
`is_nothrow_*`), members and the class's ADL properties never become
portable. The R rules are unchanged: `is_same` is an opaque trait, and
`std::string` is not a user type.

**(d)** The fix makes a class of patterns portable that are certified
exactly like user concepts (pattern initializer plus written arguments, own
parameters forcing the full site rule), plus the specialization exclusion
that concepts don't need. Direct uses in function conditions are additionally
checked per valued instance on the actual specialization.

**Interaction with D3h.** D3h uses the same classifier for requires-clause
conjuncts (`!std::is_same_v<T, std::string>` etc.); the site check there
uses the same `identityOnly` rule. Nothing else in D3h changes.

**Assumptions.** None change. (a) uses the existing target-equal mechanism
and A4, and makes explicit an implementation fact the existing `int64_t`
rule already used (equality 3 above); a violation of it would be a judge
compile error at a tripwire, inside A16/A18 as worded. (b) and (c) use only
the standard. (d) is a classifier fix.

## 4. Tests (planned)

`discarded_arms`: positive — reader-like dispatch on `std::uint32_t` (target
equal), `char`, `std::string`, user variable template in a dependent
condition and in a concept; `std::same_as<T, char>`. Negative —
`std::uint32_t` / `std::uint8_t` identity without target-equal facts;
`uint_fast32_t` with them; `wchar_t` identity; `is_signed_v<char>` and
`signed_integral<char>`; `char` through an alias template whose body uses
it arithmetically; `std::string` through `sizeof`, `is_trivially_copyable_v`,
`std::string::value_type`, `std::basic_string<char>` spelled, `std::wstring`;
`decltype(u8'a')`; `std::regular`; a variable template with a partial or
explicit specialization. `constrained_out`: a constructor constrained on
`!std::is_same_v<T, std::string>` / `char` removed, and a `wchar_t` one kept.

## 5. Indicative effect

See the addendum (§8), *Measurements*.

## 6. Implementation sketch

`src/core/prune/extract.cpp`: five more compared names.
`src/clang/constexpr_arms.cpp`: `Analysis` parses the predefined
`__*_TYPE__` spellings into builtin types; `Portable` gains `identity` and
`identityOnly`, set by `trait`/`traitSpelling`/the `sourceLoc` registry
branch and cleared at the places listed in (b); the typedef branch applies
(a) and the `string` rule; the builtin and record branches admit `char` and
`std::string` in identity mode; the `UnresolvedLookupExpr` branch handles
user variable templates; the arm and D3h site checks pass `identityOnly`.
No protocol or model change.

## 7. Independent check

Codex (`codex-run ask`), verbatim in
[`2026-12-05-typedef-identity-codex.md`](2026-12-05-typedef-identity-codex.md);
dispositions in §8.

## 8. Addendum (after the Codex check and the implementation)

**Codex finding 1 (high): associated constraints inside a constraint.**
In a user concept's constraint expression, naming `flag<T>` (a variable
template with a requires-clause) or `G<T>` (a constrained class template)
can fail substitution, which makes the concept *false* rather than the
program ill-formed; the template's own constraints (`char(-1) < 0`) then
decide the value, and neither rule (d) nor the existing class-template path
checked them. The second variant predates this proposal. Closed by failing
closed: the classifier tracks a *constraint context* (a user concept's
constraint expression, a D3h conjunct; part of every proof and site cache
key) and, inside it, any user class, alias or variable template with
associated constraints taints (`constrained template in a constraint`);
rule (d) additionally rejects every constrained variable template. Outside
constraint contexts a failing constraint is a hard error in the parse
itself, so no value can depend on it there. Both Codex programs (and an alias
variant) are `discarded_arms` fixtures; a D3h conjunct over a constrained
class template is a `constrained_out` fixture.

**Codex remark on (a).** Codex found no counterexample to (a)–(c), and notes
that (a) relies on the judge's typedef–macro agreement, which equal snapshots
do not prove: an implementation fact of the kind the existing `int64_t` /
`int32_t` / `size_t` rule already relied on, now for five more names. No
§1.3 assumption is added or changed; design §4.7 *Target-equal facts* now
states this fact explicitly. **Flag for the user:** if you prefer it in §1.3
(for example as a sentence under A4), that is a wording change, not a new
dependency.

**Implementation deviations from §2.** None in substance. `std::string`'s
qualifier (`std::string::value_type`) is a member lookup and is checked
outside identity mode, so it reports `library typedef string`.

**Tests.** `discarded_arms` 420 cases (+42: reader-like dispatch on
`uint32_t`/`char`/`std::string`, deduced `char`, `same_as`, `uint8_t`/`uint16_t`
under and without target-equal facts, typedefs of other namespaces or not
matching the predefine (real `-isystem` header), `wchar_t`, `signed_integral<char>`,
mixed category/identity, `char` through alias templates and member typedefs,
`decltype(u8'a')`, `char8_t` vs `char`, `std::string` through `sizeof`,
`is_class_v`, `value_type`, spelled `basic_string`, `wstring`, `remove_cvref_t`,
`std::regular`, user variable templates (direct, in a concept, partial and
explicit specializations, over a library base member) and the three
constrained-template counterexamples); `constrained_out` 212 (+6). All 13
listed suites pass locally (ARM64, Clang 22.1.8 build, LLVM 23.1.5 SDK).

**Measurements** (ARM64 VM, atl `5f3ca87`, `--shorten-names`, `short` bytes;
before = main `ce598e6`):

| Example | `--judge cses` before → after | local target-equal profile before → after |
|---|---:|---:|
| `convolution-mod` | 44,139 → 44,139 | 44,139 → 43,963 (−176) |
| `dynamic-tree-vertex-add-path-sum` | 48,610 → 48,610 | 48,775 → 48,775 |

The cses parse here is not target-equal (ARM64 vs x86_64:
`__CHAR_UNSIGNED__`), so (a) cannot apply and `T = mod_int32<…>` stays
tainted through `uint32_t`; the reasons at `reader.hpp:405/406/411` change
from `library typedef uint32_t` / `extended or character type` / `library
typedef string` to `builtin integer identity`, i.e. only the argument's
provenance remains. The local profile is an aarch64 GCC 15.2 snapshot made
with `ci/profiles/snapshot.py` in the scratchpad (not shipped), which is
target-equal with the parse: there `reader.hpp:405`, `:406` and `:411` are
replaced (163 arm bytes, 184 tripwire bytes) and `io::read` becomes a stub
(net −176 bytes). `writer.hpp:565` is unchanged (`sizeof`/`call`/`library
typedef type`). `dynamic-tree-*` is blocked by `atl::signed_integral` (d).
All eight outputs build with GCC 15.2 and Clang 22.1.8 and reproduce `.out`.
Not verifiable locally: the x86_64 cses result (expected like the local
target-equal one), MinGW (codeforces) typedef identities.

**Codex diff review, round 1 (on `afc2439`).** An explicitly specialized
member variable template (`template<> template<class U> … A<X>::flag`) was
certified through the primary's initializer, because the loop followed
`getInstantiatedFromMemberTemplate()` before checking for member
specializations. Fixed in `bfd8c31`: every level is checked (member
specialization on every redeclaration, partial and explicit specializations,
constraints, member-specialized enclosing classes, specialization selection)
before its link is followed. Codex's program is a fixture (arm kept).

**Codex diff review, round 2 (on `bfd8c31`).** The typedef shortcut trusted
any global or `std` alias *named* `uint32_t`, including one from a vendor
`-isystem` header defined per compiler (`#ifdef __clang__`). Fixed by
standard-library declaration provenance: every redeclaration must lie beneath
the compiler's own system include directories (new model field
`compilerSystemDirectories`, protocol 22: probe directories not named by any
command `-I`/`-isystem`, plus the Clang resource directory standing in for
GCC's internal one), reached only through such files from an `#include <H>`
in the TU with H on the standard-header list. It gates (a), the `std::string`
rule (typedef and the `basic_string`/`char_traits`/`allocator` templates) and
the pre-existing category relaxation for `intN_t`. Codex's vendor program and
two variants are fixtures (arms kept); all 13 suites pass (`discarded_arms`
425).

**Codex diff review, round 3 (on `ec1db66`).** Provenance by directory
prefix let `/usr/include/vendor/cstdint` (found through `-isystem
/usr/include/vendor`) pass as a file beneath the trusted `/usr/include`.
Fixed: a file qualifies only through the search entry that found it (its
name minus the spelled include must be one of the compiler directories, or,
for a quoted include, the validated includer's directory); its real path must
lie under no command `-I`/`-isystem`/`-iquote` root (new model fields
`commandIncludeRoots` and `commandIncludeRootsUnknown`, still protocol 22);
a command root equal to, inside or containing a compiler directory (real
paths, symlinks resolved), or any other include-search option, disables the
rule for the run. The include-line parser accepts one trailing comment
(libstdc++ writes `#include <bits/requires_hosted.h> // container`).
Fixtures: Codex's nested vendor directory (with and without the command root
listed), a symlink from a compiler directory into a vendor root, a symlinked
command-root alias of a compiler directory, an ancestor command root, an
unmodelled include option (all kept) and a control (replaced).
`discarded_arms` 432; all 13 suites pass.

**Codex diff review, round 4 (on `ee2ea78`).** `-B/tmp/vendor/` makes GCC
search `/tmp/vendor/include`, which the probe then reported as a compiler
directory. Every finding since round 2 was an option or path a denylist
missed, so the method changed to a positive allowlist
(`standardProvenanceCommand`): every user-command argument and profile flag
must be `-std=`, `-O*`, `-g*`, `-W*`, `-w`, `-pedantic*`, `-pipe`,
`-fno-exceptions`, `-fno-rtti`, a harmless link option, `-D`/`-U` of a
non-reserved name, or `-I`/`-iquote`/`-isystem` with a literal path (coordinator
refinement: those roots stay usable under the round-3 rules, and a probe
directory equal to one is never recorded as a compiler directory). Anything
else (`-B`, `--sysroot`, `-isysroot`, `-nostdinc*`, `-iprefix`,
`-iwithprefix*`, `-idirafter`, `-m*`, `-march=`, `-target`, `-stdlib=`,
`-specs`, `-include*`, unknown options), a response file
(`CompileCommand::responseFile`), or a search-path environment variable
(`CPATH`, `C_INCLUDE_PATH`, `CPLUS_INCLUDE_PATH`, `OBJC*_INCLUDE_PATH`,
`GCC_EXEC_PREFIX`, `COMPILER_PATH`, `SDKROOT`, `GCC_ROOT`, read in the process
that runs the probes) refuses the shortcut, and no compiler directory is
recorded. Note: `-B`, `--sysroot`, `-isysroot`, `-specs` and `-include` are
already rejected by the command parser, so they never reach pruning; the
allowlist covers them independently. Profiles with `-march=native`
(library-checker) therefore never use the shortcut. Fixtures (worker probes
of real commands): `-B` vendor prefix, response file, `-nostdinc++` with a
vendor directory, `-I` and `-isystem` roots holding a fake `<cstdint>` searched
first, `-I=` sysroot prefix, `-stdlib=`, `-m64`, an unknown option, a reserved
`-D`, `CPATH` (all kept; never a vendor compiler directory), plus two
controls (replaced). `discarded_arms` 445; all 13 suites pass.

Measured again (ARM64, atl `5f3ca87`, `--shorten-names`, command
`g++ -std=c++23 -O2 -I<atl>/include`): with `--judge cses` (not target-equal)
48,610 / 44,139, unchanged; with the local target-equal aarch64 GCC 15.2
profile, `convolution-mod` 43,963 (`reader.hpp:405/406/411` replaced, as
before the review rounds) and `dynamic-tree-vertex-add-path-sum` 48,775. The
shortcut stays active with atl's `-I`. All outputs build with GCC 15.2 and
Clang 22.1.8 and reproduce `.out`.

**Codex diff review, round 5 (on `e85e3e0`).** The pruning resource
directory (distill's embedded Clang builtin headers, inserted for GCC's
internal directory) was exempt from the overlap and real-path rules, so
`-isystem <resource>/include` holding a fake `<cstdint>` would be trusted.
Fixed: a command root equal to, inside or containing the resource directory
(lexically, and by real path if it exists) disables the shortcut, and a file
beneath it qualifies only if its spelled path is one of the embedded headers
distill ships (`resources()`) and it was found through the resource search
entry (embedded names always resolve to the in-memory files, which overlay
the real file system). Audit: `compilerSystemDirectories` is filled only from
the allowlisted probe and the resource directory, and is cleared when the
shortcut is refused. Fixtures: `-isystem`/`-I` at, inside and containing the
resource directory (kept; a fake header there cannot be created in the test
VM, so these exercise the overlap rule). `discarded_arms` 449; all 13 suites
pass.
