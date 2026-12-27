#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
mode=${1:?}
profile=${2:-}
# Host tools have no GCC development headers or shared C++ runtime. Do not
# propagate toolset/include/library injection into the compiler subprocesses.
unset CPATH CPLUS_INCLUDE_PATH C_INCLUDE_PATH GCC_EXEC_PREFIX COMPILER_PATH LIBRARY_PATH LD_LIBRARY_PATH PYTHONPATH PYTHONHOME CC CXX
export PATH=/opt/distill-host-tools/python/bin:/usr/bin:/bin
export DEBIAN_FRONTEND=noninteractive
# Only TLS certificates come from the image's bootstrap sources; Python/CMake
# and modern compilers are never installed into focal via live APT.
apt-get -o Acquire::Retries=2 -o Acquire::http::Timeout=30 update -qq
apt-get -o Acquire::Retries=2 -o Acquire::http::Timeout=30 install -y --no-install-recommends ca-certificates
python3 -c 'import sys, ssl, lzma, ctypes, crypt, sqlite3, tomllib; assert sys.version_info >= (3, 11)'
/opt/distill-host-tools/distill --help
bash ci/profiles/install-ubuntu.sh 'package=ubuntu-20.04:g++-10=10.3.0-1ubuntu1~20.04'
mkdir -p out/focal
python3 ci/profiles/focal-evidence.py out/focal/acquisition.json
python3 ci/profiles/test_probe_cli.py /opt/distill-host-tools/distill tests/unit/fixtures/profile
case "$mode" in
  smoke) ;;
  matrix)
    mkdir -p results
    cp out/focal/acquisition.json results/uoj-acquisition.json
    python3 ci/matrix/focal-oracles.py
    python3 ci/matrix/smoke.py --platform linux-x86_64 --label uoj-gcc10 \
      --compiler /usr/bin/g++-10 --std c++20 --uoj
    ;;
  scan)
    python3 ci/extensions/scan.py --platform linux --compiler /usr/bin/g++-10 \
      --output-dir out/extensions --headers-version 'ubuntu-20.04:g++-10=10.3.0-1ubuntu1~20.04; snapshot=20230302T000000Z' \
      --label uoj-gcc10 --no-library
    ;;
  profile)
    # The matrix validates provenance/version; never assert a reproduced build.
    python3 ci/profiles/snapshot.py "data/judges/$profile.toml" --compiler /usr/bin/g++-10
    python3 ci/profiles/probe.py "data/judges/$profile.toml" --compiler /usr/bin/g++-10 --distill /opt/distill-host-tools/distill
    printf 'regenerated\n' > "data/judges/$profile-regenerated.marker"
    ;;
  *) echo 'Unknown focal operation' >&2; exit 1 ;;
esac
