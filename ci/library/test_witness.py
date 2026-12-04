# SPDX-License-Identifier: GPL-3.0-or-later
"""Form A witnesses for positive literal pairs (synthetic headers only).

Negative fixtures include the Codex counterexamples of
docs/reviews/2026-12-04-library-config-dependence-codex.md; each also has an
all-path dependency, so only a witness could make it independent.
"""
import pytest

from audit import classify, evaluate, parse, UNDEFINED, Witnesses

HOSTED = {'_GLIBCXX_HOSTED': dict(rule='all-major-builds-hosted', builds=['a'])}
# Real GCC predefine spellings, including parenthesized negative exponents.
PREDEFINES = {n: f'#define {n} {v}' for n, v in [
    ('__cplusplus', '202100L'), ('__SIZE_WIDTH__', '64'), ('__STDC_HOSTED__', '1'),
    ('__FLT_MANT_DIG__', '24'), ('__FLT_MIN_EXP__', '(-125)'), ('__FLT_MAX_EXP__', '128'),
    ('__DBL_MANT_DIG__', '53'), ('__DBL_MIN_EXP__', '(-1021)'), ('__DBL_MAX_EXP__', '1024')]}
CONFIG = ('#ifndef _GLIBCXX_CXX_CONFIG_H\n#define _GLIBCXX_CXX_CONFIG_H 1\n'
          '#include <bits/os_defines.h>\n'
          '#define _GLIBCXX_HOSTED __STDC_HOSTED__\n'
          '#if __FLT_MANT_DIG__ == 24 \\\n  && __FLT_MIN_EXP__ == -125 \\\n  && __FLT_MAX_EXP__ == 128\n'
          '# define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif\n'
          '#if __DBL_MANT_DIG__ == 53 \\\n  && __DBL_MIN_EXP__ == -1021 \\\n  && __DBL_MAX_EXP__ == 1024\n'
          '# define _GLIBCXX_DOUBLE_IS_IEEE_BINARY64 1\n#endif\n#endif\n')


def guarded(name, body):
    guard = '_GLIBCXX_' + name.upper().replace('/', '_').replace('.', '_').replace('+', 'X')
    return f'#ifndef {guard}\n#define {guard} 1\n{body}\n#endif\n'


@pytest.fixture
def gcc13():
    """Reduced GCC 13.3 <chrono>/<format> -> <charconv> structure."""
    return {
        '0/chrono': guarded('chrono', (
            '#pragma GCC system_header\n#include <bits/requires_hosted.h>\n'
            '#if __cplusplus < 201103L\n# include <bits/c++0x_warning.h>\n#else\n'
            '#include <vector>\n#include <string>\n'
            '#if __cplusplus >= 202002L\n# include <bits/chrono_io.h>\n#endif\n#endif')),
        '0/bits/chrono_io.h': guarded('bits/chrono_io.h', '#include <sstream>\n#include <format>'),
        '0/format': guarded('format', (
            '#include <bits/requires_hosted.h>\n#if __cplusplus >= 202002L\n#include <charconv>\n'
            '#if !__has_builtin(__builtin_toupper)\n# include <cctype>\n#endif\n#endif')),
        '0/charconv': guarded('charconv', (
            '#include <bits/requires_hosted.h>\n#if __cplusplus >= 201402L\n#include <type_traits>\n'
            '#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32 && _GLIBCXX_DOUBLE_IS_IEEE_BINARY64 \\\n'
            '    && __SIZE_WIDTH__ >= 32 && _GLIBCXX_HOSTED\n# define __cpp_lib_to_chars 201611L\n#endif\n'
            '#if __cplusplus > 202002L\n# define __cpp_lib_constexpr_charconv 202207L\n#endif\n#endif')),
        '0/bits/requires_hosted.h': guarded('requires_hosted', '#include <bits/c++config.h>'),
        '1/bits/c++config.h': CONFIG,
        '1/bits/os_defines.h': guarded('os_defines', '#define __NO_CTYPE 1'),
        '0/bits/c++0x_warning.h': '#error C++11 required',
        '0/type_traits': guarded('type_traits', '#include <bits/c++config.h>'),
        # Alternative routes into c++config.h through configuration switches.
        '0/vector': guarded('vector', '#include <bits/c++config.h>\n'
                            '#ifdef _GLIBCXX_DEBUG\n# include <debug/vector>\n#endif'),
        '0/debug/vector': guarded('debug/vector', '#include <bits/c++config.h>'),
        '0/debug/debug.h': guarded('debug/debug.h', '#include <bits/c++config.h>'),
        # A tab between the guard and 1, as in libstdc++'s <string>.
        '0/string': '#ifndef _GLIBCXX_STRING\n#define _GLIBCXX_STRING\t1\n#include <bits/c++config.h>\n'
                    '#if _GLIBCXX_USE_CXX11_ABI\n#include <bits/cow_string.h>\n#endif\n#endif\n',
        '0/bits/cow_string.h': guarded('cow_string', '#include <bits/c++config.h>'),
        '0/sstream': guarded('sstream', '#include <string>'),
        '0/cctype': guarded('cctype', '#include <bits/c++config.h>'),
    }


