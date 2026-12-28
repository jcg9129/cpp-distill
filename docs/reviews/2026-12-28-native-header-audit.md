# Native libstdc++ header audit (PR 4)

Date: 2026-12-28. Research and data only; no pruning gate is implemented.

## Finding after the A21 baseline audit (step 2)

The reduced native model leaves **experimental SIMD and the SSE3 GNU bulk
normal-distribution generator** as unsafe libstdc++ surfaces in both audited
builds. All allocator/new-alignment, scalar-atomic, IEC, C++ evaluation-method,
long-double layout and extended-float availability dependencies found in step 1
are now proved CPU-independent. Both interference-size macros are fixed at 64
bytes too: x86 explicitly sets these defaults independently of detected cache
parameters, contrary to the initial hypothesis.

The [compiler-source audit](2026-12-28-native-baseline-audit.md) records A21,
exact lines for each of GCC 13.2, 14.2 and 15.2, and every original model name's
disposition. The remaining models contain 232, 264 and 265 names respectively.
The two header inventories each contain 27 positive names, all unsafe via SIMD;
SSE3 has an additional non-SIMD use. There are no remaining exposes-only or
internal positive rows. This step changes the model and audit data, **not the
pruning gate**. Older captured snapshots conservatively retain their retired
unknown joins until exact-toolchain CI recapture; the loader accepts only these
weaker historical records and infers no definitions from the audit.

Counterfactual `-U`/`-D` dependency examples retained below document step 1's
header analysis. Their fixed-macro examples are no longer realizable native
variation under A21. They explain why the compiler-source proof was necessary;
they do not justify banning ordinary containers, atomics, math overloads,
streams, allocators, futures or generators under the reduced model.

## Sources, scope and method

Profiles read: `data/judges/timus-gcc13-cpp23.toml` (GCC 13.2, x86-64 MinGW,
LLP64, C++23, UCRT/POSIX/SEH) and
`data/judges/library-checker-gcc15-cpp23.toml` (GCC 15.2, x86-64 Linux, LP64,
C++23). The matching watch files do not select another native compiler version.
The native-model contract is `docs/design.md`, “Host-dependent options”
(section title is authoritative), and the two existing `gcc-*-x86.txt` files.

