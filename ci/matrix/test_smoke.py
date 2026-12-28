# SPDX-License-Identifier: GPL-3.0-or-later
"""LLVM-free guards against false passes in compatibility evidence."""
import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
import unittest
from unittest.mock import patch

from smoke import Smoke


class AcceptanceTests(unittest.TestCase):
    def setUp(self):
        self.smoke = Smoke.__new__(Smoke)
        self.analysis = ('pruning analysis (does not certify an artifact)\n'
                         'parse configuration: "-std=gnu++23" "-target" "x86_64-linux-gnu"\n')
        self.skip = "distill: wrote flat (local), runtime skipped: can't run target binaries here\n"

    def load_profile_fixture(self, options):
        path = Path(options[options.index('--judge') + 1])
        with path.open('rb') as stream:
            profile = tomllib.load(stream)
        # Mirror src/core/profile/profile.cpp's name and relative snapshot rules.
        self.assertRegex(profile['name'], r'\A[a-z0-9]+(?:-[a-z0-9]+)*-gcc[1-9][0-9]*-(?:cpp|gnupp)[0-9]{2}(?:-[a-z0-9]+)*\Z')
        self.assertEqual(path.name, profile['name'] + '.toml')
        if 'predefined' in profile:
            snapshot = profile['predefined']
            self.assertNotIn(snapshot, ('.', '..'))
            self.assertFalse(any(char in snapshot for char in '/\\:'))
            self.assertTrue((path.parent / snapshot).is_file())
        return profile

    def test_generated_command_fact_profile_matches_loader_naming(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix='.matrix-test-') as temp:
            self.smoke.work = Path(temp)
            self.smoke.triple = 'x86_64-linux-gnu'
            self.smoke.version = '14.2.0'
            output = Path(temp) / 'output.cpp'
            output.write_text('int main() { return 0; }\n', encoding='utf-8')
            for no_prune in (True, False):
                artifact = 'flat' if no_prune else 'pruned'

                def invoke(name, fixture, dialect, options, **kwargs):
                    profile = self.load_profile_fixture(options)
                    self.assertNotIn('predefined', profile)
                    report = (self.analysis + 'pruned: passed\nflat: passed\n#if: resolved true\n'
                              'option change: "-DDISTILL_FIXTURE_JUDGE=0"\n'
                              f"profile: {profile['name']}\n")
                    return subprocess.CompletedProcess([], 0, '', ''), report, output, artifact

                with self.subTest(no_prune=no_prune), patch.object(self.smoke, 'invoke', side_effect=invoke) as call:
                    self.smoke.profile('gnu++20', no_prune)
                    call.assert_called_once()

    def test_cross_adapter_preserves_profile_and_snapshot_names(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix='.matrix-test-') as temp:
            self.smoke.work = Path(temp)
            self.smoke.triple = 'x86_64-w64-mingw32'
            output = Path(temp) / 'output.cpp'
            output.write_text('int main() {}\n', encoding='utf-8')

            def invoke(name, fixture, dialect, options):
                if options[1] == 'codeforces':
                    report = (self.skip + 'cannot find -lstdc++exp\nflat rejected:\n'
                              'configuration check: triple=x86_64-w64-mingw32\n')
                    return subprocess.CompletedProcess([], 0, '', ''), report, output, 'raw'
                profile = self.load_profile_fixture(options)
                self.assertNotIn('link_audit', profile)
                self.assertEqual(profile['predefined'], 'codeforces-gcc14-cpp23-predefined.txt')
                self.assertEqual((self.smoke.work / profile['predefined']).read_bytes(),
                                 Path('data/judges/codeforces-gcc14-cpp23-predefined.txt').read_bytes())
                report = (self.skip + 'flat: passed\n'
                          '  configuration check: x86_64-w64-mingw32-g++ triple=x86_64-w64-mingw32\n')
                return subprocess.CompletedProcess([], 0, '', ''), report, output, 'flat'

            with patch.object(self.smoke, 'invoke', side_effect=invoke) as call:
                self.smoke.cross('cross-flat', 'no_profile', True)
                self.assertEqual(call.call_count, 2)

    def test_pruned_requires_checked_candidate(self):
        self.smoke.analysis(self.analysis + 'pruned: passed\n', 'pruned')
        with self.assertRaises(AssertionError):
            self.smoke.analysis(self.analysis, 'pruned')

    def test_flat_requires_reported_analysis_refusal(self):
        reason = 'predefined macro __GNUC__: unknown judge fact'
        self.assertEqual(self.smoke.analysis(self.analysis + 'pruning disabled: ' + reason + '\n', 'flat'), reason)
        with self.assertRaises(AssertionError):
            self.smoke.analysis(self.analysis + 'flat: passed\n', 'flat')

    def test_buildable_flat_cannot_hide_parse_or_worker_failure(self):
        for reason in ('Clang parse error', 'invalid Clang parse configuration',
                       'unsupported Clang target', 'error-recovery AST: broken',
                       'pruning worker failed', 'pruning worker executable unavailable'):
            with self.subTest(reason=reason), self.assertRaises(AssertionError):
                self.smoke.analysis(self.analysis + 'pruning disabled: ' + reason + '\nflat: passed\n', 'flat')

    def test_missing_analysis_or_parse_argv_is_not_compatibility(self):
        for text in ('flat: passed\n', 'pruning analysis (does not certify an artifact)\n'):
            with self.subTest(text=text), self.assertRaises(AssertionError):
                self.smoke.analysis(text + 'pruning disabled: unknown conditional in user code\n', 'flat')

    def test_raw_is_never_a_passing_parse_row(self):
        with self.assertRaises(AssertionError):
            self.smoke.analysis(self.analysis + 'pruned: passed\n', 'raw')

    def test_cross_skip_without_target_invocation(self):
        self.smoke.cross_runtime(self.skip + 'process flat checks cwd="work" argv: "/usr/bin/x86_64-w64-mingw32-g++" "flat.cpp" "-o" "flat.exe"\n')

    def test_cross_skip_status_cannot_hide_attempted_execution(self):
        with self.assertRaises(AssertionError):
            self.smoke.cross_runtime(self.skip + 'process flat checks cwd="work" argv: "/work/flat.exe"\n')
        with self.assertRaises(AssertionError):
            self.smoke.cross_runtime('runtime compared 1 samples\n')

    def test_timeout_retains_command_and_bounded_diagnostics(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix='.matrix-test-') as temp:
            root = Path(temp)
            fixture = root / 'fixtures/simple'
            fixture.mkdir(parents=True)
            (fixture / 'main.cpp').write_text('int main(){}\n', encoding='utf-8')
            self.smoke.work = root / 'work'
            self.smoke.work.mkdir()
            self.smoke.fixtures = root / 'fixtures'
            self.smoke.output = root / 'logs'
            self.smoke.output.mkdir()
            self.smoke.binary = root / 'distill'
            self.smoke.gcc = 'g++'
            with patch('smoke.run', side_effect=subprocess.TimeoutExpired('distill', 120, b'partial stdout', b'partial stderr')):
                with self.assertRaises(subprocess.TimeoutExpired):
                    self.smoke.invoke('deadline', 'simple', 'c++17')
            log = (self.smoke.output / 'deadline.log').read_text(encoding='utf-8')
            self.assertIn('TIMEOUT after 120 seconds', log)
            self.assertIn('partial stderr', log)
            self.assertIn('source space café', log)

    def test_summary_preserves_failed_rows_and_escapes_table_cells(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix='.matrix-test-') as temp:
            root = Path(temp)
            (root / 'compiler').mkdir()
            row = dict(platform='linux-x86_64', gcc='g++ 14.2.0', dialect='c++23',
                       check='c++23', result='error', reason='parse | error\nnext line', passed=False)
            (root / 'compiler/rows.json').write_text(json.dumps([row]), encoding='utf-8')
            summary = root / 'job-summary.md'
            with patch.dict('os.environ', {'GITHUB_STEP_SUMMARY': str(summary)}):
                subprocess.run([sys.executable, str(Path(__file__).with_name('summary.py')), root],
                               check=True, capture_output=True, timeout=120)
            markdown = summary.read_text(encoding='utf-8')
            self.assertIn('parse \\| error<br>next line', markdown)
            self.assertIn('False', markdown)
            with (root / 'compatibility.tsv').open(encoding='utf-8', newline='') as stream:
                rows = list(csv.DictReader(stream, delimiter='\t'))
            self.assertEqual(rows[0]['reason'], row['reason'])
            self.assertEqual(rows[0]['passed'], 'False')