def pair(files, root, name='__cpp_lib_to_chars', value='201611L', predefines=None, trusted=None):
    data = classify(files, PREDEFINES if predefines is None else predefines, roots=[root],
                    trusted_inputs=HOSTED if trusted is None else trusted)
    entry = data['roots'][root]['macros'][name]
    return entry, entry['pairs'].get(value)


@pytest.mark.parametrize('root', ['chrono', 'format'])
def test_gcc13_chrono_format_to_chars_witness(gcc13, root):
    entry, found = pair(gcc13, root)
    assert found['independent'] and found['unrecognised'] == []
    assert found['requirements'] == ['_GLIBCXX_HOSTED']
    assert found['witness']['chain'][0] == '0/' + root and found['witness']['chain'][-1] == '0/charconv'
    assert found['witness']['settled'] == {
        '_GLIBCXX_DOUBLE_IS_IEEE_BINARY64': '1/bits/c++config.h',
        '_GLIBCXX_FLOAT_IS_IEEE_BINARY32': '1/bits/c++config.h',
        '_GLIBCXX_HOSTED': '1/bits/c++config.h'}
    assert found['witness']['trusted'] == ['_GLIBCXX_HOSTED']
    # The all-path union stays as evidence and still decides the name level.
    switch = '_GLIBCXX_DEBUG' if root == 'chrono' else '__has_builtin'
    assert switch in found['union_requirements']
    assert not entry['independent'] and switch in entry['unrecognised']
    if root == 'chrono':
        assert found['witness']['chain'] == ['0/chrono', '0/bits/chrono_io.h', '0/format', '0/charconv']


def test_gcc13_witness_keeps_trusted_input_revocable(gcc13):
    _, found = pair(gcc13, 'chrono', trusted={})
    assert not found['independent'] and found['unrecognised'] == ['_GLIBCXX_HOSTED']


def test_gcc13_witness_needs_values_of_this_build(gcc13):
    # Without predefine values __cplusplus cannot be proven: fail closed.
    _, found = pair(gcc13, 'chrono', predefines=set(PREDEFINES))
    assert not found['independent'] and 'witness' not in found
    # A C++17 build does not take the C++20 chrono_io edge.
    older = dict(PREDEFINES, __cplusplus='#define __cplusplus 201703L')
    _, found = pair(gcc13, 'chrono', predefines=older)
    assert not found['independent'] and 'witness' not in found


def test_gcc13_charconv_root_unchanged(gcc13):
    _, found = pair(gcc13, 'charconv')
    assert found['independent'] and 'witness' not in found


