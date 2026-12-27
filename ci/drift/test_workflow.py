# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stderr
import io
import importlib
import json
import os
import shlex
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import yaml

from common import ROOT, profiles
import availability
import evidence
import reproduction
import library
from plan import claims


class PlanningTests(unittest.TestCase):
    def test_drift_commands_satisfy_their_argparse_contracts(self):
        workflow = yaml.safe_load((ROOT / '.github/workflows/drift.yml').read_text())
        scripts = set()
        for job in workflow['jobs'].values():
            for step in job.get('steps', []):
                # shlex preserves quoted shell variables as single argument values.
                for line in step.get('run', '').splitlines():
                    command = shlex.split(line)
                    if len(command) < 2 or command[0] != 'python3' or not command[1].startswith('ci/drift/'):
                        continue
                    script = Path(command[1]).stem
                    scripts.add(script)
                    with self.subTest(script=script):
                        parser = importlib.import_module(script).build_parser()
                        variables = {'$PROFILES': 'all', '$CLAIMS': 'all', '$BUILD_RESULT': 'success'}
                        argv = [variables.get(arg, arg) for arg in command[2:]]
                        parser.parse_args(argv)
                        # Prove required options come from the parser, rather than
                        # an independent list that could drift with the workflow.
                        for action in parser._actions:
                            if not action.required:
                                continue
                            option = next(opt for opt in action.option_strings if opt in argv)
                            incomplete = argv.copy()
                            index = incomplete.index(option)
                            del incomplete[index:index + 2]
                            with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                                parser.parse_args(incomplete)
        self.assertEqual(scripts, {'plan', 'availability', 'evidence', 'reproduction', 'library', 'report'})

    def test_report_diagnostic_is_uploaded_even_after_failure(self):
        workflow = yaml.safe_load((ROOT / '.github/workflows/drift.yml').read_text())
        steps = workflow['jobs']['report']['steps']
        upload = next(step for step in steps if step.get('with', {}).get('name') == 'drift-report')
        self.assertIn('always()', upload['if'])
        self.assertEqual(upload['with']['path'], 'out/drift/report.json')

    def test_every_shipped_profile_has_all_three_claims(self):
        shipped = {path.stem for path in (ROOT / 'data/judges').glob('*.toml')}
        selected = profiles()
        self.assertEqual(set(selected), shipped)
        for claim in (availability, reproduction, evidence, library):
            with self.subTest(claim=claim.__name__):
                self.assertEqual({name for name, source in claim.expected(selected)}, shipped)

    def test_claim_selection_rejects_shell_and_unknown_inputs(self):
        self.assertEqual(claims('availability,reproduction'), ['availability', 'reproduction'])
        for bad in ('', 'availability,availability', 'availability,', '$(echo bad)', 'other'):
            with self.assertRaises(ValueError):
                claims(bad)

    def test_schedule_and_dispatch_plan_outputs(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            output = Path(directory) / 'output'
            for event, cron, selected, expected, selection in [
                ('schedule', '17 6 * * 1', '', 'evidence,availability,library', ''),
                ('schedule', '23 6 1 * *', '', 'reproduction', 'all'),
                ('workflow_dispatch', '', 'availability', 'availability', 'timus-gcc13-cpp23')]:
                env = dict(os.environ, EVENT_NAME=event, SCHEDULE=cron, CLAIMS=selected,
                           PROFILES=selection, GITHUB_OUTPUT=str(output))
                output.write_text('')
                subprocess.run([sys.executable, str(ROOT / 'ci/drift/plan.py')], env=env, check=True, capture_output=True)
                rows = dict(line.split('=', 1) for line in output.read_text().splitlines())
                self.assertEqual(rows['claims'], expected)
                self.assertEqual(rows['profiles'].split(','), profiles(selection or 'all'))
                self.assertEqual(len(rows), 6)

    def test_existing_profile_plan_writes_real_output_lines(self):
        # Execute only the local Python planner embedded in the workflow.
        # No workflow, downloads or builds are run.
        text = (ROOT / '.github/workflows/profiles.yml').read_text()
        code = text.split("python3 - <<'PY'\n", 1)[1].split('\n          PY', 1)[0]
        code = '\n'.join(line[10:] for line in code.splitlines())
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            output = Path(directory) / 'output'
            for selection in ('uoj-gcc10-cpp20', 'baekjoon-gcc14-gnupp23', 'cses-gcc13-cpp23', 'timus-gcc13-cpp23', 'spoj-gcc16-gnupp23', 'all'):
                with self.subTest(selection=selection):
                    output.write_text('')
                    env = dict(os.environ, PROFILES=selection, GITHUB_OUTPUT=str(output))
                    subprocess.run([sys.executable, '-c', code], cwd=ROOT, env=env, check=True, capture_output=True)
                    rows = dict(line.split('=', 1) for line in output.read_text().splitlines())
                    self.assertEqual(set(rows), {'runner_matrix', 'container_matrix', 'focal_matrix', 'has_runner', 'has_container', 'has_focal'})
                    matrices = []
                    focal = json.loads(rows['focal_matrix'])['include']
                    self.assertEqual(len(focal), int(selection in ('uoj-gcc10-cpp20', 'all')))
                    if focal:
                        self.assertEqual(focal[0]['profile'], 'uoj-gcc10-cpp20')
                        self.assertTrue(focal[0]['host_tools'])
                        self.assertEqual(focal[0]['cxx'], 'g++-10')
                        self.assertEqual(focal[0]['version'], '10.3.0')
                        self.assertEqual(focal[0]['build'], '')
                        self.assertTrue(focal[0]['container'].startswith('ubuntu:20.04@sha256:'))
                    for kind in ('runner', 'container', 'focal'):
                        matrix = json.loads(rows[kind + '_matrix'])['include']
                        self.assertEqual(json.loads(rows['has_' + kind]), bool(matrix))
                        matrices.extend(matrix)
                    self.assertEqual({row['profile'] for row in matrices}, set(profiles(selection)))
                    if selection in ('timus-gcc13-cpp23', 'all'):
                        timus = next(row for row in matrices if row['profile'] == 'timus-gcc13-cpp23')
                        self.assertEqual(timus['acquisition'], 'winlibs')
                        self.assertEqual(timus['runner'], 'windows-2025')
                    if selection in ('baekjoon-gcc14-gnupp23', 'all'):
                        boj = next(row for row in matrices if row['profile'] == 'baekjoon-gcc14-gnupp23')
                        self.assertEqual(boj['acquisition'], 'image')
                        self.assertEqual(boj['cxx'], 'g++')
                        self.assertFalse(boj['native'])
                        self.assertEqual(boj['container'], 'docker.io/library/gcc@sha256:b99b86a28812b1e6453a231a947dc43d76fe192788a12f344a9b568bf9f5d24c')
                    if selection in ('spoj-gcc16-gnupp23', 'all'):
                        spoj = next(row for row in matrices if row['profile'] == 'spoj-gcc16-gnupp23')
                        self.assertEqual(spoj['acquisition'], 'ubuntu')
                        self.assertEqual(spoj['cxx'], 'g++-16')
                        self.assertTrue(spoj['container'].startswith('ubuntu:26.10@sha256:'))


class FocalWorkflowTests(unittest.TestCase):
    def test_workflow_boundaries_and_no_library_baseline_expansion(self):
        workflows = {n: yaml.safe_load((ROOT / f'.github/workflows/{n}.yml').read_text())
                     for n in ('profiles', 'extensions', 'matrix', 'profile-host-tools')}
        profiles = workflows['profiles']['jobs']
        self.assertEqual(profiles['focal-host-tools']['if'], "needs.plan.outputs.has_focal == 'true'")
        self.assertEqual(profiles['snapshot-focal']['needs'], ['plan', 'focal-host-tools'])
        self.assertEqual(profiles['snapshot']['needs'], 'plan')
        self.assertEqual(profiles['snapshot-container']['needs'], 'plan')
        rows = workflows['extensions']['jobs']['scan']['strategy']['matrix']['include']
        focal, = [r for r in rows if r.get('acquisition') == 'focal']
        self.assertEqual(focal, dict(label='uoj-gcc10', runner='ubuntu-24.04', acquisition='focal', library=False))
        self.assertEqual([r['label'] for r in rows if r.get('library', True)],
                         ['gcc-14', 'gcc-15', 'gcc-16', 'alma-8', 'mingw'])
        for workflow in workflows.values():
            for job in workflow['jobs'].values():
                for step in job.get('steps', []):
                    if 'uses' in step:
                        if step['uses'].startswith('./'):
                            # In-repo composite action: its own external uses must be pinned.
                            local = yaml.safe_load((ROOT / step['uses'] / 'action.yml').read_text())
                            inner = [s['uses'] for s in local['runs']['steps'] if 'uses' in s]
                            self.assertTrue(inner)
                            for u in inner:
                                self.assertRegex(u, r'@[0-9a-f]{40}$')
                            continue
                        self.assertRegex(step['uses'], r'@[0-9a-f]{40}$')
        runner = (ROOT / 'ci/profiles/in-focal.sh').read_text()
        self.assertIn('--compiler /usr/bin/g++-10', runner)
        self.assertIn('--no-library', runner)
        self.assertNotIn('--reproduced-build', runner)
        self.assertNotIn('cmake -S', runner)
        self.assertIn('LD_LIBRARY_PATH', runner)
        builder = (ROOT / 'ci/profiles/build-host-tools.sh').read_text()
        self.assertIn('-static-libstdc++ -static-libgcc', builder)
        self.assertIn('binary-audit.py', builder)
        lock = json.loads((ROOT / 'ci/profiles/host-tools.json').read_text())
        self.assertRegex(lock['image'], r'@sha256:[0-9a-f]{64}$')
        self.assertRegex(lock['python_sha256'], r'^[0-9a-f]{64}$')
