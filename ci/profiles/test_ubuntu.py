# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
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
    def test_coversioned_family_and_snapshot(self):
        self.assertEqual(ubuntu.snapshot('20.04'), ('focal', '20230302T000000Z'))
        self.assertEqual(ubuntu.components('focal'), ('main', 'universe'))
        self.assertEqual(set(ubuntu.packages('10', '20.04')), {
            'g++-10', 'gcc-10', 'cpp-10', 'gcc-10-base', 'libstdc++-10-dev', 'libgcc-10-dev',
            'libgcc-s1', 'libstdc++6', 'libgomp1', 'libitm1', 'libatomic1', 'libasan6',
            'liblsan0', 'libtsan0', 'libubsan1', 'libquadmath0', 'libcc1-0'})
        for major in ('11', '12', '13'):
            with self.assertRaisesRegex(ValueError, 'audited'):
                ubuntu.packages(major, '20.04')
        for release, major in [('24.04', '13'), ('26.04', '15'), ('26.10', '16')]:
            self.assertEqual(ubuntu.packages(major, release), ubuntu.packages(major))
            self.assertEqual(ubuntu.package_versions(major, release, 'unchanged'),
                             dict.fromkeys(ubuntu.packages(major), 'unchanged'))
        with self.assertRaisesRegex(ValueError, 'audited'):
            ubuntu.package_versions('10', '20.04', '10.5.0-1ubuntu1~20.04')

    def test_installer_uses_the_shared_plan(self):
        import subprocess
        import sys
        result = subprocess.run([sys.executable, str(ROOT / 'ci/profiles/ubuntu.py'),
                                 '20.04', '--package-versions', '10', '10.3.0-1ubuntu1~20.04'], capture_output=True, text=True,
                                check=True, timeout=30)
        self.assertEqual(result.stdout.splitlines(), [f'{p}={v}' for p, v in
                         ubuntu.package_versions('10', '20.04', '10.3.0-1ubuntu1~20.04').items()])
        installer = (ROOT / 'ci/profiles/install-ubuntu.sh').read_text()
        self.assertIn('--package-versions "$major" "$revision"', installer)
        self.assertNotIn('packages=("g++-$major"', installer)
        self.assertIn('signed-by=', installer)
        self.assertIn('no fallback', installer)


