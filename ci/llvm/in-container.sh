#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Linux spike/audit builds use Docker so subsequent smoke steps run on Ubuntu.
set -euo pipefail
image=$1
shift
# The cache setup resolves the floating tag before restoring compiler objects.
image=${DISTILL_BUILD_IMAGE:-$image}
docker run --rm -v "$PWD:/work" -w /work \
  -e LC_ALL=C -e SDK_SOURCE -e LLVM_VERSION -e SDK_REV -e SDK_PLATFORM -e GITHUB_REPOSITORY \
  -e DISTILL_COMPILER_CACHE -e DISTILL_SDK_CACHE \
  -e GITHUB_STEP_SUMMARY -e GITHUB_TOKEN -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
  "$image" bash -c '
    set -euo pipefail
    source ci/llvm/environment.sh
    # Root-owned Docker cache entries must remain readable by actions/cache.
    cache_finish() {
      if [[ ${DISTILL_COMPILER_CACHE:-} == true ]]; then
        /work/.ci-cache/bin/sccache --show-stats || true
      fi
      if [[ -d .ci-cache ]]; then
        chown -R "$HOST_UID:$HOST_GID" .ci-cache || echo "::warning::Could not set cache ownership"
      fi
    }
    trap cache_finish EXIT
    if [[ ${DISTILL_COMPILER_CACHE:-} == true ]]; then
      if /work/.ci-cache/bin/sccache --version; then
        export CMAKE_C_COMPILER_LAUNCHER=/work/.ci-cache/bin/sccache
        export CMAKE_CXX_COMPILER_LAUNCHER=/work/.ci-cache/bin/sccache
        export SCCACHE_DIR=/work/.ci-cache/compiler SCCACHE_CACHE_SIZE=500M
        export SCCACHE_IGNORE_SERVER_IO_ERROR=1
        export SCCACHE_GHA_ENABLED=false
      else
        echo "::warning::Compiler cache unavailable in manylinux; using a clean compiler"
      fi
    fi
    python3 -m pip install --disable-pip-version-check cmake==3.31.6 ninja==1.13.0
    "$@"
  ' bash "$@"