@pytest.mark.parametrize('variant', ['guard', 'pragma-once', 'conditional-undef'])
def test_codex_1_request_suppressed_by_earlier_entry(variant):
    body = '#if defined(__glibcxx_want_X)\n# define __cpp_lib_X 201611L\n#endif\n'
    if variant == 'guard':
        f = '#ifndef _F_G\n#define _F_G\n' + body + '#endif\n#undef __glibcxx_want_X'
    elif variant == 'pragma-once':
        f = '#pragma once\n' + body + '#undef __glibcxx_want_X'
    else:
        f = '#if defined(_K_G)\n# undef __glibcxx_want_X\n#endif\n' + body + '#undef __glibcxx_want_X'
    files = {'0/H': '#if defined(_K_G)\n# include <F>\n#endif\n#define __glibcxx_want_X\n#include <F>',
             '0/F': f, '0/K': '#ifndef _K_G\n#define _K_G\n#endif'}
    _, found = pair(files, 'H', '__cpp_lib_X')
    assert not found['independent'] and 'witness' not in found


def test_codex_2_alias_support_macro_is_not_settled():
    files = {'0/D': '#if defined(_K_G)\n# define __glibcxx_X 0\n#else\n# define __glibcxx_X 1\n#endif',
             '0/C': '#ifndef _C_G\n#define _C_G\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 __glibcxx_X\n#endif',
             '0/H': '#include <D>\n#include <C>\n#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n'
                    '# define __cpp_lib_X 201611L\n#else\n# define __cpp_lib_X 202306L\n#endif',
             '0/K': '#ifndef _K_G\n#define _K_G\n#endif'}
    for value in ['201611L', '202306L']:
        _, found = pair(files, 'H', '__cpp_lib_X', value)
        assert not found['independent'] and 'witness' not in found
    # Also when the alias names a literal macro: aliases expand at use.
    files['0/D'] = '#define __glibcxx_X 1'
    files['0/H'] = '#if SWITCH\n#include <C>\n#endif\n' + files['0/H']
    _, found = pair(files, 'H', '__cpp_lib_X')
    assert not found['independent'] and 'witness' not in found


def test_codex_3_fixed_false_edge_is_not_executable():
    files = {'0/H': '#if 0\n# include <K>\n# include <F>\n#endif\n#ifndef _K_G\n# include <F>\n#endif',
             '0/F': '#define __cpp_lib_X 201611L', '0/K': '#ifndef _K_G\n#define _K_G\n#endif'}
    _, found = pair(files, 'H', '__cpp_lib_X')
    assert not found['independent'] and 'witness' not in found


def support_fixture(extra):
    # The union rule fails through SWITCH; only a witness could repair it.
    files = {'0/C': '#ifndef _C_G\n#define _C_G\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif',
             '0/H': '#if SWITCH\n#include <C>\n#endif\n#include <C>\n'
                    '#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n# define __cpp_lib_X 201611L\n#endif'}
    files.update(extra)
    return pair(files, 'H', '__cpp_lib_X')


def test_settled_support_macro_positive_control():
    entry, found = support_fixture({})
    assert found['independent'] and found['witness']['settled'] == {'_GLIBCXX_FLOAT_IS_IEEE_BINARY32': '0/C'}
    assert not entry['independent'] and entry['unrecognised'] == ['SWITCH']


@pytest.mark.parametrize('k', [
    '#include <C>\n#undef _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 0',
    '#include <C>\n#undef _GLIBCXX_FLOAT_IS_IEEE_BINARY32',
    '#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1',  # same value, another file
    '#pragma push_macro("_GLIBCXX_FLOAT_IS_IEEE_BINARY32")'])
def test_cross_header_undef_or_redefine_of_support_macro(k):
    # K is another permitted header, not reachable from H.
    _, found = support_fixture({'0/K': k})
    assert not found['independent'] and 'witness' not in found


@pytest.mark.parametrize('c', [
    '#if _GLIBCXX_USE_CXX11_ABI\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif',  # config condition
    '#include <H>\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1',  # C can reach H: partial processing
    '#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 (1)'])  # not a literal
def test_unsettled_support_writer(c):
    _, found = support_fixture({'0/C': c})
    assert not found['independent'] and 'witness' not in found


