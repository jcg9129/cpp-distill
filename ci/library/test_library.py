# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic headers and compiler mocks only; never build or execute C++."""
import copy
import json
from pathlib import Path
import random
import subprocess
import sys
from unittest.mock import patch

import pytest
import yaml

from audit import ROOT, VERSION, classify, identifiers, parse, header_test_key, apply_trust, root_macros
from fixtures import l1c_reference as reference
from capture import capture, dump, header_names, write
from merge import (merge, check, expected_builds, baseline_text, digest,
                   get_snapshot, get_agreement, get_classification)
from probe import compare, source, build_inputs, trusted_build_inputs
from member_inventory import inventory
from baseline import decode


def audit(text, extra=None, predefines=()):
    return classify({'0/version': text, **(extra or {})}, predefines, roots=['version'])


def macro(text, **kwargs):
    return audit(text, **kwargs)['roots']['version']['macros']['__cpp_lib_test']


def test_per_root_paths_do_not_inherit_other_roots_conditions():
    files = {
        '0/charconv': '#include <bits/version.h>',
        '0/pb_ds': '#if DEBUG && PB_DS_TRACE\n#include <middle>\n#endif',
        '0/middle': '#include <bits/version.h>',
        '0/bits/version.h': '#if __cplusplus >= 201703L\n#define __cpp_lib_test 1L\n#endif',
    }
    data = classify(files, (), roots=['charconv', 'pb_ds'])
    clean = data['roots']['charconv']['macros']['__cpp_lib_test']
    bad = data['roots']['pb_ds']['macros']['__cpp_lib_test']
    assert clean['independent'] and clean['dependencies'] == ['__cplusplus']
    assert bad['unrecognised'] == ['DEBUG', 'PB_DS_TRACE']
    # An unconditional alternative never erases a conditional path.
    files['0/charconv'] += '\n#include <pb_ds>'
    assert not classify(files, (), roots=['charconv'])['roots']['charconv']['macros']['__cpp_lib_test']['independent']


def test_own_conditions_elif_else_and_each_literal_pair():
    text = ('#if __cplusplus > 202002L\n#define __cpp_lib_test 2L\n'
            '#elif SWITCH\n#define __cpp_lib_test 1L\n#else\n#define __cpp_lib_test 3L\n#endif')
    entry = macro(text)
    assert entry['values'] == ['1L', '2L', '3L']
    assert not entry['independent']
    assert entry['pairs']['2L']['independent']
    assert entry['pairs']['1L']['unrecognised'] == ['SWITCH']
    assert entry['pairs']['3L']['unrecognised'] == ['SWITCH']
    assert macro('#ifndef __cpp_lib_test\n#define __cpp_lib_test 1L\n#endif')['independent']
    assert not macro('#if __cpp_lib_test > 2\n#define __cpp_lib_test 3L\n#endif')['independent']


@pytest.mark.parametrize('dependency', ['_GLIBCXX_USE_CXX11_ABI', '_GLIBCXX_HAS_GTHREADS',
    '_GLIBCXX_HOSTED', '_GLIBCXX_USE_TBB_PAR_BACKEND', '_GLIBCXX_HAVE_LOCALE_H', 'UNKNOWN'])
def test_build_and_unknown_configuration_fail_closed(dependency):
    entry = macro(f'#if {dependency}\n#define __cpp_lib_test 1L\n#endif')
    assert not entry['independent'] and dependency in entry['unrecognised']


@pytest.mark.parametrize('predicate', ['__has_include', '__has_include_next'])
@pytest.mark.parametrize('operand', ['<ext/numeric_traits.h>', '"stacktrace"', 'HEADER(operand)'])
def test_header_test_arguments_are_not_macro_names(predicate, operand):
    expression = f'{predicate}({operand})'
    assert identifiers(expression) == {predicate}
    entry = macro(f'#if {expression}\n#define __cpp_lib_test 1L\n#endif', predefines={predicate})
    assert entry['unrecognised'] == [header_test_key(predicate, operand, '0/version')
                                      if operand.startswith(('<', '"')) else predicate]


def test_literal_include_operands_are_not_macro_names():
    data = classify({'0/root': '#include <ext/numeric_traits.h>',
                     '0/ext/numeric_traits.h': '#define __cpp_lib_test 1L'}, (), roots=['root'])
    assert data['roots']['root']['macros']['__cpp_lib_test']['dependencies'] == []


@pytest.mark.parametrize('broken', ['#else', '#ifdef X', '#undef BAD extra'])
def test_unparsed_and_computed_taint_only_reachable_roots(broken):
    files = {'0/clean': '#define __cpp_lib_test 1L',
             '0/bad': '#include <broken>\n#define __cpp_lib_test 1L',
             '0/broken': broken + '\n#include <leaf>',
             '0/leaf': '#define __cpp_lib_leaf 2L',
             '0/computed': '#include HEADER\n#define __cpp_lib_test 1L'}
    data = classify(files, (), roots=['clean', 'bad', 'computed'])
    assert data['roots']['clean']['macros']['__cpp_lib_test']['independent']
    bad = '<unparsed-file:0/broken>'
    assert data['roots']['bad']['taint'] == [bad]
    for entry in data['roots']['bad']['macros'].values():
        assert bad in entry['unrecognised']
    assert data['roots']['computed']['taint'] == ['<computed-include>']
    assert not data['roots']['computed']['macros']['__cpp_lib_test']['independent']
    assert data['unparsed']['0/broken'].startswith('0/broken: ')


def test_unparsed_feature_tokens_do_not_taint_another_root():
    data = audit('#define __cpp_lib_test 1L', {'0/broken': '#if 1\n#define __cpp_lib_hidden 1L'})
    assert data['roots']['version']['macros']['__cpp_lib_test']['independent']
    assert data['macros']['__cpp_lib_hidden'] == []


@pytest.mark.parametrize('wrapper_guard', ['_GLIBCXX_MATH_H', '_GLIBCXX_STDLIB_H'])
def test_search_order_quotes_and_include_next_wrapper_guards(wrapper_guard):
    files = {
        '0/root': '#include <cmath>',
        '0/cmath': '#ifndef _GLIBCXX_CMATH\n#define _GLIBCXX_CMATH 1\n#include_next <math.h>\n#endif',
        # A common C wrapper guard is nested in an outer else, not whole-file.
        '1/math.h': '#if __cplusplus < 1\n#include_next <math.h>\n#else\n'
                    '#ifndef _GLIBCXX_MATH_H\n#define _GLIBCXX_MATH_H 1\n#include "feature"\n#endif\n#endif',
        '1/feature': '#define __cpp_lib_test 1L',
        '0/feature': '#if WRONG_SEARCH_HIT\n#define __cpp_lib_test 2L\n#endif',
        '0/math.h': '#if WRONG_INCLUDE_NEXT_HIT\n#define __cpp_lib_test 3L\n#endif',
    }
    files['1/math.h'] = files['1/math.h'].replace('_GLIBCXX_MATH_H', wrapper_guard)
    data = classify(files, (), roots=['root'])
    entry = data['roots']['root']['macros']['__cpp_lib_test']
    assert entry['independent'] and entry['values'] == ['1L']
    assert entry['dependencies'] == ['__cplusplus']
    assert data['guards'] == sorted(['_GLIBCXX_CMATH', wrapper_guard])
    assert next(i for i in data['includes'] if i['file'] == '0/cmath')['target'] == '1/math.h'


@pytest.mark.parametrize('outside', ['#define GUARD 2', '#undef GUARD', '#define GUARD 1'])
def test_guard_written_elsewhere_is_not_trusted(outside):
    data = audit('#ifndef GUARD\n#define GUARD 1\n#define __cpp_lib_test 1L\n#endif', {'0/other': outside})
    assert data['roots']['version']['macros']['__cpp_lib_test']['unrecognised'] == ['GUARD']


def test_guards_not_globally_trusted_and_overrides_revoke_guard_trust():
    text = '#ifndef GUARD\n#define GUARD 1\n#endif\n#if GUARD\n#define __cpp_lib_test 1L\n#endif'
    assert macro(text)['unrecognised'] == ['GUARD']
    text = '#ifndef GUARD\n#define GUARD 1\n#define __cpp_lib_test 1L\n#endif'
    assert not macro(text, predefines={'GUARD'})['independent']
    assert not classify({'0/version': text}, (), {'GUARD'}, roots=['version'])['roots']['version']['macros']['__cpp_lib_test']['independent']
    # A later negative test is not the wrapper test, and may reflect SWITCH.
    text = '#if SWITCH\n#ifndef GUARD\n#define GUARD 1\n#endif\n#endif\n#ifndef GUARD\n#define __cpp_lib_test 1L\n#endif'
    assert macro(text)['unrecognised'] == ['GUARD']
    _, _, guards = parse('#ifndef GUARD\n#define GUARD 1\n#else\n#define X 1\n#endif', 'fixture')
    assert not guards


