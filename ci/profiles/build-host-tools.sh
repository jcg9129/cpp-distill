#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run only in the locked manylinux x86_64 image; never in the capture image.
set -euo pipefail
source ci/llvm/environment.sh
python3 -m pip install --disable-pip-version-check --require-hashes --only-binary=:all: -r ci/profiles/host-tools-requirements.txt
mkdir -p out/host-tools
python3 - <<'PY'
import hashlib
import json
from pathlib import Path
from urllib.request import urlopen
lock = json.loads(Path('ci/profiles/host-tools.json').read_text())
with urlopen(lock['python_url'], timeout=60) as response:
    data = response.read(100 * 1024 * 1024 + 1)
if hashlib.sha256(data).hexdigest() != lock['python_sha256']:
    raise SystemExit('portable Python digest mismatch')
Path('out/host-python.tar.gz').write_bytes(data)
PY
tar -xzf out/host-python.tar.gz -C out/host-tools
python3 ci/profiles/audit-host-python.py out/host-tools/python out/host-tools/python-audit.json
# Scoped to this LLVM-free build. Do not copy any host C++ headers or runtime
# into focal, or change the project's default link behavior.
cmake -S . -B out/host-tools-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DDISTILL_PROFILE_ONLY=ON -DBUILD_TESTING=OFF \
  -DCMAKE_CXX_COMPILER=g++ '-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc'
cmake --build out/host-tools-build --target distill --parallel 1
cp out/host-tools-build/distill out/host-tools/distill
python3 ci/llvm/binary-audit.py out/host-tools/distill --output out/host-tools/diagnostic-audit.json
python3 ci/profiles/test_probe_cli.py out/host-tools/distill tests/unit/fixtures/profile
cp ci/profiles/host-tools.json out/host-tools/inputs.json
{
  g++ --version
  g++ -dumpmachine
  cmake --version
  ninja --version
  out/host-tools/python/bin/python3 --version
} > out/host-tools/build-info.txt
# Keep executable modes and symlinks across upload/download-artifact.
tar -czf out/profile-host-tools.tar.gz -C out/host-tools .
