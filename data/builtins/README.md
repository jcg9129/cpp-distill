<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Special-builtin source audits

Each `gcc-M.m.txt` certifies the complete upstream C++ special-builtin name
set for that release, keyed by major.minor. Availability still requires an
`#ifdef` probe in the effective mode; an ordinary definition or ordered command
operation takes precedence. A registry is independent of judge build provenance,
the approximate fact allowlist, native models and semantic pruning gates.

GCC 10.3 was audited on 2026-12-26 against
[`releases/gcc-10.3.0/libcpp/init.c`](https://github.com/gcc-mirror/gcc/blob/releases/gcc-10.3.0/libcpp/init.c):

- Lines 394–416 enumerate all 15 `builtin_array` entries; lines 478–502
  initialize them conditionally. Include `__STDC__`, whose ordinary definition
  is also emitted at lines 532–535.
- Compared with GCC 13.2's 17 entries, `__FILE_NAME__` and `__has_c_attribute`
  are absent. `__has_embed`, `__has_feature` and `__has_extension` are also absent.
- Lines 537–552 emit `201709L` for strict/GNU C++20, `201703L` for C++17,
  `201402L` for C++14, `201103L` for C++11 and `199711L` for earlier modes.
  These are compiler macro values, separate from nominal edition values.

At the same release tag, `gcc/c-family/c.opt:2076–2082,2154–2160` confirms
`c++20`/`c++2a` and `gnu++20`/`gnu++2a` select the same modes.
`gcc/c-family/c-opts.c:259–261,1696–1705` independently establishes the default
as GNU C++14. Inference uses the observed macro; it never substitutes C++20
for that default. Only GCC 10.3 gets the new draft-value mapping and alias
normalization. Other releases retain their existing handling, including
GCC 13's C++23 `202100L` exception.

This is an upstream audit, not a certificate for every downstream patch set.
Review the selected package's libcpp changes before activating a judge profile.
No GCC 10 compiler was acquired or executed for this audit. Other GCC 10 minors
and GCC 11/12 have no complete registry. No UOJ profile, acquisition, extension
inventory or library evidence is added here. GCC 10 remains outside the
approximate non-GCC identity/integer-constant and A16 character-type audits;
its A16/A19 CWG2518 gate stays closed. A18 has a separate policy and still
needs exact-compiler validation before profile activation.

The historical name audit at the same tag compared `gcc/builtins.def`
(including expanded FloatN ordinary forms) with the protected compiler-name
superset. It adds `_exit` from line 944; `_Exit` at line 945 is reserved already.
Internal stubs at lines 948–972 and TLS builtins at lines 1002–1010 have reserved
spellings, not additional ordinary counterparts. C++ traits are in
`gcc/c-family/c-common.c:397–428,527–528` in this release (there is no
`gcc/cp/cp-trait.def`); all use reserved double-underscore names. The
x86/C-family predefine audit (`gcc/config/i386/i386-c.c`,
`gcc/c-family/c-cppbuiltin.c`, `gcc/cppbuiltin.c`) found no missing ordinary
target roots. This preserves the existing conservative superset and does not
certify approximate identity absence or integer-constant derivations.