def test_completion_must_precede_the_use_in_the_writer_file():
    # H includes C only after its test: a SWITCH entry sees the macro unset.
    _, found = support_fixture({'0/H': '#if SWITCH\n#include <C>\n#endif\n'
                                       '#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n# define __cpp_lib_X 201611L\n#endif\n'
                                       '#include <C>'})
    assert not found['independent'] and 'witness' not in found
    # Completion in another file than the one testing the macro does not count.
    files = {'0/C': '#ifndef _C_G\n#define _C_G\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif',
             '0/H': '#if SWITCH\n#include <F>\n#endif\n#include <C>\n#include <F>',
             '0/F': '#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n# define __cpp_lib_X 201611L\n#endif'}
    _, found = pair(files, 'H', '__cpp_lib_X')
    assert not found['independent'] and 'witness' not in found


@pytest.mark.parametrize('once', ['#ifndef _X_G\n#define _X_G\n{}\n#endif', '#pragma once\n{}',
                                  '#ifndef _X_G\n{}\n#endif'])
def test_guarded_chain_file_preempted_by_earlier_path(once):
    # An earlier SWITCH entry of X, before C, would skip F for good.
    files = {'0/C': '#ifndef _C_G\n#define _C_G\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif',
             '0/X': once.format('#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n#include <F>\n#endif'),
             '0/H': '#if SWITCH\n#include <X>\n#endif\n#include <C>\n#include <X>',
             '0/F': '#define __cpp_lib_X 201611L'}
    if once.startswith('#ifndef') and '#define _X_G' not in once:
        files['0/other'] = '#define _X_G 1'  # an unverified guard
    _, found = pair(files, 'H', '__cpp_lib_X')
    assert not found['independent'] and 'witness' not in found
    # Control: completing C inside X, before its test, makes every entry of X
    # take the edge to F.
    files['0/X'] = once.format('#include <C>\n#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32\n#include <F>\n#endif')
    _, found = pair(files, 'H', '__cpp_lib_X')
    assert found['independent'] is ('0/other' not in files) and ('witness' in found) is found['independent']


def test_second_target_file_or_conflicting_reachable_write_fails_closed():
    base = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>', '0/F': '#define __cpp_lib_X 1L'}
    _, found = pair(base, 'H', '__cpp_lib_X', '1L')
    assert found['independent'] and found['witness']['chain'] == ['0/H', '0/F']
    for extra in [{'0/H': base['0/H'] + '\n#include <G>', '0/G': '#define __cpp_lib_X 1L // G'},
                  {'0/F': '#define __cpp_lib_X 1L\n#if SWITCH2\n#undef __cpp_lib_X\n#endif'},
                  {'0/F': '#ifndef __cpp_lib_X\n#define __cpp_lib_X 1L\n#endif\n#define __cpp_lib_X 2L'},
                  {'0/F': '#include <H>\n#define __cpp_lib_X 1L'}]:
        _, found = pair({**base, **extra}, 'H', '__cpp_lib_X', '1L')
        assert found is None or not found['independent'] and 'witness' not in found


def simulated(text, name='__cpp_lib_X'):
    """Final literal of one file's writes of name, through the witness simulation."""
    files = {'0/F': text}
    writes = {}
    for w in parse(text, '0/F')[0]:
        writes.setdefault(w['name'], []).append(w)
    prover = Witnesses(files, writes, parse(text, '0/F')[2], lambda *_: None, PREDEFINES, set(), set(PREDEFINES), {})
    found = prover.target(prover.content['0/F'], name)
    return found and found[0]


def test_own_ifndef_and_sequential_writes_select_one_value():
    text = ('#ifndef __cpp_lib_X\n#define __cpp_lib_X 1L\n#endif\n'
            '#ifndef __cpp_lib_X\n#define __cpp_lib_X 2L\n#endif')
    assert simulated(text) == '1L'
    # Changed (Codex round 2, finding 1): another value anywhere in the build
    # could be defined first, so a file writing two values gets no witness.
    files = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>', '0/F': text}
    data = classify(files, PREDEFINES, roots=['H'])['roots']['H']['macros']['__cpp_lib_X']
    assert not data['pairs']['1L']['independent'] and not data['pairs']['2L']['independent']


@pytest.mark.parametrize('f', ['#ifndef __cpp_lib_X\n#define __cpp_lib_X 1L\n#endif',
                               '#ifndef _F_G\n#define _F_G\n#define __cpp_lib_X 1L\n#endif',
                               '#pragma once\n#define __cpp_lib_X 1L'])
