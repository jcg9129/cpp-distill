# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared Ubuntu snapshot acquisition plan, also used by install-ubuntu.sh."""
import argparse
import json
from pathlib import Path
import re

LOCK = Path(__file__).with_name('ubuntu-snapshots.txt')
FOCAL_PACKAGES = Path(__file__).with_name('focal-packages.json')


def components(codename):
    # Stonking's GCC 16 frontends/development packages live in universe;
    # gcc-16-base is in main. Focal also splits GCC 10 across both components.
    return ('main', 'universe') if codename in ('focal', 'stonking') else ('main',)


def snapshot(release, lock=LOCK):
    rows = [line.split() for line in lock.read_text().splitlines()
            if line.strip() and not line.startswith('#')]
    if any(len(row) != 3 or not re.fullmatch(r'[0-9]{8}T[0-9]{6}Z', row[2]) for row in rows):
        raise ValueError('invalid Ubuntu snapshot lock')
    matches = [row for row in rows if row[0] == release]
    if len(matches) != 1:
        raise ValueError('Ubuntu release needs exactly one recorded snapshot')
    _, codename, timestamp = matches[0]
    return codename, timestamp


def packages(major, release=None):
    if release == '20.04':
        if str(major) != '10':
            raise ValueError('only GCC 10 is audited for focal acquisition')
        return [f'{p}-{major}' for p in ('g++', 'gcc', 'cpp')] + [
            f'gcc-{major}-base', f'libstdc++-{major}-dev', f'libgcc-{major}-dev',
            'libgcc-s1', 'libstdc++6', 'libgomp1', 'libitm1', 'libatomic1',
            'libasan6', 'liblsan0', 'libtsan0', 'libubsan1', 'libquadmath0', 'libcc1-0']
    return [p.format(m=major) for p in (
        'g++-{m}', 'gcc-{m}', 'cpp-{m}', 'gcc-{m}-base',
        'g++-{m}-x86-64-linux-gnu', 'gcc-{m}-x86-64-linux-gnu',
        'cpp-{m}-x86-64-linux-gnu', 'libstdc++-{m}-dev', 'libgcc-{m}-dev')]


def package_versions(major, release, revision):
    family = packages(major, release)
    if release != '20.04':
        return dict.fromkeys(family, revision)
    # Focal's newer image needs explicit runtime downgrades: APT never selects
    # them merely because --allow-downgrades is present. libc6-dev also needs
    # the snapshot's exact libc6/libc-dev-bin, not the image's later patch.
    lock = json.loads(FOCAL_PACKAGES.read_text())
    versions = {name: record['Version'] for name, record in lock['packages'].items()}
    if lock['snapshot'] != snapshot(release)[1] or any(versions.get(p) != revision for p in family):
        raise ValueError('focal package closure is audited only for the locked snapshot/revision')
    return versions


def parse(provenance):
    match = re.fullmatch(r'package=ubuntu-([0-9]{2}\.[0-9]{2}):g\+\+-([1-9][0-9]*)=((?:[0-9]+:)?[0-9][A-Za-z0-9.+~]*-[A-Za-z0-9.+~]+)', provenance)
    if not match:
        raise ValueError('unsupported Ubuntu compiler provenance')
    return match.groups()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('release')
    plan = parser.add_mutually_exclusive_group()
    plan.add_argument('--packages', metavar='MAJOR')
    plan.add_argument('--package-versions', nargs=2, metavar=('MAJOR', 'REVISION'))
    args = parser.parse_args()
    codename, timestamp = snapshot(args.release)
    if args.packages:
        print(*packages(args.packages, args.release), sep='\n')
    elif args.package_versions:
        major, revision = args.package_versions
        print(*(f'{p}={v}' for p, v in package_versions(major, args.release, revision).items()), sep='\n')
    else:
        print(codename, timestamp)
