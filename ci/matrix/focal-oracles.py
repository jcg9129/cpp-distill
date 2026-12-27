# SPDX-License-Identifier: GPL-3.0-or-later
"""Exact GCC10 tested-compiler leg; modern host binaries stay separate."""
import json
import os
from pathlib import Path
import re
import subprocess


def counts(text, pattern):
    found = re.search(pattern, text)
    if not found or int(found[1]) == 0:
        raise ValueError('oracle did not perform required comparisons: ' + pattern)
    return int(found[1])


def run(output=Path('results/uoj-oracles')):
    compiler = '/usr/bin/g++-10'
    version = subprocess.check_output([compiler, '-dumpfullversion'], text=True, timeout=30).strip()
    triple = subprocess.check_output([compiler, '-dumpmachine'], text=True, timeout=30).strip()
    if version != '10.3.0' or triple != 'x86_64-linux-gnu':
        raise ValueError(f'wrong oracle compiler: {version} {triple}')
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, DISTILL_TEST_GXX=compiler, DISTILL_TEST_EVALUATOR='differential')
    commands = [('inline', ['isolated/oracles/distill_inline_cases'], {})]
    # These C++20 fixtures cover tokens/locations, ordered operations, macros,
    # and explicit fixture profiles. C++23/new-library fixtures stay in their
    # existing legs, rather than being silently reinterpreted as C++20.
    for fixture in ('local_', 'line_', 'guard', 'integer_', 'file_profile'):
        commands.append(('resolve-' + fixture, ['isolated/oracles/distill_resolve_cases', '--filter', fixture], {}))
    for fixture in ('no_profile', 'profile_macro_replace', 'pruned_typical_library', 'pruned_strip_keep'):
        commands.append(('pipeline-' + fixture, ['isolated/oracles/distill_pipeline_cases',
                         '--worker', 'isolated/distill_prune_worker'], {'DISTILL_PIPELINE_CASE_FILTER': fixture}))
    rows = []
    for name, argv, extra in commands:
        result = subprocess.run(argv, env={**env, **extra}, capture_output=True, text=True, timeout=300)
        text = result.stdout + result.stderr
        (output / (name + '.log')).write_text(json.dumps(argv) + '\n' + text)
        row = dict(check=name, compiler=compiler, version=version, triple=triple,
                   returncode=result.returncode, passed=False)
        rows.append(row)
        try:
            if result.returncode or 'GCC unavailable' in text or re.search(r'\bFAIL\b', text):
                raise ValueError(f'oracle failed or compiler unavailable: {name} '
                                 f'(exit {result.returncode}; log: {output / (name + ".log")})\n'
                                 + text[-16000:])
            row['attempts'] = counts(text, r'(\d+) passed, 0 failed')
            if name == 'inline' or name.startswith('resolve-'):
                row['tokens'] = counts(text, r'(\d+) (?:GCC )?token/location comparisons')
            if name == 'inline':
                row['runtime'] = counts(text, r'(\d+) runtime comparisons')
            row['passed'] = True
        finally:
            (output / 'oracles.json').write_text(json.dumps(rows, indent=2) + '\n')


if __name__ == '__main__':
    run()