def test_codex_round2_1_another_header_writes_the_target(f):
    files = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>', '0/F': f}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert found['independent'] and 'witness' in found  # control
    # G is another installed header, never reached from H.
    for g in ['#define __cpp_lib_X 2L', '#define __cpp_lib_X 1', '#undef __cpp_lib_X',
              '#define __cpp_lib_X(x) 1L', '#pragma push_macro("__cpp_lib_X")']:
        _, found = pair({**files, '0/G': g}, 'H', '__cpp_lib_X', '1L')
        assert not found['independent'] and 'witness' not in found, g
    # The same literal elsewhere is an admitted prior state and keeps the value.
    _, found = pair({**files, '0/G': '#define __cpp_lib_X 1L // G'}, 'H', '__cpp_lib_X', '1L')
    assert found['independent'] and 'witness' in found


def test_witness_must_hold_from_a_prior_definition():
    # Starting undefined gives 1L, but an earlier `#define __cpp_lib_X 1L`
    # elsewhere makes the #ifdef branch undefine it.
    text = '#ifdef __cpp_lib_X\n#undef __cpp_lib_X\n#else\n#define __cpp_lib_X 1L\n#endif'
    files = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>',
             '0/F': '#ifndef _F_G\n#define _F_G\n' + text + '\n#endif'}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert not found['independent'] and 'witness' not in found


def test_witness_needs_untainted_root():
    files = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>\n#include COMPUTED',
             '0/F': '#define __cpp_lib_X 1L'}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert not found['independent'] and 'witness' not in found


@pytest.mark.parametrize('define, verified', [
    ('#define G', True), ('#define G 1', True), ('#define G\t1', True), ('#define G \t 1', True),
    ('#define G\t2', False), ('#define G1', False), ('#define G 1 1', False), ('#define G\t(1)', False)])
def test_wrapper_guard_whitespace(define, verified):
    _, _, guards = parse(f'#ifndef G\n{define}\n#define __cpp_lib_test 1L\n#endif', 'fixture')
    assert (guards == {'G'}) is verified
    data = classify({'0/version': f'#ifndef G\n{define}\n#define __cpp_lib_test 1L\n#endif'}, (), roots=['version'])
    assert data['roots']['version']['macros']['__cpp_lib_test']['independent'] is verified


def test_conflicting_tab_guard_still_rejected():
    files = {'0/version': '#ifndef G\n#define G\t1\n#define __cpp_lib_test 1L\n#endif', '0/other': '#define G\t2'}
    assert classify(files, (), roots=['version'])['roots']['version']['macros']['__cpp_lib_test']['unrecognised'] == ['G']


def test_evaluator_fails_closed_on_any_unproven_operand():
    # Changed from three-valued short-circuiting (Codex review of a2b8a0e,
    # finding 2): GCC expands macros before parsing, so an unknown operand
    # can change precedence and no short-circuit may prove a value.
    known = {'A': ('def', 3), 'U': UNDEFINED, 'V': ('def', None)}.get
    assert evaluate('A > 2 && !defined(U)', known) == 1
    assert evaluate('!defined V && U == 0', known) == 0
    for unknown in ['X', '0 && X', '1 || X', 'X && 1', 'defined X || 1', 'V || 1', 'F(0) || 1',
                    '__has_builtin(__builtin_toupper) || 1', '__has_include(<x>) || 1', "'a'",
                    "'a' == 97", '1u', '0U < 1', '(1 ? -1 : 0) < 0', '1 ? 1 : 0', '1, 1', '1 +',
                    '1 / 0', '0 && 1 / 0', '9223372036854775807 + 1', '9223372036854775808',
                    '0xFFFFFFFFFFFFFFFF', '2.0', '-1 << 1']:
        assert evaluate(unknown, known) is None, unknown
    assert evaluate('-7 / 2', known) == -3 and evaluate('-7 % 2', known) == -1
    assert evaluate('0 && 1', known) == 0 and evaluate('true || false', known) == 1


