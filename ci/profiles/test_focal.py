# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-tool boundary and pre-activation workflow contracts."""
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]


def load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / f'ci/profiles/{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class FocalInfrastructureTests(unittest.TestCase):
    def test_shell_syntax(self):
        for name in ('install-ubuntu', 'host-tools', 'build-host-tools', 'focal', 'in-focal'):
            subprocess.run(['bash', '-n', str(ROOT / f'ci/profiles/{name}.sh')], check=True, timeout=30)

    def test_evidence_requires_the_exact_compiler_and_real_draft_value(self):
        evidence = load('focal-evidence')
        def output(text='', stderr=''):
            return subprocess.CompletedProcess([], 0, text, stderr)
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            dest = Path(temp) / 'evidence.json'
            with patch.object(evidence, 'run', return_value=output('10.5.0')):
                with self.assertRaisesRegex(ValueError, 'wrong focal compiler'):
                    evidence.evidence(dest)
            for value in ('202002L', '201703L'):
                with patch.object(evidence, 'run', side_effect=[output('10.3.0'), output('x86_64-linux-gnu'),
                                  output(f'#define __cplusplus {value}\n#define __STRICT_ANSI__ 1\n')]):
                    with self.assertRaisesRegex(ValueError, 'dialect identity'):
                        evidence.evidence(dest)
            self.assertFalse(dest.exists())

    def test_python_audit_rejects_new_glibc_and_foreign_libraries(self):
        audit = load('audit-host-python')
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            root = Path(temp)
            (root / 'python').write_bytes(b'\x7fELFfixture')
            for dependency, version, good in [('libc.so.6', '2.17', True),
                                               ('libc.so.6', '2.34', False),
                                               ('libstdc++.so.6', '2.17', False),
                                               ('libunknown.so', '2.17', False)]:
                values = [subprocess.CompletedProcess([], 0, f'(NEEDED) [{dependency}]', ''),
                          subprocess.CompletedProcess([], 0, f'GLIBC_{version}', '')]
                with patch.object(audit.subprocess, 'run', side_effect=values):
                    if good:
                        self.assertEqual(len(audit.audit(root)), 1)
                    else:
                        with self.assertRaises(ValueError):
                            audit.audit(root)

    def test_successful_evidence_preserves_actual_macros_and_package_closure(self):
        evidence = load('focal-evidence')
        calls = []
        def run(argv, **kwargs):
            calls.append(argv)
            if argv[0] == evidence.COMPILER:
                value = ('10.3.0' if '-dumpfullversion' in argv else
                         'x86_64-linux-gnu' if '-dumpmachine' in argv else
                         '#define __cplusplus 201709L\n#define __STRICT_ANSI__ 1\n'
                         '#define __GLIBCXX__ 20210408\n#define __PIE__ 2\n' if '-dM' in argv else
                         'actual Ubuntu GCC banner')
                return subprocess.CompletedProcess(argv, 0, value, 'actual compiler search/configuration')
            if argv[0] == 'getconf':
                return subprocess.CompletedProcess(argv, 0, 'glibc 2.31\n', '')
            if argv[0] == 'dpkg-query':
                return subprocess.CompletedProcess(argv, 0, 'g++-10=10.3.0-1ubuntu1~20.04\nlibc6=2.31-actual\n', '')
            return subprocess.CompletedProcess(argv, 0, '', '')
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            dest = Path(temp) / 'evidence.json'
            with patch.object(evidence, 'run', side_effect=run):
                evidence.evidence(dest)
            data = json.loads(dest.read_text())
        self.assertEqual(data['macros']['__cplusplus'], '201709L')
        self.assertEqual(data['macros']['__GLIBCXX__'], '20210408')
        self.assertEqual(data['macros']['__PIE__'], '2')
        self.assertIsNone(data['macros']['_FORTIFY_SOURCE'])
        self.assertIn('libc6=2.31-actual', data['packages'])
        self.assertEqual(data['glibc_runtime'], 'glibc 2.31')
        self.assertTrue(any('-o' in call for call in calls))
        self.assertTrue(all(call[0] == '/usr/bin/g++-10' for call in calls if '-std=c++20' in call))

    def test_python_origin_dependencies_must_exist_inside_the_prefix(self):
        audit = load('audit-host-python')
        with tempfile.TemporaryDirectory(dir=ROOT) as temp:
            root = Path(temp)
            (root / 'python').write_bytes(b'\x7fELFfixture')
            (root / 'bundled.so').write_bytes(b'fixture')
            for name, good in [('$ORIGIN/bundled.so', True), ('$ORIGIN/missing.so', False),
                               ('$ORIGIN/../bundled.so', False), ('/usr/lib/bundled.so', False)]:
                values = [subprocess.CompletedProcess([], 0, f'(NEEDED) [{name}]', ''),
                          subprocess.CompletedProcess([], 0, 'GLIBC_2.17', '')]
                with patch.object(audit.subprocess, 'run', side_effect=values):
                    if good:
                        self.assertEqual(len(audit.audit(root)), 1)
                    else:
                        with self.assertRaises(ValueError):
                            audit.audit(root)
