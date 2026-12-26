# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate dispatch selection and derive compiler versions from shipped profiles."""
import argparse
import json
from pathlib import Path
import re
import tomllib
from provenance import identity


# Official Docker Hub tag API, checked 2026-12-26 (multi-platform index):
# https://hub.docker.com/v2/repositories/library/ubuntu/tags/20.04
UBUNTU_20_04 = 'ubuntu:20.04@sha256:8feb4d8ca5354def3d8fce243717141ce31e2c428701f6682bd2fafe15388214'

# Official Docker Hub tag API, checked 2026-11-17 (multi-platform index):
# https://hub.docker.com/v2/repositories/library/ubuntu/tags/26.04
UBUNTU_26_04 = 'ubuntu:26.04@sha256:d66b366dac61b575bee2aef07e9c26e8070096fbe84a3d4d3eb0da069b5d76db'
# Official Docker Hub tag API, checked 2026-12-26 (multi-platform index):
# https://hub.docker.com/v2/repositories/library/ubuntu/tags/26.10
UBUNTU_26_10 = 'ubuntu:26.10@sha256:29ac5e68db830ab61b7d77c1ffdb78c73f0631de88a5d77bf4399868f64f38dd'


def matrix(selection='all'):
    root = Path(__file__).resolve().parents[2]
    profiles = {p.stem: tomllib.loads(p.read_text(encoding='utf-8-sig')) for p in sorted((root / 'data/judges').glob('*.toml'))}
    selected = list(profiles) if selection == 'all' else [s.strip() for s in selection.split(',')]
    if not selected or any(s not in profiles for s in selected):
        raise ValueError(f'unknown or empty profile selection: {selection}; available: {", ".join(profiles)}')
    rows = []
    for name in dict.fromkeys(selected):
        p = profiles[name]
        version = p['compiler']['version']
        windows = 'mingw' in p['triple']
        build = identity(p, 'build')
        snapshot_compiler = identity(p, 'snapshot_compiler')
        compiler = build if build != 'none' else snapshot_compiler
        if windows and compiler.startswith('winlibs='):
            acquisition = 'winlibs'
        elif windows and compiler.startswith('package=msys2:mingw-w64-x86_64-gcc='):
            acquisition = 'msys2'
        elif windows:
            raise ValueError(f'{name}: Windows snapshot requires an exact MSYS2 GCC package or WinLibs archive')
        elif compiler.startswith('image='):
            acquisition = 'image'
        elif compiler.startswith('homebrew='):
            acquisition = 'homebrew'
        elif re.match(r'package=ubuntu-(20\.04|24\.04|26\.04|26\.10):g\+\+-', compiler):
            acquisition = 'ubuntu'
        elif compiler == 'recipe=https://img.atcoder.jp/file/language-update/2025-10/017-23_gcc_14-2-0.toml':
            acquisition = 'atcoder'
        else:
            raise ValueError(f'{name}: unsupported compiler acquisition: {compiler}')
        rows.append(dict(profile=name, version=version, runner='windows-2025' if windows else 'ubuntu-24.04',
                         build='' if build == 'none' else build, compiler=compiler, acquisition=acquisition))
        if compiler.startswith('package=ubuntu-20.04:'):
            from ubuntu import parse, packages
            release, major, revision = parse(compiler)
            packages(major, release)
            if version != '10.3.0' or revision != '10.3.0-1ubuntu1~20.04':
                raise ValueError('focal acquisition requires the audited GCC 10.3.0 revision')
            rows[-1].update(container=UBUNTU_20_04, cxx='g++-10', host_tools=True)
        elif compiler.startswith('package=ubuntu-26.04:'):
            rows[-1]['container'] = UBUNTU_26_04
        elif compiler.startswith('package=ubuntu-26.10:'):
            rows[-1]['container'] = UBUNTU_26_10
            rows[-1]['cxx'] = 'g++-' + version.split('.')[0]
        elif acquisition == 'image':
            rows[-1]['container'] = compiler.removeprefix('image=')
            # Use the profile's preferred executable: docker-library GCC has
            # plain g++, whereas the Kattis image supplies g++-15.
            rows[-1]['cxx'] = p['check'][0]
            rows[-1]['native'] = any(f in ('-march=native', '-mtune=native', '-mcpu=native') for f in p['flags'])
    return {'include': rows}


def job_matrices(selection='all'):
    """Separate container rows so runner jobs never receive an empty container."""
    rows = matrix(selection)['include']
    result = {}
    for name in ('runner', 'container', 'focal'):
        selected = [row for row in rows if (
            'focal' if row.get('host_tools') else
            'container' if 'container' in row else 'runner') == name]
        result[name + '_matrix'] = {'include': selected}
        result['has_' + name] = bool(selected)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profiles', default='all')
    parser.add_argument('--focal-image', action='store_true')
    args = parser.parse_args()
    try:
        print(UBUNTU_20_04 if args.focal_image else json.dumps(matrix(args.profiles)))
    except ValueError as error:
        parser.error(str(error))
