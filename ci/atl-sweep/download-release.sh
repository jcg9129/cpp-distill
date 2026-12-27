#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
platform=${SWEEP_PLATFORM:?}
case "$platform" in linux-x86_64|windows-x86_64) ;; *) echo 'Unsupported Release platform' >&2; exit 1 ;; esac
artifact="release-platform-$platform"
release_run=${RELEASE_RUN_INPUT:-}
if [[ -z $release_run ]]; then
  # Another platform may have been cancelled; require this platform's artifact.
  run_ids=$(gh api --paginate \
    "repos/$GITHUB_REPOSITORY/actions/workflows/release.yml/runs?branch=main&per_page=100" \
    --jq '.workflow_runs[].id')
  while IFS= read -r candidate; do
    [[ -n $candidate ]] || continue
    artifact_ids=$(gh api --paginate \
      "repos/$GITHUB_REPOSITORY/actions/runs/$candidate/artifacts?per_page=100" \
      --jq ".artifacts[] | select(.name == \"$artifact\" and .expired == false) | .id")
    if [[ -n $artifact_ids ]]; then
      release_run=$candidate
      break
    fi
  done <<< "$run_ids"
fi
if [[ ! $release_run =~ ^[1-9][0-9]*$ ]]; then
  echo "No eligible $platform Release run found, or release_run is not a positive run id." >&2
  exit 1
fi
echo "Using Release run $release_run ($artifact)"
mkdir -p out/atl-sweep/release out/atl-sweep/unpacked
gh run download "$release_run" --repo "$GITHUB_REPOSITORY" \
  --name "$artifact" --dir out/atl-sweep/release
suffix=tar.gz
binary=distill
if [[ $platform == windows-x86_64 ]]; then suffix=zip; binary=distill.exe; fi
mapfile -d '' -t archives < <(find out/atl-sweep/release -type f -name "distill-*-$platform.$suffix" -print0)
[[ ${#archives[@]} -eq 1 ]] || { echo "Expected exactly one $platform archive." >&2; exit 1; }
if [[ $suffix == zip ]]; then
  python -m zipfile -e "${archives[0]}" out/atl-sweep/unpacked
else
  tar -xzf "${archives[0]}" -C out/atl-sweep/unpacked
fi
mapfile -d '' -t binaries < <(find "$PWD/out/atl-sweep/unpacked" -type f -name "$binary" -print0)
[[ ${#binaries[@]} -eq 1 ]] || { echo 'Expected exactly one distill executable.' >&2; exit 1; }
chmod +x "${binaries[0]}"
"${binaries[0]}" --version
echo "DISTILL=${binaries[0]}" >> "$GITHUB_ENV"
