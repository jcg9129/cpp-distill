# SPDX-License-Identifier: GPL-3.0-or-later
"""Real-binary CLI surface checks; run only in the SDK job."""
from pathlib import Path
import os
import re
import shutil
from contextlib import contextmanager
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
passed = 0
failed = 0
checks = 0
active = ''


def check(condition, details):
    global failed, checks
    checks += 1
    if not condition:
        failed += 1
        print(f'FAIL {active}: {details!r}', file=sys.stderr)


@contextmanager
def case(name):
    global active, passed
    active = name
    before = failed
    try:
        yield
    except Exception as error:
        check(False, str(error))
    if before == failed:
        passed += 1
        print(f'PASS {name}')

with tempfile.TemporaryDirectory(prefix='.distill-cli-options-', dir=Path.cwd()) as work:
    root = Path(work)
    (root / 'main.cpp').write_text('// SPDX-License-Identifier: GPL-3.0-or-later\n#if 1\nint main(){}\n#endif\n')
    for args, code, message in [
        (['--help'], 0, 'Usage: distill'),
        (['--no-assume=A11', 'main.cpp'], 1, 'switchable names: instantiation-effects, library-spelled-members, library-macro-values'),
        (['--no-assume=unknown', 'main.cpp'], 1, 'switchable names: instantiation-effects, library-spelled-members, library-macro-values'),
        (['--no-assume=', 'main.cpp'], 1, 'switchable names: instantiation-effects, library-spelled-members, library-macro-values'),
        (['--no-assume=instantiation-effects,', 'main.cpp'], 1, 'switchable names: instantiation-effects, library-spelled-members, library-macro-values'),
        (['g++', '-std=gnu++20', 'main.cpp'], 0, 'distill: wrote pruned (local)'),
        (['--no-prune'], 1, 'missing compile command'),
        (['--no-prune', '-o'], 1, 'missing value'),
        (['--no-prune', '--unknown'], 1, 'unknown distill option'),
        (['--keep', 'unknown_function', 'g++', '-std=gnu++20', 'main.cpp'], 1, '--keep unknown_function: no indexed declaration'),
        (['--keep'], 1, 'missing value for --keep'),
        (['--verify-run'], 1, 'missing value for --verify-run'),
        (['--jobs'], 1, 'missing value for --jobs'),
        (['--jobs=0', 'main.cpp'], 1, '--jobs requires a positive integer'),
        (['--jobs=-2', 'main.cpp'], 1, '--jobs requires a positive integer'),
        (['--jobs=2x', 'main.cpp'], 1, '--jobs requires a positive integer'),
        (['--baseline=build', 'main.cpp'], 1, 'unknown distill option: --baseline=build'),
        (['--verify'], 1, 'missing value for --verify'),
        (['--verify=', 'main.cpp'], 1, '--verify requires all or final'),
        (['--verify=none', 'main.cpp'], 1, '--verify requires all or final'),
        (['--baseline=skip', 'main.cpp'], 1, 'unknown distill option: --baseline=skip'),
        (['--baseline', 'build', 'main.cpp'], 1, 'unknown distill option: --baseline'),
        (['--jobs=4', '--no-prune', 'main.cpp'], 0, 'distill: wrote flat (local)'),
        (['-j', '2', '--no-prune', 'main.cpp'], 0, 'distill: wrote flat (local)'),
        (['--verify=final', '--no-prune', 'main.cpp'], 0, 'distill: wrote flat (local)'),
        (['--verify-run', 'missing.in', 'main.cpp'], 1, 'not a sample file or directory'),
        (['--no-prune', '--strip-comments', 'main.cpp'], 0, 'distill: wrote flat (local)'),
        (['--no-prune', 'g++', '-c', 'main.cpp'], 1, 'rejected option'),
        (['--no-prune', '-o', 'main.cpp', 'main.cpp'], 1, 'must differ'),
        (['--no-prune', 'main.cpp'], 0, 'distill: wrote flat (local), runtime not requested'),
        (['--no-prune', '--strict', 'main.cpp'], 3, 'distill: wrote flat (local), runtime not requested'),
        (['--merge-only'], 1, 'missing compile command'),
        (['--merge-only', 'main.cpp'], 0, 'distill: wrote raw (local), runtime not requested'),
        (['--merge-only', '--no-prune', '--strip-comments', 'main.cpp'], 0, 'distill: wrote raw (local)'),
        (['--merge-only', '--jobs=4', 'main.cpp'], 0, 'distill: wrote raw (local)'),
        (['--verify=all', '-j', '2', '--merge-only', 'main.cpp'], 0, 'distill: wrote raw (local)'),
        *[(flags + ['main.cpp'], 1, '--merge-only cannot be combined with --verify=final')
          for flags in [['--merge-only', '--verify=final'], ['--verify=final', '--merge-only'],
                        ['--merge-only', '--verify', 'final'], ['--verify', 'final', '--merge-only'],
                        ['--merge-only', '--jobs=4', '--verify=final']]],
        *[(['--merge-only', *flags, 'main.cpp'], 1,
           '--merge-only cannot be combined with ' + flags[0].split('=')[0])
          for flags in [['--no-line-markers'], ['--squeeze-blank-lines'], ['--compact-whitespace'], ['--shorten-names'],
                        ['--keep', 'main'], ['--strict'], ['--no-assume=instantiation-effects'],
                        ['--no-assume', 'library-spelled-members'], ['--no-assume=library-macro-values'],
                        ['--no-assume=unspelled-functions'], ['--no-assume=library-spelled-names'],
                        ['--no-assume=idempotent-standard-headers'], ['--no-assume=unobserved-guard-macros']]],
    ]:
        with case(repr(args)):
            result = subprocess.run([binary, *args], cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == code, (args, result.returncode, result.stderr))
            check(message in result.stdout + result.stderr, (args, result.stdout, result.stderr))
            check(set(root.iterdir()) == {root / 'main.cpp'}, list(root.iterdir()))
    with case('merge-only preserves conditionals and checks samples on exact written bytes'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'library.h').write_text('#pragma once\n// library comment\nint unused(){return 7;}\n')
        (root / 'main.cpp').write_text('#include "library.h"\n#if 1\nint main(){return 0;}\n'
                                      '#else\nint inactive(){return 2;}\n#endif\n')
        (root / 'sample.in').write_text('')
        for flags in [[], ['--strip-comments'], ['--no-prune'], ['--jobs=4'],
                      ['-j', '2', '--no-prune', '--strip-comments']]:
            result = subprocess.run([binary, '--merge-only', *flags, '--verify-run', 'sample.in',
                                     '--report', 'report.txt', '-o', 'submit.cpp',
                                     'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, timeout=120)
            check(result.returncode == 0, result.stderr)
            check(result.stdout == b'', result.stdout)
            output = (root / 'submit.cpp').read_bytes()
            report = (root / 'report.txt').read_text()
            check(b'#if 1\n' in output and b'int inactive' in output and b'int unused' in output, output)
            check(b'#include "library.h"' not in output, output)
            check((b'// library comment' not in output) == ('--strip-comments' in flags), output)
            check(b'resolution disabled: --merge-only\n' in result.stderr, result.stderr)
            check('resolution disabled: --merge-only\n' in report, report)
            check('distill: wrote raw (local), runtime compared 1 samples' in report, report)
            check('baseline: passed\n' in report and 'raw: passed\n' in report, report)
            check('process resolve conditions ' not in report and 'process flat checks ' not in report
                  and 'process pruning analysis ' not in report, report)
        result = subprocess.run([binary, '--no-prune', 'g++', '-std=gnu++20', 'main.cpp'],
                                cwd=root, capture_output=True, timeout=120)
        check(result.returncode == 0 and b'wrote flat' in result.stderr, result.stderr)
        check(b'#if 1\n' not in result.stdout and b'int inactive' not in result.stdout, result.stdout)
        for name in ['library.h', 'sample.in', 'report.txt', 'submit.cpp']:
            (root / name).unlink()
        (root / 'main.cpp').write_bytes(saved)
    with case('verbose link failure preserves serial progress'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('extern int missing();\nint main(){return missing();}\n')
        for jobs in [1, 2, 4]:
            result = subprocess.run([binary, '-v', '--no-prune', '--jobs=' + str(jobs),
                                     'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 1 and not result.stdout, result)
            progress = [line for line in result.stderr.splitlines() if line.startswith('distill: ')]
            check(progress == ['distill: probe local compiler', 'distill: baseline build',
                               'distill: nothing written, runtime not requested'], progress)
        (root / 'main.cpp').write_bytes(saved)
    with case('final verification preserves passing rendering bytes and reports skipped builds'):
        saved = (root / 'main.cpp').read_bytes()
        sources = [
            '// comment\nint unused(){return 7;}\n  int main(){int longLocalName=0;return longLocalName;}  \n\n',
            '#define TEXT(x) #x\nconstexpr auto text = TEXT(alpha\n\n beta);\n'
            'static_assert(text[5] == \' \' && text[6] == \'b\');\nint main(){return 0;}\n',
            'int main(){const char* longLocalName=R"x(\n  raw\n\n)x";return longLocalName[0] != \'\\n\';}\n']
        for source in sources:
            (root / 'main.cpp').write_text(source)
            for rendering in ['--shorten-names', '--compact-whitespace', '--squeeze-blank-lines']:
                outputs = []
                for mode in ['all', 'final']:
                    result = subprocess.run([binary, rendering, '--verify=' + mode, '--jobs=4',
                                             '--report', 'report.txt',
                                             'g++', '-std=gnu++20', 'main.cpp'],
                                            cwd=root, capture_output=True, timeout=120)
                    check(result.returncode == 0, result.stderr)
                    outputs.append(result.stdout)
                    report = (root / 'report.txt').read_text()
                    check(('option verify=final\n' in report) == (mode == 'final'), report)
                    check('option verify=all\n' not in report and 'option jobs=' not in report, report)
                    stage = {'--shorten-names': 'pruned with shortened names',
                             '--compact-whitespace': 'pruned with compact whitespace',
                             '--squeeze-blank-lines': 'pruned with squeezed blank lines'}[rendering]
                    check(stage + ': passed\n' in report, report)
                    if mode == 'final':
                        check(report.count('verify: unmarked build skipped (--verify=final)\n') == 1, report)
                        check('process unmarked checks ' not in report, report)
                        check(report.count('verify: compact build skipped (--verify=final)\n') ==
                              (1 if rendering == '--shorten-names' else 0), report)
                        if rendering == '--shorten-names':
                            check('process compact checks ' not in report, report)
                    else:
                        check('verify: ' not in report, report)
                check(outputs[0] == outputs[1], outputs)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
    with case('jobs preserve bytes and report order'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('int unused(){return 7;}\nint main(){int longLocalName=0;return longLocalName;}\n')
        reference = None
        for flags in [['--jobs=1'], ['--jobs=4'], ['-j', '2']]:
            result = subprocess.run([binary, '--shorten-names', *flags, '--report', 'report.txt',
                                     'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, timeout=120)
            check(result.returncode == 0, result.stderr)
            report = (root / 'report.txt').read_text()
            stable = re.sub(r'\.distill-(work|probe|prune)-[0-9]+-[0-9]+', r'.distill-\1-TEMP', report)
            check('option jobs=' not in report, report)
            check('process baseline build ' in report and 'baseline: passed' in report, report)
            if reference is None:
                reference = (result.stdout, stable)
            else:
                check((result.stdout, stable) == reference, 'output or ordered report differs with ' + repr(flags))
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
    with case('instantiation-effects flag reaches the worker and modes do not mix'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('template<class T> struct Effect { friend int supplied(T); };\n'
                                      'void dormant(){(void)sizeof(Effect<int>);}\nint main(){}\n')
        selections = [[], ['--no-assume=instantiation-effects'],
                      ['--no-assume=instantiation-effects,instantiation-effects', '--no-assume=instantiation-effects'], []]
        for flags in selections:
            result = subprocess.run([binary, *flags, '--report', 'report.txt', 'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 0 and 'wrote pruned (local)' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            check(('void dormant' in result.stdout) == bool(flags), result.stdout)
            check(('pruning assumption: A11 instantiation-effects\n' in report) == (not flags), report)
            check(('policy: D3e-1, without instantiation-effects\n' in report) == bool(flags), report)
            if flags:
                check('pruning assumption disabled: A11 instantiation-effects (--no-assume=instantiation-effects)' in report, report)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
    with case('unspelled-functions option reaches retention and modes do not mix'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('struct R {};\nR helper(){return {};}\nint main(){R r;(void)r;}\n')
        selections = [[], ['--no-assume=unspelled-functions'],
                      ['--no-assume=unspelled-functions,unspelled-functions', '--no-assume=unspelled-functions'], []]
        for flags in selections:
            result = subprocess.run([binary, *flags, '--report', 'report.txt', 'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 0 and 'wrote pruned (local)' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            check(('R helper' in result.stdout) == bool(flags), result.stdout)
            check(('pruning assumption: D3f unspelled-functions\n' in report) == (not flags), report)
            check(('rule3-unkept: declarations=1 bytes=' in report) == (not flags), report)
            if flags:
                check('pruning assumption disabled: D3f unspelled-functions (--no-assume=unspelled-functions)' in report, report)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
    with case('shortenNames and A15 remain independent of member pruning'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('int main(){int longLocal=0;return longLocal;}\n')
        (root / 'sample.in').write_text('')
        selections = [[], ['--no-assume=library-spelled-names'],
                      ['--no-assume=library-spelled-members'],
                      ['--no-assume=library-spelled-members,library-spelled-names'], []]
        for flags in selections:
            result = subprocess.run([binary, '--shorten-names', *flags, '--verify-run', 'sample.in',
                                     '--report', 'report.txt', 'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 0 and 'wrote pruned (local)' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            disabled = any('library-spelled-names' in flag for flag in flags)
            check(('longLocal' in result.stdout) == disabled, result.stdout)
            assumptions = next(line for line in report.splitlines() if line.startswith('assumptions:'))
            check(('A15 library-spelled-names' in assumptions) == (not disabled), report)
            check(('pruned with shortened names: passed' in report) == (not disabled), report)
            if disabled:
                check('shorten-names: kept: A15 library-spelled-names disabled' in report, report)
            check('runtime compared 1 samples' in report, report)
            check('#line' not in result.stdout, result.stdout)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
        (root / 'sample.in').unlink()
    with case('library-spelled-members flag reaches the worker independently of A11'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('struct S { int unused(){return 0;} };\n'
                                      'int dead(){return 0;} int main(){S s;(void)s;}\n')
        selections = [[], ['--no-assume=library-spelled-members'],
                      ['--no-assume=instantiation-effects,library-spelled-members'], []]
        for flags in selections:
            result = subprocess.run([binary, *flags, '--report', 'report.txt', 'g++', '-std=gnu++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 0 and 'wrote pruned (local)' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            check(('int unused' in result.stdout) == bool(flags), result.stdout)
            check('int dead' not in result.stdout, result.stdout)
            check(('pruning assumption: A12 library-spelled-members\n' in report) == (not flags), report)
            check(('pruning assumption: A11 instantiation-effects\n' in report) ==
                  (not any('instantiation-effects' in flag for flag in flags)), report)
            if flags:
                check('member pruning disabled: --no-assume=library-spelled-members' in report, report)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
    with case('preprocessor trimming switches are independent and modes do not mix'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'once.h').write_text('#pragma once\n')
        (root / 'main.cpp').write_text('#include <vector>\n#include "once.h"\n#include <vector>\nint main(){}\n')
        selections = [[], ['idempotent-standard-headers'], ['unobserved-guard-macros'],
                      ['idempotent-standard-headers', 'unobserved-guard-macros'], []]
        for disabled in selections:
            flags = ['--no-assume=' + ','.join(disabled * 2)] if disabled else []
            result = subprocess.run([binary, *flags, '--report', 'report.txt', 'g++', '-std=c++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=30)
            check(result.returncode == 0 and 'wrote pruned' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            duplicate = 'idempotent-standard-headers' in disabled
            guard = 'unobserved-guard-macros' in disabled
            check(result.stdout.count('#include <vector>') == (2 if duplicate else 1), result.stdout)
            check(('#define DISTILL_ONCE_' in result.stdout) == guard, result.stdout)
            check(('pruning assumption: A14 unobserved-guard-macros\n' in report) == (not guard), report)
            check(f'idempotent-includes-removed: lines={0 if duplicate else 1} bytes=' in report, report)
            check(f'guard-defines-removed: lines={0 if guard else 1} bytes=' in report, report)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'once.h').unlink()
        (root / 'report.txt').unlink()
    with case('shortening follows trimming with independent A14 and A15 opt-outs'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'once.h').write_text('#pragma once\n')
        (root / 'sample.in').write_text('')
        (root / 'main.cpp').write_text('#include <cstddef>\n#include "once.h"\n#include <cstddef>\n'
                                      'int main(){int longLocal=5;return longLocal-5;}\n')
        # A minimal standard header avoids unrelated library assertion observations.
        names = ['idempotent-standard-headers', 'unobserved-guard-macros', 'library-spelled-names']
        for mask in range(8):
            disabled = [name for bit, name in enumerate(names) if mask & (1 << bit)]
            flags = ['--no-assume=' + ','.join(disabled)] if disabled else []
            result = subprocess.run([binary, '--shorten-names', *flags, '--verify-run', 'sample.in',
                                     '--report', 'report.txt', 'g++', '-std=c++20', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=60)
            check(result.returncode == 0 and 'wrote pruned' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            check(result.stdout.count('#include <cstddef>') == (2 if mask & 1 else 1), result.stdout)
            check(('#define DISTILL_ONCE_' in result.stdout) == bool(mask & 2), result.stdout)
            check(('longLocal' in result.stdout) == bool(mask & 4), result.stdout)
            assumptions = next(line for line in report.splitlines() if line.startswith('assumptions:'))
            check(('A14 unobserved-guard-macros' in assumptions) == (not mask & 2), report)
            check(('A15 library-spelled-names' in assumptions) == (not mask & 4), report)
            check(f'idempotent-includes-removed: lines={0 if mask & 1 else 1} bytes=' in report, report)
            check(f'guard-defines-removed: lines={0 if mask & 2 else 1} bytes=' in report, report)
            check('whitespace compacted:' in report and '#line' not in result.stdout, report)
            check('runtime compared 1 samples' in report, report)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'once.h').unlink()
        (root / 'sample.in').unlink()
        (root / 'report.txt').unlink()
    with case('library-macro-values switch reaches resolution and reports A9 scope'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('#include <cfloat>\n#if FLT_EVAL_METHOD != 0\n'
                                      'constexpr int value = 2;\n#else\nconstexpr int value = 0;\n#endif\n'
                                      '#include <charconv>\n#if defined(__cpp_lib_to_chars)\n'
                                      'int main(){return value;}\n#else\n#error missing charconv\n#endif\n')
        selections = [[], ['--no-assume=library-macro-values'],
                      ['--no-assume', 'library-macro-values'],
                      ['--no-assume=instantiation-effects,library-spelled-members,library-macro-values'], []]
        for flags in selections:
            result = subprocess.run([binary, *flags, '--no-prune', '--judge', 'cses', '--report', 'report.txt',
                                     'g++', '-std=c++23', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 0 and 'wrote flat' in result.stderr, result.stderr)
            report = (root / 'report.txt').read_text()
            standard_unknown = '#if FLT_EVAL_METHOD != 0' in result.stdout
            if flags:
                check(standard_unknown, result.stdout)
            elif standard_unknown:
                # A local ARM compiler has no matching CSES/x86 header capture;
                # the checked pipeline must then explicitly demote the decision.
                check('flat: demoted' in report, report)
            check('#if defined(__cpp_lib_to_chars)' not in result.stdout, result.stdout)
            scope = 'feature-test macro facts only' if standard_unknown else 'standard-macro facts used'
            check(f'resolution assumption: A9 ({scope})\n' in report, report)
            check(('resolution assumption disabled: A9 library-macro-values '
                   '(--no-assume=library-macro-values); __cpp_lib_* facts retained\n' in report) == bool(flags), report)
        (root / 'main.cpp').write_bytes(saved)
        (root / 'report.txt').unlink()
    with case('judge list, full names, aliases and collision diagnostics'):
        config = root / 'profile-config'
        judges = config / 'distill' / 'judges'
        judges.mkdir(parents=True)
        env = dict(os.environ, XDG_CONFIG_HOME=str(config), APPDATA=str(config))

        def judge_run(selector, compile=False):
            return subprocess.run([binary, '--judge', selector, *(['g++', '-c', 'main.cpp'] if compile else [])],
                                  env=env, cwd=root, capture_output=True, text=True, timeout=120)

        result = judge_run('list')
        check(result.returncode == 0 and result.stderr == '', result.stderr)
        rows = [line.split('\t') for line in result.stdout.splitlines()]
        expected = [
            ['atcoder-gcc15-gnupp23', 'atcoder', 'bundled'],
            ['baekjoon-gcc14-gnupp23', 'baekjoon,boj', 'bundled'],
            ['codeforces-gcc14-cpp23', 'codeforces', 'bundled']]
        expected.append(['cses-gcc13-cpp23', 'cses', 'bundled'])
        expected.append(['kattis-gcc15-gnupp23', 'kattis', 'bundled'])
        expected.append(['library-checker-gcc15-cpp23', 'library-checker', 'bundled'])
        expected.append(['qoj-gcc15-cpp23', 'qoj,ucup', 'bundled'])
        expected.append(['spoj-gcc16-gnupp23', 'spoj', 'bundled'])
        expected.append(['timus-gcc13-cpp23', 'timus', 'bundled'])
        expected.append(['uoj-gcc10-cpp20', 'uoj', 'bundled'])
        expected.append(['yukicoder-gcc16-cpp23', 'yukicoder', 'bundled'])
        expected.append(['yukicoder-gcc16-gnupp23', '-', 'bundled'])
        check(len(rows) == len(expected) and all(len(row) == 7 and row[6] == '-' for row in rows), rows)
        check([row[:3] for row in rows] == expected, rows)
        for name, alias, _ in expected:
            for selector in ([*alias.split(','), name] if alias != '-' else [name]):
                result = judge_run(selector, compile=True)
                check(result.returncode == 1 and 'rejected option' in result.stderr, result.stderr)
                check(f'judge: {selector} -> {name}\n' in result.stderr, result.stderr)
        profile = ("name = 'custom-gcc14-cpp23'\nalias = ['custom', 'codeforces']\ndescription = 'CLI fixture'\n"
                   "triple = 'x86_64-w64-mingw32'\ncompiler = { family = 'gcc', version = '14.2.0' }\n"
                   "std = 'c++23'\nflags = []\nlibraries = ['mingw-w64']\ncheck = []\n"
                   "updated = '2026-11-16'\nsources = ['https://example.org/fixture']\n")
        (judges / 'custom-gcc14-cpp23.toml').write_text(profile, encoding='utf-8')
        for run in range(2):
            result = judge_run('codeforces', compile=True)
            check("shadows bundled identifier 'codeforces'" in result.stderr, result.stderr)
            check('judge: codeforces -> custom-gcc14-cpp23\n' in result.stderr, result.stderr)
        for alias in ('codeforces', 'custom-gcc14-cpp23'):
            other = profile.replace("name = 'custom-gcc14-cpp23'", "name = 'other-gcc14-cpp23'")
            other = other.replace("alias = ['custom', 'codeforces']", f"alias = ['other', '{alias}']")
            (judges / 'other-gcc14-cpp23.toml').write_text(other, encoding='utf-8')
            result = judge_run('list')
            check(result.returncode == 1 and 'identifier collision' in result.stderr, result.stderr)
            check('custom-gcc14-cpp23.toml' in result.stderr and 'other-gcc14-cpp23.toml' in result.stderr, result.stderr)
        shutil.rmtree(config)
    with case('atomic output replacement and failure preserves previous output'):
        output = root / 'submit.cpp'
        output.write_bytes(b'old checked artifact')
        result = subprocess.run([binary, '-o', str(output), 'g++', '-std=gnu++20', 'main.cpp'],
                                cwd=root, capture_output=True, timeout=120)
        check(result.returncode == 0, result.stderr)
        check(b'int main(){}' in output.read_bytes(), output.read_bytes())
        saved = output.read_bytes()
        result = subprocess.run([binary, '-o', str(output), '--keep', 'unknown_function',
                                 'g++', '-std=gnu++20', 'main.cpp'], cwd=root, capture_output=True, timeout=120)
        check(result.returncode == 1, result.stderr)
        check(result.stdout == b'', result.stdout)
        check(output.read_bytes() == saved, output.read_bytes())
        output.unlink()
        check(set(root.iterdir()) == {root / 'main.cpp'}, list(root.iterdir()))
    with case('verify-run file, sorted directory, repetition, verbose report'):
        saved_source = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('#include <cstdio>\nint main(){int x; if(std::scanf("%d", &x)!=1) return 2; std::printf("%d\\n",x*2); return x<0?7:0;}\n')
        (root / 'single.txt').write_text('3')
        samples = root / 'samples'; samples.mkdir()
        (samples / 'z.in').write_text('-2')
        (samples / 'a.in').write_text('5')
        (samples / 'ignored.txt').write_text('not input')
        (samples / 'nested').mkdir()
        (samples / 'nested' / 'ignored.in').write_text('not input')
        for selection, count in [(['--verify-run', 'single.txt'], 1),
                                 (['--verify-run', 'samples'], 2),
                                 (['--verify-run', 'single.txt', '--verify-run', 'samples', '--verify-run', 'single.txt'], 4)]:
            result = subprocess.run([binary, '-v', '--report', 'report.txt', *selection,
                                     'g++', '-std=gnu++20', 'main.cpp'], cwd=root,
                                    capture_output=True, text=True, timeout=120)
            check(result.returncode == 0, result.stderr)
            check(f'runtime compared {count} samples' in result.stderr, result.stderr)
            check(f'runtime compared {count} samples' in (root / 'report.txt').read_text(), result.stderr)
            check(result.stderr.count('raw checks: sample ') == count, result.stderr)
            if 'samples' in selection:
                a, z = str(Path('samples') / 'a.in'), str(Path('samples') / 'z.in')
                check(result.stderr.index('sample ' + a) < result.stderr.index('sample ' + z), result.stderr)
        empty = root / 'empty'; empty.mkdir()
        for name in ['empty', 'samples/nested/missing.in']:
            result = subprocess.run([binary, '--verify-run', name, '-o', 'submit.cpp', 'main.cpp'],
                                    cwd=root, capture_output=True, text=True, timeout=120)
            check(result.returncode == 1 and result.stdout == '', result.stderr)
            check('--verify-run' in result.stderr, result.stderr)
            check(not (root / 'submit.cpp').exists(), result.stderr)
        (root / 'main.cpp').write_bytes(saved_source)
        (root / 'report.txt').unlink(); (root / 'single.txt').unlink()
        shutil.rmtree(samples); empty.rmdir()
    with case('verify-run rejects nondeterministic raw and keeps work'):
        saved_source = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('#include <cstdio>\nint main(){int x=0; std::printf("%p\\n",static_cast<void*>(&x));}\n')
        (root / 'sample.in').write_bytes(b'')
        result = subprocess.run([binary, '--verify-run', 'sample.in', '--report', 'report.txt',
                                 '-o', 'submit.cpp', 'g++', '-std=gnu++20', 'main.cpp'],
                                cwd=root, capture_output=True, text=True, timeout=120)
        check(result.returncode == 1 and result.stdout == '', result.stderr)
        check('raw failed: differs on sample sample.in (distill bug or nondeterministic program)' in result.stderr, result.stderr)
        check(not (root / 'submit.cpp').exists(), result.stderr)
        marker = 'work files kept at '
        if marker in result.stderr:
            kept = Path(result.stderr.split(marker, 1)[1].splitlines()[0])
            check((kept / 'raw.cpp').exists(), result.stderr)
            shutil.rmtree(kept)
        else:
            check(False, result.stderr)
        check('differs on sample sample.in' in (root / 'report.txt').read_text(), result.stderr)
        (root / 'main.cpp').write_bytes(saved_source)
        (root / 'sample.in').unlink(); (root / 'report.txt').unlink()
    # Do not use text=True here: universal newline conversion would hide a
    # Windows text-mode write in stdout, the published artifact or the report.
    source = (root / 'main.cpp').read_bytes()
    (root / 'main.cpp').write_bytes(b'// SPDX-License-Identifier: GPL-3.0-or-later\r\n#if 1\r\nint main(){}\r\n#endif\r\n')
    outputs = []
    for output_args in ([], ['-o', 'submit.cpp']):
        with case(f'line endings {output_args}'):
            result = subprocess.run([binary, '--no-prune', '--report', 'report.txt', *output_args, 'main.cpp'],
                                    cwd=root, capture_output=True, timeout=120)
            check(result.returncode == 0, result.stderr)
            check(b'distill: wrote flat (local)' in result.stderr, result.stderr)
            output = (root / 'submit.cpp').read_bytes() if output_args else result.stdout
            check(b'int main(){}\r\n' in output, output)
            check(b'#if' not in output and b'\r\r\n' not in output, output)
            check(b'\r' not in (root / 'report.txt').read_bytes(), 'report contains CR bytes')
            check(b'\r' not in result.stderr, result.stderr)
            if output_args:
                check(result.stdout == b'', result.stdout)
                (root / 'submit.cpp').unlink()
            (root / 'report.txt').unlink()
            outputs.append(output)
    with case('matching output bytes'):
        check(len(outputs) == 2 and outputs[0] == outputs[1], outputs)
    (root / 'main.cpp').write_bytes(source)
    with case('discarded-arms analysis and opt-out preserve published bytes'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('template<bool B> int chosen(){if constexpr(B)return 1;else return 0;} int main(){return chosen<false>();}\n')
        variants = []
        for disabled in (False, True):
            result = subprocess.run([binary, '--shorten-names', '--report', 'arms.txt',
                                     *(['--no-assume=discarded-arms'] if disabled else []),
                                     'g++', '-std=gnu++20', 'main.cpp'], cwd=root,
                                    capture_output=True, timeout=120)
            check(result.returncode == 0, result.stderr)
            variants.append(result.stdout)
            report = (root / 'arms.txt').read_text()
            check(('pruning assumption disabled: A16 discarded-arms' if disabled else
                   'discarded-arms facts: strict') in report, report)
            (root / 'arms.txt').unlink()
        check(variants[0] == variants[1], variants)
        (root / 'main.cpp').write_bytes(saved)
    with case('constrained-out restoration and opt-out preserve published bytes'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('template<bool B>struct X{X(){} X(int)requires(B){}};int main(){X<false>x;}\n')
        for rendering in ([], ['--shorten-names']):
            variants = []
            for flags in ([], ['--no-assume=constrained-out-members'],
                          ['--no-assume=constrained-out-members,constrained-out-members']):
                result = subprocess.run([binary, *rendering, *flags, '--report', 'ctors.txt',
                                         'g++', '-std=gnu++20', 'main.cpp'], cwd=root,
                                        capture_output=True, timeout=120)
                check(result.returncode == 0, result.stderr)
                variants.append(result.stdout)
                report = (root / 'ctors.txt').read_text()
                check(('pruning assumption disabled: A18 constrained-out-members' if flags else
                       'constrained-out: removed=0') in report, report)
                (root / 'ctors.txt').unlink()
            check(variants[0] == variants[1] == variants[2], variants)
        (root / 'main.cpp').write_bytes(saved)
    with case('uninstantiated-bodies stubs and repeated opt-out byte identity'):
        saved = (root / 'main.cpp').read_bytes()
        (root / 'main.cpp').write_text('template<class T>struct X{int body(){int value=123;value+=456;return value;}};X<int> x;int main(){}\n')
        for rendering in ([], ['--shorten-names']):
            variants = []
            for flags in ([], ['--no-assume=uninstantiated-bodies'],
                          ['--no-assume=uninstantiated-bodies,uninstantiated-bodies']):
                result = subprocess.run([binary, *rendering, *flags, '--judge', 'cses', '--report', 'bodies.txt',
                                         'g++', '-std=c++23', 'main.cpp'], cwd=root,
                                        capture_output=True, timeout=120)
                check(result.returncode == 0, result.stderr)
                variants.append(result.stdout)
                report = (root / 'bodies.txt').read_text()
                check(('pruning assumption disabled: A19 uninstantiated-bodies' if flags else
                       'stubbed-bodies: stubbed=1') in report, report)
                (root / 'bodies.txt').unlink()
            check(b'{static_assert(false);throw;}' in variants[0], variants[0])
            check(b'{static_assert(false);throw;}' not in variants[1], variants[1])
            check(variants[1] == variants[2], variants)
        (root / 'main.cpp').write_bytes(saved)
    if os.name != 'nt':
        farm = root / 'symlink-farm'
        farm.mkdir()
        alias = farm / 'distill'
        alias.symlink_to(binary)
        for executable, argv0 in [(binary, 'distill-custom-argv0-not-on-path-17931'),
                                  (str(alias), str(alias))]:
            with case(f'executable {argv0}'):
                result = subprocess.run([argv0, '--no-prune', 'main.cpp'], executable=executable,
                                        cwd=root, capture_output=True, text=True, timeout=120)
                check(result.returncode == 0, (argv0, result.stderr))
                check('distill: wrote flat (local)' in result.stderr, result.stderr)
                check('#if' not in result.stdout, result.stdout)
                check(set(root.iterdir()) == {root / 'main.cpp', farm}, list(root.iterdir()))
print(f'{passed} CLI cases passed; {checks} checks, {failed} failures')
sys.exit(1 if failed else 0)