def test_compiler_inputs_and_candidate_writes_are_verified_per_root():
    feature = '#include <config>\n#if _GLIBCXX_FLOAT_IS_IEEE_BINARY32 && __SIZE_WIDTH__\n#define __cpp_lib_test 1L\n#endif'
    config = '#if __FLT_MANT_DIG__ == 24\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif'
    extra = {'0/config': config, '0/other': '#define __SIZE_WIDTH__ 2'}
    entry = macro(feature, extra=extra, predefines={'__FLT_MANT_DIG__', '__SIZE_WIDTH__'})
    assert entry['independent']
    assert not macro(feature, extra={'0/config': config.replace('__FLT_MANT_DIG__', '_GLIBCXX_HOSTED')},
                     predefines={'__SIZE_WIDTH__'})['independent']
    assert not macro(feature, extra={'0/config': config + '\n#undef _GLIBCXX_FLOAT_IS_IEEE_BINARY32'},
                     predefines={'__FLT_MANT_DIG__', '__SIZE_WIDTH__'})['independent']
    assert not macro('#define __SIZE_WIDTH__ 64\n#if __SIZE_WIDTH__\n#define __cpp_lib_test 1L\n#endif',
                     predefines={'__SIZE_WIDTH__'})['independent']


def test_verified_requests_alias_values_and_unwritten_alternatives():
    generated = ('#ifndef __cpp_lib_test\n#if __cplusplus > 0\n#define __glibcxx_test 202100L\n'
                 '#if defined(__glibcxx_want_all) || defined(__glibcxx_want_test)\n'
                 '#define __cpp_lib_test __glibcxx_test\n#endif\n#endif\n#endif\n#undef __glibcxx_want_test')
    extra = {'0/generated': generated, '0/other': '#define __glibcxx_want_all'}
    entry = macro('#define __glibcxx_want_test\n#include <generated>', extra=extra)
    assert entry['independent'] and entry['values'] == ['202100L']
    assert not macro(generated)['independent']  # prefix alone is insufficient
    extra['0/request'] = '#if THREADS\n#define __glibcxx_want_test\n#endif'
    assert 'THREADS' in macro('#include <request>\n#include <generated>', extra=extra)['unrecognised']


@pytest.mark.parametrize('text', ['#define __cpp_lib_test OTHER', '#define __cpp_lib_test(x) x',
                                 '#define __cpp_lib_test 1L\n#undef __cpp_lib_test'])
def test_nonliteral_writes_and_undef_fail_closed(text):
    entry = macro(text)
    assert not entry['independent']
    assert all(not p['independent'] for p in entry['pairs'].values())


def test_comments_raw_strings_continuations_and_malformed_directives():
    text = '/* #define __cpp_lib_fake 1 */\n#ifndef G\n#define G\n#de' + chr(92) + '\nfine __cpp_lib_test 201703L\n#endif'
    assert macro(text)['independent']
    assert not audit('auto x = R"(\n#define __cpp_lib_fake 1L\n)";')['macros']
    for text in ['#else', '#endif', '#if 1', '#define 123', '#undef X extra', '#if 1\n#else\n#elif 1']:
        with pytest.raises(ValueError):
            parse(text, 'fixture')


def report(build='a', value='1L', status='ok', independent=True):
    text = '#define __cpp_lib_test 1L'
    if not independent:
        text = '#if _GLIBCXX_HAS_GTHREADS\n' + text + '\n#endif'
    return dict(schema=2, generator=VERSION, build=build, gcc='14.2.0', major='14',
                std='c++23', triple='x86_64-linux-gnu', flags=[],
                member_inventory=inventory({'0/charconv': text}),
                headers={'charconv': dict(status=status, macros={} if value is None else {'__cpp_lib_test': value})},
                audit=classify({'0/charconv': text}, (), roots=['charconv']))


def test_agreement_presence_value_absence_and_explicit_unknown():
    data = merge([report('a'), report('b')], ['a', 'b'])
    assert get_agreement(data, '14', 'charconv')['defined'] == {'__cpp_lib_test': '1L'}
    for value in ['2L', None]:
        data = merge([report('a'), report('b', value)], ['a', 'b'])
        assert get_agreement(data, '14', 'charconv')['unknown']['__cpp_lib_test'] == 'cross-build-disagreement'
    data = merge([report('a', None), report('b', None)], ['a', 'b'])
    assert get_agreement(data, '14', 'charconv')['absent'] == ['__cpp_lib_test']
    for status in ['missing', 'error', 'disabled']:
        data = merge([report('a'), report('b', status=status)], ['a', 'b'])
        assert get_agreement(data, '14', 'charconv')['unknown']['__cpp_lib_test'] == 'unavailable-header'
    data = merge([report('a'), report('b', independent=False)], ['a', 'b'])
    assert get_classification(data, '14', 'charconv')['macros']['__cpp_lib_test']['dependencies'] == ['_GLIBCXX_HAS_GTHREADS']
    assert get_agreement(data, '14', 'charconv')['unknown']['__cpp_lib_test'] == 'config-dependent'
    assert get_snapshot(data, 'b', 'charconv')['macros']['__cpp_lib_test'] == '1L'


def test_merger_classifies_per_header_and_absence_needs_complete_root():
    data = report()
    data['headers']['other'] = dict(status='ok', macros={})
    data['audit'] = classify({'0/charconv': '#define __cpp_lib_test 1L',
                              '0/other': '#include COMPUTED'}, (), roots=data['headers'])
    merged = merge([data], ['a'])
    assert get_agreement(merged, '14', 'charconv')['defined']
    assert get_agreement(merged, '14', 'other')['unknown'] == {'__cpp_lib_test': 'config-dependent'}
    data['audit'] = classify({'0/charconv': '#if CONFIG\n#define __cpp_lib_test 1L\n#endif',
                              '0/other': ''}, (), roots=data['headers'])
    merged = merge([data], ['a'])
    assert get_agreement(merged, '14', 'other')['absent'] == ['__cpp_lib_test']


def test_merger_retains_independent_literal_pairs_and_rejects_unaudited_values():
    data = report(value='2L')
    data['audit'] = classify({'0/charconv': '#if __cplusplus > 0\n#define __cpp_lib_test 2L\n'
                             '#elif CONFIG\n#define __cpp_lib_test 1L\n#endif'}, (), roots=['charconv'])
    merged = merge([data], ['a'])
    entry = get_classification(merged, '14', 'charconv')['macros']['__cpp_lib_test']
    assert not entry['independent'] and entry['values'] == ['2L']
    assert get_agreement(merged, '14', 'charconv')['defined'] == {'__cpp_lib_test': '2L'}
    data['headers']['charconv']['macros']['__cpp_lib_test'] = '999L'
    assert not get_agreement(merge([data], ['a']), '14', 'charconv')['defined']


def test_full_matrix_versions_headers_and_schema_required():
    for reports, expected in [([report('a')], ['a', 'b']), ([report('a'), report('a')], ['a']),
                              ([report('a'), report('b')], ['a'])]:
        with pytest.raises(ValueError):
            merge(reports, expected)
    for field in ['schema', 'generator']:
        bad = report(); bad[field] = 1
        with pytest.raises(ValueError):
            merge([bad], ['a'])
    other = report('b'); other.update(major='17', gcc='17.1.0')
    other['headers']['new'] = dict(status='missing', macros={})
    result = merge([report(), other], ['a', 'b'])
    assert set(result['versions']) == {'14', '17'}
    assert get_agreement(result, '17', 'new')['unknown']
    assert any(b.startswith('profile-timus-') for b in expected_builds())
    assert 'profile-uoj-gcc10-cpp20' in expected_builds()
    assert 'extensions-uoj-gcc10' not in expected_builds()
    assert 'profile-spoj-gcc16-gnupp23' in expected_builds()
    assert 'profile-baekjoon-gcc14-gnupp23' in expected_builds()
    assert 'extensions-mingw' in expected_builds() and 'extensions-macos-arm64' not in expected_builds()


def test_compact_digest_determinism_and_evidence_only_check(tmp_path, capsys):
    a, b = report('a'), report('b')
    original = merge([a, b], ['a', 'b'])
    text = baseline_text(original)
    assert text == baseline_text(merge([b, a], ['b', 'a']))
    assert decode(json.loads(text)) == original
    assert 'audit' not in original['builds']['a']
    assert original['builds']['a']['evidence_sha256'] == digest(a)
    assert len(original['builds']['a']['evidence_sha256']) == 64
    path = tmp_path / 'library.json'; path.write_text(text)
    assert check(text, path)
    changed = copy.deepcopy(a)
    changed['audit']['includes'].append(dict(file='0/unrelated', operand='<new>', conditions=['CONFIG']))
    candidate = merge([changed, b], ['a', 'b'])
    assert candidate['agreement'] == original['agreement']
    assert candidate['versions'] == original['versions']
    assert not check(baseline_text(candidate), path)
    assert 'evidence_sha256' in capsys.readouterr().out
    assert not check('{}\n', tmp_path / 'absent')
    path.write_bytes(b'{}\r\n')
    assert not check(b'{}\n', path)
    assert 'line endings' in capsys.readouterr().out


