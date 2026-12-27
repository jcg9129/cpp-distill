#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
mode=${1:-all}
group=${2:-}
case "$mode" in
  all|build) ;;
  test) [[ $# == 2 ]] || exit 2 ;;
  *) echo "Usage: $0 [all|build|test GROUP]" >&2; exit 2 ;;
esac
# Same compiler/glibc baseline as the SDK and distribution spike. Avoid relying
# on the Ubuntu runner's libstdc++ ABI for these static SDK archives.
trap 'rm -rf build-resolver spike-work' EXIT
phase_started=$SECONDS
report_phase() {
  echo "resolver phase $1: $((SECONDS - phase_started)) seconds"
  phase_started=$SECONDS
}
if [[ $mode == test ]]; then
  # Every consumer uses the same /work paths and exact manylinux image as the
  # producer. Tar preserves executable permissions (artifact ZIPs do not).
  tar -xzf resolver-build.tar.gz
  python3 ci/llvm/resolver-groups.py check "$group"
else
  python3 ci/llvm/acquire.py --source release --version 23.1.5 --rev 1 --platform linux-x86_64
  report_phase sdk
  cmake -S . -B build-resolver -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
    -DDISTILL_LLVM_DIR="$PWD/spike-work/sdk/lib/cmake/llvm"
  cmake --build build-resolver -j2
  report_phase build
  if [[ ${DISTILL_COMPILER_CACHE:-} == true ]]; then
    /work/.ci-cache/bin/sccache --show-stats || true
  fi
  if [[ $mode == build ]]; then
    python3 ci/llvm/resolver-groups.py write
    tar -czf resolver-build.tar.gz build-resolver
    report_phase artifact
    exit 0
  fi
fi
# Includes the thin CLI, shared pipeline cases through its real binary, and
# CLI help/option/runtime checks, all 81 caide assertion cases (one CTest per
# case), and both pruning extraction model/case suites.
# All subprocess/test deadlines remain bounded.
status=0
if [[ $mode == all || $group != measurements ]]; then
  selection=()
  if [[ $mode == test ]]; then
    selection=(--tests-from-file "$PWD/build-resolver/selected-tests.txt" --no-tests=error)
  fi
  if ctest --test-dir build-resolver --output-on-failure --timeout 120 -j1 "${selection[@]}"; then
    :
  else
    status=$?
    # Preserve the original failure even if the diagnostic rerun passes.
    ctest --test-dir build-resolver -R 'caide_|prune_extract|pipeline|checker|cli_options' --output-on-failure -V --timeout 120 -j1 || true
  fi
  report_phase ctest
fi
# Each solution gets its own 120-second runner deadline. Keep the observations
# outside build-resolver so the EXIT cleanup leaves workflow artifacts intact.
if [[ $mode == all || $group == measurements ]]; then
  python3 ci/measure.py --runner build-resolver/tests/runner/distill_measure \
    --worker build-resolver/distill_prune_worker \
    --root tests/cases/prune --root tests/cases/pipeline --output measurements/adversarial || status=1
  report_phase measure-adversarial
  python3 ci/measure.py --runner build-resolver/tests/runner/distill_measure \
    --worker build-resolver/distill_prune_worker \
    --root tests/corpus/caide --output measurements/caide || status=1
  report_phase measure-caide
fi
exit "$status"
