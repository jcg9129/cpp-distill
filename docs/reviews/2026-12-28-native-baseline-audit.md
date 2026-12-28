# Native baseline source audit (PR 4, step 2)

Date: 2026-12-28. Trust assumption: **A21 (`x86-64-baseline`)**, approved by
the user on this date. This is a source audit, not a CPU sampling argument.
A20 already identifies a shelved 2026-12-05 proposal in repository history;
A21 is the next unused identifier. The reduced two-column model files have
audit revision 2.

The judge supplies CMOV, CX8, FPU, FXSR, MMX, OSFXSR, SCE, SSE and SSE2;
TARGET_64BIT and the remaining ABI are fixed by the triple/profile. Other
CPUID bits (including CX16, SSE3, and XSAVE), vendor/family/model, cache
parameters and tune may vary. We consider successful preprocessing outcomes;
a driver selection rejected for lacking x86-64 is not another macro environment.
Explicit command options and language/build defaults remain fixed for each
comparison; values below give the GNU/Linux/MinGW C++23 defaults, not overrides
of `-mfpmath`, `-faligned-new`, `-fcf-protection`, `--param`, or `-D`/`-U`.
The supported command classifier keeps the default fpmath; arbitrary target
flags such as `-mfpmath=both` or `-mno-sse2` are outside that contract and must
not be admitted as inert options on the strength of this audit.

