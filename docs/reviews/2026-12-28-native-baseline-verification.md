# Independent verification of the native baseline audit

Date: 2026-12-28. Reviewed cpp-distill HEAD
`2f6fc5224f3f3d53ba5b7c4a79e6f4960eaf8007`, audit revision 2.

**Verdict: B1–B10 are confirmed for the audit's stated default C++ command
scope under A21.** B11–B13, which are also present in HEAD, have confirmed
CPU-independence where applicable, but **B12’s shared GNU/Linux/MinGW
code-model default values are refuted**. No default-scope removal was
refuted or left uncertain. There are also citation omissions and a V5
version-detail error to correct, listed below. The proof must retain its
command restrictions: keeping an arbitrary target option identical between
machines does not by itself make
all the removed names invariant.

## Acquisition and scope

I independently fetched upstream files using read-only `gh api` requests to
`repos/gcc-mirror/gcc/contents/...` with the following tag refs, and resolved
each ref through the commits API:

| Tag | Independently resolved commit |
| --- | --- |
| [releases/gcc-13.2.0](https://github.com/gcc-mirror/gcc/tree/releases/gcc-13.2.0/gcc) | `c891d8dc23e1a46ad9f3e757d09e57b500d40044` |
| [releases/gcc-14.2.0](https://github.com/gcc-mirror/gcc/tree/releases/gcc-14.2.0/gcc) | `04696df09633baf97cdbbdd6e9929b9d472161d3` |
| [releases/gcc-15.2.0](https://github.com/gcc-mirror/gcc/tree/releases/gcc-15.2.0/gcc) | `5115c7e447fc07457443df874bf57840e8316d5f` |

The final source copies came from decoded JSON `content` fields; large files
used the Git blobs API. Every copy was checked against its upstream Git blob
SHA-1 and byte length: **190 files verified**, including every `.md` file in
each tag's `gcc/config/i386` directory. This avoids `gh api` raw-output control
character rendering: form feeds can become literal `^L`. All citations below
count LF characters, not Python `splitlines()` separators. Initial raw-output
copies and the verified blobs had identical LF counts.

Sources and scratch data were held only in the worktree directory
`.gcc-native-verification-tmp`, and removed by that exact path after checking.
The existing audit supplied claims to challenge, not source evidence.

The evaluated domain is successful fixed-x86-64 ABI preprocessing, the
GNU/Linux or MinGW build defaults used by the audit, default floating-point
target options, and fixed language/optimization flags. C++23 is the dialect
for the reported default values. A21 is read as supplying the **CPUID-visible**
baseline bits, consistently with the design's decision about masked baseline
bits. Other feature bits, usable extended state, vendor/model, tune and caches
can vary. There is no x86-64-v2 minimum, CX16 assumption, or inference from a
sweep of named processors.

For source citations, paths are relative to upstream `gcc/`. Unqualified
`i386-c.cc`, `i386-options.cc`, `i386.cc`, `i386.h`, `i386.opt`, `i386.md`,
`i386-modes.def`, `sync.md`, `sse.md`, and `cygming.h` mean `config/i386/<file>`.
`i386-common.cc`, `i386-isas.h`, and `cpuinfo.h` mean
`common/config/i386/<file>`. `c-cppbuiltin.cc`, `c-common.cc`, and `c-opts.cc`
mean `c-family/<file>`. Other paths are written explicitly.

## Verdicts and source chains

### B1 — baseline ISA and default math: confirmed at all three tags

MMX, SSE, SSE2 and FXSAVE are populated from their own CPUID bits, without
the AVX OSXSAVE/XCR0 usability gate. The ISA table maps these to `-mmmx`,
`-msse`, `-msse2`, and `-mfxsr`. With A21 the feature loop emits their positive
forms. Negative nonbaseline options propagate upward through ISA dependencies;
they do not clear a prerequisite baseline bit. Default 64-bit SSE math then
fixes both SSE math macros; `MMX_WITH_SSE` is `TARGET_64BIT && TARGET_SSE2`.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `cpuinfo.h:696-707`; `i386-isas.h:50-55,123`; `driver-i386.cc:840-861`; `i386-common.cc:191-220,483-510`; `i386-options.cc:2581-2615`; `i386.h:52,243-250`; `i386-c.cc:486-500,586-587,594-597,638-639` |
| 14.2 | `cpuinfo.h:761-772`; `i386-isas.h:50-55,123`; `driver-i386.cc:886-918`; `i386-common.cc:203-232,509-536`; `i386-options.cc:2854-2888`; `i386.h:52,248-255`; `i386-c.cc:536-550,639-640,647-650,691-692` |
| 15.2 | `cpuinfo.h:768-779`; `i386-isas.h:50-55,115`; `driver-i386.cc:897-924`; `i386-common.cc:209-238,517-544`; `i386-options.cc:2841-2875`; `i386.h:52,253-260`; `i386-c.cc:537-551,632-633,638-641,682-683` |

GCC 14/15's selective suppression of negative AVX10/AVX512 options does not
include these baseline options. The proof does not claim that 64-bit mode
repairs an explicit `-mno-sse2`; it does not.

### B2 — scalar layout and floating environment: confirmed at all three tags

The architecture table's sole `PTA_NO_80387` entry is Lakemont, which lacks
`PTA_64BIT`. Successful default 64-bit selections enable x87. The native
driver does not generate an x87-disable, soft-float or long-double-format
option. The long-double switches and Bionic/IAMCU defaults are ABI/build
inputs, not CPUID/tune inputs. Successful 64-bit configuration requires
128-bit **storage** for XFmode: `__SIZEOF_FLOAT80__` is therefore 16 even
though the default long-double precision is 80 bits. The endian hook reaches
`FLOAT_WORDS_BIG_ENDIAN`, which defaults to `WORDS_BIG_ENDIAN = 0`.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `i386-common.cc:1991-2276` (Lakemont at `1997-1998`); `i386-options.cc:2199-2205,2256-2266,2425-2435,2866-2878`; `i386-c.cc:817-829`; `i386-modes.def:24-38`; `i386.h:671-674,696`; `cppbuiltin.cc:186-189`; `targhooks.cc:609-612`; `defaults.h:925-927` |
| 14.2 | `i386-common.cc:2176-2476` (Lakemont at `2182-2183`); `i386-options.cc:2343-2349,2422-2432,2600-2610,3145-3157`; `i386-c.cc:893-920`; `i386-modes.def:24-38`; `i386.h:682-685,707`; `cppbuiltin.cc:186-189`; `targhooks.cc:619-622`; `defaults.h:935-937` |
| 15.2 | `i386-common.cc:2215-2492` (Lakemont at `2221-2222`); `i386-options.cc:2346-2352,2412-2422,2591-2601,3141-3153`; `i386-c.cc:895-922`; `i386-modes.def:24-38`; `i386.cc:26311-26316`; `i386.h:725`; `cppbuiltin.cc:186-189`; `targhooks.cc:632-635`; `defaults.h:927-929` |

GCC 15 selects the long-double machine mode through
`ix86_c_mode_for_floating_type`; its DF/TF/XF choice still reads only the
explicit long-double flags. The x87-enabling code is outside the B2 ranges
originally cited for GCC 14/15; the corrected ranges above close that gap.

### B3 — scalar atomics: confirmed at all three tags

QI/HI/SI CAS requires `TARGET_CMPXCHG`, whose architecture mask excludes only
i386. That architecture is rejected for 64-bit compilation. DI CAS is
available with `TARGET_64BIT` even without CX16. The frontend consequently
sets `have_swap[1,2,4,8]`, producing CAS macros equal to 1 and all the listed
scalar/pointer lock-free macros equal to 2. LP64 versus LLP64 changes some
type sizes but leaves them within this set. The test-and-set true value is
the unoverridden target default 1. Char8 macro presence follows the dialect
flag. TI CAS separately needs `TARGET_CX16` and remains V7.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `i386.h:42-43,466-467`; `i386-options.cc:721-725,2199-2205,2309-2311`; `sync.md:371-413`; `c-cppbuiltin.cc:665-792`; `target.def:6801-6805` |
| 14.2 | `i386.h:42-43,477-478`; `i386-options.cc:748-752,2343-2349`; `sync.md:371-413`; `c-cppbuiltin.cc:665-792`; `target.def:6989-6993` |
| 15.2 | `i386.h:42-43,499-500`; `i386-options.cc:751-755,2346-2352`; `sync.md:391-433`; `c-cppbuiltin.cc:656-783`; `target.def:7166-7170` |

### B4 — IEC 559 macros: confirmed at all three tags

The frontend starts at 2, checks the fixed SF/DF formats, fixed math flags,
and the exceptions/rounding hook. The two strict-C excess-precision and
contraction tests explicitly exclude C++. x86's hook returns
`TARGET_80387 || (TARGET_SSE && TARGET_SSE_MATH)`, true here. The complex
macro additionally checks the fixed complex-method flag. Both values are 2
at ordinary defaults; fast/unsafe math can select 0 without introducing a
native CPU dependency. This verifies the predefines, not every runtime
floating-point instruction's conformance.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `c-cppbuiltin.cc:823-909`; `i386.cc:23958-23965`; `i386.h:671-672`; `real.cc:3079-3100,3370-3391` |
| 14.2 | `c-cppbuiltin.cc:823-909`; `i386.cc:25524-25531`; `i386.h:682-683`; `real.cc:3091-3112,3382-3403` |
| 15.2 | `c-cppbuiltin.cc:814-900`; `i386.cc:25850-25857,26311-26316`; `targhooks.cc:306-311`; `real.cc:3105-3126,3396-3417` |

### B5 — default new alignment: confirmed at all three tags

The default C++17-or-later threshold becomes `malloc_alignment()/8`.
`malloc_alignment` takes the maximum of `MALLOC_ABI_ALIGNMENT` and
`max_align_t_align()`. The latter considers long long, long double, and
float128, not vectors. The default 64-bit XF layout supplies 128-bit
alignment, giving **16 bytes**. AVX-dependent `BIGGEST_ALIGNMENT` is not
the input to this computation. Explicit `-faligned-new` settings remain
separate command facts.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `cp/decl.cc:4809-4812`; `cp/init.cc:2933-2936`; `c-common.cc:8680-8687`; `defaults.h:825-827`; `i386-modes.def:25,37-38`; `i386-options.cc:2425-2435`; `c-cppbuiltin.cc:1109-1114` |
| 14.2 | `cp/decl.cc:4999-5002`; `cp/init.cc:2960-2963`; `c-common.cc:9106-9113`; `defaults.h:825-827`; `i386-modes.def:25,37-38`; `i386-options.cc:2600-2610`; `c-cppbuiltin.cc:1119-1124` |
| 15.2 | `cp/decl.cc:5165-5168`; `cp/init.cc:2973-2976`; `c-common.cc:9404-9411`; `defaults.h:813-815`; `i386-modes.def:25,37-38`; `i386-options.cc:2591-2601`; `c-cppbuiltin.cc:1118-1123` |

### B6 — extended float availability: confirmed at all three tags

The tree builder asks the floatn and scalar/libgcc mode hooks. In GCC 13,
SSE2 suffices for both HF and BF; TF is supported unconditionally. In GCC
14/15, HF/BF mode support is unconditional, but the x86 macro hook removes
the two C++ availability macros without SSE2. A21 satisfies that condition.
Neither F16C, AVX512FP16 nor AVX512BF16 appears in the availability predicates.
All five `__STDCPP_FLOAT{16,32,64,128}_T__` / `__STDCPP_BFLOAT16_T__` names
are 1 in C++23. Their absence in older dialects is fixed by the dialect.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `tree.cc:9496-9528`; `targhooks.cc:493-576`; `i386.cc:22473-22497`; `i386-modes.def:25-28`; `c-cppbuiltin.cc:1250-1276` |
| 14.2 | `tree.cc:9610-9642`; `targhooks.cc:503-586`; `i386.cc:23864-23888`; `i386-modes.def:25-28`; `c-cppbuiltin.cc:1283-1309`; `i386-c.cc:896-909` |
| 15.2 | `tree.cc:9740-9772`; `targhooks.cc:516-599`; `i386.cc:24110-24134`; `i386-modes.def:25-28`; `c-cppbuiltin.cc:1282-1308`; `i386-c.cc:898-911` |

The nearby libgcc-mode comment about requiring AVX512FP16 for moves is not
the type-availability predicate. The executable hook conditions, including
the GCC 13 SSE2 condition, are the relevant evidence.

### B7 — C++ evaluation method: confirmed at all three tags

With default SSE math, the target requests FLOAT (0), or FLOAT16 (16) with
AVX512FP16. This applies to both requested and implicit precision at the
defaults. C++ selects the C11 permitted-method set in `c-opts.cc`, in both
strict and GNU dialects. `c_c11_flt_eval_method` joins the result with FLOAT;
the join treats FLOAT16 as narrower, returning FLOAT. Thus
`__FLT_EVAL_METHOD__ = 0` for every ISA outcome in scope, including FP16.
The separately emitted TS macro does not pass through this clamp and varies
between 0 and 16.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `i386.cc:24286-24332`; `c-opts.cc:829-839`; `c-common.cc:8898-8972`; `c-cppbuiltin.cc:1227-1230`; default math in B1 |
| 14.2 | `i386.cc:25913-25959`; `c-opts.cc:872-882`; `c-common.cc:9324-9398`; `c-cppbuiltin.cc:1260-1263`; default math in B1 |
| 15.2 | `i386.cc:26239-26285`; `c-opts.cc:904-914`; `c-common.cc:9622-9696`; `c-cppbuiltin.cc:1259-1262`; default math in B1 |

### B8 — interference sizes: confirmed at all three tags

Both parameters are explicitly defaulted to **64**, independently of tune
costs and L1/L2 parameters. `SET_OPTION_IF_UNSET` checks the option-set flag
and assigns the value; it does not mark the option explicitly supplied.
I therefore also checked the later C++ initialization: it preserves any
nonzero internal interference value before considering a cache-line fallback.
The fallback cannot replace the x86 backend's 64. Native tuning emits only
`l1-cache-size`, `l1-cache-line-size`, and `l2-cache-size`; the native feature
table contains no interference-size option.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `opts.h:518-524`; `params.opt:345-356`; `i386-options.cc:2683-2696`; `cp/decl.cc:4973-5008`; `driver-i386.cc:45-60,434-448,840-861`; `c-cppbuiltin.cc:771-783` |
| 14.2 | `opts.h:528-534`; `params.opt:352-363`; `i386-options.cc:2956-2969`; `cp/decl.cc:5163-5198`; `driver-i386.cc:45-60,465-479,886-918`; `c-cppbuiltin.cc:771-783` |
| 15.2 | `opts.h:528-534`; `params.opt:364-375`; `i386-options.cc:2947-2960`; `cp/decl.cc:5210-5245`; `driver-i386.cc:46-61,466-480,897-924`; `c-cppbuiltin.cc:762-774` |

This establishes 64 for both `-march=native` and `-mtune=native`, including
their combination. The actual parameter variables are
`param_destruct_interfere_size` and `param_construct_interfere_size`.
Explicit interference parameters override these defaults; detected cache
parameters do not. The original B8 conclusion is correct, but its source
chain should include `opts.h` and the later `cp/decl.cc` guards.

### B9 — unconditional or explicit facts: confirmed at all three tags

HLE acquire/release are always the constants `1<<16` and `1<<17`; neither
tests HLE hardware. The asm flag-output macro is unconditional. The
speculation-safe-value predefine asks the default hook with `active=false`;
the unconditional x86 `speculation_barrier` pattern makes the answer true.
`__CET__` reads CF-protection flags, including hardened defaults in GCC
14/15. Its compatibility check is already true in 64-bit mode, independent
of SHSTK/IBT CPUID. The `__seg_fs`/`__seg_gs` strings register address-space
keywords and are not macro definitions.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `i386-c.cc:831-847,862-863`; `i386.h:2874-2875`; `c-cppbuiltin.cc:1571-1572`; `targhooks.cc:2555-2561`; `i386.md:25310-25315`; `i386-options.cc:2983-2991`; `c/c-decl.cc:12993-13007` |
| 14.2 | `i386-c.cc:922-938,953-954`; `i386.h:2959-2960`; `c-cppbuiltin.cc:1604-1605`; `targhooks.cc:2671-2677`; `i386.md:28042-28047`; `i386-options.cc:3262-3285`; `c/c-decl.cc:13526-13540` |
| 15.2 | `i386-c.cc:924-940,955-956`; `i386.h:3012-3013`; `c-cppbuiltin.cc:1606-1607`; `targhooks.cc:2759-2765`; `i386.md:29952-29957`; `i386-options.cc:3258-3281`; `c/c-decl.cc:13746-13760` |

### B10 — absent FMA spellings/modes: confirmed at all three tags

`mode_has_fma` handles SF, DF, KF, XF and TF, and returns false for HF/BF.
Thus FP16 hardware does not cause a fast-FMA FP16 predefine. x86's scalar
FMA patterns provide SF, DF and HF, not XF/TF/scalar BF. GCC 15's additional
BF patterns are vectors. I searched all fetched x86 machine descriptions,
including `mmx.md`, not just the cited `sse.md` iterator. Default long double
uses XF; float128 uses TF; float64x selects XF. Their fast-FMA macros remain
absent. The generic suffix builder uses lower-case `x`, and the default
floatn hook supplies no float128x mode.

| Tag | Exact evidence |
| --- | --- |
| 13.2 | `c-cppbuiltin.cc:71-105,315-319,1247-1275`; `sse.md:5245-5264`; `tree.cc:9285-9294`; `targhooks.cc:493-576`; long-double format in B2 |
| 14.2 | `c-cppbuiltin.cc:71-105,315-319,1280-1308`; `sse.md:5405-5424`; `tree.cc:9399-9408`; `targhooks.cc:503-586`; long-double format in B2 |
| 15.2 | `c-cppbuiltin.cc:71-105,315-319,1279-1307`; `sse.md:5807-5829`; `tree.cc:9518-9527`; `targhooks.cc:516-599`; `i386.cc:26311-26316` |

The `__FP_FAST_FMAL` conclusion specifically assumes the default long-double
format. See the command-scope qualification below before applying it to
`-mlong-double-64`.

### B11–B13 — additional classes present in HEAD

| Class | Verdict | GCC 13.2 evidence | GCC 14.2 evidence | GCC 15.2 evidence |
| --- | --- | --- | --- | --- |
| B11: old architecture/tune names | confirmed | `i386-c.cc:54-457,794-815`; `i386-options.cc:2199-2205,2319-2335`; `i386-common.cc:1991-2276` | `i386-c.cc:54-507,870-891`; `i386-options.cc:2343-2349,2485-2501`; `i386-common.cc:2176-2476` | `i386-c.cc:54-508,872-893`; `i386-options.cc:2346-2352,2475-2491`; `i386-common.cc:2215-2492` |
| B12: fixed ABI/unconditional facts | confirmed CPU-independence; refuted common GNU/Linux/MinGW code-model values | `i386-c.cc:458-480,794-815,829,843-844`; `i386-options.cc:2152-2163`; `cygming.h:55-56`; `config.gcc:2124-2125` | `i386-c.cc:508-530,870-891,920,934-935`; `i386-options.cc:2296-2307`; `cygming.h:55-56`; `config.gcc:2192-2193` | `i386-c.cc:509-531,872-893,922,936-937`; `i386-options.cc:2299-2310`; `cygming.h:57-58`; `config.gcc:2225-2226` |
| B13: APX inline-asm GPR32 flag | confirmed in 14/15; not applicable in 13 | option and macro absent | `i386-c.cc:754-755`; `i386.opt:1362-1364` | `i386-c.cc:742-743`; `i386.opt:1354-1356` |

For B11 I checked all 30 aliases mapping to the old processor enums in each
tag: none carries `PTA_64BIT`. Unsupported architecture selections fail;
unsupported tuning selections fail or, for a defaulted tune, fall back to
x86-64. These are not successful environments defining the retired old-CPU
macros. `i386` itself is emitted only in 32-bit mode, and IAMCU is an explicit
ABI input. B12's identity, ILP32, code-model, segment-capability and float128
size producers read ABI/options or constants. However, the default code
model is target-specific: 64-bit PE/COFF selects `CM_MEDIUM_PIC`, defining
`__code_model_medium__ = 1`, while the ordinary GNU/Linux default selects
small. The audit’s `medium = absent`, `small = 1` table is wrong for MinGW;
this does not make either name CPU-dependent. The B13 flag initializes to
zero and has no option in the native feature-emission table; APX_F detection
does not enable it.

## Adversarial driver, tune and option checks

I expanded the `_UNSET` macro dependency graph in `i386-common.cc`: 114
definitions in GCC 13, 123 in GCC 14, and 124 in GCC 15. Exactly the four
baseline-disable masks and `OPTION_MASK_ISA_GENERAL_REGS_ONLY_UNSET` reach
MMX/SSE/SSE2/FXSR. The latter is used for `-mgeneral-regs-only`, which has no
entry in `i386-isas.h` and is never generated by native detection. The
native-generated negative nonbaseline feature options therefore cannot
invalidate B1 or its consequences.

The exceptional aggregate mask is at `i386-common.cc:338-340` (13),
`361-363` (14), and `370-372` (15); its handler starts at `386`, `412`, and
`420`, respectively. The baseline feature options and the complete feature
loop are cited in B1. In particular, `-mno-sse3`, `-mno-avx`, and `-mno-xsave`
do not clear SSE2, while an explicit `-mno-sse2` does. This distinguishes
an A21-conforming native result from an unsupported explicit target command.

I also inspected the complete driver return construction and cache builder.
The return consists of cache options, the selected arch/tune name, and the
ISA-table feature options. There is no route emitting `-mfpmath`,
`-mlong-double-*`, `-faligned-new`, either interference parameter, CF-protection
flags, or the APX inline-asm syntax option. Tuning can change prefetch/cache
defaults and scheduling choices, but not any of the default-scope B values.

## V-class sample: 25 retained names really vary

These are source-derived pairs of possible native environments, not measured
macro dumps. For each ISA sample, the relevant nonbaseline feature can be
absent on an x86-64 baseline machine and present on an appropriate later
machine, retaining any prerequisites and OS extended-state support. The
driver table/loop in B1 converts that detection to options. Hence each sample
has two outcomes while preserving A21 and the fixed ABI. No claim is made
that arbitrary combinations of V values are jointly achievable.

For the first 17 rows, the per-tag evidence column is the exact defining
line in `i386-c.cc`; each ISA condition immediately precedes its definition.

| Name | Class; differing outcomes | 13.2 | 14.2 | 15.2 |
| --- | --- | --- | --- | --- |
| `__SSE3__` | V1; absent / 1 (SSE3) | `497` | `547` | `548` |
| `__SSSE3__` | V1; absent / 1 (SSSE3) | `499` | `549` | `550` |
| `__SSE4_1__` | V1; absent / 1 (SSE4.1) | `501` | `551` | `552` |
| `__SSE4_2__` | V1; absent / 1 (SSE4.2) | `503` | `553` | `554` |
| `__AVX__` | V1; absent / 1 (usable AVX) | `511` | `561` | `562` |
| `__AVX2__` | V1; absent / 1 (usable AVX2) | `513` | `563` | `564` |
| `__AVX512F__` | V1; absent / 1 (usable AVX512F) | `515` | `565` | `566` |
| `__AVX512FP16__` | V1; absent / 1 (usable AVX512FP16) | `637` | `690` | `681` |
| `__F16C__` | V1; absent / 1 (F16C) | `579` | `632` | `625` |
| `__POPCNT__` | V1; absent / 1 (POPCNT) | `573` | `626` | `619` |
| `__BMI__` | V1; absent / 1 (BMI) | `563` | `616` | `609` |
| `__BMI2__` | V1; absent / 1 (BMI2) | `565` | `618` | `611` |
| `__AES__` | V1; absent / 1 (AES ISA support) | `505` | `555` | `556` |
| `__haswell__` | V2; Haswell 1 / Zen absent | `179` | `187` | `191` |
| `__znver1__` | V2; Zen 1 / Haswell absent | `125` | `125` | `125` |
| `__tune_haswell__` | V3; Haswell tune 1 / Zen tune absent | `380` | `415` | `419` |
| `__tune_znver1__` | V3; Zen tune 1 / Haswell tune absent | `341` | `370` | `371` |
| `__FLT_EVAL_METHOD_TS_18661_3__` | V4; 0 / 16 with AVX512FP16 | `c-cppbuiltin.cc:1229-1230`; B7 | `c-cppbuiltin.cc:1262-1263`; B7 | `c-cppbuiltin.cc:1261-1262`; B7 |
| `__BIGGEST_ALIGNMENT__` | V5; 16 / 32 / 64 bytes | `i386.h:771-772`; `cppbuiltin.cc:164-165` | `i386.h:788-790`; `cppbuiltin.cc:164-165` | `i386.h:806-808`; `cppbuiltin.cc:164-165` |
| `__FP_FAST_FMA` | V6; absent / 1, DF FMA | `c-cppbuiltin.cc:1242-1246`; B10 | `c-cppbuiltin.cc:1275-1279`; B10 | `c-cppbuiltin.cc:1274-1278`; B10 |
| `__FP_FAST_FMAF` | V6; absent / 1, SF FMA | `c-cppbuiltin.cc:1236`; B10 | `c-cppbuiltin.cc:1269`; B10 | `c-cppbuiltin.cc:1268`; B10 |
| `__FP_FAST_FMAF32` | V6; absent / 1, SF FMA | `c-cppbuiltin.cc:1263-1268`; B10 | `c-cppbuiltin.cc:1296-1301`; B10 | `c-cppbuiltin.cc:1295-1300`; B10 |
| `__FP_FAST_FMAF64` | V6; absent / 1, DF FMA | `c-cppbuiltin.cc:1263-1268`; B10 | `c-cppbuiltin.cc:1296-1301`; B10 | `c-cppbuiltin.cc:1295-1300`; B10 |
| `__FP_FAST_FMAF32x` | V6; absent / 1, DF FMA | `targhooks.cc:501-505`; B10 | `targhooks.cc:511-515`; B10 | `targhooks.cc:524-528`; B10 |
| `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16` | V7; absent / 1 with CX16 | `sync.md:399-413`; `c-cppbuiltin.cc:733-736`; B3 | `sync.md:399-413`; `c-cppbuiltin.cc:733-736`; B3 | `sync.md:419-433`; `c-cppbuiltin.cc:724-727`; B3 |

The CPUID producers for the ISA sample are `cpuinfo.h:709-857` (13),
`774-924` (14), and `781-921` (15). The corresponding option mappings are in
`i386-isas.h:52-69`, with F16C at `120` (13/14), `112` (15), and AVX512FP16
at `172` (13/14), `162` (15). For architecture/tune examples, the native driver
selects Haswell at `driver-i386.cc:642-644` (13), `683-684` (14), and
`691-692` (15); Zen is selected at `787-789`, `827-829`, and
`835-837`. The CPU detector also names Haswell at `cpuinfo.h:433-435`,
`449-451`, and `444-446`. Those are reachable detections, not merely accepted
spellings of `-march`/`-mtune`.

V5 needs AVX512F and, in **both GCC 14 and GCC 15**, EVEX512 for its 64-byte
branch. This version-detail correction does not change its varying status.
Scalar SF/DF FMA needs SSE math and one of FMA/FMA4/AVX512F; the predicate
does not require a tuned throughput threshold. Every sampled V name should
remain in the model.

## Disagreements, proof additions and proposed corrections

1. **B2 citations omit the x87-enable block in GCC 14/15.** The audit's
   `i386-options.cc:2375-2423` and `2365-2413` stop before the relevant code.
   Add/extend to `2422-2432` for 14 and `2412-2422` for 15. The default
   `_SOFT_FLOAT` conclusion is nevertheless confirmed by those blocks and
   the full processor-alias table.
2. **B8's original chain omits a later writer.** Add `opts.h:518-524` (13),
   `528-534` (14/15), and `cp/decl.cc:4973-5008`, `5163-5198`, `5210-5245`.
   The frontend can derive interference sizes from the L1 cache line only
   when its parameter is still zero; x86 already set 64. This is a proof
   completion, not a proposal to restore either name to V.
3. **V5 understates GCC 14's EVEX512 condition.** Replace “GCC 15 also uses
   EVEX512” with “GCC 14 and GCC 15 also require EVEX512 for the 64-byte
   branch.” Evidence: `i386.h:788-790` in 14 and `806-808` in 15. Keep V5.
4. **B12's common code-model defaults are wrong for MinGW.** Split the
   table values by target: ordinary GNU/Linux has `__code_model_small__ = 1`
   and medium absent; MinGW x86-64 defaults have `__code_model_medium__ = 1`
   and small absent. `config.gcc:2124-2125` (13), `2192-2193` (14), and
   `2225-2226` (15) select `i386/cygming.h` for MinGW.
   `cygming.h:55-56` (13/14), `57-58` (15) sets
   `TARGET_PECOFF = 1`. The default branch in
   `i386-options.cc:2152-2163`, `2296-2307`, `2299-2310` then selects
   `CM_MEDIUM_PIC`; the B12 macro switch emits the medium name. The existing
   Timus GCC 13 and Codeforces GCC 14 snapshots also contain medium = 1
   (`data/judges/timus-gcc13-cpp23-predefined.txt:575` and
   `data/judges/codeforces-gcc14-cpp23-predefined.txt:440`), corroborating
   the source chain without a new compiler run. Correct the audit and model
   header values, but keep both names outside the CPU dependency model.
5. **Make B10's long-double restriction explicit alongside B1/B7's math
   restriction.** The audit's blanket reference to fixed explicit command
   inputs must not be read as a proof for every such input. With the same
   explicit `-mlong-double-64` on both machines, long double uses DFmode and
   `__FP_FAST_FMAL` follows CPU-dependent DF FMA availability. Evidence:
   `i386.h:673-674` (13), `684-685` (14), `i386.cc:26311-26316` (15), and
   the B10 emitter/pattern chain. Similarly, fixed `-mfpmath=both` can give
   implicit UNPREDICTABLE without AVX512FP16 and FLOAT16 with it, so the C11
   clamp does not establish B7 invariance for that option. Proposed wording:
   “B7 and the FMAL part of B10 require the audited default fpmath and
   long-double format; target overrides need a separate dependency audit.”
   These are boundaries of the stated default-scope verdict, not default
   native counterexamples. Do not admit these options as inert based on A21.

There is no disagreement requiring a default-scope B name to be restored to
the model. The report proposes no further removals from the V classes and
does not change captures, models, classifiers or code.

## Verification performed and limits

Independent Git blob/size verification passed for all 190 source files.
The option-mask dependency checks passed at each tag, including the explicit
general-registers-only exception described above. The old-processor table
check found 30 relevant aliases per tag and exactly one `PTA_NO_80387` entry
per table, Lakemont. All 25 V samples were checked against their tagged
producers and their source variation chains.

I also compared the parent-commit inventories with HEAD: `329 = 97 + 232`
(GCC 13), `376 = 112 + 264` (14), and `363 = 98 + 265` (15). Every removed
row is recorded in the corresponding baseline-fixed inventory, no retained
row overlaps it, and no new active row was introduced. Report citations were
checked against the independently fetched, LF-numbered source files.

This is a source review. No execution or build of the three tagged x86
compilers, compiler-preset sampling, project build, or project runtime test
suite is claimed. Checks were lightweight local source/inventory assertions
and report validation; they do not prove unexamined compiler configurations
or options. Only this verification report was added. Temporary source data
was deleted; nothing was staged, committed or pushed.