def test_codex_review_1_group_decided_once_in_execution_order():
    files = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>',
             '0/F': '#ifndef __cpp_lib_X\n#define __cpp_lib_X 1L\n#if SWITCH\n#define __cpp_lib_X 2L\n'
                    '#endif\n#endif'}
    for value in ['1L', '2L']:
        _, found = pair(files, 'H', '__cpp_lib_X', value)
        assert not found['independent'] and 'witness' not in found
    # #elif after a taken branch is never evaluated, even once its operand changes.
    elif_ = '#ifndef __cpp_lib_X\n#define __cpp_lib_X 1L\n#elif __cpp_lib_X == 1\n#define __cpp_lib_X 2L\n#endif'
    assert simulated('#ifndef _F_G\n#define _F_G\n' + elif_ + '\n#endif') == '1L'
    # Unguarded, a second entry (only with SWITCH) does take the #elif: no witness.
    files['0/F'] = elif_
    assert simulated(elif_) is None
    data = classify(files, PREDEFINES, roots=['H'])['roots']['H']['macros']['__cpp_lib_X']
    assert not data['pairs']['1L']['independent'] and not data['pairs']['2L']['independent']


@pytest.mark.parametrize('test', ['_SELECT(0) || 1', 'OBJECT || 1', '(1 ? -1 : 0U) < 0', '(1 ? -1 : 0) < 0',
                                  "'\\377' < 0", '0xFFFFFFFFFFFFFFFF > 0', '18446744073709551615 > 0'])
def test_codex_review_2_3_unproven_operands_never_prove_an_edge(test):
    files = {'0/H': '#define _SELECT(x) 1 ? 0 : x\n#define OBJECT 1 ? 0 : 0\n'
                    '#if !SWITCH\n#include <F>\n#endif\n#if ' + test + '\n#include <F>\n#endif',
             '0/F': '#define __cpp_lib_X 1L'}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert not found['independent'] and 'witness' not in found


def test_compiler_predefine_values_only_single_operands():
    predefines = dict(PREDEFINES, __SUM__='#define __SUM__ 1 + 1', __NEG__='#define __NEG__ (-2)')
    files = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#if 2 * __SUM__ == 4\n#include <F>\n#endif',
             '0/F': '#define __cpp_lib_X 1L'}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L', predefines=predefines)
    assert not found['independent']
    files['0/H'] = files['0/H'].replace("2 * __SUM__ == 4", '2 * __NEG__ == -4')
    _, found = pair(files, 'H', '__cpp_lib_X', '1L', predefines=predefines)
    assert found['independent'] and 'witness' in found


@pytest.mark.parametrize('hosted', ['__glibcxx_hosted', '__STDC_HOSTED__ + 0', 'UNDEFINED_PREDEFINE'])
def test_hosted_alias_only_to_a_stable_predefine(gcc13, hosted):
    gcc13['1/bits/c++config.h'] = CONFIG.replace('__STDC_HOSTED__', hosted)
    gcc13['0/other'] = '#define __glibcxx_hosted 1'
    _, found = pair(gcc13, 'chrono')
    assert not found['independent'] and 'witness' not in found


@pytest.mark.parametrize('special', ['#define true 0\n#if true', '#define false 1\n#if !false',
                                     '#undef true\n#if true', '#define defined 1\n#if !defined(__STRICT_ANSI__)'])
def test_codex_round2_2_special_names_defined_as_macros(special):
    files = {'0/H': '#if !SWITCH\n#include <F>\n#endif\n' + special + '\n#include <F>\n#endif',
             '0/F': '#define __cpp_lib_X 1L'}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert not found['independent'] and 'witness' not in found
    # Defined in another header only: still fails closed.
    define, test = special.split('\n')
    files['0/H'] = '#if !SWITCH\n#include <F>\n#endif\n' + test + '\n#include <F>\n#endif'
    files['0/G'] = define
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert not found['independent'] and 'witness' not in found
    del files['0/G']
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert found['independent'] and 'witness' in found  # control: the keyword or operator


STACK_BASE = {'0/H': '#if SWITCH\n#include <F>\n#endif\n#include <F>', '0/F': '#pragma once\n#define __cpp_lib_X 1L'}


