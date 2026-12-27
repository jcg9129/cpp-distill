# SPDX-License-Identifier: GPL-3.0-or-later
"""Sweep routing and diagnostics regressions; no real compiler, downloads or build."""
import csv
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import call, patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('sweep_profile', Path(__file__).with_name('profile.py'))
profile = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profile)


class ProfileTests(unittest.TestCase):
    def test_aliases_preserve_snapshot_acquisition_and_platform(self):
        expected = {
            'atcoder': ('atcoder', 'linux-x86_64', False),
            'cses': ('ubuntu', 'linux-x86_64', False),
            'qoj': ('ubuntu', 'linux-x86_64', True),
            'spoj': ('ubuntu', 'linux-x86_64', True),
            'uoj': ('ubuntu', 'linux-x86_64', True),
            'boj': ('image', 'linux-x86_64', True),
            'kattis': ('image', 'linux-x86_64', True),
            'library-checker': ('image', 'linux-x86_64', True),
            'yukicoder-gcc16-cpp23': ('homebrew', 'linux-x86_64', False),
            'yukicoder-gcc16-gnupp23': ('homebrew', 'linux-x86_64', False),
            'codeforces': ('msys2', 'windows-x86_64', False),
            'timus': ('winlibs', 'windows-x86_64', False),
        }
        for selector, values in expected.items():
            with self.subTest(selector=selector):
                row = profile.plan(selector)
                self.assertEqual((row['acquisition'], row['platform'], bool(row.get('container'))), values)
                self.assertEqual(profile.plan(row['profile']), row)
        self.assertTrue(profile.plan('uoj')['host_tools'])
        with self.assertRaisesRegex(ValueError, 'unknown judge'):
            profile.plan('all')

    def test_first_available_check_cannot_be_bypassed_for_a_later_correct_compiler(self):
        with patch.object(profile.shutil, 'which', side_effect=['/wrong/g++-15', '/right/g++']), \
             patch.object(profile.subprocess, 'check_output', return_value='13.3.0\n'), \
             self.assertRaisesRegex(ValueError, 'wrong check compiler version'):
            profile.configuration('atcoder')

    def test_no_check_compiler_fails_early(self):
        with patch.object(profile.shutil, 'which', return_value=None), \
             self.assertRaisesRegex(ValueError, 'no profile check compiler'):
            profile.configuration('cses')

    def test_config_uses_worktree_profile_and_preprocessing_flags_without_judge_only_links(self):
        with patch.object(profile.shutil, 'which', return_value='/exact/g++-15'), \
             patch.object(profile.subprocess, 'check_output', return_value='15.2.0\n'):
            args = profile.configuration('kattis')
        path, data = profile.resolve('kattis')
        self.assertEqual(args, ['/exact/g++-15', str(path), '-std=gnu++23', *data['flags']])

    def test_linux_aliases_shadow_every_fallback(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            compiler = work / 'gcc/bin/g++'
            compiler.parent.mkdir(parents=True)
            compiler.touch(mode=0o755)
            resolved = profile.resolve('atcoder')
            with patch.object(profile, 'ROOT', work), \
                 patch.object(profile, 'resolve', return_value=resolved), \
                 patch.object(profile, 'verify'):
                profile.link_compiler('atcoder', str(compiler))
            for name in ('g++-15', 'g++'):
                self.assertEqual((work / 'out/atl-sweep/check-bin' / name).resolve(), compiler)

    def test_windows_aliases_are_native_drivers_beside_the_original(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            compiler = Path(temp) / 'bin/g++.exe'
            compiler.parent.mkdir()
            compiler.write_bytes(b'PE fixture')
            compiler.chmod(0o755)
            with patch.object(profile, 'os', SimpleNamespace(name='nt')), \
                 patch.object(profile, 'verify'):
                profile.link_compiler('timus', str(compiler))
            self.assertEqual((compiler.parent / 'x86_64-w64-mingw32-g++.exe').read_bytes(), compiler.read_bytes())

    def test_host_python_digest_failure_removes_download(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            lock = work / 'ci/profiles/host-tools.json'
            lock.parent.mkdir(parents=True)
            lock.write_text(json.dumps({'python_url': 'https://example.invalid/python', 'python_sha256': '0' * 64}))
            with patch.object(profile, 'ROOT', work), patch.object(profile, 'urlopen', return_value=io.BytesIO(b'fixture')), \
                 self.assertRaisesRegex(ValueError, 'digest mismatch'):
                profile.host_python()
            self.assertFalse((work / 'out/atl-sweep/host-tools/python.tar.gz').exists())

    def test_stub_only_missing_profile_libraries_and_remove_stale_stubs(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            directory = work / 'out/atl-sweep/stub-libs'
            directory.mkdir(parents=True)
            (directory / 'libinstalled_static.a').touch()
            data = {'link': ['-Wl,--as-needed', '-L::install_dir::/lib64',
                             '-linstalled_static', '-linstalled_shared',
                             '-lboost_atomic', '-ltorch', '-lboost_atomic']}

            def lookup(args, **kwargs):
                self.assertEqual(args[0], '/acquired/g++')
                filename = args[1].removeprefix('-print-file-name=')
                if filename in ('libinstalled_static.a', 'libinstalled_shared.so'):
                    return '/compiler/lib/' + filename + '\n'
                return filename + '\n'

            log = io.StringIO()
            with patch.object(profile, 'ROOT', work), \
                 patch.object(profile, 'resolve', return_value=(None, data)) as resolve, \
                 patch.object(profile.subprocess, 'check_output', side_effect=lookup) as query, \
                 patch.object(profile.subprocess, 'run') as archive, patch('sys.stderr', log):
                self.assertEqual(profile.stub_libraries('any-profile', '/acquired/g++'), directory.as_posix())
            resolve.assert_called_once_with('any-profile')
            self.assertFalse((directory / 'libinstalled_static.a').exists())
            self.assertEqual(archive.call_args_list, [
                call(['ar', 'rcs', str(directory / 'libboost_atomic.a')], check=True, timeout=30),
                call(['ar', 'rcs', str(directory / 'libtorch.a')], check=True, timeout=30),
            ])
            self.assertEqual(query.call_count, 7)
            self.assertIn('stubbed -lboost_atomic', log.getvalue())
            self.assertIn('stubbed -ltorch', log.getvalue())
            self.assertNotIn('stubbed -linstalled', log.getvalue())

    def test_profile_without_link_libraries_needs_no_tools(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp, \
             patch.object(profile, 'ROOT', Path(temp)), \
             patch.object(profile, 'resolve', return_value=(None, {})), \
             patch.object(profile.subprocess, 'check_output') as query, \
             patch.object(profile.subprocess, 'run') as archive:
            self.assertTrue(Path(profile.stub_libraries('cses', '/acquired/g++')).is_dir())
            query.assert_not_called()
            archive.assert_not_called()


class SweepTests(unittest.TestCase):
    def fixture(self, work):
        atl = work / 'atl'
        examples = atl / 'docs/examples'
        examples.mkdir(parents=True)
        (atl / 'include').mkdir()
        (examples / 'sample.cpp').write_text('int main() {}\n')
        (examples / 'sample.out').write_bytes(b'')
        tools = work / 'bin'
        tools.mkdir()
        # Records both the distill command and the separate output run check.
        compiler = tools / 'g++-13'
        compiler.write_text('''#!/usr/bin/env python3
import json, os, pathlib, sys
if '-dumpfullversion' in sys.argv:
    print(os.environ.get('FAKE_VERSION', '13.3.0'))
else:
    with open(os.environ['COMPILER_CALLS'], 'a') as stream:
        stream.write(json.dumps(sys.argv[1:]) + '\\n')
    binary = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])
    binary.write_text('#!/bin/sh\\n' + os.environ.get('FAKE_PROGRAM', 'exit 0') + '\\n')
    binary.chmod(0o755)
''')
        compiler.chmod(0o755)
        distill = work / 'distill'
        distill.write_text('''#!/usr/bin/env python3
import json, os, pathlib, sys
if '--help' in sys.argv:
    print('--compact-whitespace --shorten-names')
    sys.exit(0)
args = sys.argv[1:]
with open(os.environ['DISTILL_CALLS'], 'a') as stream:
    stream.write(json.dumps(args) + '\\n')
output = pathlib.Path(args[args.index('-o') + 1])
case = json.loads(os.environ.get('FAKE_CASES', '{}')).get(output.parent.name, {})
report = case.get('report', os.environ['FAKE_REPORT'])
if not report.startswith('distill: nothing written'):
    output.write_text('int main() {}\\n')
pathlib.Path(args[args.index('--report') + 1]).write_text(report)
print(case.get('log', os.environ.get('FAKE_LOG', '')), file=sys.stderr)
sys.exit(case.get('exit', int(os.environ.get('FAKE_EXIT', '0'))))
''')
        distill.chmod(0o755)
        env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ['PATH'],
                   PYTHONDONTWRITEBYTECODE='1', COMPILER_CALLS=str(work / 'compiler.jsonl'),
                   DISTILL_CALLS=str(work / 'distill.jsonl'), GITHUB_STEP_SUMMARY=str(work / 'summary.md'))
        # Exercise the supplied PATH, independent of a developer's Bash hooks.
        env.pop('BASH_ENV', None)
        return atl, distill, env

    def test_fallback_reasons_are_single_line_tsv_values_and_in_summary(self):
        cases = [
            ('raw', 'check compiler unavailable: g++-15\nconfiguration g++: probe failed\n', 'check compiler unavailable: g++-15'),
            ('raw', 'configuration g++-15: compiler probe failed\nmore details\n', 'configuration g++-15: compiler probe failed'),
            ('flat', 'pruning disabled: syntax\tunsupported\r\n', 'pruning disabled: syntax unsupported'),
            ('flat', 'arm include/top_tree_engine.hpp:1038 then: kept (pruning disabled)\n'
             'pruning disabled: untranslated semantic option: -march=native\n'
             'pruning disabled: external library option: -lstdc++exp\n'
             'pruning disabled: untranslated semantic option: -march=native\n',
             'pruning disabled: untranslated semantic option: -march=native; '
             'pruning disabled: external library option: -lstdc++exp'),
            ('raw', 'arm include/tree.hpp:1 then: kept (pruning disabled)\nflat rejected: build failed\n',
             'flat rejected: build failed'),
            ('raw', 'flat rejected: build failed\n', 'flat rejected: build failed'),
            ('pruned', 'check compiler unavailable: ignored\n', ''),
        ]
        for kind, diagnostics, reason in cases:
            with self.subTest(kind=kind, diagnostics=diagnostics), tempfile.TemporaryDirectory(dir=ROOT) as temp:
                work = Path(temp)
                atl, distill, env = self.fixture(work)
                env['FAKE_REPORT'] = f'distill: wrote {kind} (target) fixture.cpp\n' + diagnostics
                result = subprocess.run(['bash', str(ROOT / 'ci/atl-sweep/sweep.sh'), str(atl), str(distill),
                                         str(work / 'results'), 'cses'], env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('profile requires 13.3.0', result.stderr)
                with (work / 'results/summary.tsv').open() as stream:
                    rows = list(csv.DictReader(stream, delimiter='\t'))
                self.assertEqual(len(rows), 5)
                self.assertTrue(all(row['pruning_disabled'] == reason and row['artifact'] == kind and
                                    row['run_check'] == 'ok' for row in rows), rows)
                if reason:
                    self.assertIn(f'| 5 | {reason} |', (work / 'summary.md').read_text())
                compiles = [json.loads(line) for line in (work / 'compiler.jsonl').read_text().splitlines()]
                self.assertTrue(all('-std=c++23' in args and '-Wall' in args for args in compiles))
                self.assertTrue(all(not any(arg.startswith('-I') for arg in args) for args in compiles))
                invocations = [json.loads(line) for line in (work / 'distill.jsonl').read_text().splitlines()]
                self.assertTrue(all(args[args.index('--judge') + 1] == str(profile.resolve('cses')[0]) for args in invocations))
                self.assertTrue(all(str(work / 'bin/g++-13') in args and '-O2' in args for args in invocations))

    def test_nothing_written_baseline_failures_have_compiler_error_and_do_not_fail_job(self):
        cases = [
            ('baseline: failed\n', True),
            ('baseline: baseline build: process g++ failed (exit 1) in workspace\n', True),
            ('baseline failed: baseline build: process g++ failed (exit 1)\n', False),
        ]
        for baseline, error_in_report in cases:
            with self.subTest(baseline=baseline), tempfile.TemporaryDirectory(dir=ROOT) as temp:
                work = Path(temp)
                atl, distill, env = self.fixture(work)
                error = f"{atl}/include/top_tree_engine.hpp:916:26: error: incomplete type 'splay_engine' used in nested name specifier"
                env.update(FAKE_EXIT='1', FAKE_LOG=error + '\nsecond error: ignored',
                           FAKE_REPORT='distill: nothing written, runtime unknown\nprofile: fixture\n' + baseline +
                           (error + '\nsecond error: ignored\n' if error_in_report else ''))
                result = subprocess.run(['bash', str(ROOT / 'ci/atl-sweep/sweep.sh'), str(atl), str(distill),
                                         str(work / 'results'), 'cses'], env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                with (work / 'results/summary.tsv').open() as stream:
                    rows = list(csv.DictReader(stream, delimiter='\t'))
                self.assertEqual(len(rows), 5)
                expected = 'baseline failed: ' + error.removeprefix(str(atl) + '/')
                self.assertTrue(all(row['pruning_disabled'] == expected and row['distill_exit'] == '1' and
                                    row['run_check'] == '-' and row['artifact'] == '-' for row in rows), rows)
                markdown = (work / 'summary.md').read_text()
                self.assertIn('Original fails to build with the judge compiler: 5.', markdown)
                self.assertIn('Distill non-zero exits: 0.', markdown)
                self.assertFalse((work / 'compiler.jsonl').exists())

    def test_other_distill_failure_still_fails_with_baseline_failed_rows(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            atl, distill, env = self.fixture(work)
            env.update(FAKE_EXIT='1', FAKE_REPORT='distill: nothing written, runtime unknown\nbaseline failed: build failed\n',
                       FAKE_CASES=json.dumps({'short': {'exit': 7, 'report':
                           'distill: nothing written, runtime unknown\nbaseline: passed\nerror: distill failure\n'}}))
            result = subprocess.run(['bash', str(ROOT / 'ci/atl-sweep/sweep.sh'), str(atl), str(distill),
                                     str(work / 'results'), 'cses'], env=env, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
            markdown = (work / 'summary.md').read_text()
            self.assertIn('Original fails to build with the judge compiler: 4.', markdown)
            self.assertIn('Distill non-zero exits: 1.', markdown)
            self.assertIn('baseline failed: build failed', markdown)
            self.assertIn('| 1 | error: distill failure |', markdown)

    def test_reasons_strip_both_msys_and_native_windows_atl_prefixes(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            atl, distill, env = self.fixture(work)
            native = 'D:/a/cpp-distill/cpp-distill/out/atl-sweep/atl'
            cygpath = work / 'bin/cygpath'
            cygpath.write_text('#!/bin/sh\n[ "$1" = -m ] || exit 1\nprintf "%s\\n" "$FAKE_NATIVE_ATL"\n')
            cygpath.chmod(0o755)
            env.update(FAKE_NATIVE_ATL=native, FAKE_REPORT='distill: wrote raw (target) fixture.cpp\n'
                       f'flat rejected: {native}/include/native.hpp:1: error: see {atl}/include/msys.hpp:2\n')
            result = subprocess.run(['bash', str(ROOT / 'ci/atl-sweep/sweep.sh'), str(atl), str(distill),
                                     str(work / 'results'), 'cses'], env=env, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            with (work / 'results/summary.tsv').open() as stream:
                rows = list(csv.DictReader(stream, delimiter='\t'))
            self.assertTrue(all(row['pruning_disabled'] ==
                                'flat rejected: include/native.hpp:1: error: see include/msys.hpp:2'
                                for row in rows), rows)

    def test_windows_crlf_stdout_and_executable_suffix(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            atl, distill, env = self.fixture(work)
            (atl / 'docs/examples/sample.out').write_bytes(b'answer\n')
            env.update(FAKE_PROGRAM="printf 'answer\\r\\n'", FAKE_REPORT='distill: wrote pruned (target) fixture.cpp\n')
            result = subprocess.run(['bash', '-c', 'OSTYPE=msys; source "$0" "$@"',
                                     str(ROOT / 'ci/atl-sweep/sweep.sh'), str(atl), str(distill),
                                     str(work / 'results'), 'cses'], env=env, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            calls = [json.loads(line) for line in (work / 'compiler.jsonl').read_text().splitlines()]
            self.assertTrue(all(args[args.index('-o') + 1].endswith('.exe') for args in calls))

    def test_wrong_version_stops_before_distill_or_summary(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            work = Path(temp)
            atl, distill, env = self.fixture(work)
            env.update(FAKE_VERSION='15.2.0', FAKE_REPORT='unused')
            result = subprocess.run(['bash', str(ROOT / 'ci/atl-sweep/sweep.sh'), str(atl), str(distill),
                                     str(work / 'results'), 'cses'], env=env, capture_output=True, text=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('wrong check compiler version', result.stderr)
            self.assertFalse((work / 'distill.jsonl').exists())
            self.assertFalse((work / 'results/summary.tsv').exists())


class ContainerTests(unittest.TestCase):
    def fixture(self, work):
        tools = work / 'bin'
        tools.mkdir()
        dispatcher = f'#!{sys.executable}\n' + '''
import json, os, pathlib, sys
tool, args = pathlib.Path(sys.argv[0]).name, sys.argv[1:]
work = pathlib.Path.cwd()
with open(os.environ['TOOL_CALLS'], 'a') as stream:
    stream.write(json.dumps([tool, args, os.environ.get('LIBRARY_PATH')]) + '\\n')
if tool == 'python3':
    if args[-1] == 'host-python':
        (work / 'out/atl-sweep').mkdir(parents=True)
    elif 'stub-libs' in args:
        print(work / 'out/atl-sweep/stub-libs')
elif tool == 'docker':
    summary = next(arg.split('=', 1)[1] for arg in args if arg.startswith('GITHUB_STEP_SUMMARY='))
    pathlib.Path(summary).write_text('container summary\\n')
    sys.exit(int(os.environ['DOCKER_EXIT']))
elif tool == 'bash':
    if args[0] == 'ci/profiles/install-ubuntu.sh':
        sys.exit(int(os.environ['ACQUIRE_EXIT']))
    assert args[0] == 'ci/atl-sweep/sweep.sh', args
    pathlib.Path(os.environ['GITHUB_STEP_SUMMARY']).write_text('sweep summary\\n')
    sys.exit(int(os.environ['SWEEP_EXIT']))
elif tool == 'distill':
    assert args == ['--version'], args
    sys.exit(int(os.environ['RELEASE_EXIT']))
elif tool == 'chown':
    sys.exit(int(os.environ['CHOWN_EXIT']))
else:
    assert tool == 'apt-get', tool
'''
        for name in ('python3', 'docker', 'bash', 'distill', 'chown', 'apt-get'):
            executable = tools / name
            executable.write_text(dispatcher)
            executable.chmod(0o755)
        env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ['PATH'],
                   TOOL_CALLS=str(work / 'tools.jsonl'), SWEEP_CONTAINER='fixture/image',
                   GITHUB_STEP_SUMMARY=str(work / 'summary.md'), DISTILL=str(tools / 'distill'),
                   ACQUISITION='ubuntu', COMPILER_PROVENANCE='fixture-compiler', SWEEP_COMPILER='g++',
                   PROFILE='fixture-profile', JUDGE='fixture-judge', SWEEP_HOST_UID='1234', SWEEP_HOST_GID='5678',
                   DOCKER_EXIT='0', ACQUIRE_EXIT='0', RELEASE_EXIT='0', SWEEP_EXIT='0', CHOWN_EXIT='0',
                   LIBRARY_PATH='stale-library-path')
        env.pop('BASH_ENV', None)
        return env

    def test_host_summary_is_copied_after_container_success_or_failure(self):
        for status in (0, 17):
            with self.subTest(status=status), tempfile.TemporaryDirectory(dir=ROOT) as temp:
                work = Path(temp)
                env = self.fixture(work)
                env['DOCKER_EXIT'] = str(status)
                (work / 'summary.md').write_text('previous step\n')
                result = subprocess.run(['sh', str(ROOT / 'ci/atl-sweep/container.sh')], cwd=work,
                                        env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                self.assertEqual((work / 'summary.md').read_text(), 'previous step\ncontainer summary\n')
                calls = [json.loads(line) for line in (work / 'tools.jsonl').read_text().splitlines()]
                args = next(args for tool, args, _ in calls if tool == 'docker')
                self.assertEqual(args[args.index('--user') + 1], '0')
                self.assertEqual([args[i + 1] for i, arg in enumerate(args) if arg == '-v'], [f'{work}:{work}'])
                self.assertIn(f'SWEEP_HOST_UID={os.getuid()}', args)
                self.assertIn(f'SWEEP_HOST_GID={os.getgid()}', args)
                self.assertIn(f'GITHUB_STEP_SUMMARY={work}/out/atl-sweep/step-summary.md', args)

    def test_container_restores_ownership_on_success_and_each_failure_path(self):
        for acquire, release, sweep, chown, expected in (
                (0, 0, 0, 0, 0), (19, 0, 0, 0, 19), (0, 23, 0, 0, 23),
                (0, 0, 29, 0, 29), (0, 0, 29, 42, 29), (0, 0, 0, 42, 42)):
            with self.subTest(acquire=acquire, release=release, sweep=sweep, chown=chown), \
                 tempfile.TemporaryDirectory(dir=ROOT) as temp:
                work = Path(temp)
                env = self.fixture(work)
                env.update(ACQUIRE_EXIT=str(acquire), RELEASE_EXIT=str(release),
                           SWEEP_EXIT=str(sweep), CHOWN_EXIT=str(chown))
                result = subprocess.run(['sh', str(ROOT / 'ci/atl-sweep/container.sh'), 'inside'], cwd=work,
                                        env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
                calls = [json.loads(line) for line in (work / 'tools.jsonl').read_text().splitlines()]
                self.assertEqual(calls[-1][:2], ['chown', ['-R', '1234:5678', str(work)]])
                if acquire == release == 0:
                    stub = next(item for item in calls if item[0] == 'python3' and 'stub-libs' in item[1])
                    self.assertIsNone(stub[2])
                    run = next(item for item in calls if item[0] == 'bash' and item[1][0].endswith('sweep.sh'))
                    self.assertEqual(run[2], str(work / 'out/atl-sweep/stub-libs'))


class ReleaseDownloadTests(unittest.TestCase):
    def test_latest_run_selection_and_archive_for_each_platform(self):
        for platform in ('linux-x86_64', 'windows-x86_64'):
            with self.subTest(platform=platform), tempfile.TemporaryDirectory(dir=ROOT) as temp:
                work = Path(temp)
                tools = work / 'bin'
                tools.mkdir()
                (tools / 'python').symlink_to(sys.executable)
                gh = tools / 'gh'
                gh.write_text('''#!/usr/bin/env python3
import io, json, os, pathlib, sys, tarfile, zipfile
args = sys.argv[1:]
with open(os.environ['GH_CALLS'], 'a') as output:
    output.write(json.dumps(args) + '\\n')
platform = os.environ['SWEEP_PLATFORM']
if args[0] == 'api':
    if 'workflows/release.yml/runs' in args[2]:
        print('9\\n8')
    elif '/runs/8/artifacts' in args[2] and 'release-platform-' + platform in args[-1]:
        print('42')
else:
    assert args[:3] == ['run', 'download', '8']
    assert args[args.index('--name') + 1] == 'release-platform-' + platform
    destination = pathlib.Path(args[args.index('--dir') + 1])
    contents = b'#!/bin/sh\\necho fixture-release\\n'
    if platform.startswith('windows'):
        with zipfile.ZipFile(destination / ('distill-fixture-' + platform + '.zip'), 'w') as archive:
            archive.writestr('package/distill.exe', contents)
    else:
        with tarfile.open(destination / ('distill-fixture-' + platform + '.tar.gz'), 'w:gz') as archive:
            info = tarfile.TarInfo('package/distill')
            info.size, info.mode = len(contents), 0o755
            archive.addfile(info, io.BytesIO(contents))
''')
                gh.chmod(0o755)
                env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ['PATH'],
                           GH_CALLS=str(work / 'gh.jsonl'), SWEEP_PLATFORM=platform, RELEASE_RUN_INPUT='',
                           GITHUB_REPOSITORY='fixture/cpp-distill', GITHUB_ENV=str(work / 'github-env'))
                env.pop('BASH_ENV', None)
                result = subprocess.run(['bash', str(ROOT / 'ci/atl-sweep/download-release.sh')], cwd=work,
                                        env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('fixture-release', result.stdout)
                binary = 'distill.exe' if platform.startswith('windows') else 'distill'
                self.assertIn('/package/' + binary, (work / 'github-env').read_text())
                calls = [json.loads(line) for line in (work / 'gh.jsonl').read_text().splitlines()]
                self.assertEqual(len(calls), 4)


if __name__ == '__main__':
    unittest.main()