class FocalClosureTests(unittest.TestCase):
    def setUp(self):
        self.lock = json.loads(ubuntu.FOCAL_PACKAGES.read_text())
        self.versions = ubuntu.package_versions('10', '20.04', '10.3.0-1ubuntu1~20.04')

    def test_exact_versions_and_index_evidence_for_every_pin(self):
        expected = dict.fromkeys(ubuntu.packages('10', '20.04'), '10.3.0-1ubuntu1~20.04')
        expected.update(dict.fromkeys(('libc6', 'libc6-dev', 'libc-bin', 'libc-dev-bin'), '2.31-0ubuntu9.9'))
        expected.update(dict.fromkeys(('binutils', 'binutils-common', 'binutils-x86-64-linux-gnu',
                                      'libbinutils', 'libctf0', 'libctf-nobfd0'), '2.34-6ubuntu1.4'))
        expected.update(dict.fromkeys(('libcrypt1', 'libcrypt-dev'), '1:4.4.10-10ubuntu4'))
        expected.update({'linux-libc-dev': '5.4.0-139.156', 'libgmp10': '2:6.2.0+dfsg-4ubuntu0.1',
                         'libmpfr6': '4.0.2-1', 'libisl22': '0.22.1-1', 'libmpc3': '1.1.0-1',
                         'zlib1g': '1:1.2.11.dfsg-2ubuntu1.5', 'libzstd1': '1.4.4+dfsg-3ubuntu0.1'})
        self.assertEqual(self.versions, expected)
        self.assertEqual(len(expected), 36)
        indexes = {
            'focal/main': (970408, '7757921ff8feed9c3934a0c9936d441ba4a238bee3ea6c8c1df5cbcd43fc9861'),
            'focal/universe': (8627544, '46a746dac789bd9537aca54db1680b9dff51c248153111350382199d7d96b9d1'),
            'focal-updates/main': (2385980, '435cf23db79b803a89047d33bae3c30aa968eeffecad3ff85756cb8124e3296c'),
            'focal-updates/universe': (1030892, '08f22656b8428b9566ac9a63ef8b3a96f50bac6b3bca3e08c11f73e952dbc86c'),
            'focal-security/main': (2007176, 'b639ab0b60748864494daaee522a1a4427d7ef73dd93bdebfec0d4a015364a5f'),
            'focal-security/universe': (805024, 'ea1ade45ba2f669564e6c543d4b7798a75d2bbee242561412c5ce4af234fe4bd'),
        }
        self.assertEqual(self.lock['indexes'], {p + '/binary-amd64/Packages.xz': dict(size=s, sha256=h)
                                               for p, (s, h) in indexes.items()})
        documentation = (ROOT / 'ci/profiles/focal.md').read_text()
        for package, record in self.lock['packages'].items():
            with self.subTest(package=package):
                self.assertIn(record['Index'], self.lock['indexes'])
                self.assertEqual(record['Architecture'], 'amd64')
                self.assertTrue(record['Filename'].startswith('pool/'))
                self.assertGreater(int(record['Size']), 0)
                self.assertRegex(record['SHA256'], r'^[0-9a-f]{64}$')
                for value in (package, record['Version'], record['Filename'], record['SHA256']):
                    self.assertIn(value, documentation)
                # All hard dependencies are captured, including exact-version
                # edges that make a mixed 2023/2025 image unsatisfiable.
                for dependency in re.split(r',\s*', record.get('Depends', '')):
                    if dependency:
                        name, _, constraint = dependency.partition(' ')
                        self.assertIn(name, expected)
                        if constraint.startswith('(= '):
                            self.assertEqual(expected[name], constraint[3:-1])

    @unittest.skipUnless(shutil.which('apt-get'), 'APT solver is unavailable on this platform')
    def test_real_apt_solver_requires_runtime_and_libc_downgrades(self):
        # Offline fixture: verified snapshot control records plus synthetic
        # installed GCC 10.5 / glibc .17, matching the later focal image shape.
        # No package download, installation or host APT state is used.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ('lists/partial', 'cache/archives/partial', 'log', 'empty'):
                (root / name).mkdir(parents=True)
            config = root / 'apt.conf'
            config.write_text(f'Dir::Etc::parts "{root}/empty";\nDir::Etc::main "-";\n')
            sources = root / 'sources.list'
            sources.write_text(''.join(f'deb [trusted=yes] https://snapshot.invalid/ubuntu {s} main universe\n'
                                      for s in ('focal', 'focal-updates', 'focal-security')))
            def control(package, record):
                return 'Package: ' + package + '\n' + '\n'.join(f'{k}: {v}' for k, v in record.items()
                                                                 if k != 'Index') + '\n\n'
            for suite in ('focal', 'focal-updates', 'focal-security'):
                for component in ('main', 'universe'):
                    index = f'{suite}/{component}/binary-amd64/Packages.xz'
                    data = ''.join(control(p, r) for p, r in self.lock['packages'].items() if r['Index'] == index)
                    (root / 'lists' / f'snapshot.invalid_ubuntu_dists_{suite}_{component}_binary-amd64_Packages').write_text(data)
            status = []
            for package in ('gcc-10-base', 'libgcc-s1', 'libstdc++6', 'libc6', 'libc-bin', 'libcrypt1'):
                record = self.lock['packages'][package]
                old = record['Version']
                newer = ('10.5.0-1ubuntu1~20.04' if old.startswith('10.3') else
                         '2.31-0ubuntu9.17' if old.startswith('2.31') else old)
                installed = {k: v.replace(old, newer) for k, v in record.items()}
                status.append(control(package, {**installed, 'Status': 'install ok installed'}))
            (root / 'status').write_text(''.join(status))
            (root / 'preferences').touch()
            settings = {'Dir::State': str(root), 'Dir::State::status': str(root / 'status'),
                        'Dir::State::lists': str(root / 'lists'), 'Dir::Cache': str(root / 'cache'),
                        'Dir::Log': str(root / 'log'), 'Dir::Etc::sourcelist': str(sources),
                        'Dir::Etc::sourceparts': str(root / 'empty'),
                        'Dir::Etc::preferences': str(root / 'preferences'),
                        'Dir::Etc::preferencesparts': str(root / 'empty'),
                        'APT::Architecture': 'amd64', 'APT::Architectures': 'amd64',
                        'Debug::NoLocking': '1', 'Dir::Cache::pkgcache': '', 'Dir::Cache::srcpkgcache': ''}
            command = ['apt-get', *(arg for k, v in settings.items() for arg in ('-o', f'{k}={v}')),
                       '-s', 'install', '--no-install-recommends', '--allow-downgrades', '--no-remove']
            def solve(packages):
                return subprocess.run(command + [f'{p}={self.versions[p]}' for p in packages],
                                      env={**os.environ, 'APT_CONFIG': str(config)}, capture_output=True,
                                      text=True, timeout=60)
            compiler = ('g++-10', 'gcc-10', 'cpp-10', 'gcc-10-base', 'libstdc++-10-dev', 'libgcc-10-dev')
            for packages in (compiler, ubuntu.packages('10', '20.04')):
                result = solve(packages)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn('libc6-dev', result.stdout + result.stderr)
            result = solve(self.versions)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotRegex(result.stdout, r'(?m)^Remv ')
            for package, version in self.versions.items():
                if package != 'libcrypt1':  # already installed at its locked version
                    self.assertRegex(result.stdout, r'(?m)^Inst ' + re.escape(package) + r' .*\(' + re.escape(version) + r' ')

    def test_installer_requests_and_verifies_the_complete_plan(self):
        # Execute the shell with fake OS/package tools, so this also exercises
        # argument quoting, per-package versions, and fail-closed verification.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            tools = root / 'bin'
            tools.mkdir()
            for name in ('ubuntu.py', 'ubuntu-snapshots.txt', 'focal-packages.json'):
                shutil.copy(ROOT / 'ci/profiles' / name, root / name)
            installer = (ROOT / 'ci/profiles/install-ubuntu.sh').read_text()
            self.assertEqual(installer.count('. /etc/os-release'), 1)
            (root / 'install.sh').write_text(installer.replace('. /etc/os-release', 'ID=ubuntu; VERSION_ID=20.04'))
            stub = tools / 'stub'
            stub.write_text(f'#!{sys.executable}\n' + '''import json, os, sys
from pathlib import Path
name = Path(sys.argv[0]).name
args = sys.argv[1:]
versions = json.loads(os.environ['FIXTURE_VERSIONS'])
with open(os.environ['FIXTURE_LOG'], 'a') as log:
    log.write(json.dumps([name, *args]) + '\\n')
if name == 'sudo':
    os.execvp(args[0], args)
elif name == 'dpkg':
    print('amd64')
elif name == 'apt-cache':
    package = args[-1]
    if package != os.environ.get('FIXTURE_MISSING'):
        print(package + ' | ' + versions[package] + ' | snapshot')
elif name == 'dpkg-query':
    print('newer-image-version' if args[-1] == os.environ.get('FIXTURE_WRONG') else versions[args[-1]], end='')
elif name == 'g++-10':
    print(os.environ.get('FIXTURE_COMPILER', '10.3.0'))
elif name == 'apt-get':
    options = dict(a.split('=', 1) for a in args if a.startswith('Dir::'))
    sources = Path(options['Dir::Etc::sourcelist']).read_text()
    assert all('/20230302T000000Z/ ' + s + ' main universe' in sources
               for s in ('focal', 'focal-updates', 'focal-security'))
    assert 'signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg' in sources
    assert not Path(options['Dir::Etc::preferences']).read_text()
    assert not list(Path(options['Dir::Etc::preferencesparts']).iterdir())
else:
    raise AssertionError(name)
''')
            stub.chmod(0o755)
            for name in ('sudo', 'dpkg', 'apt-cache', 'apt-get', 'dpkg-query', 'g++-10'):
                (tools / name).symlink_to(stub.name)
            log = root / 'calls.jsonl'
            env = {**os.environ, 'PATH': str(tools) + os.pathsep + os.environ['PATH'],
                   'BASH_ENV': os.devnull,
                   'FIXTURE_VERSIONS': json.dumps(self.versions), 'FIXTURE_LOG': str(log)}
            def execute(**changes):
                log.write_text('')
                return subprocess.run(['bash', str(root / 'install.sh'),
                                       'package=ubuntu-20.04:g++-10=10.3.0-1ubuntu1~20.04'],
                                      cwd=root, env={**env, **changes}, text=True, capture_output=True, timeout=60)
            result = execute()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            calls = [json.loads(line) for line in log.read_text().splitlines()]
            install, = [c for c in calls if c[0] == 'apt-get' and 'install' in c]
            self.assertIn('--allow-downgrades', install)
            self.assertIn('--no-remove', install)
            self.assertEqual([a for a in install if not a.startswith('Dir::') and '=' in a],
                             [f'{p}={v}' for p, v in self.versions.items()])
            self.assertEqual([c[-1] for c in calls if c[0] == 'dpkg-query'], list(self.versions))
            for changes, message in [({'FIXTURE_MISSING': 'libgcc-s1'}, 'no fallback'),
                                     ({'FIXTURE_WRONG': 'libc6'}, 'Installed package differs'),
                                     ({'FIXTURE_COMPILER': '10.5.0'}, 'Wrong focal compiler')]:
                result = execute(**changes)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(message, result.stderr)
                if 'FIXTURE_MISSING' in changes:
                    calls = [json.loads(line) for line in log.read_text().splitlines()]
                    self.assertFalse(any(c[0] == 'apt-get' and 'install' in c for c in calls))
