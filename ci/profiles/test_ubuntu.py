# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import tempfile
import unittest

import ubuntu

ROOT = Path(__file__).resolve().parents[2]


class UbuntuTests(unittest.TestCase):
    def test_exact_release_revision_and_nine_packages(self):
        for release, major, revision in [('24.04', '13', '13.3.0-6ubuntu2~24.04.1'), ('26.04', '15', '15.2.0-16ubuntu1')]:
            self.assertEqual(ubuntu.parse(f'package=ubuntu-{release}:g++-{major}={revision}'), (release, major, revision))
            self.assertEqual(ubuntu.snapshot(release)[1], '20261117T000000Z')
            packages = ubuntu.packages(major)
            self.assertEqual(len(set(packages)), 9)
            self.assertIn(f'g++-{major}-x86-64-linux-gnu', packages)
        for bad in ('package=ubuntu:g++-13=13.3.0', 'package=ubuntu-24.04:g++-13=13.3.0', 'package=ubuntu-24.04:g++-13=*'):
            with self.assertRaises(ValueError):
                ubuntu.parse(bad)

    def test_duplicate_missing_or_bad_snapshot(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            lock = Path(directory) / 'lock'
            for text in ['24.04 noble bad', '24.04 noble 20261117T000000Z\n24.04 noble 20261117T000000Z', '26.04 resolute 20261117T000000Z']:
                lock.write_text(text)
                with self.assertRaises(ValueError):
                    ubuntu.snapshot('24.04', lock)

    def test_spoj_stonking_snapshot_and_universe_compiler(self):
        self.assertEqual(ubuntu.parse('package=ubuntu-26.10:g++-16=16.2.0-3ubuntu1'),
                         ('26.10', '16', '16.2.0-3ubuntu1'))
        self.assertEqual(ubuntu.snapshot('26.10'), ('stonking', '20261226T000000Z'))
        self.assertEqual(ubuntu.components('stonking'), ('main', 'universe'))
        self.assertEqual(ubuntu.components('resolute'), ('main',))
        self.assertEqual(len(set(ubuntu.packages('16'))), 9)


class FocalTests(unittest.TestCase):
    def test_six_package_family_and_snapshot(self):
        self.assertEqual(ubuntu.snapshot('20.04'), ('focal', '20230302T000000Z'))
        self.assertEqual(ubuntu.components('focal'), ('main', 'universe'))
        self.assertEqual(set(ubuntu.packages('10', '20.04')), {
            'g++-10', 'gcc-10', 'cpp-10', 'gcc-10-base', 'libstdc++-10-dev', 'libgcc-10-dev'})
        for major in ('11', '12', '13'):
            with self.assertRaisesRegex(ValueError, 'audited'):
                ubuntu.packages(major, '20.04')
        for release, major in [('24.04', '13'), ('26.04', '15'), ('26.10', '16')]:
            self.assertEqual(ubuntu.packages(major, release), ubuntu.packages(major))

    def test_installer_uses_the_shared_plan(self):
        import subprocess
        import sys
        result = subprocess.run([sys.executable, str(ROOT / 'ci/profiles/ubuntu.py'),
                                 '20.04', '--packages', '10'], capture_output=True, text=True,
                                check=True, timeout=30)
        self.assertEqual(result.stdout.splitlines(), ubuntu.packages('10', '20.04'))
        installer = (ROOT / 'ci/profiles/install-ubuntu.sh').read_text()
        self.assertIn('--packages "$major"', installer)
        self.assertNotIn('packages=("g++-$major"', installer)
        self.assertIn('signed-by=', installer)
        self.assertIn('no fallback', installer)