| Version/tag | Peeled upstream commit | Roots scanned |
| --- | --- | --- |
| [`releases/gcc-13.2.0`](https://github.com/gcc-mirror/gcc/tree/releases/gcc-13.2.0/libstdc++-v3) | `c891d8dc23e1a46ad9f3e757d09e57b500d40044` | `include`, `config/cpu/i486`, `config/os/mingw32`, `config/os/mingw32-w64` |
| [`releases/gcc-15.2.0`](https://github.com/gcc-mirror/gcc/tree/releases/gcc-15.2.0/libstdc++-v3) | `5115c7e447fc07457443df874bf57840e8316d5f` | `include`, `config/cpu/i486`, `config/os/gnu-linux` |

Each version also includes the 18 extensionless/`.h` files in `libsupc++`.
This supplement is essential: upstream keeps the installed `<new>`, `<compare>`
and `bits/atomic_lockfree_defines.h` there, outside `include`. Build-time
`configure` was read only to establish the long-double compatibility guard.
`bits/version.def` is recorded as generator input alongside generated
`bits/version.h`; it is not itself compiled as a header.

Step 1 used read-only shallow sparse HTTPS clones. Step 2 projects that complete
site inventory onto the reduced model; it does not claim another header scan.
All references below are
**upstream source lines relative to `libstdc++-v3`**, not installed-header line
numbers. For example `libsupc++/new` installs as `<new>`, and
`include/bits/c++config` generates `bits/c++config.h`.

For every noncomment model row, take its first token. Strip C/C++ comments while
preserving newlines, tokenize all scoped source files, and intersect exact
identifier spellings with that version's entire model. Search all branches,
including currently inactive ones. Ignore documentary occurrences: the word
`i386` in a SIMD comment is not a macro consultation, and the mention of
`__GCC_IEC_559` in `experimental/bits/numeric_traits.h` is only a TODO comment.
Then follow each public `ATOMIC_*_LOCK_FREE` forwarding definition to every
consumer, and trace the resulting types, calls, feature macros and guards.

| Version | Reduced model names | Files scanned including supplement | Names with uses | Direct sites | Sites with forwarding consumers |
| --- | ---: | ---: | ---: | ---: | ---: |
| 13.2 | 232 | 872 | 27 | 29 | 29 |
| 15.2 | 265 | 890 | 27 | 29 | 29 |

There are respectively 205 and 238 remaining model names with no code occurrence
in these roots. The same 27 names occur in both versions, with shifted line
numbers. Each data file enumerates all positive rows, so its complement in the
reduced model is the complete negative set. Neither OS subtree contributes a
model-name site. The i486 subtree contributes the SSE3 random optimization.

The original scan checked 329/363 names and found 55 positive rows per version
(199/211 direct sites; 225/235 including forwarding). Step 2 intersects those
complete results with the reduced models: 28 positive names per version become
baseline-fixed. Appendix A retains every original site with its current
revision-2 disposition; its dependency rule labels describe the historical
counterfactual effects. Every retained positive row has worst-use classification
`unsafe`; none of the retired rows remains an unsafe CPU dependency under A21.

Intrinsic headers included from GCC's compiler resource directory,
CRT/glibc/MinGW headers, AC Library and arbitrary user headers are outside this
libstdc++ inventory. The historical cross-check below includes transitive
system-header consultations and does not turn them into audited libstdc++ sites.
The gate scope and required direct-construct checks are listed below.

## Historical dependency rules, reclassified by Appendix A

The following rule identifiers are used in Appendix A. Parameter `T` in an
atomic-value entry is the type corresponding to the macro suffix: bool, char /
signed char / unsigned char, wchar_t, char8_t, char16_t, char32_t, short /
unsigned short, int / unsigned int, long / unsigned long, long long / unsigned
long long, or pointer. Atomic typedef aliases name the same specializations.

| Rule | Class | Finding / exposed names |
| --- | --- | --- |
| `atomic-forward` | exposes-only | Defines the corresponding public `ATOMIC_*_LOCK_FREE` macro. Definitions alone do not expand their replacement. |
| `atomic-value` | exposes-only | `std::atomic<T>::is_always_lock_free`; pointer sites also expose `std::atomic_ref<T*>::is_always_lock_free`. No native-dependent user-object storage is selected here. |
| `atomic-alias` | exposes-only | Chooses `std::atomic_signed_lock_free`, `std::atomic_unsigned_lock_free`. Ban these aliases too; banning only `is_always_lock_free` misses type observation. |
| `atomic-feature` | exposes-only | GCC 15 defines `__cpp_lib_atomic_lock_free_type_aliases` / its internal forwarding feature macro from CHAR, INT and LONG capability. GCC 13's public feature macro is unconditional in the relevant language mode. |
| `futex-layout` | unsafe | GCC 15/Linux futex-versus-mutex/condition-variable shared state; see below. |
| `no-linux-futex` | internal | GCC 13/MinGW has no Linux futex configuration, so either value of INT chooses the same mutex/condition-variable class. No type/value/call variation from this guard. |
| `wait-pool` | internal | Without platform futexes, LONG selects unsigned long versus unsigned int for the private waiter pool. On MinGW LLP64 both have size/alignment 4 and the same range; no public atomic storage changes. Linux takes the fixed int platform branch before this test. |
| `flag-type` | unsafe | bool-versus-unsigned-char base member is accessible by structured binding; user overload selection changes. |
| `flag-encoding` | internal | The remaining uses encode/decode the target's true representation and still return the same public bool results for test/wait. The unsafe type definition is separately recorded. |
| `interference` | exposes-only | `std::hardware_destructive_interference_size`, `std::hardware_constructive_interference_size`, and `__cpp_lib_hardware_interference_size`. GCC 13's destructive-size presence test also guards the constructive constant. No library container uses these constants for its storage. The waiter pool explicitly uses a fixed 64-byte alignment (`bits/atomic_wait.h`: 13.2:194–198, 15.2:196–200), rather than the public interference constant. |
| `inactive-ldbl-compat` | internal | All 13 `__LONG_DOUBLE_128__` sites per version require `_GLIBCXX_LONG_DOUBLE_COMPAT`. Upstream configure enables that only for powerpc, sparc, s390 or alpha Linux, not either x86 profile (`configure`: 13.2:68996–69032, 15.2:51345–51381). Thus no namespace, locale vtable, iterator hook or facet dispatch changes here for these builds. On a build with that compatibility option these sites would require a separate, potentially unsafe audit. |
| `float80-alias` | internal | `<compare>` recognizes `__float80`; on these fixed x86-64 ABIs it is the long-double extended format already recognized by the preceding `__LDBL_MANT_DIG__ == 64` branch. The extra type test returns the same format, not a new layout or user dispatch. This is not a general claim for other long-double ABIs. |
| `inactive-i386` | internal | `__SSE_MATH__` is tested under `defined __i386__`; that branch is inactive for the x86-64 profiles. |
| `x86-64-baseline` | internal | The SIMD SSE/SSE2 predicates are `defined(feature) || defined(__x86_64__)`. Their internal booleans, ABI support and proxy arguments are unchanged by the raw SSE/SSE2 macro at fixed x86-64. |
| `sfmt-equivalence` | internal | SSE2 adds vector storage/recurrence/equality code to GNU's SFMT engine. The union already has fixed 16-byte alignment and equally sized scalar state arrays, and the optimized operations implement the same integer recurrence and state comparison. Its required unsigned builtin integer parameter supplies no user arithmetic callbacks. It does not change library template layout, output sequence, calls to a user generator, or user iterator hooks. |
| `normal-urng` | unsafe | SSE3 chooses a specialized normal-distribution bulk generator which changes calls into the user URNG. |
| `simd-proxy` | unsafe | Feature and FP flags enter the public SIMD reference proxy type; some also change native ABI, size and user generator calls. |
| `simd-plus-minus` | internal | The IEC test in `simd_builtin.h` implements the same `(x+y)-y` operation with an optimization barrier when needed; it has builtin arithmetic operands and no user hooks or storage choice. The separate IEC flag in the proxy type is unsafe. |
| `inactive-neon` | internal | The first IEC presence/value tests set the ARM NEON float-support flag. That flag affects ARMv7 support and ARM machine flags, not these x86 builds. |
| `eval-alias` | exposes-only | `c_global/cfloat` and `tr1/cfloat` supply `FLT_EVAL_METHOD` when the C header did not. The separate use in SIMD is unsafe. |
| `float-alias` | exposes-only | `std::float16_t`, `float32_t`, `float64_t`, `float128_t` or `bfloat16_t`, matching the macro. |
| `float-bfloat-alias` | exposes-only | GCC 13's config header defines `__gnu_cxx::__bfloat16_t`. This is a GNU implementation name, not a standard alias. GCC 15 guards it with `__BFLT16_DIG__`, outside this macro inventory. |
| `float-limits` | exposes-only | The corresponding `std::numeric_limits` specialization and all its members. GCC 15 guards FLOAT32/64/128 limits by `__FLT*_DIG__` instead, so those names have no model-macro site there. In particular `is_iec559` is derived from the format facts; there is no direct `__GCC_IEC_559` use in `<limits>`. |
| `float-numbers` | exposes-only | The 13 `std::numbers` variable templates listed below. Both tags spell the BF16 guard `__STDCPP_BFLOAT128_T__`; that is not the model's `__STDCPP_BFLOAT16_T__` and is not counted as its use. |
| `float-traits` | exposes-only | `is_floating_point`, `is_arithmetic`, `is_fundamental`, `is_scalar`, `is_compound`, their `_v` forms, and concept `floating_point`, all in std. Their internal consumers must also be considered by a future gate. |
| `float-copy-dispatch` | unsafe | GCC 13 floating/scalar recognition changes the fill implementation on user iterators, including the identity of the value passed to a user proxy assignment. See below. |
| `float-scalar-traits` | exposes-only | GCC 15 recognition affects named math overload constraints and `std::complex` scalar dispatch. GCC 15 removed the old scalar-trait-based fill dispatch. This is a named math/complex surface, not an unrestricted no-effects claim. |
| `builtin-copy-traits` | internal | GCC 15 enables memcpy only between equivalent builtin scalar formats. These pointer-only cases do not match user iterators or user element types; they preserve scalar values and have no user assignment hook. |
| `float-promotion` | exposes-only | `__gnu_cxx::__promote` recognizes the extended builtin scalar and propagates it to named math/complex APIs, including the std/tr1 math functions and special functions. These helper specializations do not match a user scalar type; the overload additions themselves have separate unsafe entries. |
| `float-atomic` | exposes-only | `std::atomic` specializations for the extended builtin floating type (including floating fetch operations). They do not specialize `atomic<UserT>`. |
| `float-complex` | exposes-only | Extended-type `std::complex` specialization and math operations on it. Each helper/specialization matches a builtin scalar or builtin complex representation; `complex<UserScalar>` continues through its existing generic implementation. |
| `float-format` | exposes-only | GCC 15's `std::formatter` specializations for builtin float16/bfloat16, observed through `format`, `format_to`, `vformat`, `vformat_to`, `formatted_size`, `format_to_n` and formatting/printing consumers. No specialization matching a user value type is added. |
| `bfloat-order` | exposes-only | The BF16 format choice in `strong_order`, `weak_order`, `compare_strong_order_fallback`, `compare_weak_order_fallback`. A user class takes the existing ADL/three-way branch, not the floating-point branch. |
| `float-overloads` | unsafe | All recorded sites in `bits/std_abs.h`, `c_global/cmath`, `std/charconv`, `std/istream`, and GCC 13 `std/ostream` / GCC 15 `bits/ostream.h`: added overload candidates can accept a user conversion. |
| `allocation` | unsafe | All default/extension allocator thresholds, GCC 15 temporary buffer thresholds, and generator block size/alignment. |

The numbers variable templates are `std::numbers::{e_v, log2e_v, log10e_v,
pi_v, inv_pi_v, inv_sqrtpi_v, ln2_v, ln10_v, sqrt2_v, sqrt3_v, inv_sqrt3_v,
egamma_v, phi_v}`. `float-promotion` includes the named APIs in
`c_global/cmath`, `c_std/cmath`, `tr1/cmath`, `std/complex`, `tr1/complex`,
and `bits/specfun.h`. Thus this surface includes `pow`, `atan2`, `fmod`,
`hypot`, `lerp`, `copysign`, `fdim`, `fmax`, `fmin`, `nextafter`, `remainder`,
`remquo`, `fma`, the floating classification/comparison functions, and the
standard mathematical special functions. It is not just the extended type alias.

### Historical allocation dependency (fixed under A21)

`bits/new_allocator.h` compares `alignof(_Tp)` against the default new alignment
(13.2:140,161; 15.2:144,165), then calls a different replaceable global new/delete
signature. A class-specific new is not used by this allocator; global
replacements are the relevant user hooks. A custom container allocator bypassing
this default path does not prove that the default path is safe.

The same threshold is used by bitmap, pool and multithreaded GNU allocators
(six extension sites per version are in the data). GCC 15 adds
`bits/stl_tempbuf.h`:89,111,172, reachable through temporary buffers used by
`stable_sort`, `stable_partition` and `inplace_merge`. Allocation success or
failure can further change the algorithm's comparisons and user moves.

GCC 15 `std/generator`:404–405 defines `_Alloc_block` with both size and alignment
from the macro. Lines 423–464 rebind the **user allocator** to that block,
round the requested block count with `_M_cnt`, and call its allocate member.
A user allocator can choose an implementation with `if constexpr(sizeof(T) > k)`
or `alignof(T)` without knowing `_Alloc_block`'s name. This is a direct library
layout/argument escape, not merely a public `align_val_t` constant.

### Historical GCC 13 scalar recognition dependency (fixed under A21)

An internal trait definition is not automatically an internal effect. The five
extended-float sites in GCC 13 `bits/cpp_type_traits.h` feed `__is_scalar` at
391–394. In `bits/stl_algobase.h`:914–934, `__fill_a1` uses that trait to select
between passing the original `const T&` and making a local `const T` copy before
the loop. A user iterator can return a proxy with `operator=(const T&)` which
observes whether the argument is the original source object. Its user code
then differs even though the value type is a builtin floating scalar. This
path is reachable via `std::fill`/`fill_n`, without naming the internal trait.
The header itself permits user iterators; considering only raw float pointers
would miss this escape. GCC 15 `stl_algobase.h`:894–926 instead checks trivial
assignment to the actual dereference type, so this particular scalar-trait
escape no longer follows from its model-macro sites. This GCC 13 finding is
from the pinned source; no local GCC 13 runtime is claimed.

### Historical atomic dependencies and the direct-query cross-check

On GCC 15/Linux `bits/atomic_futex.h`:38,53 selects between an atomic<unsigned>
member and unsigned + mutex + condition_variable (fallback at line 293).
`std/future`:334–344 embeds this class in `_State_baseV2`. The allocator-taking
promise constructor uses `allocate_shared<_State>` at line 1121 (also the
reference/void variants at 1240,1338). The user allocator is rebound to a
control block containing that state, so its instantiated type's size changes.
This can select different user allocate/deallocate code even though the user
never names the futex class, the macro, or `is_always_lock_free`. It is therefore
unsafe to describe this particular atomic wait implementation as merely
internal. The same guard in the MinGW profile cannot activate the Linux path.

Conversely, the **primary** `std::atomic<UserT>` does not derive its storage
alignment from these lock-free macros: it rounds supported sizes 1/2/4/8/16
up to their size, otherwise uses `alignof(UserT)` (13.2 `std/atomic`:204–213;
15.2:204–212). `atomic_ref<UserT>::required_alignment` uses the corresponding
size/alignment rule. Copy/compare operations use compiler atomic and padding
primitives on the required trivially copyable object, not user `operator==`.
`is_always_lock_free` and `is_lock_free()` additionally query
`__atomic_always_lock_free` / `__atomic_is_lock_free` **directly**, independent
of a macro spelling (`std/atomic`:13.2:273–275, 15.2:282–284;
`bits/atomic_base.h`:15.2:1530–1537). These direct queries need a separate source
check; the scalar lock-free macro proof alone does not establish their results.

That check also gives no remaining native compilation dependency here. GCC's
`fold_builtin_atomic_always_lock_free` requires both CAS and an atomic load.
The x86 ATOMIC load iterator contains only QI/HI/SI/DI, and the generic load
query refuses a wider-than-word fallback. Consequently the 16-byte result is
always false even when CX16 enables CAS; larger modes cannot gain a lock-free
load either. For the 1/2/4/8-byte cases the CAS/load and scalar alignment facts
are baseline-fixed. `fold_builtin_atomic_is_lock_free` folds only the true
cases; the other cases keep the same runtime library query and arguments on
the judge. This does not claim that its runtime result is a CPU-independent
constant. Required alignment remains the header's size/alignment rule above.
Direct user compiler builtins remain subject to the gate's separate checks.

| Version | GCC source evidence (relative to `gcc/`) |
| --- | --- |
| 13.2 | `builtins.cc:6784–6850,6881–6891`; `optabs-query.cc:673–687`; `config/i386/sync.md:157–168` |
| 14.2 | `builtins.cc:7212–7278,7309–7319`; `optabs-query.cc:607–621`; `config/i386/sync.md:157–168` |
| 15.2 | `builtins.cc:7245–7311,7342–7352`; `optabs-query.cc:632–646`; `config/i386/sync.md:157–168` |

The `atomic_flag` bool/unsigned-char case is less obvious. In both versions
`atomic_flag` publicly inherits a base with its sole public data member. This
legal code uses no reserved identifier:

```cpp
std::atomic_flag f{};
auto& [bit] = f;
selected(bit); // selected(bool) versus selected(unsigned char)
```

A true-encoding change preserves the intended logical atomic operations, but
can change this user's overload selection. This is why the type-definition site
is unsafe and the later encoding/decoding sites are internal.

### Unsafe SIMD and random dispatch

All experimental SIMD feature flags other than the redundant x86-64 SSE/SSE2
checks feed `__machine_flags`; `__GCC_IEC_559` and `__FLT_EVAL_METHOD__` feed
`__floating_point_flags`. These are template arguments in `__odr_helper`
(`experimental/bits/simd.h`:13.2:293–396; 15.2:334–421).

This is not only symbol mangling. `simd_builtin.h`:15.2:805–812 uses that helper
as the default argument to the implementation classes; `_VecBuiltin` chooses
one of those classes at 842–854. `simd.h`:15.2:5439–5444 exposes
`reference = _SmartReference<_MemberType, _Impl, value_type>`
(13.2:5242; mask references at 13.2:4593, 15.2:4795). A user template deducing
`decltype(v[0])` can decompose its template arguments without spelling the
implementation names. The machine/FP flag values then enter user template
selection. This makes even a flag used only for the ODR helper unsafe under
the task's criterion. Some flags have further effects: AVX/AVX2/AVX512F/BW
change native widths, AVX512VL changes the mask ABI, and generator constructors
call user functors for the selected number of lanes (`simd_builtin.h`:15.2:1300).

The i486 SSE3 normal-distribution specialization is also unsafe, independently
of SIMD. `config/cpu/i486/opt/bits/opt_random.h`:45 selects the bulk
`normal_distribution<double>::__generate` implementation. It calls a user URNG
with a different integer scaling/rejection scheme and potentially different
count/order than the `_Adaptor`/`generate_canonical` generic path in
`bits/random.tcc`:13.2:1847 onward, 15.2:1850 onward. Even if the statistical
contract is satisfied, user URNG side effects need not be identical. This
specialization is for the GNU bulk `__generate` interface; the ordinary scalar
`normal_distribution::operator()` is not replaced at this site. It is not
correct to infer the scalar interface varies just from this guard.

## `__has_builtin` audit

There is **no** `__has_builtin(__builtin_ia32_*)` occurrence in either source
scope, including the installed-header supplement. There are exactly two
nonliteral-argument sites per version, both inside `_GLIBCXX_HAS_BUILTIN(B)`:

| Version | Sites | Classification |
| --- | --- | --- |
| 13.2 | `include/bits/c++config`:833,835 | internal wrapper; all in-tree invocations resolve to generic literal builtin names |
| 15.2 | `include/bits/c++config`:896,898 | internal wrapper; same, including `_GLIBCXX_USE_BUILTIN_TRAIT(BT)` forwarding at 919 |

The `__is_identifier` disjunct is a compatibility branch for other compilers;
GCC uses the `__has_builtin(B)` branch. GCC 13 supplies literal
`__has_unique_object_representations`, `__is_aggregate`, `__is_same`,
`__builtin_launder` at 839,843,847,851. GCC 15 supplies the first two and
launder at 902,906,910. The 15.2 trait-forwarding calls resolve to:

```text
__add_lvalue_reference __add_pointer __add_rvalue_reference __array_rank
__builtin_clzg __builtin_ctzg __builtin_popcountg __decay __is_array
__is_bounded_array __is_const __is_convertible __is_function __is_invocable
__is_member_function_pointer __is_member_object_pointer __is_member_pointer
__is_nothrow_convertible __is_nothrow_invocable __is_object __is_pointer
__is_reference __is_same __is_scoped_enum __is_unbounded_array __is_volatile
__reference_converts_from_temporary __remove_all_extents __remove_cv
__remove_cvref __remove_extent __remove_pointer __remove_reference
__type_pack_element
```

Those calls are in `std/type_traits`, `std/bit`, `bits/stl_algobase.h`,
`bits/deque.tcc`, `bits/unique_ptr.h`, `bits/utility.h`, and `libsupc++/new`.
They query frontend/generic builtin **availability**, not the result of a trait
on a particular user type or the hardware instruction used to implement a
bit-counting operation. The availability of these generic facilities is not a
native ISA feature test for these pinned GCC versions. Queries such as
`__has_builtin(__is_layout_compatible)` have a literal builtin name even though
it does not start with `__builtin_`; they are not nonliteral queries. For an
additional check, the scan enumerated all such alternate-spelling literal
queries too (20 sites in 13.2, 28 in 15.2 including version generator metadata).
No pasted or expanded in-tree argument resolves to a target builtin.

This result says nothing about a user-supplied argument to a reserved wrapper,
or a user's own `__has_builtin` expression; the ordinary builtin restrictions
still need to cover those.

## Final forbidden-construct list for the gate (A21, revision 2)

For the audited GCC 13.2 x86-64 MinGW and GCC 15.2 x86-64 GNU/Linux C++23
libstdc++ builds, reject or disable pruning on the following surfaces. This is
the final list arising from **this native-model/header audit**, not a claim of
coverage for C/CRT, compiler-resource or arbitrary third-party headers. The
existing standard-header/library checks and all other pruning preconditions
remain necessary. No GCC 14 header gate is approved by this two-version scan.

1. **Every remaining model identifier**, including `__BIGGEST_ALIGNMENT__`,
   `__FLT_EVAL_METHOD_TS_18661_3__`, optional ISA names, architecture/tune names,
   scalar FMA availability and 16-byte CAS capability. The exact per-version
   lists are the noncomment rows in `data/native/gcc-*-x86.txt`; the 27 names
   consulted in these libstdc++ builds appear in the matching `*-headers.txt`.
   Cover tested presence, expansions, aliases and macro-generated spellings.
2. **Experimental SIMD.** Refuse `<experimental/simd>` and any direct
   `experimental/bits/simd*.h` implementation header. Its user-visible names
   include `std::experimental::simd`, `simd_mask`, `native_simd`,
   `native_simd_mask`, `fixed_size_simd`, `fixed_size_simd_mask`, `simd_abi`,
   native/deduced ABI queries, and element-reference proxies (including proxies
   reached through `auto`, element access, aliases and deductions). All 27
   remaining consulted model names feed this surface. A header exclusion is
   needed because forbidding only spelled type names misses deduced proxy
   types, layout-dependent template arguments and generator-functor calls.
   Refuse other unaudited experimental SIMD/math headers that transitively
   include this implementation too.
3. **GNU normal-distribution bulk generation.** The SSE3 specialization in
   `config/cpu/i486/opt/bits/opt_random.h:33,45` changes calls to a user URNG
   through `std::normal_distribution<double>::__generate`. Its generic and
   specialized paths consume the URNG differently. Cover direct, aliased,
   dependent/member-pointer and macro-expanded access to `__generate` (and
   direct inclusion of the implementation `bits/opt_random.h`); otherwise
   refuse the use. `<random>` is the public header reaching this code. Its
   inclusion and the ordinary scalar `operator()` alone need no new exclusion
   from this site; it is the GNU bulk extension that is unsafe. The separate
   SSE2 extension-random guards are baseline-fixed.
4. **Direct CPU constructs outside the header inventory.** Continue refusing
   target intrinsics and `__builtin_ia32_*` predicates/calls, target-specific
   `__has_builtin`/attribute queries, target/options pragmas and attributes,
   inline assembly, target-specific vector/scalar types and literal suffixes,
   and direct/indirect unsupported system or user headers. These were not made
   CPU-independent by removing their macro names. Macro expansion, using
   declarations, unqualified lookup, dependent use and aliases must be covered;
   a search for qualified `std::name` strings is not sufficient.

**No remaining interference-size exclusion:**
`std::hardware_destructive_interference_size`,
`std::hardware_constructive_interference_size` and
`__cpp_lib_hardware_interference_size` are fixed for the audited x86 backends
at ordinary defaults (64/64 and the language-selected feature macro). They
leave the native forbidden list. Explicit `--param` changes are command facts.

Likewise the old atomic/allocator/extended-float/math/stream/format/future/
generator exclusions in step 1 are withdrawn as native dependencies under
A21. This does not bypass unrelated gate rules for builtins, unsupported types
or headers. The source audit does not enable pruning, recapture snapshots,
expand supported libraries, or prove that arbitrary user headers obey A1/A6.

### Revision 3 note (2026-12-29): C/CRT coverage via the gate's raw scan

The list above deliberately excludes C/CRT, compiler-resource and third-party
headers. The gate (design §4.7, "System-header raw scan") now covers them
dynamically: every system file in the judge trace is read and every spelling of
a model name or of the derived glibc names `FP_FAST_FMA{,F,L}` (comments and
inactive code included) must be an audited site; system directives that could
paste such a name or query a CPU builtin block. The sites found in the plain
`<bits/stdc++.h>` traces of the two audited toolchains (gcc:15.2 image with
glibc 2.41; WinLibs GCC 13.2.0 r4 with MinGW-w64 11.0.1), each checked byte for
byte against upstream: `bits/opt_random.h` (this inventory's two SSE3 guards),
GCC `pmmintrin.h` (`#ifndef __SSE3__`, reached only from the SSE3 branch),
glibc `bits/fp-fast.h` (`__FP_FAST_FMA{,F,L}` → `FP_FAST_FMA{,F,L}`; whole file
matched), glibc `math.h` (comment only) and GCC `float.h`
(`__FLT_EVAL_METHOD_TS_18661_3__`, only under
`__STDC_WANT_IEC_60559_TYPES_EXT__`; the gate blocks if it is selected).
MinGW-w64 CRT headers have no site.

Correction to item 3: the SSE3 branch is not confined to `__generate`. Its
`#include <pmmintrin.h>` brings `emmintrin.h`, `xmmintrin.h`, `mmintrin.h`,
`mwaitintrin.h` and `mm_malloc.h`, i.e. reserved intrinsic names, and on
GNU/Linux GCC 15.2 the libstdc++ `<stdlib.h>` wrapper, whose `using std::abs;`
and `using std::div;` add C++ overloads to the global namespace only on SSE3
CPUs (in the MinGW `<bits/stdc++.h>` trace the CRT `assert.h` of `<cassert>`
already includes the wrapper). The gate
forbids those reserved names, confines intrinsic headers to this branch, and
blocks global `abs`/`div` uses when the wrapper first appears there.

## Historical local GCC 15 cross-check (step 1 inventory)

Compiler: `g++-15 (Ubuntu 15.2.0-16ubuntu1) 15.2.0`, target
`aarch64-linux-gnu`. The installed distribution headers are not byte-identical
to the upstream tags. These are consultation and dependency probes, not
execution of the two x86 judge toolchains.

For each header below a separate source consisted of `#include <header>` and
`int main() {}`. Both commands succeeded for every source:

```sh
g++-15 -std=c++23 -O2 -march=native -E -dU probe.cpp > probe.du
g++-15 -std=c++23 -O2 -march=native -fsyntax-only probe.cpp
```

Extract `#define`/`#undef` names from `probe.du` and intersect with the 15.2
model. `-dU` includes expansion and tested-but-undefined names; an unexpanded
forwarding definition is not evidence that its replacement was consulted.
It is not a reachability trace of instantiated user templates. Let:

```text
A = __GCC_IEC_559 __GCC_IEC_559_COMPLEX __LONG_DOUBLE_128__
B = A + __GCC_ATOMIC_CHAR_LOCK_FREE __GCC_ATOMIC_INT_LOCK_FREE
        __GCC_ATOMIC_LONG_LOCK_FREE __GCC_CONSTRUCTIVE_SIZE
        __GCC_DESTRUCTIVE_SIZE __SIZEOF_FLOAT80__
        __STDCPP_BFLOAT16_T__ __STDCPP_DEFAULT_NEW_ALIGNMENT__
        __STDCPP_FLOAT16_T__ __STDCPP_FLOAT32_T__ __STDCPP_FLOAT64_T__
        __STDCPP_FLOAT128_T__
C = B + __FLT_EVAL_METHOD__ __FP_FAST_FMAL
D = C + __GCC_ATOMIC_BOOL_LOCK_FREE __GCC_ATOMIC_CHAR16_T_LOCK_FREE
        __GCC_ATOMIC_CHAR32_T_LOCK_FREE __GCC_ATOMIC_CHAR8_T_LOCK_FREE
        __GCC_ATOMIC_LLONG_LOCK_FREE __GCC_ATOMIC_POINTER_LOCK_FREE
        __GCC_ATOMIC_SHORT_LOCK_FREE __GCC_ATOMIC_TEST_AND_SET_TRUEVAL
        __GCC_ATOMIC_WCHAR_T_LOCK_FREE
```

| Header(s), each in its own TU | Model names consulted |
| --- | --- |
| `cstdio` | A (3) |
| `vector`, `string`, `map`, `algorithm`, `iostream`, `generator` | B (15 each) |
| `cmath` | C - `__STDCPP_DEFAULT_NEW_ALIGNMENT__` (16) |
| `bits/stdc++.h` | D (26) |
| `new` | A + CHAR/INT/LONG lock-free + constructive/destructive size (8) |
| `limits` | A + BFLOAT16/FLOAT16 availability (5) |
| `atomic` | B - SIZEOF_FLOAT80/default-new-alignment + nine additional atomic names in D (22) |
| `future` | B + nine additional atomic names in D (24) |
| `experimental/simd` | B + 33 additional names; exact 48-name set in Appendix C |

The seven common-header results in the task are reproduced exactly.

`__GCC_IEC_559` and `__GCC_IEC_559_COMPLEX` are read in the implicitly included
local `/usr/include/stdc-predef.h`:36–47; the latter has **no libstdc++ source
site**. `__FP_FAST_FMAL` is tested in the local glibc
`bits/fp-fast.h`:30; `__FLT_EVAL_METHOD__` is also read by glibc's
`bits/flt-eval-method.h`:32–36. These explain measured names that should not be
invented as libstdc++ source rows. `__SIZEOF_FLOAT80__` is tested by `<compare>`.
A transitive-C-header audit, especially of MinGW CRT, would be separate work.

Four paired dependency probes also compiled and ran with the same base flags.
Only the counterfactual variant added the listed `-Uname -Dname=value` (or `-U`).

| Probe | Default result | Counterfactual result |
| --- | --- | --- |
| vector of `alignas(32)` payload, with ordinary/aligned global new replacements that count calls and provide valid alignment | `7 ordinary=0 aligned=1` | default alignment=64: `7 ordinary=1 aligned=0` |
| user conversion template constrained to `sizeof(T)==2 && std::is_floating_point_v<T>`; `requires { std::abs(x); }` | `HasAbs<User>=0` (multiple enabled 16-bit candidates) | `-U__STDCPP_FLOAT16_T__`: `HasAbs<User>=1` |
| `atomic_flag` structured binding passed to bool/unsigned-char overloads | `bool` | true-encoding=2: `unsigned char` |
| sizes of `std::__atomic_futex_unsigned<>` and future's `_State_base` (diagnostic implementation names only) | `futex=4 state=32` | INT lock-free=1: `futex=104 state=128` |

The conversion probe source, notably with no extended type or suffix, was:

```cpp
#include <cmath>
#include <type_traits>
#include <cstdio>
struct User {
  template<class T> requires (sizeof(T)==2 && std::is_floating_point_v<T>)
  operator T() const { return T(-2); }
};
template<class T> concept HasAbs = requires(T x) { std::abs(x); };
int main() { std::printf("HasAbs<User>=%d\n", int(HasAbs<User>)); }
```

These eight executable builds plus the 14 independent preprocessing/syntax
checks passed. Inventory validation checked complete model intersections,
all direct and forwarded source references, classification aggregation and the
two pinned tag commits. No repository executable tests were needed for this
three-file research-only change. Temporary clones, probes and audit scripts
were removed by their exact session-created directory path after validation.

## Appendix A: complete sites with revision-2 disposition

Each row retains all original references by dependency rule and records the
current disposition. Baseline-fixed rows are outside the reduced model and
are not active unsafe sites; only the 27 unsafe rows remain in each data file.
Rules above supply the reasoning and the exposed entity names (including the
corresponding public `ATOMIC_*` name and scalar suffix where parameterized).
A dash means no site in that class. Forwarding consumers are included;
`version.def` references remain generator metadata. Repeated sites belonging to
different macros are intentional.

### GCC 13.2

| Macro | Revision 2 | historical exposes-only | historical internal | historical unsafe |
| --- | --- | --- | --- | --- |
| `__AVX2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:111` |
| `__AVX512BITALG__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:176` |
| `__AVX512BW__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:171` |
| `__AVX512CD__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:196` |
| `__AVX512DQ__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:161` |
| `__AVX512F__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:156` |
| `__AVX512IFMA__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:191` |
| `__AVX512VBMI2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:181` |
| `__AVX512VBMI__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:186` |
| `__AVX512VL__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:166` |
| `__AVX512VNNI__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:201` |
| `__AVX512VP2INTERSECT__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:211` |
| `__AVX512VPOPCNTDQ__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:206` |
| `__AVX__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:106` |
| `__BMI2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:121` |
| `__BMI__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:116` |
| `__F16C__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:146` |
| `__FLT_EVAL_METHOD__` | baseline-fixed B7 / A21 | `eval-alias`: `include/c_global/cfloat:52`, `include/tr1/cfloat:41` | - | `simd-proxy`: `include/experimental/bits/simd.h:321` |
| `__FMA4__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:141` |
| `__FMA__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:136` |
| `__GCC_ATOMIC_BOOL_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:99`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:49` | - | - |
| `__GCC_ATOMIC_CHAR16_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:1027`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:55` | - | - |
| `__GCC_ATOMIC_CHAR32_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:1051`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:56` | - | - |
| `__GCC_ATOMIC_CHAR8_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:1002`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:53` | - | - |
| `__GCC_ATOMIC_CHAR_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:724`, `include/std/atomic:747`, `include/std/atomic:770`<br>`atomic-alias`: `include/std/atomic:1775`, `include/std/atomic:1781`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:50` | - | - |
| `__GCC_ATOMIC_INT_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:839`, `include/std/atomic:862`<br>`atomic-alias`: `include/std/atomic:1775`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:58` | `no-linux-futex`: `include/bits/atomic_futex.h:36`, `include/bits/atomic_futex.h:51` | - |
| `__GCC_ATOMIC_LLONG_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:931`, `include/std/atomic:954`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:60` | - | - |
| `__GCC_ATOMIC_LONG_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:885`, `include/std/atomic:908`<br>`atomic-alias`: `include/std/atomic:1775`, `include/std/atomic:1778`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:59` | `wait-pool`: `include/bits/atomic_wait.h:67` | - |
| `__GCC_ATOMIC_POINTER_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/bits/atomic_base.h:1863`, `include/std/atomic:562`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:61` | - | - |
| `__GCC_ATOMIC_SHORT_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:793`, `include/std/atomic:816`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:57` | - | - |
| `__GCC_ATOMIC_TEST_AND_SET_TRUEVAL` | baseline-fixed B3 / A21 | - | `flag-encoding`: `include/bits/atomic_base.h:245`, `include/bits/atomic_base.h:253`, `include/bits/atomic_base.h:262`, `include/bits/atomic_base.h:311` | `flag-type`: `include/bits/atomic_base.h:180` |
| `__GCC_ATOMIC_WCHAR_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:977`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:51` | - | - |
| `__GCC_CONSTRUCTIVE_SIZE` | baseline-fixed B8 / A21 | `interference`: `libsupc++/new:213` | - | - |
| `__GCC_DESTRUCTIVE_SIZE` | baseline-fixed B8 / A21 | `interference`: `include/std/version:125`, `libsupc++/new:210`, `libsupc++/new:212` | - | - |
| `__GCC_IEC_559` | baseline-fixed B4 / A21 | - | `inactive-neon`: `include/experimental/bits/simd.h:245`, `include/experimental/bits/simd.h:246`<br>`simd-plus-minus`: `include/experimental/bits/simd_builtin.h:2172` | `simd-proxy`: `include/experimental/bits/simd.h:318` |
| `__LONG_DOUBLE_128__` | baseline-fixed B2 / A21 | - | `inactive-ldbl-compat`: `include/bits/c++config:506`, `include/bits/locale_facets.h:2262`, `include/bits/locale_facets.h:2291`, `include/bits/locale_facets.h:2562`, `include/bits/locale_facets.h:2581`, `include/bits/locale_facets.tcc:718`, `include/bits/locale_facets.tcc:1179`, `include/bits/locale_facets_nonio.h:1606`, `include/bits/locale_facets_nonio.h:1637`, `include/bits/locale_facets_nonio.h:1759`, `include/bits/locale_facets_nonio.h:1802`, `include/bits/locale_facets_nonio.tcc:352`, `include/bits/locale_facets_nonio.tcc:580` | - |
| `__LZCNT__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:126` |
| `__MMX__` | baseline-fixed B1 / A21 | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:66` |
| `__POPCNT__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:151` |
| `__SIZEOF_FLOAT80__` | baseline-fixed B2 / A21 | - | `float80-alias`: `libsupc++/compare:714` | - |
| `__SSE2__` | baseline-fixed B1 / A21 | - | `sfmt-equivalence`: `config/cpu/i486/opt/ext/opt_random.h:37`, `include/ext/random:44`, `include/ext/random:194`<br>`x86-64-baseline`: `include/experimental/bits/simd_detail.h:76` | - |
| `__SSE3__` | unsafe (retained) | - | - | `normal-urng`: `config/cpu/i486/opt/bits/opt_random.h:33`, `config/cpu/i486/opt/bits/opt_random.h:45`<br>`simd-proxy`: `include/experimental/bits/simd_detail.h:81` |
| `__SSE4A__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:131` |
| `__SSE4_1__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:91` |
| `__SSE4_2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:96` |
| `__SSE_MATH__` | baseline-fixed B1 / A21 | - | `inactive-i386`: `include/experimental/bits/simd_builtin.h:2160` | - |
| `__SSE__` | baseline-fixed B1 / A21 | - | `x86-64-baseline`: `include/experimental/bits/simd_detail.h:71` | - |
| `__SSSE3__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:86` |
| `__STDCPP_BFLOAT16_T__` | baseline-fixed B6 / A21 | `float-bfloat-alias`: `include/bits/c++config:823`<br>`float-promotion`: `include/ext/type_traits.h:217`<br>`float-atomic`: `include/std/atomic:1735`<br>`float-complex`: `include/std/complex:806`, `include/std/complex:1831`, `include/std/complex:2153`, `include/std/complex:2524`<br>`float-limits`: `include/std/limits:1999`<br>`float-alias`: `include/std/stdfloat:55`<br>`float-traits`: `include/std/type_traits:486`<br>`bfloat-order`: `libsupc++/compare:718` | - | `float-copy-dispatch`: `include/bits/cpp_type_traits.h:354`<br>`float-overloads`: `include/bits/std_abs.h:128`, `include/c_global/cmath:955`, `include/c_global/cmath:1714`, `include/c_global/cmath:3288`, `include/c_global/cmath:3611`, `include/c_global/cmath:3687`, `include/std/charconv:767`, `include/std/charconv:924`, `include/std/istream:290`, `include/std/ostream:274` |
| `__STDCPP_DEFAULT_NEW_ALIGNMENT__` | baseline-fixed B5 / A21 | - | - | `allocation`: `include/bits/new_allocator.h:140`, `include/bits/new_allocator.h:161`, `include/ext/bitmap_allocator.h:1021`, `include/ext/bitmap_allocator.h:1049`, `include/ext/mt_allocator.h:698`, `include/ext/mt_allocator.h:753`, `include/ext/pool_allocator.h:228`, `include/ext/pool_allocator.h:276` |
| `__STDCPP_FLOAT128_T__` | baseline-fixed B6 / A21 | `float-promotion`: `include/ext/type_traits.h:211`<br>`float-atomic`: `include/std/atomic:1718`<br>`float-complex`: `include/std/complex:730`, `include/std/complex:767`, `include/std/complex:1825`, `include/std/complex:2103`, `include/std/complex:2127`, `include/std/complex:2514`, `include/std/complex:2518`<br>`float-limits`: `include/std/limits:1992`<br>`float-numbers`: `include/std/numbers:214`<br>`float-alias`: `include/std/stdfloat:51`<br>`float-traits`: `include/std/type_traits:480` | - | `float-copy-dispatch`: `include/bits/cpp_type_traits.h:345`<br>`float-overloads`: `include/bits/std_abs.h:118`, `include/bits/std_abs.h:122`, `include/c_global/cmath:773`, `include/c_global/cmath:865`, `include/c_global/cmath:1663`, `include/c_global/cmath:3020`, `include/c_global/cmath:3153`, `include/c_global/cmath:3603`, `include/c_global/cmath:3679`, `include/std/charconv:733`, `include/std/charconv:744`, `include/std/charconv:863`, `include/std/charconv:880`, `include/std/istream:278`, `include/std/ostream:265` |
| `__STDCPP_FLOAT16_T__` | baseline-fixed B6 / A21 | `float-promotion`: `include/ext/type_traits.h:193`<br>`float-atomic`: `include/std/atomic:1667`<br>`float-complex`: `include/std/complex:602`, `include/std/complex:1807`, `include/std/complex:2025`, `include/std/complex:2496`<br>`float-limits`: `include/std/limits:1983`<br>`float-numbers`: `include/std/numbers:202`<br>`float-alias`: `include/std/stdfloat:39`<br>`float-traits`: `include/std/type_traits:462` | - | `float-copy-dispatch`: `include/bits/cpp_type_traits.h:318`<br>`float-overloads`: `include/bits/std_abs.h:100`, `include/c_global/cmath:491`, `include/c_global/cmath:1510`, `include/c_global/cmath:2570`, `include/c_global/cmath:3585`, `include/c_global/cmath:3661`, `include/std/charconv:692`, `include/std/charconv:818`, `include/std/istream:228`, `include/std/ostream:238` |
| `__STDCPP_FLOAT32_T__` | baseline-fixed B6 / A21 | `float-promotion`: `include/ext/type_traits.h:199`<br>`float-atomic`: `include/std/atomic:1684`<br>`float-complex`: `include/std/complex:652`, `include/std/complex:1813`, `include/std/complex:2051`, `include/std/complex:2502`<br>`float-limits`: `include/std/limits:1986`<br>`float-numbers`: `include/std/numbers:206`<br>`float-alias`: `include/std/stdfloat:43`<br>`float-traits`: `include/std/type_traits:468` | - | `float-copy-dispatch`: `include/bits/cpp_type_traits.h:327`<br>`float-overloads`: `include/bits/std_abs.h:106`, `include/c_global/cmath:585`, `include/c_global/cmath:1561`, `include/c_global/cmath:2750`, `include/c_global/cmath:3591`, `include/c_global/cmath:3667`, `include/std/charconv:707`, `include/std/charconv:835`, `include/std/istream:254`, `include/std/ostream:247` |
| `__STDCPP_FLOAT64_T__` | baseline-fixed B6 / A21 | `float-promotion`: `include/ext/type_traits.h:205`<br>`float-atomic`: `include/std/atomic:1701`<br>`float-complex`: `include/std/complex:691`, `include/std/complex:1819`, `include/std/complex:2077`, `include/std/complex:2508`<br>`float-limits`: `include/std/limits:1989`<br>`float-numbers`: `include/std/numbers:210`<br>`float-alias`: `include/std/stdfloat:47`<br>`float-traits`: `include/std/type_traits:474` | - | `float-copy-dispatch`: `include/bits/cpp_type_traits.h:336`<br>`float-overloads`: `include/bits/std_abs.h:112`, `include/c_global/cmath:679`, `include/c_global/cmath:1612`, `include/c_global/cmath:2885`, `include/c_global/cmath:3597`, `include/c_global/cmath:3673`, `include/std/charconv:720`, `include/std/charconv:849`, `include/std/istream:266`, `include/std/ostream:256` |
| `__XOP__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:101` |

### GCC 15.2

| Macro | Revision 2 | historical exposes-only | historical internal | historical unsafe |
| --- | --- | --- | --- | --- |
| `__AVX2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:121` |
| `__AVX512BITALG__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:186` |
| `__AVX512BW__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:181` |
| `__AVX512CD__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:206` |
| `__AVX512DQ__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:171` |
| `__AVX512F__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:166` |
| `__AVX512IFMA__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:201` |
| `__AVX512VBMI2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:191` |
| `__AVX512VBMI__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:196` |
| `__AVX512VL__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:176` |
| `__AVX512VNNI__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:211` |
| `__AVX512VP2INTERSECT__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:221` |
| `__AVX512VPOPCNTDQ__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:216` |
| `__AVX__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:116` |
| `__BMI2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:131` |
| `__BMI__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:126` |
| `__F16C__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:156` |
| `__FLT_EVAL_METHOD__` | baseline-fixed B7 / A21 | `eval-alias`: `include/c_global/cfloat:54`, `include/tr1/cfloat:41` | - | `simd-proxy`: `include/experimental/bits/simd.h:346` |
| `__FMA4__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:151` |
| `__FMA__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:146` |
| `__GCC_ATOMIC_BOOL_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:108`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:51` | - | - |
| `__GCC_ATOMIC_CHAR16_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:1037`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:57` | - | - |
| `__GCC_ATOMIC_CHAR32_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:1061`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:58` | - | - |
| `__GCC_ATOMIC_CHAR8_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:1012`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:55` | - | - |
| `__GCC_ATOMIC_CHAR_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-feature`: `include/bits/version.def:756`, `include/bits/version.h:839`<br>`atomic-value`: `include/std/atomic:734`, `include/std/atomic:757`, `include/std/atomic:780`<br>`atomic-alias`: `include/std/atomic:1788`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:52` | - | - |
| `__GCC_ATOMIC_INT_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-feature`: `include/bits/version.def:756`, `include/bits/version.h:839`<br>`atomic-value`: `include/std/atomic:849`, `include/std/atomic:872`<br>`atomic-alias`: `include/std/atomic:1782`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:60` | - | `futex-layout`: `include/bits/atomic_futex.h:38`, `include/bits/atomic_futex.h:53` |
| `__GCC_ATOMIC_LLONG_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:941`, `include/std/atomic:964`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:62` | - | - |
| `__GCC_ATOMIC_LONG_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-feature`: `include/bits/version.def:756`, `include/bits/version.h:839`<br>`atomic-value`: `include/std/atomic:895`, `include/std/atomic:918`<br>`atomic-alias`: `include/std/atomic:1785`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:61` | `wait-pool`: `include/bits/atomic_wait.h:69` | - |
| `__GCC_ATOMIC_POINTER_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/bits/atomic_base.h:1948`, `include/std/atomic:572`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:63` | - | - |
| `__GCC_ATOMIC_SHORT_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:803`, `include/std/atomic:826`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:59` | - | - |
| `__GCC_ATOMIC_TEST_AND_SET_TRUEVAL` | baseline-fixed B3 / A21 | - | `flag-encoding`: `include/bits/atomic_base.h:242`, `include/bits/atomic_base.h:250`, `include/bits/atomic_base.h:260`, `include/bits/atomic_base.h:308` | `flag-type`: `include/bits/atomic_base.h:179` |
| `__GCC_ATOMIC_WCHAR_T_LOCK_FREE` | baseline-fixed B3 / A21 | `atomic-value`: `include/std/atomic:987`<br>`atomic-forward`: `libsupc++/atomic_lockfree_defines.h:53` | - | - |
| `__GCC_CONSTRUCTIVE_SIZE` | baseline-fixed B8 / A21 | `interference`: `libsupc++/new:250` | - | - |
| `__GCC_DESTRUCTIVE_SIZE` | baseline-fixed B8 / A21 | `interference`: `include/bits/version.def:410`, `include/bits/version.h:444`, `libsupc++/new:249` | - | - |
| `__GCC_IEC_559` | baseline-fixed B4 / A21 | - | `inactive-neon`: `include/experimental/bits/simd.h:267`, `include/experimental/bits/simd.h:268`<br>`simd-plus-minus`: `include/experimental/bits/simd_builtin.h:2025` | `simd-proxy`: `include/experimental/bits/simd.h:343` |
| `__LONG_DOUBLE_128__` | baseline-fixed B2 / A21 | - | `inactive-ldbl-compat`: `include/bits/c++config:547`, `include/bits/locale_facets.h:2270`, `include/bits/locale_facets.h:2299`, `include/bits/locale_facets.h:2576`, `include/bits/locale_facets.h:2595`, `include/bits/locale_facets.tcc:722`, `include/bits/locale_facets.tcc:1186`, `include/bits/locale_facets_nonio.h:1608`, `include/bits/locale_facets_nonio.h:1639`, `include/bits/locale_facets_nonio.h:1761`, `include/bits/locale_facets_nonio.h:1804`, `include/bits/locale_facets_nonio.tcc:354`, `include/bits/locale_facets_nonio.tcc:582` | - |
| `__LZCNT__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:136` |
| `__MMX__` | baseline-fixed B1 / A21 | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:76` |
| `__POPCNT__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:161` |
| `__SIZEOF_FLOAT80__` | baseline-fixed B2 / A21 | - | `float80-alias`: `libsupc++/compare:728` | - |
| `__SSE2__` | baseline-fixed B1 / A21 | - | `sfmt-equivalence`: `config/cpu/i486/opt/ext/opt_random.h:37`, `include/ext/random:46`, `include/ext/random:196`<br>`x86-64-baseline`: `include/experimental/bits/simd_detail.h:86` | - |
| `__SSE3__` | unsafe (retained) | - | - | `normal-urng`: `config/cpu/i486/opt/bits/opt_random.h:33`, `config/cpu/i486/opt/bits/opt_random.h:45`<br>`simd-proxy`: `include/experimental/bits/simd_detail.h:91` |
| `__SSE4A__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:141` |
| `__SSE4_1__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:101` |
| `__SSE4_2__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:106` |
| `__SSE_MATH__` | baseline-fixed B1 / A21 | - | `inactive-i386`: `include/experimental/bits/simd_builtin.h:2013` | - |
| `__SSE__` | baseline-fixed B1 / A21 | - | `x86-64-baseline`: `include/experimental/bits/simd_detail.h:81` | - |
| `__SSSE3__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:96` |
| `__STDCPP_BFLOAT16_T__` | baseline-fixed B6 / A21 | `float-scalar-traits`: `include/bits/cpp_type_traits.h:346`<br>`float-promotion`: `include/ext/type_traits.h:222`<br>`float-atomic`: `include/std/atomic:1741`<br>`float-complex`: `include/std/complex:883`, `include/std/complex:1940`, `include/std/complex:2267`, `include/std/complex:2638`<br>`float-format`: `include/std/format:2827`<br>`float-limits`: `include/std/limits:2012`<br>`float-alias`: `include/std/stdfloat:55`<br>`float-traits`: `include/std/type_traits:511`<br>`bfloat-order`: `libsupc++/compare:732` | - | `float-overloads`: `include/bits/ostream.h:283`, `include/bits/std_abs.h:134`, `include/c_global/cmath:966`, `include/c_global/cmath:1725`, `include/c_global/cmath:3504`, `include/c_global/cmath:3828`, `include/c_global/cmath:3902`, `include/std/charconv:761`, `include/std/charconv:918`, `include/std/istream:295` |
| `__STDCPP_DEFAULT_NEW_ALIGNMENT__` | baseline-fixed B5 / A21 | - | - | `allocation`: `include/bits/new_allocator.h:144`, `include/bits/new_allocator.h:165`, `include/bits/stl_tempbuf.h:89`, `include/bits/stl_tempbuf.h:111`, `include/bits/stl_tempbuf.h:172`, `include/ext/bitmap_allocator.h:1021`, `include/ext/bitmap_allocator.h:1049`, `include/ext/mt_allocator.h:698`, `include/ext/mt_allocator.h:753`, `include/ext/pool_allocator.h:228`, `include/ext/pool_allocator.h:276`, `include/std/generator:404`, `include/std/generator:405` |
| `__STDCPP_FLOAT128_T__` | baseline-fixed B6 / A21 | `float-scalar-traits`: `include/bits/cpp_type_traits.h:337`<br>`float-promotion`: `include/ext/type_traits.h:216`<br>`float-atomic`: `include/std/atomic:1724`<br>`float-complex`: `include/std/complex:807`, `include/std/complex:844`, `include/std/complex:1934`, `include/std/complex:2217`, `include/std/complex:2241`, `include/std/complex:2628`, `include/std/complex:2632`<br>`float-numbers`: `include/std/numbers:221`<br>`float-alias`: `include/std/stdfloat:51`<br>`float-traits`: `include/std/type_traits:505` | `builtin-copy-traits`: `include/bits/cpp_type_traits.h:580` | `float-overloads`: `include/bits/ostream.h:274`, `include/bits/std_abs.h:124`, `include/bits/std_abs.h:128`, `include/c_global/cmath:784`, `include/c_global/cmath:876`, `include/c_global/cmath:1674`, `include/c_global/cmath:3236`, `include/c_global/cmath:3369`, `include/c_global/cmath:3820`, `include/c_global/cmath:3894`, `include/std/charconv:727`, `include/std/charconv:738`, `include/std/charconv:857`, `include/std/charconv:874`, `include/std/istream:283` |
| `__STDCPP_FLOAT16_T__` | baseline-fixed B6 / A21 | `float-scalar-traits`: `include/bits/cpp_type_traits.h:310`<br>`float-promotion`: `include/ext/type_traits.h:198`<br>`float-atomic`: `include/std/atomic:1673`<br>`float-complex`: `include/std/complex:679`, `include/std/complex:1916`, `include/std/complex:2139`, `include/std/complex:2610`<br>`float-format`: `include/std/format:2739`<br>`float-limits`: `include/std/limits:1992`<br>`float-numbers`: `include/std/numbers:209`<br>`float-alias`: `include/std/stdfloat:39`<br>`float-traits`: `include/std/type_traits:487` | - | `float-overloads`: `include/bits/ostream.h:247`, `include/bits/std_abs.h:106`, `include/c_global/cmath:502`, `include/c_global/cmath:1521`, `include/c_global/cmath:2782`, `include/c_global/cmath:3802`, `include/c_global/cmath:3876`, `include/std/charconv:686`, `include/std/charconv:812`, `include/std/istream:233` |
| `__STDCPP_FLOAT32_T__` | baseline-fixed B6 / A21 | `float-scalar-traits`: `include/bits/cpp_type_traits.h:319`<br>`float-promotion`: `include/ext/type_traits.h:204`<br>`float-atomic`: `include/std/atomic:1690`<br>`float-complex`: `include/std/complex:729`, `include/std/complex:1922`, `include/std/complex:2165`, `include/std/complex:2616`<br>`float-numbers`: `include/std/numbers:213`<br>`float-alias`: `include/std/stdfloat:43`<br>`float-traits`: `include/std/type_traits:493` | `builtin-copy-traits`: `include/bits/cpp_type_traits.h:566` | `float-overloads`: `include/bits/ostream.h:256`, `include/bits/std_abs.h:112`, `include/c_global/cmath:596`, `include/c_global/cmath:1572`, `include/c_global/cmath:2966`, `include/c_global/cmath:3808`, `include/c_global/cmath:3882`, `include/std/charconv:701`, `include/std/charconv:829`, `include/std/istream:259` |
| `__STDCPP_FLOAT64_T__` | baseline-fixed B6 / A21 | `float-scalar-traits`: `include/bits/cpp_type_traits.h:328`<br>`float-promotion`: `include/ext/type_traits.h:210`<br>`float-atomic`: `include/std/atomic:1707`<br>`float-complex`: `include/std/complex:768`, `include/std/complex:1928`, `include/std/complex:2191`, `include/std/complex:2622`<br>`float-numbers`: `include/std/numbers:217`<br>`float-alias`: `include/std/stdfloat:47`<br>`float-traits`: `include/std/type_traits:499` | `builtin-copy-traits`: `include/bits/cpp_type_traits.h:573` | `float-overloads`: `include/bits/ostream.h:265`, `include/bits/std_abs.h:118`, `include/c_global/cmath:690`, `include/c_global/cmath:1623`, `include/c_global/cmath:3101`, `include/c_global/cmath:3814`, `include/c_global/cmath:3888`, `include/std/charconv:714`, `include/std/charconv:843`, `include/std/istream:271` |
| `__XOP__` | unsafe (retained) | - | - | `simd-proxy`: `include/experimental/bits/simd_detail.h:111` |

## Appendix B: withdrawn math exclusions (step 1 counterfactual inventory)

These identifiers were extracted from namespace-level function declarations in
the audited `c_global/cmath` files (both versions) and `bits/std_abs.h`.
This deliberately broad list includes existing overloads of names whose
extended overload sets vary. It does not imply every overload or every name
varies, and is not sufficient for indirect calls or the special-function
promotion surface discussed above. Include the `std::tr1` counterparts when
that interface is used.

```text
abs acos acosh asin asinh atan atan2 atanh cbrt ceil copysign cos cosh erf erfc exp exp2
expm1 fabs fdim floor fma fmax fmin fmod fpclassify frexp hypot ilogb isfinite isgreater
isgreaterequal isinf isless islessequal islessgreater isnan isnormal isunordered ldexp
lerp lgamma llrint llround log log10 log1p log2 logb lrint lround modf nearbyint
nextafter nexttoward pow remainder remquo rint round scalbln scalbn signbit sin sinh
sqrt tan tanh tgamma trunc
```

## Appendix C: original experimental SIMD consultation set (step 1)

Local GCC 15 aarch64, same commands as the common-header checks, intersected
with the x86 15.2 model (the model is used as a spelling inventory here, not as
an aarch64 CPU model):

```text
__AVX2__ __AVX512BITALG__ __AVX512BW__ __AVX512CD__ __AVX512DQ__ __AVX512F__
__AVX512IFMA__ __AVX512VBMI2__ __AVX512VBMI__ __AVX512VL__ __AVX512VNNI__
__AVX512VP2INTERSECT__ __AVX512VPOPCNTDQ__ __AVX__ __BMI2__ __BMI__ __F16C__
__FLT_EVAL_METHOD__ __FMA4__ __FMA__ __FP_FAST_FMAL __GCC_ATOMIC_CHAR_LOCK_FREE
__GCC_ATOMIC_INT_LOCK_FREE __GCC_ATOMIC_LONG_LOCK_FREE __GCC_CONSTRUCTIVE_SIZE
__GCC_DESTRUCTIVE_SIZE __GCC_IEC_559 __GCC_IEC_559_COMPLEX __LONG_DOUBLE_128__ __LZCNT__
__MMX__ __POPCNT__ __SIZEOF_FLOAT80__ __SSE2__ __SSE3__ __SSE4A__ __SSE4_1__ __SSE4_2__
__SSE_MATH__ __SSE__ __SSSE3__ __STDCPP_BFLOAT16_T__ __STDCPP_DEFAULT_NEW_ALIGNMENT__
__STDCPP_FLOAT128_T__ __STDCPP_FLOAT16_T__ __STDCPP_FLOAT32_T__ __STDCPP_FLOAT64_T__
__XOP__
```
