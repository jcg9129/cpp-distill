# SPDX-License-Identifier: GPL-3.0-or-later
"""Partition caches by the actual compiler/image as well as workflow settings."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess


def settings():
    # hashFiles('ci/**') also includes timestamped __pycache__ files created by
    # the Linux self-tests. Hash tracked inputs only, including names/deletions.
    # Container jobs run as a different user than the checkout's owner; git
    # then refuses the repository ("dubious ownership", exit 128). Trust only
    # this checkout, only for this read-only call.
    names = subprocess.check_output(
        ["git", "-c", "safe.directory=" + str(Path.cwd().resolve()), "ls-files", "-z"],
        text=True).split("\0")
    entries = []
    for name in sorted(set(names)):
        path = Path(name)
        if path.name == "CMakeLists.txt" or name.startswith((
                "cmake/", "ci/", ".github/workflows/", ".github/actions/")):
            digest = hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None
            entries.append([name, digest])
    if not entries:
        raise RuntimeError("No tracked build settings found")
    return hashlib.sha256(json.dumps(entries).encode()).hexdigest()


def identity():
    image = os.environ.get("CACHE_CONTAINER")
    if image:
        # Resolve floating manylinux tags once; subsequent build/smoke containers
        # use exactly this local image, whose digest also partitions the cache.
        subprocess.run(["docker", "pull", image], check=True)
        digest = subprocess.check_output(
            ["docker", "image", "inspect", "--format", "{{.Id}}", image], text=True).strip()
        with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as output:
            output.write(f"DISTILL_BUILD_IMAGE={digest}\n")
        compiler = digest
    else:
        compiler = shutil.which(os.environ["CACHE_COMPILER"])
        if not compiler:
            raise RuntimeError("Build compiler not found")
        # Hash the executable too: a compiler upgrade with an unchanged path
        # cannot restore objects from another toolchain namespace.
        compiler = hashlib.sha256(Path(compiler).read_bytes()).hexdigest()
    flags = {key: os.environ.get(key, "") for key in (
        "CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "CL", "_CL_",
        "CC", "CXX", "CPATH", "CPLUS_INCLUDE_PATH", "C_INCLUDE_PATH",
        "LIBRARY_PATH", "GCC_EXEC_PREFIX", "COMPILER_PATH", "INCLUDE", "LIB",
        "SDKROOT", "DEVELOPER_DIR", "MACOSX_DEPLOYMENT_TARGET",
        "VCToolsVersion", "WindowsSDKVersion", "VisualStudioVersion", "ImageOS", "ImageVersion")}
    return hashlib.sha256(json.dumps([compiler, flags], sort_keys=True).encode()).hexdigest()


if __name__ == "__main__":
    with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
        output.write(f"toolchain={identity()}\n")
        output.write(f"settings={settings()}\n")
        # Matrix labels can contain commas, which actions/cache keys forbid.
        configuration = hashlib.sha256(os.environ["CACHE_VARIANT"].encode()).hexdigest()
        output.write(f"configuration={configuration}\n")