| GCC tag | Peeled commit | Original names | Moved | Remaining |
| --- | --- | ---: | ---: | ---: |
| [`releases/gcc-13.2.0`](https://github.com/gcc-mirror/gcc/tree/releases/gcc-13.2.0/gcc) | `c891d8dc23e1a46ad9f3e757d09e57b500d40044` | 329 | 97 | 232 |
| [`releases/gcc-14.2.0`](https://github.com/gcc-mirror/gcc/tree/releases/gcc-14.2.0/gcc) | `04696df09633baf97cdbbdd6e9929b9d472161d3` | 376 | 112 | 264 |
| [`releases/gcc-15.2.0`](https://github.com/gcc-mirror/gcc/tree/releases/gcc-15.2.0/gcc) | `5115c7e447fc07457443df874bf57840e8316d5f` | 363 | 98 | 265 |

## Proofs for the moved names

All line numbers count LF newlines in the tagged upstream files, not form-feed
page separators. Paths are relative to `gcc/`: `i386-*`, `sync.md`, `sse.md`,
`i386.h` and `i386.opt` are in `config/i386/`; `i386-common.cc`, `i386-isas.h`
and `cpuinfo.h` are in `common/config/i386/`; `c-*` are in `c-family/`;
`decl.cc` and `init.cc` are in `cp/`. The source chains below also appear in
each model header; every moved name has its value, proof ID and A21 there.
The complete per-name table below supplies the per-version disposition.

- **B1 — baseline ISA and math.** `cpuinfo.h` sets MMX/SSE/SSE2/FXSAVE from
  their individual CPUID bits. A21 supplies all four. `i386-isas.h` maps them
  to `-mmmx`, `-msse`, `-msse2`, `-mfxsr`; the driver's feature loop emits each
  positive option when present and normally `-mno-*` otherwise. GCC 14/15
  suppress selected negative AVX10/AVX512 options to avoid conflict warnings;
  none of these exceptions affects the four baseline options. Its negative options
  for nonbaseline features do not clear these bits: the common option masks
  propagate disabling from lower to higher ISA levels, not the reverse.
  In particular `-mno-sse3` leaves SSE2 enabled. GCC *does honor* an explicitly
  negative SSE2 flag in 64-bit mode: neither the PTA preset application nor
  the 64-bit default overrides an explicit ISA bit. The proof therefore uses
  A21, not a claim that GCC unconditionally forces SSE2. Default fpmath is
  `FPMATH_SSE` with TARGET_64BIT and SSE; fast-math also chooses SSE with SSE2.
  The driver emits no fpmath option. MMX_WITH_SSE is exactly 64BIT && SSE2.
- **B2 — scalar layout and floating environment.** `_SOFT_FLOAT` follows
  TARGET_80387; the only preset with PTA_NO_80387 is 32-bit Lakemont and the
  driver emits no x87-disable option. The explicit-flag/64-bit override code
  leaves x87 enabled. Long-double format switches are explicit ABI options
  (the Bionic/IAMCU defaults depend on build/ABI, not CPU). XFmode storage is
  16 bytes because 64-bit requires 128-bit long-double storage; the float80
  macro reports that mode size, not the long-double precision. Floating word
  order uses the default target hook, FLOAT_WORDS_BIG_ENDIAN = WORDS_BIG_ENDIAN
  = 0. None of these consults a cache or tune choice.
- **B3 — scalar atomics.** QI/HI/SI compare-and-swap patterns require
  TARGET_CMPXCHG, false only for the i386 processor mask; that architecture is
  rejected in 64-bit mode. DI CAS is enabled by TARGET_64BIT independently
  of CX16. The common frontend consequently sets have_swap[1,2,4,8] and every
  scalar/pointer lock-free macro to 2 for both LP64 and LLP64. The char8 macro's
  presence follows `flag_char8_t`. The test-and-set hook defaults to 1 in
  `target.def`; x86 does not override it. The 16-byte CAS iterator separately
  requires TARGET_CMPXCHG16B = TARGET_CX16, so that name stays varying.
- **B4 — IEC semantics.** The common code checks fixed SF/DF formats and
  explicit language/math flags; its strict-C excess-precision check does not
  apply to C++. The x86 exceptions/rounding hook returns x87 || (SSE && SSE_MATH),
  true with the baseline. Both macros are 2 at ordinary defaults, or fixed
  values selected by explicit math flags; no nonbaseline bit or tune enters.
- **B5 — default new alignment.** `aligned_new_threshold` comes from the
  explicit option, or `malloc_alignment()/BITS_PER_UNIT` in C++17 and later.
  That takes the maximum of MALLOC_ABI_ALIGNMENT and max_align_t alignment;
  the latter inspects only long long, long double and float128 scalar types.
  Their fixed x86-64 ABI alignment yields 16 bytes. It does *not* use
  BIGGEST_ALIGNMENT's AVX-dependent vector maximum.
- **B6 — extended float availability.** Tree creation uses the target
  floatn-mode/scalar-mode hooks. x86 supports TF unconditionally, SF/DF by
  their scalar ABI formats, and HF/BF with SSE2 in GCC 13. GCC 14/15 allow
  scalar HF/BF unconditionally but explicitly undefine the two availability
  macros when SSE2 is absent. SSE2 suffices in all three versions; neither
  F16C, AVX512FP16 nor AVX512BF16 is required for these software-backed types.
  All five macros are 1 in C++23 (absent in earlier dialects).
- **B7 — C++ evaluation method.** SSE math gives FLOAT (0), or FLOAT16 (16)
  when AVX512FP16 is enabled. `c-opts.cc` chooses the C11 permitted methods
  for C++ (strict and GNU); `c_c11_flt_eval_method` joins with FLOAT, clamping
  FLOAT16 to 0. Thus `__FLT_EVAL_METHOD__` is fixed at 0 at defaults, while
  the separately emitted TS macro remains variable (0/16). This distinction
  prevents an incorrect removal of both evaluation-method macros.
- **B8 — interference sizes.** x86 sets both interference parameters to 64
  with SET_OPTION_IF_UNSET, separately from its L1/L2 cache defaults. The driver
  emits only l1-cache-size, l1-cache-line-size and l2-cache-size measurements,
  and only in its tune path. It never sets either interference parameter.
  The common frontend reads the interference parameters directly. Therefore
  both macros are fixed at 64 under `-march=native` *and* `-mtune=native`.
  Explicit `--param` settings remain fixed command inputs. This contradicts
  the task's tentative expectation that these two macros vary with the cache.
- **B9 — unconditional/explicit facts.** HLE memory-order constants are
  unconditional integer constants, not tests of HLE hardware; flag-output
  support is unconditional. The speculation-safe-value macro tests the
  default hook with `active=false`; x86 supplies an unconditional
  speculation_barrier pattern. `__CET__` reads CF-protection/hardened command flags with a compatibility
  check fixed true by TARGET_64BIT, not SHSTK/IBT CPUID. `__seg_fs` and `__seg_gs` register C address-space
  keywords; these strings are not preprocessor macro definitions.
- **B10 — absent FMA spellings/modes.** FMA macros require `mode_has_fma`.
  The frontend mode_has_fma switch considers SF, DF, KF, XF and TF,
  and defaults to false for HF/BF, even with native FP16 instructions.
  The only scalar FMA modes in the x86 fma pattern iterator are SF, DF and HF;
  neither XF, TF nor scalar BF has a pattern (GCC 15 adds *vector* BF only).
  Thus float16/long-double/float128/float64x/bfloat16 FMA macros are absent. The
  generic suffix builder uses lower-case `x`; upper-case X aliases are never emitted,
  and no float128x tree exists on x86. Float/float32/double/float64/float32x
  FMA names remain CPU-dependent.
- **B11 — 32-bit-only architecture/tune names.** The complete processor
  alias table gives these processors no PTA_64BIT; architecture selection
  rejects them and tune selection rejects or replaces the default with
  x86-64. Their target-macro switch cases are therefore unreachable for a
  successful fixed-64-bit outcome. `i386` is emitted only in !TARGET_64BIT.
  IAMCU is an explicit ABI option, not something native detection emits.
- **B12 — ABI/unconditional facts already excluded in 13/15.** Apply the
  same source proof to GCC 14: TARGET_64BIT identity, TARGET_X32 ILP32 names,
  ix86_cmodel selected by explicit ABI options, unconditional segment
  capability macros and sizeof(float128). This moves 14 additional names
  out of GCC 14's previously broader inventory.
- **B13 — explicit APX assembly syntax.** The GPR32 inline-asm macro reads
  ix86_apx_inline_asm_use_gpr32, an explicit flag initialized to 0. It does not
  test APX_F; the native feature table emits no such option. Absent by default.

### Exact evidence by version

Each row is one complete chain; B1's driver and option-mask reasoning applies
to the other chains too. The full processor alias tables in B11 establish the
absence of PTA_NO_80387 on 64-bit selections as well as the old-CPU exclusions.

| Proof | GCC 13.2 | GCC 14.2 | GCC 15.2 |
| --- | --- | --- | --- |
| B1 | `i386-c.cc:486-500`<br>`i386-c.cc:586-587`<br>`i386-c.cc:594-597`<br>`i386-c.cc:638-639`<br>`i386.h:52`<br>`i386.h:249-250`<br>`i386-options.cc:2581-2615`<br>`i386-common.cc:191-217`<br>`i386-common.cc:483-508`<br>`i386-isas.h:51-55`<br>`i386-isas.h:123`<br>`cpuinfo.h:698-707`<br>`driver-i386.cc:840-861` | `i386-c.cc:536-550`<br>`i386-c.cc:639-640`<br>`i386-c.cc:647-650`<br>`i386-c.cc:691-692`<br>`i386.h:52`<br>`i386.h:254-255`<br>`i386-options.cc:2854-2888`<br>`i386-common.cc:203-229`<br>`i386-common.cc:509-534`<br>`i386-isas.h:51-55`<br>`i386-isas.h:123`<br>`cpuinfo.h:763-772`<br>`driver-i386.cc:886-918` | `i386-c.cc:537-551`<br>`i386-c.cc:632-633`<br>`i386-c.cc:638-641`<br>`i386-c.cc:682-683`<br>`i386.h:52`<br>`i386.h:259-260`<br>`i386-options.cc:2841-2875`<br>`i386-common.cc:209-235`<br>`i386-common.cc:517-542`<br>`i386-isas.h:51-55`<br>`i386-isas.h:115`<br>`cpuinfo.h:770-779`<br>`driver-i386.cc:897-924` |
| B2 | `i386-c.cc:817-829`<br>`i386-options.cc:2218-2266`<br>`i386-options.cc:2424-2436`<br>`i386-options.cc:2865-2880`<br>`i386-modes.def:37`<br>`cppbuiltin.cc:186-189`<br>`targhooks.cc:609-612`<br>`defaults.h:925-927`<br>`i386.h:696` | `i386-c.cc:893-921`<br>`i386-options.cc:2375-2423`<br>`i386-options.cc:2599-2611`<br>`i386-options.cc:3144-3159`<br>`i386-modes.def:37`<br>`cppbuiltin.cc:186-189`<br>`targhooks.cc:619-622`<br>`defaults.h:935-937`<br>`i386.h:707` | `i386-c.cc:895-923`<br>`i386-options.cc:2365-2413`<br>`i386-options.cc:2590-2602`<br>`i386-options.cc:3140-3155`<br>`i386-modes.def:37`<br>`cppbuiltin.cc:186-189`<br>`targhooks.cc:632-635`<br>`defaults.h:927-929`<br>`i386.h:725` |
| B3 | `c-cppbuiltin.cc:665-792`<br>`sync.md:371-416`<br>`i386-options.cc:721-726`<br>`i386-options.cc:2199-2206`<br>`target.def:6801-6805` | `c-cppbuiltin.cc:665-792`<br>`sync.md:371-416`<br>`i386-options.cc:748-753`<br>`i386-options.cc:2343-2350`<br>`target.def:6989-6993` | `c-cppbuiltin.cc:656-783`<br>`sync.md:391-436`<br>`i386-options.cc:751-756`<br>`i386-options.cc:2346-2353`<br>`target.def:7166-7170` |
| B4 | `c-cppbuiltin.cc:823-909`<br>`i386.cc:23958-23965` | `c-cppbuiltin.cc:823-909`<br>`i386.cc:25524-25531` | `c-cppbuiltin.cc:814-900`<br>`i386.cc:25850-25857` |
| B5 | `c-cppbuiltin.cc:1109-1114`<br>`decl.cc:4809-4812`<br>`init.cc:2933-2936`<br>`c-common.cc:8680-8687`<br>`defaults.h:825-827`<br>`i386-modes.def:37-38` | `c-cppbuiltin.cc:1119-1124`<br>`decl.cc:4999-5002`<br>`init.cc:2960-2963`<br>`c-common.cc:9106-9113`<br>`defaults.h:825-827`<br>`i386-modes.def:37-38` | `c-cppbuiltin.cc:1118-1123`<br>`decl.cc:5165-5168`<br>`init.cc:2973-2976`<br>`c-common.cc:9404-9411`<br>`defaults.h:813-815`<br>`i386-modes.def:37-38` |
| B6 | `c-cppbuiltin.cc:1246-1276`<br>`tree.cc:9496-9531`<br>`targhooks.cc:493-574`<br>`i386.cc:22473-22485`<br>`i386.cc:22489-22499`<br>`i386-modes.def:25-28` | `c-cppbuiltin.cc:1279-1309`<br>`tree.cc:9610-9645`<br>`targhooks.cc:503-584`<br>`i386.cc:23864-23876`<br>`i386.cc:23880-23890`<br>`i386-modes.def:25-28`<br>`i386-c.cc:895-910` | `c-cppbuiltin.cc:1278-1308`<br>`tree.cc:9740-9775`<br>`targhooks.cc:516-597`<br>`i386.cc:24110-24122`<br>`i386.cc:24126-24136`<br>`i386-modes.def:25-28`<br>`i386-c.cc:897-912` |
| B7 | `c-cppbuiltin.cc:1227-1230`<br>`c-opts.cc:832-839`<br>`c-common.cc:8898-8963`<br>`i386.cc:24286-24339`<br>`c-common.cc:8964-8975` | `c-cppbuiltin.cc:1260-1263`<br>`c-opts.cc:875-882`<br>`c-common.cc:9324-9389`<br>`i386.cc:25913-25966`<br>`c-common.cc:9390-9401` | `c-cppbuiltin.cc:1259-1262`<br>`c-opts.cc:907-914`<br>`c-common.cc:9622-9687`<br>`i386.cc:26239-26292`<br>`c-common.cc:9688-9699` |
| B8 | `i386-options.cc:2684-2697`<br>`c-cppbuiltin.cc:771-784`<br>`driver-i386.cc:45-62`<br>`driver-i386.cc:434-449` | `i386-options.cc:2957-2970`<br>`c-cppbuiltin.cc:771-784`<br>`driver-i386.cc:45-62`<br>`driver-i386.cc:465-480` | `i386-options.cc:2948-2961`<br>`c-cppbuiltin.cc:762-775`<br>`driver-i386.cc:46-63`<br>`driver-i386.cc:466-481` |
| B9 | `i386-c.cc:831-847`<br>`i386.h:2874-2875`<br>`c-cppbuiltin.cc:1571-1572`<br>`targhooks.cc:2555-2563`<br>`i386.md:25310-25315`<br>`i386-c.cc:862-863`<br>`i386-c.cc:846-847`<br>`i386-options.cc:2983-2991`<br>`c/c-decl.cc:12993-13007` | `i386-c.cc:922-938`<br>`i386.h:2959-2960`<br>`c-cppbuiltin.cc:1604-1605`<br>`targhooks.cc:2671-2679`<br>`i386.md:28042-28047`<br>`i386-c.cc:953-954`<br>`i386-c.cc:937-938`<br>`i386-options.cc:3262-3288`<br>`c/c-decl.cc:13526-13540` | `i386-c.cc:924-940`<br>`i386.h:3012-3013`<br>`c-cppbuiltin.cc:1606-1607`<br>`targhooks.cc:2759-2767`<br>`i386.md:29952-29957`<br>`i386-c.cc:955-956`<br>`i386-c.cc:939-940`<br>`i386-options.cc:3258-3284`<br>`c/c-decl.cc:13746-13760` |
| B10 | `c-cppbuiltin.cc:71-106`<br>`c-cppbuiltin.cc:315-320`<br>`c-cppbuiltin.cc:1263-1268`<br>`sse.md:5245-5265`<br>`tree.cc:9285-9295` | `c-cppbuiltin.cc:71-106`<br>`c-cppbuiltin.cc:315-320`<br>`c-cppbuiltin.cc:1296-1301`<br>`sse.md:5405-5425`<br>`tree.cc:9399-9409` | `c-cppbuiltin.cc:71-106`<br>`c-cppbuiltin.cc:315-320`<br>`c-cppbuiltin.cc:1295-1300`<br>`sse.md:5807-5827`<br>`tree.cc:9518-9528` |
| B11 | `i386-c.cc:54-457`<br>`i386-options.cc:2199-2206`<br>`i386-options.cc:2319-2338`<br>`i386-common.cc:1991-2276` | `i386-c.cc:54-507`<br>`i386-options.cc:2343-2350`<br>`i386-options.cc:2485-2504`<br>`i386-common.cc:2176-2476` | `i386-c.cc:54-508`<br>`i386-options.cc:2346-2353`<br>`i386-options.cc:2475-2494`<br>`i386-common.cc:2215-2492` |
| B12 | `i386-c.cc:458-483`<br>`i386-c.cc:794-817`<br>`i386-c.cc:843-844`<br>`i386-c.cc:829` | `i386-c.cc:508-533`<br>`i386-c.cc:870-893`<br>`i386-c.cc:934-935`<br>`i386-c.cc:920` | `i386-c.cc:509-534`<br>`i386-c.cc:872-895`<br>`i386-c.cc:936-937`<br>`i386-c.cc:922` |
| B13 | not in this release | `i386-c.cc:754-755`<br>`i386.opt:1362-1364` | `i386-c.cc:742-743`<br>`i386.opt:1354-1356` |

## Names kept and why

Every name marked V in the disposition table remains an unknown model row;
this is still an overapproximation of possible combinations, not a claim that
all combinations are jointly achievable. No named-CPU sweep narrows it.

| ID | Reason |
| --- | --- |
| V1 | ISA mask in i386-c.cc; a nonbaseline CPUID bit or an ISA dependency can change it. The driver emits both positive and negative ISA options from i386-isas.h. |
| V2 | Architecture-name switch in i386-c.cc; native CPU identification can select different 64-bit processors. |
| V3 | Tune-name switch in i386-c.cc; native identification/default tuning can select different 64-bit processors. |
| V4 | TS evaluation method: AVX512FP16 changes 0 to 16; the C11 clamp applies only to the other macro. |
| V5 | BIGGEST_ALIGNMENT: AVX/AVX512 change 16 to 32/64 bytes (GCC 14 and 15 also require EVEX512 for the 64-byte branch). |
| V6 | Scalar SF/DF FMA needs FMA/FMA4/AVX512F; float32x uses DF. The frontend emits no HF/BF fast-FMA macro. |
| V7 | 16-byte CAS needs CX16. A hypervisor may mask it independently of the approved baseline. |

Mask producers and switches are fully enumerated in each `i386-c.cc` up to
`ix86_target_macros_internal`'s closing brace, and the feature emission loop
cited in B1 consumes the complete `i386-isas.h` table. GCC 14/15 do not impose
an x86-64-v2 or later minimum on native detection: `host_detect_local_cpu`
returns a detected processor name plus independent feature options. The
x86-64-v2/v3/v4 entries are named presets, not fallback native defaults; option
override chooses plain x86-64 only when no architecture is supplied.
Masking SSE3 or CX16 therefore still matters. For V5, see `i386.h`'s
BIGGEST_ALIGNMENT definition and `cppbuiltin.cc`'s corresponding emission;
for V4/V6/V7 see B7/B10/B3 respectively.

## Per-name, per-version disposition

`B*:value` means baseline-fixed under A21, removed if it was in that version's
original inventory; `V*` means retained. A dash means the name was not in that
version's original model. Values are defaults subject to the fixed command
qualifications above. This table covers **every original model row**, including
names with no libstdc++ occurrence; it is not just the header-positive subset.

| Name | GCC 13.2 | GCC 14.2 | GCC 15.2 |
| --- | --- | --- | --- |
| `_ILP32` | — | `B12:absent` | — |
| `_SOFT_FLOAT` | `B2:absent` | `B2:absent` | `B2:absent` |
| `__3dNOW_A__` | V1 | V1 | V1 |
| `__3dNOW__` | V1 | V1 | V1 |
| `__ABM__` | V1 | V1 | V1 |
| `__ADX__` | V1 | V1 | V1 |
| `__AES__` | V1 | V1 | V1 |
| `__AMX_AVX512__` | — | — | V1 |
| `__AMX_BF16__` | V1 | V1 | V1 |
| `__AMX_COMPLEX__` | V1 | V1 | V1 |
| `__AMX_FP16__` | V1 | V1 | V1 |
| `__AMX_FP8__` | — | — | V1 |
| `__AMX_INT8__` | V1 | V1 | V1 |
| `__AMX_MOVRS__` | — | — | V1 |
| `__AMX_TF32__` | — | — | V1 |
| `__AMX_TILE__` | V1 | V1 | V1 |
| `__AMX_TRANSPOSE__` | — | — | V1 |
| `__APX_F__` | — | V1 | V1 |
| `__APX_INLINE_ASM_USE_GPR32__` | — | `B13:absent` | `B13:absent` |
| `__ATOMIC_HLE_ACQUIRE` | `B9:65536` | `B9:65536` | `B9:65536` |
| `__ATOMIC_HLE_RELEASE` | `B9:131072` | `B9:131072` | `B9:131072` |
| `__AVX10_1_256__` | — | V1 | V1 |
| `__AVX10_1_512__` | — | V1 | — |
| `__AVX10_1__` | — | V1 | V1 |
| `__AVX10_2__` | — | — | V1 |
| `__AVX2__` | V1 | V1 | V1 |
| `__AVX5124FMAPS__` | V1 | V1 | — |
| `__AVX5124VNNIW__` | V1 | V1 | — |
| `__AVX512BF16__` | V1 | V1 | V1 |
| `__AVX512BITALG__` | V1 | V1 | V1 |
| `__AVX512BW__` | V1 | V1 | V1 |
| `__AVX512CD__` | V1 | V1 | V1 |
| `__AVX512DQ__` | V1 | V1 | V1 |
| `__AVX512ER__` | V1 | V1 | — |
| `__AVX512FP16__` | V1 | V1 | V1 |
| `__AVX512F__` | V1 | V1 | V1 |
| `__AVX512IFMA__` | V1 | V1 | V1 |
| `__AVX512PF__` | V1 | V1 | — |
| `__AVX512VBMI2__` | V1 | V1 | V1 |
| `__AVX512VBMI__` | V1 | V1 | V1 |
| `__AVX512VL__` | V1 | V1 | V1 |
| `__AVX512VNNI__` | V1 | V1 | V1 |
| `__AVX512VP2INTERSECT__` | V1 | V1 | V1 |
| `__AVX512VPOPCNTDQ__` | V1 | V1 | V1 |
| `__AVXIFMA__` | V1 | V1 | V1 |
| `__AVXNECONVERT__` | V1 | V1 | V1 |
| `__AVXVNNIINT16__` | — | V1 | V1 |
| `__AVXVNNIINT8__` | V1 | V1 | V1 |
| `__AVXVNNI__` | V1 | V1 | V1 |
| `__AVX__` | V1 | V1 | V1 |
| `__BIGGEST_ALIGNMENT__` | V5 | V5 | V5 |
| `__BMI2__` | V1 | V1 | V1 |
| `__BMI__` | V1 | V1 | V1 |
| `__CET__` | `B9:absent` | `B9:absent` | `B9:absent` |
| `__CLDEMOTE__` | V1 | V1 | V1 |
| `__CLFLUSHOPT__` | V1 | V1 | V1 |
| `__CLWB__` | V1 | V1 | V1 |
| `__CLZERO__` | V1 | V1 | V1 |
| `__CMPCCXADD__` | V1 | V1 | V1 |
| `__CRC32__` | V1 | V1 | V1 |
| `__ENQCMD__` | V1 | V1 | V1 |
| `__EVEX256__` | — | V1 | V1 |
| `__EVEX512__` | — | V1 | V1 |
| `__F16C__` | V1 | V1 | V1 |
| `__FLOAT_WORD_ORDER__` | `B2:__ORDER_LITTLE_ENDIAN__` | `B2:__ORDER_LITTLE_ENDIAN__` | `B2:__ORDER_LITTLE_ENDIAN__` |
| `__FLT_EVAL_METHOD_TS_18661_3__` | V4 | V4 | V4 |
| `__FLT_EVAL_METHOD__` | `B7:0` | `B7:0` | `B7:0` |
| `__FMA4__` | V1 | V1 | V1 |
| `__FMA__` | V1 | V1 | V1 |
| `__FP_FAST_FMA` | V6 | V6 | V6 |
| `__FP_FAST_FMABF16` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF` | V6 | V6 | V6 |
| `__FP_FAST_FMAF128` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF128X` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF128x` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF16` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF32` | V6 | V6 | V6 |
| `__FP_FAST_FMAF32X` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF32x` | V6 | V6 | V6 |
| `__FP_FAST_FMAF64` | V6 | V6 | V6 |
| `__FP_FAST_FMAF64X` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAF64x` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FP_FAST_FMAL` | `B10:absent` | `B10:absent` | `B10:absent` |
| `__FSGSBASE__` | V1 | V1 | V1 |
| `__FXSR__` | `B1:1` | `B1:1` | `B1:1` |
| `__GCC_ASM_FLAG_OUTPUTS__` | `B9:1` | `B9:1` | `B9:1` |
| `__GCC_ATOMIC_BOOL_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_CHAR16_T_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_CHAR32_T_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_CHAR8_T_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_CHAR_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_INT_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_LLONG_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_LONG_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_POINTER_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_SHORT_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_ATOMIC_TEST_AND_SET_TRUEVAL` | `B3:1` | `B3:1` | `B3:1` |
| `__GCC_ATOMIC_WCHAR_T_LOCK_FREE` | `B3:2` | `B3:2` | `B3:2` |
| `__GCC_CONSTRUCTIVE_SIZE` | `B8:64` | `B8:64` | `B8:64` |
| `__GCC_DESTRUCTIVE_SIZE` | `B8:64` | `B8:64` | `B8:64` |
| `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_1` | `B3:1` | `B3:1` | `B3:1` |
| `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16` | V7 | V7 | V7 |
| `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_2` | `B3:1` | `B3:1` | `B3:1` |
| `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_4` | `B3:1` | `B3:1` | `B3:1` |
| `__GCC_HAVE_SYNC_COMPARE_AND_SWAP_8` | `B3:1` | `B3:1` | `B3:1` |
| `__GCC_IEC_559` | `B4:2` | `B4:2` | `B4:2` |
| `__GCC_IEC_559_COMPLEX` | `B4:2` | `B4:2` | `B4:2` |
| `__GFNI__` | V1 | V1 | V1 |
| `__HAVE_SPECULATION_SAFE_VALUE` | `B9:1` | `B9:1` | `B9:1` |
| `__HRESET__` | V1 | V1 | V1 |
| `__ILP32__` | — | `B12:absent` | — |
| `__KL__` | V1 | V1 | V1 |
| `__LAHF_SAHF__` | V1 | V1 | V1 |
| `__LONG_DOUBLE_128__` | `B2:absent` | `B2:absent` | `B2:absent` |
| `__LONG_DOUBLE_64__` | `B2:absent` | `B2:absent` | `B2:absent` |
| `__LWP__` | V1 | V1 | V1 |
| `__LZCNT__` | V1 | V1 | V1 |
| `__MMX_WITH_SSE__` | `B1:1` | `B1:1` | `B1:1` |
| `__MMX__` | `B1:1` | `B1:1` | `B1:1` |
| `__MOVBE__` | V1 | V1 | V1 |
| `__MOVDIR64B__` | V1 | V1 | V1 |
| `__MOVDIRI__` | V1 | V1 | V1 |
| `__MOVRS__` | — | — | V1 |
| `__MWAITX__` | V1 | V1 | V1 |
| `__PCLMUL__` | V1 | V1 | V1 |
| `__PCONFIG__` | V1 | V1 | V1 |
| `__PKU__` | V1 | V1 | V1 |
| `__POPCNT__` | V1 | V1 | V1 |
| `__PREFETCHI__` | V1 | V1 | V1 |
| `__PREFETCHWT1__` | V1 | V1 | — |
| `__PRFCHW__` | V1 | V1 | V1 |
| `__PTWRITE__` | V1 | V1 | V1 |
| `__RAOINT__` | V1 | V1 | V1 |
| `__RDPID__` | V1 | V1 | V1 |
| `__RDRND__` | V1 | V1 | V1 |
| `__RDSEED__` | V1 | V1 | V1 |
| `__RTM__` | V1 | V1 | V1 |
| `__SEG_FS` | — | `B12:1` | — |
| `__SEG_GS` | — | `B12:1` | — |
| `__SERIALIZE__` | V1 | V1 | V1 |
| `__SGX__` | V1 | V1 | V1 |
| `__SHA512__` | — | V1 | V1 |
| `__SHA__` | V1 | V1 | V1 |
| `__SHSTK__` | V1 | V1 | V1 |
| `__SIZEOF_FLOAT128__` | — | `B12:16` | — |
| `__SIZEOF_FLOAT80__` | `B2:16` | `B2:16` | `B2:16` |
| `__SM3__` | — | V1 | V1 |
| `__SM4__` | — | V1 | V1 |
| `__SSE2_MATH__` | `B1:1` | `B1:1` | `B1:1` |
| `__SSE2__` | `B1:1` | `B1:1` | `B1:1` |
| `__SSE3__` | V1 | V1 | V1 |
| `__SSE4A__` | V1 | V1 | V1 |
| `__SSE4_1__` | V1 | V1 | V1 |
| `__SSE4_2__` | V1 | V1 | V1 |
| `__SSE_MATH__` | `B1:1` | `B1:1` | `B1:1` |
| `__SSE__` | `B1:1` | `B1:1` | `B1:1` |
| `__SSSE3__` | V1 | V1 | V1 |
| `__STDCPP_BFLOAT16_T__` | `B6:1` | `B6:1` | `B6:1` |
| `__STDCPP_DEFAULT_NEW_ALIGNMENT__` | `B5:16` | `B5:16` | `B5:16` |
| `__STDCPP_FLOAT128_T__` | `B6:1` | `B6:1` | `B6:1` |
| `__STDCPP_FLOAT16_T__` | `B6:1` | `B6:1` | `B6:1` |
| `__STDCPP_FLOAT32_T__` | `B6:1` | `B6:1` | `B6:1` |
| `__STDCPP_FLOAT64_T__` | `B6:1` | `B6:1` | `B6:1` |
| `__TBM__` | V1 | V1 | V1 |
| `__TSXLDTRK__` | V1 | V1 | V1 |
| `__UINTR__` | V1 | V1 | V1 |
| `__USER_MSR__` | — | V1 | V1 |
| `__VAES__` | V1 | V1 | V1 |
| `__VPCLMULQDQ__` | V1 | V1 | V1 |
| `__WAITPKG__` | V1 | V1 | V1 |
| `__WBNOINVD__` | V1 | V1 | V1 |
| `__WIDEKL__` | V1 | V1 | V1 |
| `__XOP__` | V1 | V1 | V1 |
| `__XSAVEC__` | V1 | V1 | V1 |
| `__XSAVEOPT__` | V1 | V1 | V1 |
| `__XSAVES__` | V1 | V1 | V1 |
| `__XSAVE__` | V1 | V1 | V1 |
| `__alderlake` | V2 | V2 | V2 |
| `__alderlake__` | V2 | V2 | V2 |
| `__amd64` | — | `B12:1` | — |
| `__amd64__` | — | `B12:1` | — |
| `__amdfam10` | V2 | V2 | V2 |
| `__amdfam10__` | V2 | V2 | V2 |
| `__arrowlake` | — | V2 | V2 |
| `__arrowlake__` | — | V2 | V2 |
| `__arrowlake_s` | — | V2 | V2 |
| `__arrowlake_s__` | — | V2 | V2 |
| `__athlon` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__athlon__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__athlon_sse__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__atom` | V2 | V2 | V2 |
| `__atom__` | V2 | V2 | V2 |
| `__bdver1` | V2 | V2 | V2 |
| `__bdver1__` | V2 | V2 | V2 |
| `__bdver2` | V2 | V2 | V2 |
| `__bdver2__` | V2 | V2 | V2 |
| `__bdver3` | V2 | V2 | V2 |
| `__bdver3__` | V2 | V2 | V2 |
| `__bdver4` | V2 | V2 | V2 |
| `__bdver4__` | V2 | V2 | V2 |
| `__bonnell` | V2 | V2 | V2 |
| `__bonnell__` | V2 | V2 | V2 |
| `__btver1` | V2 | V2 | V2 |
| `__btver1__` | V2 | V2 | V2 |
| `__btver2` | V2 | V2 | V2 |
| `__btver2__` | V2 | V2 | V2 |
| `__cannonlake` | V2 | V2 | V2 |
| `__cannonlake__` | V2 | V2 | V2 |
| `__cascadelake` | V2 | V2 | V2 |
| `__cascadelake__` | V2 | V2 | V2 |
| `__clearwaterforest` | — | V2 | V2 |
| `__clearwaterforest__` | — | V2 | V2 |
| `__code_model_32__` | — | `B12:absent` | — |
| `__code_model_kernel__` | — | `B12:absent` | — |
| `__code_model_large__` | — | `B12:absent` | — |
| `__code_model_medium__` | — | `B12:linux absent, mingw 1` | — |
| `__code_model_small__` | — | `B12:linux 1, mingw absent` | — |
| `__cooperlake` | V2 | V2 | V2 |
| `__cooperlake__` | V2 | V2 | V2 |
| `__core2` | V2 | V2 | V2 |
| `__core2__` | V2 | V2 | V2 |
| `__core_avx2` | V2 | V2 | V2 |
| `__core_avx2__` | V2 | V2 | V2 |
| `__corei7` | V2 | V2 | V2 |
| `__corei7__` | V2 | V2 | V2 |
| `__corei7_avx` | V2 | V2 | V2 |
| `__corei7_avx__` | V2 | V2 | V2 |
| `__diamondrapids` | — | — | V2 |
| `__diamondrapids__` | — | — | V2 |
| `__geode` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__geode__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__goldmont` | V2 | V2 | V2 |
| `__goldmont__` | V2 | V2 | V2 |
| `__goldmont_plus` | V2 | V2 | V2 |
| `__goldmont_plus__` | V2 | V2 | V2 |
| `__grandridge` | V2 | V2 | V2 |
| `__grandridge__` | V2 | V2 | V2 |
| `__graniterapids` | V2 | V2 | V2 |
| `__graniterapids__` | V2 | V2 | V2 |
| `__graniterapids_d` | — | V2 | V2 |
| `__graniterapids_d__` | — | V2 | V2 |
| `__haswell` | V2 | V2 | V2 |
| `__haswell__` | V2 | V2 | V2 |
| `__i486` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__i486__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__i586` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__i586__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__i686` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__i686__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__iamcu` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__iamcu__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__icelake_client` | V2 | V2 | V2 |
| `__icelake_client__` | V2 | V2 | V2 |
| `__icelake_server` | V2 | V2 | V2 |
| `__icelake_server__` | V2 | V2 | V2 |
| `__k6` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__k6_2__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__k6_3__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__k6__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__k8` | V2 | V2 | V2 |
| `__k8__` | V2 | V2 | V2 |
| `__knl` | V2 | V2 | — |
| `__knl__` | V2 | V2 | — |
| `__knm` | V2 | V2 | — |
| `__knm__` | V2 | V2 | — |
| `__lujiazui` | V2 | V2 | V2 |
| `__lujiazui__` | V2 | V2 | V2 |
| `__nehalem` | V2 | V2 | V2 |
| `__nehalem__` | V2 | V2 | V2 |
| `__nocona` | V2 | V2 | V2 |
| `__nocona__` | V2 | V2 | V2 |
| `__pantherlake` | — | V2 | V2 |
| `__pantherlake__` | — | V2 | V2 |
| `__pentium` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__pentium4` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__pentium4__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__pentium__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__pentium_mmx__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__pentiumpro` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__pentiumpro__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__rocketlake` | V2 | V2 | V2 |
| `__rocketlake__` | V2 | V2 | V2 |
| `__sandybridge` | V2 | V2 | V2 |
| `__sandybridge__` | V2 | V2 | V2 |
| `__sapphirerapids` | V2 | V2 | V2 |
| `__sapphirerapids__` | V2 | V2 | V2 |
| `__seg_fs` | `B9:absent` | `B9:absent` | `B9:absent` |
| `__seg_gs` | `B9:absent` | `B9:absent` | `B9:absent` |
| `__shijidadao` | — | — | V2 |
| `__shijidadao__` | — | — | V2 |
| `__sierraforest` | V2 | V2 | V2 |
| `__sierraforest__` | V2 | V2 | V2 |
| `__silvermont` | V2 | V2 | V2 |
| `__silvermont__` | V2 | V2 | V2 |
| `__skylake` | V2 | V2 | V2 |
| `__skylake__` | V2 | V2 | V2 |
| `__skylake_avx512` | V2 | V2 | V2 |
| `__skylake_avx512__` | V2 | V2 | V2 |
| `__slm` | V2 | V2 | V2 |
| `__slm__` | V2 | V2 | V2 |
| `__tigerlake` | V2 | V2 | V2 |
| `__tigerlake__` | V2 | V2 | V2 |
| `__tremont` | V2 | V2 | V2 |
| `__tremont__` | V2 | V2 | V2 |
| `__tune_alderlake__` | V3 | V3 | V3 |
| `__tune_amdfam10__` | V3 | V3 | V3 |
| `__tune_arrowlake__` | — | V3 | V3 |
| `__tune_arrowlake_s__` | — | V3 | V3 |
| `__tune_athlon__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_athlon_sse__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_atom__` | V3 | V3 | V3 |
| `__tune_bdver1__` | V3 | V3 | V3 |
| `__tune_bdver2__` | V3 | V3 | V3 |
| `__tune_bdver3__` | V3 | V3 | V3 |
| `__tune_bdver4__` | V3 | V3 | V3 |
| `__tune_bonnell__` | V3 | V3 | V3 |
| `__tune_btver1__` | V3 | V3 | V3 |
| `__tune_btver2__` | V3 | V3 | V3 |
| `__tune_cannonlake__` | V3 | V3 | V3 |
| `__tune_cascadelake__` | V3 | V3 | V3 |
| `__tune_clearwaterforest__` | — | V3 | V3 |
| `__tune_cooperlake__` | V3 | V3 | V3 |
| `__tune_core2__` | V3 | V3 | V3 |
| `__tune_core_avx2__` | V3 | V3 | V3 |
| `__tune_corei7__` | V3 | V3 | V3 |
| `__tune_corei7_avx__` | V3 | V3 | V3 |
| `__tune_diamondrapids__` | — | — | V3 |
| `__tune_geode__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_goldmont__` | V3 | V3 | V3 |
| `__tune_goldmont_plus__` | V3 | V3 | V3 |
| `__tune_grandridge__` | V3 | V3 | V3 |
| `__tune_graniterapids__` | V3 | V3 | V3 |
| `__tune_graniterapids_d__` | — | V3 | V3 |
| `__tune_haswell__` | V3 | V3 | V3 |
| `__tune_i386__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_i486__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_i586__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_i686__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_icelake_client__` | V3 | V3 | V3 |
| `__tune_icelake_server__` | V3 | V3 | V3 |
| `__tune_k6_2__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_k6_3__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_k6__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_k8__` | V3 | V3 | V3 |
| `__tune_knl__` | V3 | V3 | — |
| `__tune_knm__` | V3 | V3 | — |
| `__tune_lakemont__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_lujiazui__` | V3 | V3 | V3 |
| `__tune_nehalem__` | V3 | V3 | V3 |
| `__tune_nocona__` | V3 | V3 | V3 |
| `__tune_pantherlake__` | — | V3 | V3 |
| `__tune_pentium2__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_pentium3__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_pentium4__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_pentium__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_pentium_mmx__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_pentiumpro__` | `B11:absent` | `B11:absent` | `B11:absent` |
| `__tune_rocketlake__` | V3 | V3 | V3 |
| `__tune_sandybridge__` | V3 | V3 | V3 |
| `__tune_sapphirerapids__` | V3 | V3 | V3 |
| `__tune_shijidadao__` | — | — | V3 |
| `__tune_sierraforest__` | V3 | V3 | V3 |
| `__tune_silvermont__` | V3 | V3 | V3 |
| `__tune_skylake__` | V3 | V3 | V3 |
| `__tune_skylake_avx512__` | V3 | V3 | V3 |
| `__tune_slm__` | V3 | V3 | V3 |
| `__tune_tigerlake__` | V3 | V3 | V3 |
| `__tune_tremont__` | V3 | V3 | V3 |
| `__tune_yongfeng__` | — | V3 | V3 |
| `__tune_znver1__` | V3 | V3 | V3 |
| `__tune_znver2__` | V3 | V3 | V3 |
| `__tune_znver3__` | V3 | V3 | V3 |
| `__tune_znver4__` | V3 | V3 | V3 |
| `__tune_znver5__` | — | V3 | V3 |
| `__x86_64` | — | `B12:1` | — |
| `__x86_64__` | — | `B12:1` | — |
| `__yongfeng` | — | V2 | V2 |
| `__yongfeng__` | — | V2 | V2 |
| `__znver1` | V2 | V2 | V2 |
| `__znver1__` | V2 | V2 | V2 |
| `__znver2` | V2 | V2 | V2 |
| `__znver2__` | V2 | V2 | V2 |
| `__znver3` | V2 | V2 | V2 |
| `__znver3__` | V2 | V2 | V2 |
| `__znver4` | V2 | V2 | V2 |
| `__znver4__` | V2 | V2 | V2 |
| `__znver5` | — | V2 | V2 |
| `__znver5__` | — | V2 | V2 |
| `i386` | `B11:absent` | `B11:absent` | `B11:absent` |

## Loader, captures and format compatibility

The model rows remain `name isa|tune`; C++ `nativeDependencies` and Python
`snapshot.data` ignore comments. Revision 2 is an audit revision, not a new
snapshot wire format. The existing profile digest deliberately excludes native
model data (`data/judges/README.md`); it belongs to the distill release, so no
profile digest or probe-format bump is required.

Shipped snapshots and their expected probe outputs remain byte-for-byte CI
artifacts. They discarded fixed macro definitions when recording revision 1's
unknown native joins. Reconstructing compiler captures from this proof would
misrepresent their provenance. The loader therefore accepts only *unknown*
native records for retired names enumerated by the `# baseline-fixed` comments;
it preserves their old unknown state and native diagnostic markers. It still
rejects stronger retired native records and arbitrary out-of-model names.
Fresh captures automatically retain fixed definitions as ordinary snapshot
facts, and fail closed on any observed variation outside the reduced model.
This compatibility rule makes no new compiler fact known. CI recapture with the
exact toolchains is the remaining step for existing snapshots to gain the newly
proved ordinary definitions; this audit itself does not enable native pruning.

## Header consequence and limits

See the [updated header audit](2026-12-28-native-header-audit.md) for the final
scoped forbidden-construct list. Only experimental SIMD and the SSE3 GNU normal
bulk generator remain unsafe among the libstdc++ consultations of the reduced
model. The interference constants are fixed too. Standard atomic, allocator,
extended-float overload, future and generator dependencies from step 1 no longer
supply a CPU-varying obstacle under A21. This does not cover compiler-resource,
C/CRT, third-party or user headers; the gate must still handle direct target
constructs and unsupported headers. No GCC 14 header audit is claimed.

## Validation and doubts (2026-12-28)

All executions below used `sbx-check --timeout N -- ...` with worktree-local
`TMPDIR`; builds and CTest used one worker. The shared build pool serialized
build/test execution. No test ran alongside a build from this task.

| Check | Result |
| --- | --- |
| `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`; `cmake --build build -j1` | Passed; GCC 15.2 on AArch64, core configuration. Final refresh after citation edits also passed (41.77 seconds). |
| `ctest --test-dir build --output-on-failure --timeout 240 -j1` | All 11 configured suites passed (126 seconds) |
| `python3 -m unittest discover -s ci/profiles -p 'test_*.py'` | 83 tests passed |
| `python3 -m unittest discover -s ci/drift -p 'test_*.py'` | 65 tests passed |
| Inventory/format/report/header projection check | All original names partitioned: 329 = 97 + 232; 376 = 112 + 264; 363 = 98 + 265. Both 27-row header inventories exactly match the retained original sites. |

The CTest selection includes the profile/snapshot compatibility and shipped
expected-probe tests. The new capture regressions retain baseline SSE2 as an
ordinary definition; the loader tests distinguish a fresh known definition,
a retained legacy unknown, and rejected stronger retired native records.
There is no `ci/native` directory. No LLVM 23.1.5 SDK is present in this
worktree, so the Clang worker suites are not configured or claimed as tested.
No execution of the three x86 tagged compilers is claimed: the invariance
argument is their source, not a local CPU run or preset sweep.

The proof uses the CPUID-observable baseline of A21. It cannot be reused for a
hypervisor hiding a baseline bit: GCC really honors `-mno-sse2` in 64-bit mode.
Nonbaseline masks, cache values and tune remain unconstrained. Unsupported
explicit target/math options and unaudited library/build configurations need
separate evidence. Existing CI captures deliberately retain their old unknown
states until exact-toolchain recapture; the source audit is not a fabricated
capture. No native pruning gate is enabled by this work.

Raw GCC sources were fetched read-only into a temporary directory inside the
worktree and removed after the audit. No temporary clone or directory was
created outside it. Nothing was staged or committed.