class Gcc10CapabilityTests(unittest.TestCase):
    def test_four_editions_two_aliases_and_explicit_unsupported_rows(self):
        from types import SimpleNamespace
        from smoke import DIALECTS, GCC10_DIALECTS, dialect_supported
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
            smoke = Smoke.__new__(Smoke)
            smoke.args = SimpleNamespace(std='gnu++20', cross=False, parse_only=True, smoke_only=False,
                                         platform='linux-x86_64')
            smoke.output = Path(temp)
            smoke.version = '10.3.0'
            smoke.triple = 'x86_64-linux-gnu'
            smoke.gcc = '/usr/bin/g++-10'
            smoke.rows = []
            with patch.object(smoke, 'cli_case', return_value=('pruned', 'checked')) as checked:
                self.assertEqual(smoke.execute(), 0)
            self.assertEqual([call.args[2] for call in checked.call_args_list], list(GCC10_DIALECTS))
            unsupported = [row for row in smoke.rows if row['result'] == 'unsupported']
            self.assertEqual([row['dialect'] for row in unsupported], ['c++23', 'gnu++23'])
            self.assertTrue(all(row['passed'] is None for row in unsupported))
            # A real failure in a supported mode is still a failing job.
            smoke.rows = []
            with patch.object(smoke, 'cli_case', side_effect=AssertionError('worker failed')):
                self.assertEqual(smoke.execute(), 1)
            for version in ('8.5.0', '13.3.0', '14.2.0', '15.2.0', '16.2.0'):
                self.assertTrue(all(dialect_supported(version, d) for d in DIALECTS))

    def test_summary_displays_unsupported_without_claiming_a_pass(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
            root = Path(temp)
            row = dict(platform='linux-x86_64', gcc='g++-10 10.3.0', dialect='c++23',
                       check='c++23', result='unsupported', reason='no C++23 mode', passed=None)
            (root / 'rows.json').write_text(json.dumps([row]))
            subprocess.run([sys.executable, str(Path(__file__).with_name('summary.py')), root],
                           check=True, capture_output=True, timeout=30)
            self.assertIn('unsupported', (root / 'compatibility.md').read_text())
            with (root / 'compatibility.tsv').open() as stream:
                displayed, = list(csv.DictReader(stream, delimiter='\t'))
            self.assertEqual(displayed['passed'], '')




class FocalOracleTests(unittest.TestCase):
    def module(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location('focal_oracles', Path(__file__).with_name('focal-oracles.py'))
        module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
        return module

    def test_exact_identity_applicable_commands_and_nonzero_counts(self):
        module = self.module()
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp)
            summary = '1 passed, 0 failed; 1 token/location comparisons, 1 runtime comparisons'
            with patch.object(module.subprocess, 'check_output', side_effect=['10.3.0', 'x86_64-linux-gnu']), \
                 patch.object(module.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, summary, '')) as run:
                module.run(output)
            rows = json.loads((output / 'oracles.json').read_text())
            self.assertEqual(len(rows), 10)
            self.assertTrue(all(r['passed'] and r['attempts'] > 0 for r in rows))
            self.assertEqual(rows[0]['runtime'], 1)
            self.assertTrue(all(c.kwargs['env']['DISTILL_TEST_GXX'] == '/usr/bin/g++-10' for c in run.call_args_list))
            self.assertTrue(all(c.kwargs['env']['DISTILL_TEST_EVALUATOR'] == 'differential' for c in run.call_args_list))
            self.assertEqual([r['check'] for r in rows if r['check'].startswith('pipeline-')],
                             ['pipeline-no_profile', 'pipeline-profile_macro_replace',
                              'pipeline-pruned_typical_library', 'pipeline-pruned_strip_keep'])
            self.assertTrue(all((output / (r['check'] + '.log')).exists() for r in rows))

    def test_unavailable_zero_comparisons_and_wrong_identity_fail(self):
        module = self.module()
        with tempfile.TemporaryDirectory() as temp:
            for version, triple in [('10.5.0', 'x86_64-linux-gnu'), ('10.3.0', 'aarch64-linux-gnu')]:
                with patch.object(module.subprocess, 'check_output', side_effect=[version, triple]), self.assertRaises(ValueError):
                    module.run(Path(temp))
            for summary in ['SKIP GCC unavailable', '0 passed, 0 failed',
                            '1 passed, 0 failed; 0 token/location comparisons', 'FAIL broken']:
                with patch.object(module.subprocess, 'check_output', side_effect=['10.3.0', 'x86_64-linux-gnu']), \
                     patch.object(module.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, summary, '')), \
                     self.assertRaises(ValueError):
                    module.run(Path(temp))
                self.assertFalse(json.loads((Path(temp) / 'oracles.json').read_text())[0]['passed'])

    def test_failed_oracle_reports_compiler_diagnostics_and_retains_log(self):
        module = self.module()
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp)
            diagnostic = 'FAIL raw_strings: original preprocessing failed: unterminated raw string'
            result = subprocess.CompletedProcess([], 1, '2 passed, 1 failed', diagnostic)
            with patch.object(module.subprocess, 'check_output', side_effect=['10.3.0', 'x86_64-linux-gnu']), \
                 patch.object(module.subprocess, 'run', return_value=result), \
                 self.assertRaises(ValueError) as raised:
                module.run(output)
            self.assertIn(diagnostic, str(raised.exception))
            self.assertIn('exit 1', str(raised.exception))
            self.assertIn(str(output / 'inline.log'), str(raised.exception))
            self.assertIn(diagnostic, (output / 'inline.log').read_text())
            self.assertFalse(json.loads((output / 'oracles.json').read_text())[0]['passed'])

    def test_uoj_smoke_requires_gate_and_real_runtime_evidence(self):
        smoke = Smoke.__new__(Smoke)
        smoke.version = '10.3.0'; smoke.triple = 'x86_64-linux-gnu'; smoke.fixtures = Path('unused')
        with tempfile.TemporaryDirectory() as temp:
            smoke.work = Path(temp)
            output = Path(temp) / 'output.cpp'; output.write_text('unreachable constructor')
            report = ('pruning analysis (does not certify an artifact)\nparse configuration: -std=c++20\n'
                      'pruned: passed\nruntime compared 1 samples\n'
                      'constrained-out gate: GCC 10 unverified\n'
                      'compiler capability: GCC 10 unverified\n'
                      'discarded-arms gate: GCC 10.3.0 CWG2518 not listed\n')
            result = subprocess.CompletedProcess([], 0, '', '')
            with patch.object(smoke, 'invoke', return_value=(result, report, output, 'pruned')):
                smoke.uoj()
            for missing in ('runtime compared 1 samples', 'compiler capability: GCC 10 unverified',
                            'GCC 10.3.0 CWG2518 not listed'):
                with patch.object(smoke, 'invoke', return_value=(result, report.replace(missing, ''), output, 'pruned')), \
                     self.assertRaises(AssertionError):
                    smoke.uoj()


if __name__ == '__main__':
    unittest.main()
