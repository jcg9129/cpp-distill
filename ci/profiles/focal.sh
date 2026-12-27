#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Shared acquisition for profile capture, A1/A2, and portability smoke.
# Call on an amd64 Docker host after downloading profile-host-tools.tar.gz.
set -euo pipefail
mode=${1:?Pass smoke, scan, profile, or matrix}
case "$mode" in smoke|scan|profile|matrix) ;; *) echo 'Unknown focal operation' >&2; exit 1 ;; esac
profile=${2:-}
if [[ $mode == profile && ! $profile =~ ^[a-z0-9]+(-[a-z0-9]+)*$ ]]; then
  echo 'Invalid profile name' >&2; exit 1
fi
mkdir -p out/focal-host-tools
tar -xzf out/profile-host-tools.tar.gz -C out/focal-host-tools
image=$(python3 ci/profiles/matrix.py --focal-image)
docker run --rm --platform linux/amd64 -v "$PWD:/work" -w /work \
  -v "$PWD/out/focal-host-tools:/opt/distill-host-tools:ro" "$image" \
  bash ci/profiles/in-focal.sh "$mode" "$profile"
