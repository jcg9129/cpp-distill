#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Host and container share the exact workspace path, including Release paths.
set -eu
if [ "${1:-}" != inside ]; then
  python3 ci/atl-sweep/profile.py host-python
  python3 ci/profiles/audit-host-python.py out/atl-sweep/host-tools/python out/atl-sweep/host-tools/python-audit.json
  summary="$PWD/out/atl-sweep/step-summary.md"
  : > "$summary"
  status=0
  docker run --rm --user 0 --platform linux/amd64 -v "$PWD:$PWD" -w "$PWD" \
    -e ACQUISITION -e COMPILER_PROVENANCE -e SWEEP_COMPILER -e PROFILE -e JUDGE \
    -e DISTILL -e SWEEP_EXAMPLES \
    -e SWEEP_HOST_UID="$(id -u)" -e SWEEP_HOST_GID="$(id -g)" \
    -e GITHUB_STEP_SUMMARY="$summary" \
    "$SWEEP_CONTAINER" sh ci/atl-sweep/container.sh inside || status=$?
  if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    cat "$summary" >> "$GITHUB_STEP_SUMMARY" || {
      append_status=$?
      [ "$status" -ne 0 ] || status=$append_status
    }
  fi
  exit "$status"
fi

# Restore ownership even when compiler acquisition or the sweep fails. Python
# also creates caches under ci/, so cover the whole bind-mounted workspace.
cleanup() {
  status=$?
  trap - 0
  chown -R "${SWEEP_HOST_UID:?}:${SWEEP_HOST_GID:?}" "$PWD" || {
    chown_status=$?
    [ "$status" -ne 0 ] || status=$chown_status
  }
  exit "$status"
}
trap cleanup 0
unset CPATH CPLUS_INCLUDE_PATH C_INCLUDE_PATH GCC_EXEC_PREFIX COMPILER_PATH LIBRARY_PATH LD_LIBRARY_PATH PYTHONPATH PYTHONHOME CC CXX
export PATH="$PWD/out/atl-sweep/host-tools/python/bin:$PATH"
export DEBIAN_FRONTEND=noninteractive
if [ "$ACQUISITION" = image ]; then
  # Resolve before installing tooling, as snapshot-container does. Protect the
  # compiler, headers and runtime against any transitive tooling upgrade.
  SWEEP_COMPILER=$(command -v "$SWEEP_COMPILER")
  export SWEEP_COMPILER
  python3 ci/atl-sweep/profile.py link "$PROFILE" "$SWEEP_COMPILER"
  apt-get update -qq
  dpkg-query -W -f='${binary:Package} ${db:Status-Status}\n' |
    awk '$2 == "installed" {print $1}' | xargs -r apt-mark hold > /dev/null
  apt-get install -y --no-upgrade --no-install-recommends bash coreutils findutils grep sed diffutils ca-certificates
else
  # As in in-focal.sh, supply modern Python separately, then acquire GCC and
  # its exact closure from the snapshot. No distro Python or modern GCC in focal.
  apt-get -o Acquire::Retries=2 -o Acquire::http::Timeout=30 update -qq
  apt-get -o Acquire::Retries=2 -o Acquire::http::Timeout=30 install -y --no-install-recommends ca-certificates
  bash ci/profiles/install-ubuntu.sh "$COMPILER_PROVENANCE"
fi
# Release Linux binaries are audited at glibc <= 2.28 with static C++ runtime;
# focal's glibc 2.31 and the newer image bases can run them directly. Prove it.
"$DISTILL" --version
python3 ci/atl-sweep/profile.py link "$PROFILE" "$SWEEP_COMPILER"
export PATH="$PWD/out/atl-sweep/check-bin:$PATH"
LIBRARY_PATH=$(python3 ci/atl-sweep/profile.py stub-libs "$PROFILE" "$SWEEP_COMPILER")
export LIBRARY_PATH
bash ci/atl-sweep/sweep.sh out/atl-sweep/atl "$DISTILL" out/atl-sweep/results "$JUDGE"
