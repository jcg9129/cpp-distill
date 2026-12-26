#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build separate host tools; callers may archive them or use them immediately.
set -euo pipefail
# Keep the parent writable by the runner after the root container exits.
mkdir -p out
image=$(python3 -c 'import json; print(json.load(open("ci/profiles/host-tools.json"))["image"])')
docker run --rm --platform linux/amd64 -v "$PWD:/work" -w /work "$image" bash ci/profiles/build-host-tools.sh
