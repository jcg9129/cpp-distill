# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep caches outside disposable SDK/build trees; setup failures are cache misses."""
import os
from pathlib import Path
import shutil
import subprocess


def enable():
    root = Path(".ci-cache").resolve()
    values = {}
    usable = os.environ["CACHE_INSTALLED"] == "success"
    if os.environ["CACHE_SDK"] != "none":
        # Relative to the checkout both on the host and in /work in manylinux.
        values["DISTILL_SDK_CACHE"] = ".ci-cache/sdk"
    if os.environ["CACHE_RESTORED"] == "failure":
        try:
            shutil.rmtree(root / "compiler")
        except FileNotFoundError:
            pass
        except OSError:
            usable = False
    if usable:
        binary = shutil.which("sccache")
        if binary:
            destination = root / "bin" / ("sccache.exe" if os.name == "nt" else "sccache")
            try:
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(binary, destination)
                available = subprocess.run([str(destination), "--version"], check=False).returncode == 0
            except OSError:
                available = False
            if available:
                values.update(
                    DISTILL_COMPILER_CACHE="true",
                    CMAKE_C_COMPILER_LAUNCHER=str(destination),
                    CMAKE_CXX_COMPILER_LAUNCHER=str(destination),
                    SCCACHE_DIR=str(root / "compiler"),
                    SCCACHE_CACHE_SIZE="500M",
                    # A failed/unavailable cache server must invoke the compiler.
                    SCCACHE_IGNORE_SERVER_IO_ERROR="1",
                    SCCACHE_GHA_ENABLED="false",
                )
    if "DISTILL_COMPILER_CACHE" not in values:
        print("::warning::Compiler cache setup unavailable; using a clean compiler")
    with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as output:
        for key, value in values.items():
            output.write(f"{key}={value}\n")


if __name__ == "__main__":
    enable()
