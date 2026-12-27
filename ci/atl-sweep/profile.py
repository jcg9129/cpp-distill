# SPDX-License-Identifier: GPL-3.0-or-later
"""Resolve sweep selections using the snapshot acquisition matrix, without fallback."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tomllib
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'ci/profiles'))
from matrix import matrix  # noqa: E402


def resolve(selector):
    for path in sorted((ROOT / 'data/judges').glob('*.toml')):
        profile = tomllib.loads(path.read_text(encoding='utf-8-sig'))
        aliases = profile.get('alias', [])
        if isinstance(aliases, str):
            aliases = [aliases]
        if selector in [path.stem, *aliases]:
            return path, profile
    raise ValueError(f'unknown judge profile: {selector}')


def plan(selector):
    path, profile = resolve(selector)
    row = matrix(path.stem)['include'][0]
    acquisition = row['acquisition']
    row['platform'] = 'windows-x86_64' if row['runner'].startswith('windows-') else 'linux-x86_64'
    row['cxx'] = {
        'atcoder': str(ROOT / 'out/atcoder-gcc/bin/g++'),
        'homebrew': '/home/linuxbrew/.linuxbrew/bin/g++-16',
        'msys2': 'C:/msys64/mingw64/bin/g++.exe',
        'winlibs': 'out/timus-winlibs/mingw64/bin/g++.exe',
        'ubuntu': '/usr/bin/g++-' + profile['compiler']['version'].split('.')[0],
        'image': row.get('cxx'),
    }[acquisition]
    return row


def verify(compiler, profile):
    actual = subprocess.check_output([str(compiler), '-dumpfullversion'], text=True, timeout=30).strip()
    expected = profile['compiler']['version']
    print(f'atl-sweep: {compiler} -dumpfullversion = {actual} (profile requires {expected})', file=sys.stderr)
    if actual != expected:
        raise ValueError(f'wrong check compiler version: {actual}; expected {expected}; refusing sweep')


def link_compiler(selector, compiler):
    _, profile = resolve(selector)
    found = shutil.which(compiler)
    if not found:
        raise ValueError(f'acquired compiler unavailable: {compiler}; refusing sweep')
    compiler = Path(found).resolve()
    verify(compiler, profile)
    names = set(profile['check']) | {'g++'}
    if os.name == 'nt':
        # A shell wrapper cannot be launched by native distill. Keep PE aliases
        # beside the original driver so GCC's relative tool/header lookup works.
        for name in names:
            alias = compiler.with_name(name + '.exe')
            if alias != compiler and not (alias.exists() and alias.samefile(compiler)):
                shutil.copy2(compiler, alias)
    else:
        directory = ROOT / 'out/atl-sweep/check-bin'
        directory.mkdir(parents=True, exist_ok=True)
        for name in names:
            alias = directory / name
            alias.unlink(missing_ok=True)
            alias.symlink_to(compiler)


def configuration(selector):
    path, profile = resolve(selector)
    # Match distill's ordered check lookup. Fail even if a later executable has
    # the right version: the earlier executable is the one distill would use.
    for name in profile['check']:
        compiler = shutil.which(name)
        if compiler:
            verify(compiler, profile)
            # Distill applies profile link options itself. The independent run
            # check, like profiles/probe.py, does not require judge-only libraries.
            return [Path(compiler).absolute().as_posix(), path.as_posix(),
                    '-std=' + profile['std'], *profile['flags']]
    raise ValueError('no profile check compiler available; refusing sweep')


def stub_libraries(selector, compiler):
    _, profile = resolve(selector)
    directory = ROOT / 'out/atl-sweep/stub-libs'
    # Do not let a previous sweep's stubs hide newly installed real libraries.
    if directory.exists():
        shutil.rmtree(directory)
    directory.mkdir(parents=True)
    for option in dict.fromkeys(profile.get('link', [])):
        if not option.startswith('-l'):
            continue
        name = option[2:]
        filenames = [f'lib{name}.a', f'lib{name}.so']
        if any(subprocess.check_output([compiler, '-print-file-name=' + filename],
                                       text=True, timeout=30).strip() != filename
               for filename in filenames):
            continue
        # atl-cpp examples reference no symbol from these judge-only libraries,
        # so an empty archive satisfies -l without changing the program. Any
        # reference to a library symbol would still fail to link.
        subprocess.run(['ar', 'rcs', str(directory / filenames[0])], check=True, timeout=30)
        print(f'atl-sweep: stubbed {option} ({filenames[0]})', file=sys.stderr)
    return directory.as_posix()


def host_python():
    # Reuse focal's locked portable host Python, without building the diagnostic
    # distill: the sweep must consume the downloaded full Release binary.
    lock = json.loads((ROOT / 'ci/profiles/host-tools.json').read_text())
    destination = ROOT / 'out/atl-sweep/host-tools'
    destination.mkdir(parents=True, exist_ok=True)
    archive = destination / 'python.tar.gz'
    try:
        with urlopen(lock['python_url'], timeout=60) as response, archive.open('wb') as output:
            shutil.copyfileobj(response, output)
        if hashlib.sha256(archive.read_bytes()).hexdigest() != lock['python_sha256']:
            raise ValueError('portable host Python digest mismatch')
        with tarfile.open(archive) as stream:
            stream.extractall(destination, filter='data')
    finally:
        archive.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='operation', required=True)
    for operation in ('plan', 'configuration', 'link', 'stub-libs'):
        command = sub.add_parser(operation)
        command.add_argument('judge')
        if operation in ('link', 'stub-libs'):
            command.add_argument('compiler')
    sub.add_parser('host-python')
    args = parser.parse_args()
    try:
        if args.operation == 'plan':
            row = plan(args.judge)
            with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as output:
                output.write('row=' + json.dumps(row, separators=(',', ':')) + '\n')
                output.write('runner=' + row['runner'] + '\n')
        elif args.operation == 'link':
            link_compiler(args.judge, args.compiler)
        elif args.operation == 'configuration':
            print(*configuration(args.judge), sep='\n')
        elif args.operation == 'stub-libs':
            print(stub_libraries(args.judge, args.compiler))
        else:
            host_python()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f'atl-sweep: {error}\n')


if __name__ == '__main__':
    main()