def test_merger_cli_uploads_full_evidence_even_when_check_fails(tmp_path):
    artifacts = tmp_path / 'input'; artifacts.mkdir()
    reports = []
    for build in expected_builds():
        data = report(build); reports.append(data)
        write(artifacts / (build + '-library.json'), data)
    output = tmp_path / 'out/library.json'
    command = [sys.executable, str(ROOT / 'ci/library/merge.py'), str(artifacts),
               '--output', str(output), '--check', str(tmp_path / 'absent')]
    result = subprocess.run(command, capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and 'L1c data changed' in result.stderr
    full = json.loads(output.with_name('library-evidence.json').read_text())
    assert full['builds'] == {r['build']: r for r in reports}
    compact = json.loads(output.read_text())
    for report_ in reports:
        assert digest(full['builds'][report_['build']]) == compact['builds'][report_['build']]['evidence_sha256']
    result = subprocess.run(command[:-1] + [str(output)], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stderr


def test_capture_exact_flags_single_header_missing_error_empty_and_native(tmp_path):
    search = tmp_path / 'include'
    (search / 'ext/pb_ds').mkdir(parents=True)
    for name in ['charconv', 'empty', 'broken', 'ext/pb_ds/tree.hpp']:
        (search / name).write_text('')
    (search / 'charconv').write_text('#define __cpp_lib_test 1L')
    (search / 'ext/pb_ds/tree.hpp').write_text('#ifdef PB_DS_CLASS_C_DEC')
    libc = '#if 0\nint libc_only_member;\n#define CAT(x,y) x %:%: y\n#endif\n"string_hidden" /* comment_hidden */'
    (search / 'libc.h').write_text(libc)
    calls = []
    def compiler(executable, args, source='', check=True):
        calls.append((args, source, check))
        if args[0] == '-dumpfullversion':
            out = '15.2.0'
        elif args[0] == '-dumpmachine':
            out = 'x86_64-linux-gnu'
        elif args[0] == '--version':
            out = 'fixture GCC'
        elif '-dD' in args:
            out = '# 0 "<built-in>"\n#define __AVX2__ 1\n#define __cplusplus 202302L\n'
        else:
            out = '#define __cpp_lib_test 1L\n' if 'charconv' in source else ''
        return subprocess.CompletedProcess(args, 1 if 'broken' in source or 'tree.hpp' in source else 0, out, '')
    flags = ['-O2', '-DX=1', '-UX', '-march=native']
    with patch('capture.command', side_effect=compiler), patch('capture.header_names',
            return_value=['charconv', 'empty', 'missing', 'broken', 'ext/pb_ds/tree.hpp']):
        path = capture('/fixture/g++', 'c++23', flags, 'fixture', tmp_path / 'capture.json',
                       search=[search], reached={'0/charconv': search / 'charconv',
                           '1/libc.h': search / 'libc.h',
                           '0/ext/pb_ds/tree.hpp': search / 'ext/pb_ds/tree.hpp'})
    data = json.loads(path.read_text())
    assert data['member_inventory'] == inventory({'0/charconv': '#define __cpp_lib_test 1L',
                                                '1/libc.h': libc,
                                                '0/ext/pb_ds/tree.hpp': '#ifdef PB_DS_CLASS_C_DEC'})
    assert 'libc_only_member' in data['member_inventory']['names']
    assert 'string_hidden' not in data['member_inventory']['names']
    assert data['member_inventory']['token_pasting_headers'] == ['1/libc.h']
    assert data['headers']['charconv']['macros'] == {'__cpp_lib_test': '1L'}
    assert data['headers']['empty'] == dict(status='ok', macros={}, function_like=[])
    assert data['headers']['missing']['status'] == 'missing'
    assert data['headers']['broken']['status'] == 'error'
    assert data['headers']['ext/pb_ds/tree.hpp'] == dict(status='error', macros={})
    assert data['audit']['unparsed'] == {
        '0/ext/pb_ds/tree.hpp': '0/ext/pb_ds/tree.hpp: unterminated conditional'}
    assert root_macros(data['audit'], data['audit']['roots']['charconv'])['__cpp_lib_test']['independent']
    for args, source_text, _ in calls:
        if '-dM' in args:
            assert args == ['-x', 'c++', '-std=c++23', *flags, '-dM', '-E', '-']
            assert source_text.count('#include') == 1
    assert [source_ for args, source_, _ in calls if '-dM' in args] == [
        f'#include <{h}>\n' for h in ['charconv', 'empty', 'broken', 'ext/pb_ds/tree.hpp', 'bits/c++config.h']]
    assert '__AVX2__' in data['volatile']
    assert '__AVX2__' not in data['audit']['compiler_inputs']
    assert data['audit']['compiler_inputs']['__cplusplus'] == '#define __cplusplus 202302L'
    assert 'ext/pb_ds/tree.hpp' in header_names([search])
    assert dump('#define __glibcxx_a 201703L\n#define __cpp_lib_a __glibcxx_a') == {'__cpp_lib_a': '201703L'}
    assert dump('#define __cpp_lib_a 2L\n#define __GNUC__ 15') == {'__cpp_lib_a': '2L'}
    assert dump('#define __cpp_lib_a(x) x') == {}


@pytest.mark.parametrize('handoff', [False, True], ids=['profile', 'extensions'])
def test_capture_symlinked_headers_preserves_include_dependencies(tmp_path, handoff):
    from generate import reachable
    search, outside = tmp_path / 'include', tmp_path / 'uapi'
    search.mkdir()
    outside.mkdir()
    try:
        (search / 'asm').symlink_to(outside, target_is_directory=True)
        (search / 'alias').symlink_to(outside, target_is_directory=True)
    except (OSError, NotImplementedError) as error:
        pytest.skip(f'directory symlinks unavailable: {error}')
    (search / 'charconv').write_text('#if _GLIBCXX_HOSTED\n#include <asm/bitsperlong.h>\n#endif\n'
                                   '#if _GLIBCXX_HAS_GTHREADS\n#include <alias/bitsperlong.h>\n#endif\n')
    (outside / 'bitsperlong.h').write_text('#include "local.h"\n')
    (outside / 'local.h').write_text('#define __cpp_lib_test 1L\n')

    def compiler(executable, args, source='', check=True):
        out = '15.2.0' if args[0] == '-dumpfullversion' else 'fixture'
        return subprocess.CompletedProcess(args, 0, out, '')

    kwargs = {'reached': reachable([search], with_spellings=True)} if handoff else {}
    with patch('capture.command', side_effect=compiler), patch('capture.header_names', return_value=['charconv']):
        path = capture('/fixture/g++', 'c++23', [], 'fixture', tmp_path / 'symlink.json',
                       search=[search], **kwargs)
    data = json.loads(path.read_text())['audit']
    entry = root_macros(data, data['roots']['charconv'])['__cpp_lib_test']
    assert not entry['independent']
    assert entry['unrecognised'] == ['_GLIBCXX_HAS_GTHREADS', '_GLIBCXX_HOSTED']
    assert {definition['file'] for definition in data['macros']['__cpp_lib_test']} == {
        '0/asm/local.h', '0/alias/local.h'}
    assert {include['file'] for include in data['includes']} == {
        '0/charconv', '0/asm/bitsperlong.h', '0/alias/bitsperlong.h'}
    assert not data['unparsed']


def test_profile_forced_includes_have_no_header_facts(tmp_path):
    def compiler(executable, args, source='', check=True):
        text = '15.2.0' if args[0] == '-dumpfullversion' else 'fixture'
        return subprocess.CompletedProcess(args, 0, text, '')
    with patch('capture.command', side_effect=compiler), patch('capture.header_names', return_value=['charconv']):
        path = capture('/fixture/g++', 'c++23', ['-include', 'forced.h'], 'fixture',
                       tmp_path / 'disabled.json', search=[], reached={})
    assert json.loads(path.read_text())['headers']['charconv'] == dict(status='disabled', macros={})


def test_diagnostic_probe_separate_tu_no_added_headers_and_mismatch():
    data = report()
    data['audit']['macros']['__cpp_lib_absent'] = []
    generated = source(data, 'charconv')
    assert generated.count('#include') == 1
    assert '#include <charconv>' in generated
    assert '#ifdef __cpp_lib_absent' in generated
    lines = 'DLIB|charconv|<header>|ok\nDLIB|charconv|__cpp_lib_test|1L\nDLIB|charconv|__cpp_lib_absent|<undefined>\n'
    assert compare(data, 'charconv', lines) == []
    assert '__cpp_lib_test' in compare(data, 'charconv', lines.replace('|1L', '|2L'))[0]
    with pytest.raises(ValueError):
        compare(data, 'charconv', lines + lines)
    assert compare(data, 'charconv', '')
    data['headers']['charconv']['status'] = 'error'
    with pytest.raises(ValueError):
        compare(data, 'charconv', lines)


def test_workflow_wiring_and_actions_pinned():
    workflows = {n: yaml.safe_load((ROOT / f'.github/workflows/{n}.yml').read_text())
                 for n in ['library', 'extensions', 'profiles', 'drift']}
    pipeline = workflows['library']['jobs']
    assert pipeline['profiles']['with']['profiles'] == 'all'
    assert pipeline['profiles']['with']['artifact_prefix'] == 'library-snapshot'
    assert pipeline['profiles']['with']['cold_start'] == '${{ inputs.cold_start || false }}'
    assert workflows['library'][True]['workflow_call']['inputs']['cold_start']['default'] is False
    assert workflows['profiles'][True]['workflow_call']['inputs']['cold_start']['default'] is False
    assert workflows['drift']['jobs']['library']['with']['cold_start'] == (
        "${{ github.event_name == 'schedule' && github.event.schedule == '17 6 * * 1' }}")
    assert set(pipeline['data']['needs']) == {'profiles', 'extensions'}
    assert any('--check data/library/library.json' in s.get('run', '') for s in pipeline['data']['steps'])
    upload = next(s for s in pipeline['data']['steps'] if s.get('with', {}).get('name') == 'library-generated')
    assert set(upload['with']['path'].splitlines()) == {'out/library/library.json', 'out/library/library-evidence.json'}
    assert 'library' in workflows['drift']['jobs']
    assert 'library-comparison' in workflows['drift']['jobs']['report']['needs']
    for name, workflow in workflows.items():
        assert workflow['permissions'] == {'contents': 'read'}
        for job in workflow['jobs'].values():
            for step in job.get('steps', []):
                if 'uses' in step:
                    if step['uses'].startswith('./'):
                        # In-repo composite action: its own external uses must be pinned.
                        local = yaml.safe_load((ROOT / step['uses'] / 'action.yml').read_text())
                        inner = [s['uses'] for s in local['runs']['steps'] if 'uses' in s]
                        assert inner and all('@' in u and len(u.split('@')[1]) == 40 for u in inner), step['uses']
                        continue
                    assert '@' in step['uses'] and len(step['uses'].split('@')[1]) == 40
    for job in ['snapshot', 'snapshot-container']:
        upload = next(s for s in workflows['profiles']['jobs'][job]['steps'] if s.get('with', {}).get('name', '').endswith('${{ matrix.profile }}'))
        assert '-library.json' in upload['with']['path']
    container = workflows['profiles']['jobs']['snapshot-container']
    assert container['timeout-minutes'] == 30
    setup = next(s for s in container['steps'] if s.get('name') == 'Install container tools')
    assert 'time apt-get' in setup['run'] and 'Acquire::http::Timeout=30' in setup['run']
    assert 'ninja-build g++' not in setup['run']
    snapshot = next(s for s in container['steps'] if s.get('name', '').startswith('Snapshot Ubuntu'))
    assert 'time python3' in snapshot['run']
    assert '${SNAPSHOT_CXX:-g++-15}' in snapshot['run']
    probe = next(s for s in container['steps'] if s.get('name') == 'Produce Ubuntu expected diagnostic output')
    assert '${SNAPSHOT_CXX:-g++-15}' in probe['run']




def test_per_root_all_path_evidence_against_small_graph_oracle():
    for seed in range(40):
        rng = random.Random(seed)
        nodes = list(range(6))
        edges = [(a, b, f'SWITCH_{a}_{b}') for a in nodes for b in nodes if rng.random() < .2]
        files = {f'0/h{a}': f'#define __cpp_lib_f{a} 1L\n' + ''.join(
            f'#if {dep}\n#include <h{b}>\n#endif\n' for source, b, dep in edges if source == a) for a in nodes}
        closure = {a: {a} for a in nodes}
        for _ in nodes:
            for a, b, _ in edges:
                closure[a].update(closure[b])
        result = classify(files, (), roots=[f'h{a}' for a in nodes])
        for root in nodes:
            macros = result['roots'][f'h{root}']['macros']
            assert set(macros) == {f'__cpp_lib_f{a}' for a in closure[root]}
            for target in closure[root]:
                expected = sorted(dep for a, b, dep in edges if a in closure[root] and target in closure[b])
                entry = macros[f'__cpp_lib_f{target}']
                assert entry['dependencies'] == expected, (seed, root, target)
                assert entry['independent'] == (not expected)


def test_request_sccs_match_frozen_reference_for_all_three_node_graphs():
    # The old global include semantics are deliberately not the oracle. Its
    # request/value expansion still supplies an independent single-file oracle.
    names = ['__glibcxx_want_' + str(i) for i in range(3)]
    for mask in range(1 << 9):
        text = ''
        for i, name in enumerate(names):
            deps = [other for j, other in enumerate(names) if mask & (1 << (3*i+j))]
            if deps:
                text += '#if ' + ' && '.join(deps) + '\n'
            text += f'#define {name}\n'
            if deps:
                text += '#endif\n'
            text += f'#if {name}\n#define __cpp_lib_{i} 1L\n#endif\n'
        files = {'0/version': text}
        actual = classify(files, (), roots=['version'])['roots']['version']['macros']
        expected = reference.classify(files, ())['macros']
        for name in actual:
            for field in ('values', 'independent', 'dependencies'):
                assert actual[name][field] == expected[name][field], (mask, name, field)
        reach = {i: {j for j in range(3) if mask & (1 << (3*i+j))} for i in range(3)}
        for _ in range(3):
            for i in range(3):
                reach[i].update(set().union(*(reach[j] for j in list(reach[i]))))
        cyclic = {i for i in range(3) if i in reach[i]}
        for i in range(3):
            bad = sorted(names[j] for j in (reach[i] | {i}) & cyclic)
            assert actual[f'__cpp_lib_{i}']['unrecognised'] == bad


def test_shared_request_and_value_chains_scale_without_losing_evidence():
    text = '#define __glibcxx_want_0\n#define __glibcxx_want_1\n'
    text += '#define __glibcxx_0 202600L\n#define __glibcxx_1 202600L\n'
    for i in range(2, 60):
        text += (f'#if __glibcxx_want_{i-1} && __glibcxx_want_{i-2}\n'
                 f'#define __glibcxx_want_{i}\n#endif\n'
                 f'#define __glibcxx_{i} __glibcxx_{i-1}\n'
                 f'#define __glibcxx_{i} __glibcxx_{i-2}\n')
    for i in range(60):
        text += f'#if __glibcxx_want_{i}\n#define __cpp_lib_{i} __glibcxx_{i}\n#endif\n'
    macros = classify({'0/version': text}, (), roots=['version'])['roots']['version']['macros']
    assert len(macros) == 60
    assert all(e['values'] == ['202600L'] and e['independent'] for e in macros.values())


def test_delta_maps_restore_all_classifications_and_default_taint():
    reports = []
    for i in range(3):
        headers = {f'h{h}': dict(status='ok', macros={}) for h in range(9)}
        files = {f'0/h{h}': '#include <version>\n' + (f'#if SWITCH_{h}\n#include <version>\n#endif' if h else '')
                 for h in range(8)}
        files['0/version'] = ''.join(f'#if BUILTIN_{n}\n#define __cpp_lib_f{n} {n}L\n#endif\n' for n in range(12))
        files['0/h7'] += '\n#include COMPUTED'
        files['0/h8'] = '#include <partial>'
        files['0/partial'] = ''.join(f'#if BUILTIN_{n}\n#define __cpp_lib_f{n} {n}L\n#endif\n' for n in range(11))
        data = report(str(i)); data['headers'] = headers
        data['audit'] = classify(files, {f'BUILTIN_{n}' for n in range(12)}, roots=headers)
        reports.append(data)
    merged = merge(reports, ['0', '1', '2'])
    assert any('base' in s for s in merged['macro_sets'].values())
    for header in reports[0]['headers']:
        decoded = get_classification(merged, '14', header)
        original = reports[0]['audit']['roots'][header]
        assert decoded['default']['dependencies'] == original['taint']
        for name, entry in original['macros'].items():
            restored = decoded['macros'][name]
            assert restored['independent'] == entry['independent']
            assert restored['values'] == sorted(v for v, p in entry['pairs'].items() if p['independent'])
            assert restored['dependencies'] == sorted(set(entry['dependencies']) | set(entry['unrecognised']))


def test_negative_guard_before_entering_another_file_needs_path_proof():
    files = {'0/root': '#ifndef G\n#include <feature>\n#endif',
             '0/feature': '#ifndef G\n#define G 1\n#define __cpp_lib_test 1L\n#endif'}
    result = classify(files, (), roots=['root'])['roots']['root']['macros']['__cpp_lib_test']
    assert result['independent'] and result['dependencies'] == []
    # A sibling may already have entered the guarded file. Retain the guard
    # uncertainty and the sibling's configuration, rather than assuming fresh.
    files['0/root'] = '#if SWITCH\n#include <feature>\n#endif\n#ifndef G\n#include <middle>\n#endif'
    files['0/middle'] = '#include <feature>'
    result = classify(files, (), roots=['root'])['roots']['root']['macros']['__cpp_lib_test']
    assert result['unrecognised'] == ['G', 'SWITCH']


def test_else_and_negated_own_tests_are_not_treated_as_own_ifndef():
    for text in ('#ifndef __cpp_lib_test\n#else\n#define __cpp_lib_test 1L\n#endif',
                 '#if !(!defined(__cpp_lib_test))\n#define __cpp_lib_test 1L\n#endif',
                 '#if !defined(__cpp_lib_test) == 0\n#define __cpp_lib_test 1L\n#endif'):
        assert macro(text)['unrecognised'] == ['__cpp_lib_test']


def test_same_guard_in_distinct_files_and_include_parent_spelling_fail_closed():
    data = classify({'0/root': '#include "sub/../feature"',
                     '0/sub/../feature': '#ifndef G\n#define G 1\n#define __cpp_lib_test 1L\n#endif',
                     '0/another': '#ifndef G\n#define G 1\n#define SOMETHING_ELSE 1\n#endif'}, (), roots=['root'])
    assert data['roots']['root']['macros']['__cpp_lib_test']['unrecognised'] == ['G']


@pytest.fixture
def trust_files():
    # Reduced GCC 15 request/value plumbing, including a return to the macro
    # provider through a feature-conditional include (concepts -> type_traits).
    return {
        '0/charconv': '#include <bit>\n#define __glibcxx_want_to_chars\n#include <bits/version.h>',
        '0/bit': '#include <concepts>\n#if _GLIBCXX_HOSTED || __has_include(<ext/numeric_traits.h>)\n'
                 '#include <ext/numeric_traits.h>\n#endif',
        '0/concepts': '#define __glibcxx_want_concepts\n#include <bits/version.h>\n'
                      '#if defined(__cpp_lib_concepts)\n#include <type_traits>\n#endif',
        '0/type_traits': '#include <bits/version.h>\n#if __glibcxx_type_trait_variable_templates\n'
                         '#include <concepts>\n#endif',
        '0/ext/numeric_traits.h': '#include <type_traits>\n#include <bits/c++config.h>',
        '0/bits/c++config.h': '#if __has_include(<pstl/pstl_config.h>)\n#include <pstl/pstl_config.h>\n#endif',
        '0/pstl/pstl_config.h': '',
        '0/bits/version.h': (
            '#ifndef __cpp_lib_concepts\n#if __cplusplus > 201703L\n#define __glibcxx_concepts 202002L\n'
            '#if defined(__glibcxx_want_concepts)\n#define __cpp_lib_concepts 202002L\n#endif\n#endif\n#endif\n'
            '#undef __glibcxx_want_concepts\n'
            '#ifndef __cpp_lib_type_trait_variable_templates\n#if __cplusplus > 201402L\n'
            '#define __glibcxx_type_trait_variable_templates 201510L\n#endif\n#endif\n'
            '#if __cplusplus > 201402L\n#if defined(__glibcxx_want_to_chars)\n'
            '#define __cpp_lib_to_chars 201611L\n#endif\n#endif\n#undef __glibcxx_want_to_chars'),
        '0/syncstream': '#if _GLIBCXX_USE_CXX11_ABI\n#define __cpp_lib_syncbuf 201803L\n#endif',
        '0/thread': '#if _GLIBCXX_HAS_GTHREADS\n#define __cpp_lib_jthread 201911L\n#endif',
    }


def trust_report(files, build='a', hosted='1', present=True):
    audit_ = classify(files, (), roots=['charconv', 'syncstream', 'thread'])
    data = dict(schema=2, generator=VERSION, build=build, major='15', gcc='15.2.0',
                std='c++23', triple='x86_64-linux-gnu', flags=[],
                member_inventory=inventory(files),
                headers={'charconv': dict(status='ok', macros={'__cpp_lib_to_chars': '201611L'})},
                audit=audit_, observations=dict(hosted=hosted,
                    headers={k: present for k in audit_['header_tests']}))
    apply_trust(audit_, trusted_build_inputs(data, [data]))
    return data


def test_gcc15_to_chars_trust_fixture_and_config_negatives(trust_files):
    a, b = trust_report(trust_files), trust_report(trust_files, 'b')
    merged = merge([a, b], ['a', 'b'])
    assert get_agreement(merged, '15', 'charconv')['defined'] == {'__cpp_lib_to_chars': '201611L'}
    root = a['audit']['roots']['charconv']
    assert root['macros']['__cpp_lib_to_chars']['independent']
    for name in ['__cpp_lib_concepts', '__glibcxx_type_trait_variable_templates']:
        assert root['trusted_inputs'][name] == dict(rule='independent-library-macro', root='charconv')
    assert root['trusted_inputs']['_GLIBCXX_HOSTED']['rule'] == 'all-major-builds-hosted'
    assert root['trusted_inputs']['_GLIBCXX_HOSTED']['builds'] == ['a', 'b']
    for header, name, config in [('syncstream', '__cpp_lib_syncbuf', '_GLIBCXX_USE_CXX11_ABI'),
                                 ('thread', '__cpp_lib_jthread', '_GLIBCXX_HAS_GTHREADS')]:
        entry = a['audit']['roots'][header]['macros'][name]
        assert not entry['independent'] and config in entry['unrecognised']


@pytest.mark.parametrize('hosted', ['0', None])
def test_nonhosted_or_missing_build_revokes_hosted_trust(trust_files, hosted):
    a, b = trust_report(trust_files), trust_report(trust_files, 'b', hosted=hosted)
    assert a['audit']['roots']['charconv']['macros']['__cpp_lib_to_chars']['independent']
    merged = merge([a, b], ['a', 'b'])
    assert get_agreement(merged, '15', 'charconv')['unknown']['__cpp_lib_to_chars'] == 'config-dependent'
    assert '_GLIBCXX_HOSTED' not in a['audit']['trusted_inputs']
    assert '_GLIBCXX_HOSTED' in a['audit']['roots']['charconv']['macros']['__cpp_lib_to_chars']['unrecognised']


@pytest.mark.parametrize('predicate', ['__has_include', '__has_include_next'])
@pytest.mark.parametrize('present', [True, False])
def test_header_presence_requires_all_builds_including_negative_answers(predicate, present):
    files = {'0/charconv': f'#if {predicate}(<optional.h>)\n#define __cpp_lib_to_chars 201611L\n#endif'}
    a, b = trust_report(files, present=present), trust_report(files, 'b', present=present)
    merged = merge([a, b], ['a', 'b'])
    assert get_agreement(merged, '15', 'charconv')['defined']
    key = next(iter(a['audit']['header_tests']))
    assert a['audit']['trusted_inputs'][key]['value'] is present
    for other in [not present, None]:
        b['observations']['headers'][key] = other
        merged = merge([a, b], ['a', 'b'])
        assert not get_agreement(merged, '15', 'charconv')['defined']
        assert key not in a['audit']['trusted_inputs']
    del b['observations']
    assert not get_agreement(merge([a, b], ['a', 'b']), '15', 'charconv')['defined']


def test_reproduced_profile_header_scope_and_major_isolation():
    files = {'0/charconv': '#if __has_include(<optional.h>)\n#define __cpp_lib_to_chars 201611L\n#endif'}
    a, b = trust_report(files), trust_report(files, 'b', present=False)
    a['reproduced'] = True
    merge([a, b], ['a', 'b'])
    key = next(iter(a['audit']['header_tests']))
    assert a['audit']['trusted_inputs'][key]['builds'] == ['a']
    assert key not in b['audit']['trusted_inputs']
    b['major'] = '14'
    a['reproduced'] = False
    merge([a, b], ['a', 'b'])
    assert a['audit']['trusted_inputs'][key]['builds'] == ['a']
    assert b['audit']['trusted_inputs'][key]['builds'] == ['b']


def test_dependent_library_macro_and_other_root_never_grant_trust():
    files = {'0/charconv': '#include <base>\n#if defined(__cpp_lib_base)\n'
                          '#define __cpp_lib_to_chars 201611L\n#endif',
             '0/base': '#if _GLIBCXX_HAS_GTHREADS\n#define __cpp_lib_base 1L\n#endif',
             '0/other': '#define __cpp_lib_unrelated 1L'}
    data = trust_report(files)
    entry = data['audit']['roots']['charconv']['macros']['__cpp_lib_to_chars']
    assert not entry['independent'] and entry['unrecognised'] == ['_GLIBCXX_HAS_GTHREADS']
    assert '__cpp_lib_base' not in data['audit']['roots']['charconv']['trusted_inputs']
    files['0/charconv'] = files['0/charconv'].replace('__cpp_lib_base', '__cpp_lib_unrelated')
    entry = trust_report(files)['audit']['roots']['charconv']['macros']['__cpp_lib_to_chars']
    assert entry['unrecognised'] == ['__cpp_lib_unrelated']


def test_library_condition_fixpoint_and_unanchored_cycles():
    text = '#define __cpp_lib_base 1L\n'
    for i in range(80):
        previous = '__cpp_lib_base' if not i else f'__glibcxx_link_{i-1}'
        text += f'#if {previous}\n#define __glibcxx_link_{i} 1L\n#endif\n'
    text += '#if __glibcxx_link_79\n#define __cpp_lib_test 1L\n#endif'
    assert macro(text)['independent']
    for cycle in ['#if __cpp_lib_base\n#define __cpp_lib_base 1L\n#endif',
                  '#if __glibcxx_b\n#define __cpp_lib_base 1L\n#endif\n'
                  '#if __cpp_lib_base\n#define __glibcxx_b 1L\n#endif']:
        entry = macro(cycle + '\n#if __cpp_lib_base\n#define __cpp_lib_test 1L\n#endif')
        assert not entry['independent'] and '__cpp_lib_base' in entry['unrecognised']


def test_build_input_probes_batch_contexts_hosted_alias_and_fail_closed(tmp_path):
    search = [tmp_path / 'first', tmp_path / 'second', tmp_path / 'third']
    files = {'1/sub/header': '#if __has_include_next(<h>) && __has_include("local.h")\n'
                            '#define __cpp_lib_test 1L\n#endif'}
    audit_ = classify(files, (), roots=['sub/header'])
    calls = []
    def compiler(executable, args, source='', check=True):
        calls.append((args, source))
        output = ('#define _GLIBCXX_HOSTED __STDC_HOSTED__\n#define __STDC_HOSTED__ 1\n' if '-dM' in args
                  else 'DLIB_INPUT_0 1\n')
        return subprocess.CompletedProcess(args, 0, output, '')
    result = build_inputs('g++', 'c++23', ['-O2'], search, audit_, compiler)
    assert result['hosted'] == '1' and set(result['headers'].values()) == {True}
    assert len(calls) == 3
    next_args = next(a for a, s in calls if '__has_include(<h>)' in s)
    assert next_args == ['-x', 'c++', '-std=c++23', '-nostdinc', '-I-', '-I', str(search[2]), '-E', '-P', '-']
    quote_args = next(a for a, s in calls if '__has_include("local.h")' in s)
    assert quote_args[quote_args.index('-iquote') + 1] == str(search[1] / 'sub')
    def failed(*args, **kwargs):
        return subprocess.CompletedProcess([], 1, '', 'fixture error')
    result = build_inputs('g++', 'c++23', [], search, audit_, failed)
    assert result['hosted'] is None and set(result['headers'].values()) == {None}


def test_header_probe_conflicting_contexts_missing_records_and_overrides(tmp_path):
    files = {f'{i}/header': '#if __has_include_next("local.h")\n#define __cpp_lib_test 1L\n#endif'
             for i in range(2)}
    audit_ = classify(files, (), roots=['header'])
    search = [tmp_path / 'first', tmp_path / 'second']
    def compiler(executable, args, source='', check=True):
        if '-dM' in args:
            output = '#define _GLIBCXX_HOSTED 1\n'
        else:
            # include_next ignores the source's local quote directory. Two
            # spellings of one query must both agree before evidence is usable.
            assert '-iquote' not in args
            output = f'DLIB_INPUT_0 {int("-I" in args)}\n'
        return subprocess.CompletedProcess(args, 0, output, '')
    observed = build_inputs('g++', 'c++23', [], search, audit_, compiler)
    assert observed['hosted'] == '1' and set(observed['headers'].values()) == {None}
    audit_['blocked_inputs'] = ['_GLIBCXX_HOSTED', '__has_include_next']
    observed = build_inputs('g++', 'c++23', [], search, audit_, compiler)
    assert observed['hosted'] is None and set(observed['headers'].values()) == {None}
    audit_['blocked_inputs'] = []
    def missing(*args, **kwargs):
        return subprocess.CompletedProcess([], 0, '', '')
    observed = build_inputs('g++', 'c++23', [], search, audit_, missing)
    assert observed['hosted'] is None and set(observed['headers'].values()) == {None}


def test_absolute_includes_are_explicit_unknown_not_proven_absence():
    result = classify({'0/root': '#include "/not-a-search-relative-name"\n#define __cpp_lib_test 1L'}, (), roots=['root'])
    assert result['roots']['root']['taint'] == ['<absolute-include>']


def test_fourteen_build_compact_size_and_classifications_survive_sharing():
    reports = []
    names = [f'__cpp_lib_feature_{i}' for i in range(242)]
    headers = [f'ext/pb_ds/detail/header_{h}.hpp' for h in range(397)]
    for i in range(14):
        major = str(10 + i//2)
        values = {n: f'{202000 + 100*int(major) + j}L' for j, n in enumerate(names)}
        roots, source_records = {}, {}
        for h, header in enumerate(headers):
            deps = [f'CONFIG_{h % 20}'] if h else ['__cplusplus']
            # Identical synthetic records can share storage without changing
            # serialized evidence. Keep the full 14-build/397-root/242-name
            # stress case within the memory budget of local verification.
            key = (bool(h), tuple(deps))
            if key not in source_records:
                source_records[key] = {n: dict(independent=not h, values=[v], dependencies=deps,
                                             unrecognised=deps if h else [],
                                             requirements=deps if h else [],
                                             pairs={v: dict(independent=not h, requirements=deps if h else [])})
                                       for n, v in values.items()}
            roots[header] = dict(macros=source_records[key], taint=[])
        reports.append(dict(schema=2, generator=VERSION, build=f'build-{i}', major=major,
                            std='c++23', triple='x86_64-linux-gnu', flags=[],
                            member_inventory=inventory({}),
                            headers={h: dict(status='ok', macros=values) for h in headers},
                            audit=dict(generator=VERSION, macros=dict.fromkeys(names, []), roots=roots)))
    data = merge(reports, [r['build'] for r in reports])
    assert len(baseline_text(data).encode()) < 2_000_000
    for report_ in reports:
        for header in (headers[0], headers[-1]):
            assert get_snapshot(data, report_['build'], header) == report_['headers'][header]
            restored = get_classification(data, report_['major'], header)['macros']
            for name, entry in report_['audit']['roots'][header]['macros'].items():
                assert restored[name]['independent'] == entry['independent']
                assert restored[name]['dependencies'] == entry['dependencies']


@pytest.mark.parametrize('generated', [False, True], ids=['gcc13-distributed', 'gcc14-generated'])
def test_charconv_compiler_only_conditions_survive_unrelated_pbds_paths(generated):
    condition = ('__cplusplus >= 201703L && _GLIBCXX_FLOAT_IS_IEEE_BINARY32 && '
                 '_GLIBCXX_DOUBLE_IS_IEEE_BINARY64 && __SIZE_WIDTH__ >= 32')
    feature = f'#if {condition}\n#define __cpp_lib_to_chars 201611L\n#endif'
    files = {
        '0/charconv': '#include <bits/c++config.h>\n',
        '0/bits/c++config.h': '#ifndef CONFIG_GUARD\n#define CONFIG_GUARD 1\n'
                             '#if __FLT_MANT_DIG__ == 24\n#define _GLIBCXX_FLOAT_IS_IEEE_BINARY32 1\n#endif\n'
                             '#if __DBL_MANT_DIG__ == 53\n#define _GLIBCXX_DOUBLE_IS_IEEE_BINARY64 1\n#endif\n#endif',
        '0/pb_ds': '#if PB_DS_TREE_TRACE && _GLIBCXX_DEBUG\n#include <charconv>\n#endif',
    }
    if generated:
        files['0/charconv'] += '#define __glibcxx_want_to_chars\n#include <bits/version.h>'
        files['0/bits/version.h'] = ('#ifndef __cpp_lib_to_chars\n'
            f'#if {condition}\n#define __glibcxx_to_chars 201611L\n'
            '#if defined(__glibcxx_want_all) || defined(__glibcxx_want_to_chars)\n'
            '#define __cpp_lib_to_chars __glibcxx_to_chars\n#endif\n#endif\n#endif\n#undef __glibcxx_want_to_chars')
        files['0/version'] = '#define __glibcxx_want_all\n#include <bits/version.h>'
    else:
        files['0/charconv'] += feature
    data = classify(files, {'__FLT_MANT_DIG__', '__DBL_MANT_DIG__', '__SIZE_WIDTH__'}, roots=['charconv', 'pb_ds'])
    clean = data['roots']['charconv']['macros']['__cpp_lib_to_chars']
    assert clean['independent'] and clean['values'] == ['201611L']
    assert not data['roots']['pb_ds']['macros']['__cpp_lib_to_chars']['independent']
    assert 'PB_DS_TREE_TRACE' not in clean['dependencies']


def test_request_replacements_in_another_root_do_not_override_local_evidence():
    files = {'0/root': '#define __glibcxx_want_test\n#if __glibcxx_want_test\n#define __cpp_lib_test 1L\n#endif',
             '0/other': '#define __glibcxx_want_test BAD'}
    assert classify(files, (), roots=['root'])['roots']['root']['macros']['__cpp_lib_test']['independent']
    files['0/root'] = '#include <other>\n' + files['0/root']
    assert not classify(files, (), roots=['root'])['roots']['root']['macros']['__cpp_lib_test']['independent']


def test_internal_own_ifndef_never_erases_inbound_feature_conditions():
    files = {'0/root': '#if __cpp_lib_test\n#include <internal>\n#endif\n#include <feature>',
             '0/internal': '#define __glibcxx_test 1L',
             '0/feature': '#define __cpp_lib_test __glibcxx_test'}
    entry = classify(files, (), roots=['root'])['roots']['root']['macros']['__cpp_lib_test']
    assert not entry['independent']
    assert '__cpp_lib_test' in entry['unrecognised']


def test_standard_macro_dump_records_only_objects_and_integer_chains():
    from audit import INTEGER
    text = ('#define __FLT_EVAL_METHOD__ 2\n#define __alias __FLT_EVAL_METHOD__\n'
            '#define FLT_EVAL_METHOD __alias\n#define FLT_RADIX 2\n'
            '#define NULL __null\n#define HUGE_VAL (__builtin_huge_val ())\n'
            '#define errno (*__errno_location ())\n#define assert(x) ((void)0)\n'
            '#define __cpp_lib_test 1L\n#define UNLISTED 42\n#define NDEBUG\n')
    values = dump(text)
    assert values == {'FLT_EVAL_METHOD': '2', 'FLT_RADIX': '2', 'NULL': '__null',
                      'HUGE_VAL': '(__builtin_huge_val ())', 'errno': '(*__errno_location ())',
                      '__cpp_lib_test': '1L', 'NDEBUG': ''}
    for value in ['0', '2', '201703L', '0xffUL', '077', '0b10', "1'000", '42UZ']:
        assert INTEGER.fullmatch(value)
    for value in ['(0)', '-1', '(-1)', '1 + 1', '0.0', '08', '2LLLL', '1uu', '0x', '']:
        assert not INTEGER.fullmatch(value)
    with pytest.raises(ValueError, match='duplicate'):
        dump('#define FLT_RADIX 2\n#define FLT_RADIX 3')
    assert dump('#define FLT_RADIX other\n#define other FLT_RADIX')['FLT_RADIX'] == 'other'


def test_standard_macro_compiler_alias_and_float_header_reset():
    files = {'0/cfloat': '#include <float.h>', '1/float.h':
             '#undef FLT_EVAL_METHOD\n#if __cplusplus > 201703L\n'
             '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__\n#else\n'
             '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__\n#endif\n'
             '#define assert(x) x\n#define NULL __null'}
    predefines = {'__FLT_EVAL_METHOD__': '#define __FLT_EVAL_METHOD__ 0',
                  '__FLT_EVAL_METHOD_TS_18661_3__': '#define __FLT_EVAL_METHOD_TS_18661_3__ 2'}
    result = classify(files, predefines, roots=['cfloat'])
    root = result['roots']['cfloat']
    entry = root['macros']['FLT_EVAL_METHOD']
    assert root['reset_prefixes'] == ['FLT_EVAL_METHOD']
    assert entry['values'] == ['0', '2']
    assert all(p['independent'] for p in entry['pairs'].values())
    assert not entry['independent']  # No absence/identity claim for an undef.
    assert 'assert' not in root['macros']
    assert not root['macros']['NULL']['pairs']
    assert result['macros']['FLT_EVAL_METHOD'][0]['value'] is None
    # An absent/blocked/locally overwritten compiler alias cannot license a value.
    for blocked, extra in [({'__FLT_EVAL_METHOD__', '__FLT_EVAL_METHOD_TS_18661_3__'}, ''),
                           (set(), '\n#define __FLT_EVAL_METHOD__ 0\n'
                                   '#define __FLT_EVAL_METHOD_TS_18661_3__ 2')]:
        changed = dict(files)
        changed['1/float.h'] += extra
        entry = classify(changed, predefines, blocked, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
        assert not entry['pairs']
    for extra in ['\n#undef FLT_EVAL_METHOD', '\n#define FLT_EVAL_METHOD (0)']:
        changed = dict(files)
        changed['1/float.h'] += extra
        entry = classify(changed, predefines, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
        assert all(not p['independent'] for p in entry['pairs'].values())
    changed = dict(files, **{'0/other': '#undef FLT_EVAL_METHOD'})
    changed['0/cfloat'] += '\n#include <other>'
    entry = classify(changed, predefines, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
    assert all(not p['independent'] for p in entry['pairs'].values())


def test_float_reset_with_forwarding_fallback_keeps_all_real_inputs():
    files = {'0/cfloat': '#include <float.h>\n#if __cplusplus >= 201103L\n'
                         '#ifndef FLT_EVAL_METHOD\n#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__\n#endif\n#endif',
             '1/float.h': '#undef FLT_EVAL_METHOD\n#ifdef __STDC_WANT_IEC_60559_TYPES_EXT__\n'
                          '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__\n#else\n'
                          '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__\n#endif'}
    predefines = {'__FLT_EVAL_METHOD__': '#define __FLT_EVAL_METHOD__ 0',
                  '__FLT_EVAL_METHOD_TS_18661_3__': '#define __FLT_EVAL_METHOD_TS_18661_3__ 0'}
    result = classify(files, predefines, roots=['cfloat'])
    entry = result['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
    assert entry['pairs']['0']['independent']
    assert entry['pairs']['0']['dependencies'] == ['__FLT_EVAL_METHOD_TS_18661_3__',
        '__FLT_EVAL_METHOD__', '__STDC_WANT_IEC_60559_TYPES_EXT__', '__cplusplus']
    assert not entry['independent']  # A reset still cannot license absence.
    assert result['macros']['FLT_EVAL_METHOD'][1]['value'] is None
    # Missing/native/overridden aliases and locally written opt-ins still block.
    for blocked, extra in [({'__FLT_EVAL_METHOD__'}, ''),
                           ({'__STDC_WANT_IEC_60559_TYPES_EXT__'}, ''),
                           (set(), '\n#define __STDC_WANT_IEC_60559_TYPES_EXT__ 1')]:
        changed = dict(files)
        changed['1/float.h'] += extra
        e = classify(changed, predefines, blocked, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
        assert not e['pairs']['0']['independent']
    # A later undef in any file remains a possible final write.
    changed = dict(files, **{'2/other': '#undef FLT_EVAL_METHOD'})
    changed['0/cfloat'] += '\n#include <other>'
    e = classify(changed, predefines, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
    assert not e['pairs']['0']['independent']


@pytest.mark.parametrize('definitions', [
    '#if SWITCH\n#define FLT_EVAL_METHOD 0\n#endif',
    '#if A\n#define FLT_EVAL_METHOD 0\n#elif B\n#define FLT_EVAL_METHOD 0\n#endif',
    '#define FLT_EVAL_METHOD 0\n#undef FLT_EVAL_METHOD',
    '#define FLT_EVAL_METHOD (0)',
])
def test_uncovered_reset_or_unsupported_definition_stays_blocked(definitions):
    entry = classify({'0/cfloat': '#include <earlier>\n#undef FLT_EVAL_METHOD\n' + definitions,
                      '0/earlier': '#define FLT_EVAL_METHOD 0'},
                     {'SWITCH', 'A', 'B'}, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
    assert not any(p['independent'] for p in entry['pairs'].values())


def test_standard_macro_capture_uses_exact_profile_argv_and_merge_disagrees(tmp_path):
    search = tmp_path / 'include'
    search.mkdir()
    header = search / 'cfloat'
    header.write_text('#undef FLT_EVAL_METHOD\n#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__\n'
                      '#define NULL __null\n#define assert(x) x')
    reports, calls = [], []
    def compiler(executable, argv, source='', check=True):
        calls.append((str(executable), argv, source))
        value = '2' if '-mfpmath=387' in argv else '0'
        if argv[0] == '-dumpfullversion':
            out = '13.3.0'
        elif argv[0] == '-dumpmachine':
            out = 'x86_64-linux-gnu'
        elif argv[0] == '--version':
            out = 'fixture GCC 13.3'
        elif '-dD' in argv:
            # GCC can reset and redefine its own predefines under <built-in>.
            out = ('# 0 "<built-in>"\n#undef __FLT_EVAL_METHOD__\n'
                   '#define __FLT_EVAL_METHOD__ ' + value + '\n')
        else:
            out = '#define __FLT_EVAL_METHOD__ ' + value + '\n'
            if source == '#include <cfloat>\n':
                out += '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__\n#define NULL __null\n#define assert(x) x\n'
        return subprocess.CompletedProcess(argv, 0, out, '')
    for key, flags in [('default', ['-O2', '-Wall']), ('x87', ['-O2', '-m32', '-mfpmath=387'])]:
        with patch('capture.command', side_effect=compiler), patch('capture.header_names', return_value=['cfloat']):
            path = capture('/fixture/g++-13', 'c++23', flags, key, tmp_path / (key + '.json'),
                           search=[search], reached={'0/cfloat': header})
        report_ = json.loads(path.read_text())
        reports.append(report_)
        value = '2' if key == 'x87' else '0'
        assert report_['headers']['cfloat']['macros'] == {'FLT_EVAL_METHOD': value}
        assert report_['headers']['cfloat']['noninteger'] == ['NULL']
        assert report_['headers']['cfloat']['function_like'] == ['assert']
        assert root_macros(report_['audit'], report_['audit']['roots']['cfloat'])['FLT_EVAL_METHOD']['pairs'][value]['independent']
        own_calls = [(args, src) for _, args, src in calls if src == '#include <cfloat>\n']
        assert own_calls[-1][0] == ['-x', 'c++', '-std=c++23', *flags, '-dM', '-E', '-']
    merged = merge(reports, ['default', 'x87'])
    assert get_agreement(merged, '13', 'cfloat')['unknown'] == {'FLT_EVAL_METHOD': 'cross-build-disagreement'}
    assert get_snapshot(merged, 'default', 'cfloat')['macros']['FLT_EVAL_METHOD'] == '0'
    assert get_snapshot(merged, 'x87', 'cfloat')['macros']['FLT_EVAL_METHOD'] == '2'


def test_standard_macro_dlib_values_and_unsupported_are_diagnostic_only():
    data = report()
    data['headers']['charconv']['macros'].update(FLT_EVAL_METHOD='2', NULL='__null')
    generated = source(data, 'charconv')
    assert '__distill_lib_s(FLT_EVAL_METHOD)' in generated
    assert '__distill_lib_s(NULL)' not in generated
    assert 'DLIB|charconv|NULL|<unsupported>' in generated
    output = ('DLIB|charconv|<header>|ok\nDLIB|charconv|__cpp_lib_test|1L\n'
              'DLIB|charconv|FLT_EVAL_METHOD|2\nDLIB|charconv|NULL|<unsupported>\n')
    before = copy.deepcopy(data)
    assert compare(data, 'charconv', output) == []
    assert 'FLT_EVAL_METHOD' in compare(data, 'charconv', output.replace('METHOD|2', 'METHOD|0'))[0]
    assert data == before


def test_float_header_default_entry_absences_are_narrow_and_revocable():
    text = ('#if (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L) || '
            '(defined(__cplusplus) && __cplusplus >= 201103L)\n'
            '#undef FLT_EVAL_METHOD\n#ifdef __STDC_WANT_IEC_60559_TYPES_EXT__\n'
            '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD_TS_18661_3__\n#else\n'
            '#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__\n#endif\n#endif')
    predefines = {'__cplusplus': '#define __cplusplus 202302L',
                  '__FLT_EVAL_METHOD__': '#define __FLT_EVAL_METHOD__ 0',
                  '__FLT_EVAL_METHOD_TS_18661_3__': '#define __FLT_EVAL_METHOD_TS_18661_3__ 0'}
    data = classify({'0/cfloat': text}, predefines, roots=['cfloat'])
    assert data['source_entry_absences'] == ['__STDC_VERSION__', '__STDC_WANT_IEC_60559_TYPES_EXT__']
    assert data['roots']['cfloat']['macros']['FLT_EVAL_METHOD']['pairs']['0']['independent']
    for name in ['__STDC_VERSION__', '__STDC_WANT_IEC_60559_TYPES_EXT__']:
        for blocked, extra in [({name}, ''), (set(), '\n#define ' + name + ' 1')]:
            entry = classify({'0/cfloat': text + extra}, predefines, blocked,
                             roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']
            assert not entry['pairs']['0']['independent']
    other = text.replace('__STDC_WANT_IEC_60559_TYPES_EXT__', '_GLIBCXX_HAS_GTHREADS')
    assert not classify({'0/cfloat': other}, predefines, roots=['cfloat'])['roots']['cfloat']['macros']['FLT_EVAL_METHOD']['pairs']['0']['independent']


def test_function_like_presence_is_not_an_absence_claim():
    from capture import function_macros
    text = '#define FLT_EVAL_METHOD(x) x\n#define assert(x) x\n#define private_fn(x) x'
    assert dump(text) == {}
    assert function_macros(text) == ['FLT_EVAL_METHOD', 'assert']
    a, b = report('a'), report('b', value=None)
    b['headers']['charconv']['function_like'] = ['__cpp_lib_test']
    merged = merge([a, b], ['a', 'b'])
    assert get_agreement(merged, '14', 'charconv')['unknown'] == {'__cpp_lib_test': 'function-like-definition'}
    generated = source(b, 'charconv')
    assert '__distill_lib_s(__cpp_lib_test)' not in generated
    assert 'DLIB|charconv|__cpp_lib_test|<function-like>' in generated


def test_integer_candidate_audit_keeps_omitted_presence_and_fails_closed():
    files = {'0/cfloat': '#define FLT_EVAL_METHOD __unsupported\n'
                         '#define NULL __null\n#define assert(x) x\n'
                         '#if NULL\n#define __cpp_lib_test 1L\n#endif'}
    data = classify(files, (), roots=['cfloat'], integer_names=set())
    root = data['roots']['cfloat']
    assert root['noninteger'] == ['FLT_EVAL_METHOD', 'NULL', 'assert']
    assert set(data['macros']) == {'__cpp_lib_test'}
    assert not root['macros']['__cpp_lib_test']['independent']
    assert 'NULL' in root['macros']['__cpp_lib_test']['unrecognised']


def test_cross_build_integer_candidate_cannot_borrow_omitted_absence():
    from test_embed import standard_report
    a = standard_report()
    b = standard_report('other', reproduced=False)
    b['headers']['cfloat']['macros'] = {}
    b['audit'] = classify({'0/cfloat': '#if SWITCH\n#define FLT_EVAL_METHOD __helper\n#endif'},
                          (), roots=['cfloat'], integer_names=set())
    data = merge([a, b], [a['build'], b['build']])
    assert 'FLT_EVAL_METHOD' not in get_agreement(data, '14', 'cfloat')['absent']
    assert not get_classification(data, '14', 'cfloat')['macros']['FLT_EVAL_METHOD']['independent']
    # Synthetic blockers used for merging must not pollute the full evidence.
    assert b['audit']['roots']['cfloat']['macros'] == {}


def test_committed_baseline_covers_complete_matrix():
    # Activation requires CI evidence for every derived profile and scan build.
    data = decode(json.loads((ROOT / 'data/library/library.json').read_text()))
    assert set(data['builds']) == set(expected_builds())


def test_gcc10_singleton_agreement_and_negative_evidence(trust_files):
    def old(build='profile-uoj-gcc10-cpp20', hosted='1'):
        data = trust_report(trust_files, build, hosted=hosted)
        data.update(major='10', gcc='10.3.0', std='c++20', reproduced=False,
                    provenance={'snapshot_compiler': 'package=ubuntu-20.04:g++-10=10.3.0-1ubuntu1~20.04'})
        return data
    a = old()
    merged = merge([a], [a['build']])
    assert get_agreement(merged, '10', 'charconv')['defined'] == {'__cpp_lib_to_chars': '201611L'}
    for hosted in ('0', None):
        bad = old(hosted=hosted)
        assert not get_agreement(merge([bad], [bad['build']]), '10', 'charconv')['defined']
        second = old('second', hosted=hosted)
        assert not get_agreement(merge([old(), second], [a['build'], 'second']), '10', 'charconv')['defined']
    # Relabelling the same acquisition neither proves build independence nor
    # bypasses a contradictory observation; current policy permits singleton.
    b = old('same-acquisition')
    assert get_agreement(merge([old(), b], [a['build'], b['build']]), '10', 'charconv')['defined']
    b['headers']['charconv']['macros']['__cpp_lib_to_chars'] = '999L'
    assert not get_agreement(merge([old(), b], [a['build'], b['build']]), '10', 'charconv')['defined']
