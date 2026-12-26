# SPDX-License-Identifier: GPL-3.0-or-later
"""Partition the complete CTest inventory; new/unmatched tests stay in core."""
import argparse
import json
from pathlib import Path
import re
import subprocess

PATTERNS = {
    # The measured caide cases are short; pair them with discarded-arm tests.
    "caide-arms": r"^(caide_|discarded_arms)",
    "cli": r"^(pipeline_cli.*|cli_options)$",
    "pipeline": r"^pipeline_(pruning.*|clang)$",
    "pruning": r"^(prune_extract.*|member_.*|constrained_out.*|arity_dead_guides.*|uninstantiated_bodies.*)$",
}
GROUPS = ("core", *PATTERNS)


def partition(tests):
    groups = {name: [] for name in GROUPS}
    names = [test["name"] for test in tests]
    if not names or len(set(names)) != len(names):
        raise ValueError("CTest inventory must be nonempty and unique")
    for name in names:
        if "\n" in name or "\r" in name:
            raise ValueError("CTest names must fit on one line")
        matches = [group for group, pattern in PATTERNS.items() if re.search(pattern, name)]
        if len(matches) > 1:
            raise ValueError(f"Overlapping test groups: {name}")
        groups[matches[0] if matches else "core"].append(name)
    return groups


def inventory(build):
    return json.loads(subprocess.check_output(
        ["ctest", "--test-dir", str(build), "--show-only=json-v1"], text=True))["tests"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("write", "check"))
    parser.add_argument("group", nargs="?", choices=(*GROUPS, "measurements"))
    args = parser.parse_args()
    build = Path("build-resolver")
    tests = inventory(build)
    groups = partition(tests)
    if any(not names for names in groups.values()):
        raise ValueError("Resolver test groups must all be nonempty")
    manifest = {"tests": tests, "groups": groups}
    path = build / "test-groups.json"
    if args.mode == "write":
        path.write_text(json.dumps(manifest, indent=2) + "\n")
    else:
        if not args.group or json.loads(path.read_text()) != manifest:
            raise ValueError("Artifact CTest commands/properties/coverage differ from build inventory")
        if args.group != "measurements":
            (build / "selected-tests.txt").write_text("\n".join(groups[args.group]) + "\n")
    print("Resolver coverage: " + ", ".join(f"{name}={len(items)}" for name, items in groups.items()))


if __name__ == "__main__":
    main()
