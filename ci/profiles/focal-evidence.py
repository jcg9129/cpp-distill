# SPDX-License-Identifier: GPL-3.0-or-later
"""Acquisition smoke and actual installed environment, without a judge profile."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import ubuntu

COMPILER = '/usr/bin/g++-10'


def run(argv, **kwargs):
    return subprocess.run(argv, check=True, text=True, capture_output=True, timeout=60, **kwargs)


def evidence(output):
    version = run([COMPILER, '-dumpfullversion']).stdout.strip()
    triple = run([COMPILER, '-dumpmachine']).stdout.strip()
    if version != '10.3.0' or triple != 'x86_64-linux-gnu':
        raise ValueError(f'wrong focal compiler: {version}; {triple}')
    source = '#include <cstddef>\n#include <features.h>\n'
    macros = run([COMPILER, '-std=c++20', '-O2', '-dM', '-E', '-x', 'c++', '-'], input=source).stdout
    definitions = dict(line.removeprefix('#define ').split(' ', 1) for line in macros.splitlines()
                       if line.startswith('#define ') and ' ' in line.removeprefix('#define '))
    if definitions.get('__cplusplus') != '201709L' or definitions.get('__STRICT_ANSI__') != '1':
        raise ValueError('wrong focal C++20 dialect identity')
    packages = run(['dpkg-query', '-W', '-f=${binary:Package}=${Version}\n']).stdout.splitlines()
    installed = {name.removesuffix(':amd64'): value for name, value in (p.split('=', 1) for p in packages)}
    locked = ubuntu.package_versions('10', '20.04', '10.3.0-1ubuntu1~20.04')
    for name, expected in locked.items():
        if installed.get(name) != expected:
            raise ValueError(f'wrong focal package: {name}={installed.get(name)}; expected {expected}')
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        executable = Path(temp) / 'smoke'
        run([COMPILER, '-std=c++20', '-O2', '-x', 'c++', '-', '-o', str(executable)],
            input='#include <vector>\nint main(){return std::vector<int>{0}[0];}\n')
        run([str(executable)])
    search = run([COMPILER, '-std=c++20', '-E', '-v', '-x', 'c++', '-'], input='').stderr
    if '/opt/distill-host-tools' in search:
        raise ValueError('host tools contaminated the compiler search environment')
    data = dict(version=version, triple=triple,
                glibc_runtime=run(['getconf', 'GNU_LIBC_VERSION']).stdout.strip(),
                predefines_argv=[COMPILER, '-std=c++20', '-O2'], banner=run([COMPILER, '--version']).stdout,
                configuration=run([COMPILER, '-v']).stderr,
                search=search,
                macros={name: definitions.get(name) for name in (
                    '__cplusplus', '__STRICT_ANSI__', '__GLIBCXX__', '_GLIBCXX_RELEASE',
                    '__GLIBC__', '__GLIBC_MINOR__', '__PIE__', '_FORTIFY_SOURCE')},
                snapshot=ubuntu.snapshot('20.04')[1], locked_packages=locked,
                # Retain the entire image/bootstrap set as well as the verified
                # compiler closure; neither asserts a judge runtime match.
                packages=packages)
    output.write_text(json.dumps(data, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    evidence(args.output)
