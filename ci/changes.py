# SPDX-License-Identifier: GPL-3.0-or-later
"""Conservative docs-only detection; unknown events/diffs always run every check."""
import os
from pathlib import PurePosixPath
import re
import subprocess


def documentation(path):
    # Markdown in fixture/data/build directories can itself be test input.
    parts = PurePosixPath(path).parts
    if not parts:
        return False
    if parts[0] == "docs":
        return True
    return (parts[0] not in {"src", "tests", "data", "ci", "cmake", "spike", ".github"}
            and PurePosixPath(path).suffix.lower() in {".md", ".markdown"})


def should_build(event, base):
    if event not in {"pull_request", "push"} or not re.fullmatch(r"[0-9a-f]{40}", base or "") or set(base) == {"0"}:
        return True
    try:
        subprocess.run(["git", "fetch", "--no-tags", "--depth=1", "origin", base],
                       check=True, timeout=120)
        # Compare the event base with the checked-out merge commit (PR) or push
        # tip. --no-renames includes BOTH paths of a code-to-doc rename. No API
        # pagination or GitHub's 300-file workflow-path-filter truncation.
        paths = subprocess.check_output(
            ["git", "diff", "--no-renames", "--name-only", "-z", base, "HEAD"], timeout=30)
        changed = [p.decode("utf-8", errors="surrogateescape") for p in paths.split(b"\0") if p]
        return not changed or not all(documentation(p) for p in changed)
    except (OSError, subprocess.SubprocessError):
        print("::warning::Could not establish a docs-only diff; running all checks")
        return True


if __name__ == "__main__":
    build = should_build(os.environ["GITHUB_EVENT_NAME"], os.environ.get("BASE_SHA", ""))
    with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
        output.write(f"build={str(build).lower()}\n")
    print("Run every build/test" if build else "Docs-only: report existing checks without building")