@pytest.mark.parametrize('g, recognised', [
    # Codex round 3: a two-level _Pragma wrapper with macro-spelled operations.
    ('#define _PRAGMA_I(x) _Pragma(#x)\n#define _PRAGMA(x) _PRAGMA_I(x)\n#define _PUSH push_macro\n'
     '#define _POP pop_macro\n_PRAGMA(_PUSH("__cpp_lib_X"))\n#include <F>\n_PRAGMA(_POP("__cpp_lib_X"))', False),
    # Direct pragmas continued with backslash-newline: recognised, the name is stacked.
    ('#pragma push_\\\nmacro("__cpp_lib_X")\n#include <F>\n#pragma pop_macro(\\\n"__cpp_lib_X")', True),
    # Codex round 4: words split by backslash-newline, absent from the raw text.
    ('#pragma push_ma\\\ncro("__cpp_lib_X")\n#include <F>\n#pragma pop_ma\\\ncro("__cpp_lib_X")', True),
    ('_Pra\\\ngma("push_macro(\\"__cpp_lib_X\\")")\n#include <F>\n_Pra\\\ngma("pop_macro(\\"__cpp_lib_X\\")")', True),
    ('#define P(x) _Pra\\\ngma(x)', False),
    ('#define Q push_ma\\\ncro', False),
    # Literal _Pragma operands: recognised, the name is stacked.
    ('_Pragma("push_macro(\\"__cpp_lib_X\\")")\n#include <F>\n_Pragma("pop_macro(\\"__cpp_lib_X\\")")', True),
    # Other unboundable forms: non-literal operand, stray text, wrong parameter.
    ('#define P(x) _Pragma(x)\nP("push_macro(\\"__cpp_lib_X\\")")', False),
    ('static const char* s = "pop_macro";', False),
    ('#define W(x) _Pragma(#y)', False)])
def test_codex_round3_macro_stack_pragmas_fail_closed(g, recognised):
    _, found = pair(STACK_BASE, 'H', '__cpp_lib_X', '1L')
    assert found['independent'] and 'witness' in found  # control
    data = classify({**STACK_BASE, '0/G': g}, PREDEFINES, roots=['H'], trusted_inputs=HOSTED)
    found = data['roots']['H']['macros']['__cpp_lib_X']['pairs']['1L']
    assert not found['independent'] and 'witness' not in found
    assert bool(data.get('witness_disabled')) is not recognised


@pytest.mark.parametrize('g', [
    # pstl_config.h:36 and glibc sys/cdefs.h:807 shapes, with their uses.
    '#    define _PSTL_PRAGMA(x) _Pragma(#    x)\n#define _PSTL_PRAGMA_SIMD _PSTL_PRAGMA(omp simd)\n'
    '#define _PSTL_HIDE_FROM_ABI_POP _Pragma("clang attribute pop")',
    '# define __glibc_macro_warning1(message) _Pragma (#message)\n# define __glibc_macro_warning(message) \\\n'
    '  __glibc_macro_warning1 (GCC warning message)\n__glibc_macro_warning ("deprecated")',
    '#define V(...) _Pragma(#__VA_ARGS__)\nV(GCC diagnostic push)'])
def test_stringizing_pragma_wrappers_stay_bounded(g):
    data = classify({**STACK_BASE, '0/G': g}, PREDEFINES, roots=['H'], trusted_inputs=HOSTED)
    assert 'witness_disabled' not in data
    assert data['roots']['H']['macros']['__cpp_lib_X']['pairs']['1L']['independent']


def test_special_name_split_in_an_unparsed_file_fails_closed():
    # G is unparseable (stray #endif); its spliced text still defines `true`.
    files = {'0/H': '#if !SWITCH\n#include <F>\n#endif\n#if true\n#include <F>\n#endif',
             '0/F': '#define __cpp_lib_X 1L', '0/G': '#define tr\\\nue 0\n#endif'}
    _, found = pair(files, 'H', '__cpp_lib_X', '1L')
    assert not found['independent'] and 'witness' not in found
