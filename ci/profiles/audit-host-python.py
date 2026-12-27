# SPDX-License-Identifier: GPL-3.0-or-later
"""Bound the portable Python ELF dependencies before copying it into focal."""
import argparse
import json
from pathlib import Path
import re
import subprocess


def audit(root):
    root = root.resolve()
    files = [p for p in root.rglob('*') if p.is_file() and not p.is_symlink()]
    provided = {p.name for p in root.rglob('*') if p.is_file()}
    system = {'libc.so.6', 'libm.so.6', 'libpthread.so.0', 'libdl.so.2',
              'librt.so.1', 'libutil.so.1', 'libresolv.so.2', 'libcrypt.so.1', 'ld-linux-x86-64.so.2'}
    rows = []
    for path in files:
        with path.open('rb') as stream:
            if stream.read(4) != b'\x7fELF':
                continue
        dynamic = subprocess.run(['readelf', '-d', path], check=True, capture_output=True,
                                 text=True, timeout=30).stdout
        symbols = subprocess.run(['objdump', '-T', path], check=True, capture_output=True,
                                 text=True, timeout=30).stdout
        needed = re.findall(r'\(NEEDED\).*?\[(.*?)\]', dynamic)
        versions = [tuple(map(int, v.split('.'))) for v in re.findall(r'GLIBC_(\d+(?:\.\d+)+)', symbols)]
        highest = max(versions, default=())
        def bundled(name):
            if '/' not in name:
                return name in provided
            if not name.startswith('$ORIGIN/'):
                return False
            target = (path.parent / name.removeprefix('$ORIGIN/')).resolve()
            return target.is_relative_to(root) and target.is_file()
        if any(n not in system and not bundled(n) for n in needed) or any(
                n.split('/')[-1].startswith(('libstdc++', 'libgcc_s')) for n in needed):
            raise ValueError(f'nonportable Python dependencies: {path}: {needed}')
        if highest > (2, 28):
            raise ValueError(f'Python requires glibc newer than 2.28: {path}: {highest}')
        rows.append(dict(file=str(path.relative_to(root)), needed=needed, highest_glibc=highest))
    if not rows:
        raise ValueError('no Python ELF files audited')
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(audit(args.root), indent=2) + '\n')
