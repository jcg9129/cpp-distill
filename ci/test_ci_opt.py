# SPDX-License-Identifier: GPL-3.0-or-later
"""Cache correctness and conservative change detection; no network or SDK needed."""
import contextlib
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


changes = load("changes", "ci/changes.py")
common = load("llvm_common_cache_tests", "ci/llvm/common.py")
enable = load("cache_enable", "ci/cache/enable.py")
identity = load("cache_identity", "ci/cache/identity.py")


@contextlib.contextmanager
def workspace():
    with tempfile.TemporaryDirectory() as directory:
        old = Path.cwd()
        try:
            os.chdir(directory)
            yield Path(directory)
        finally:
            os.chdir(old)


class ChangesTests(unittest.TestCase):
    def test_docs_and_code(self):
        for path in ["README.md", "CHANGELOG.markdown", "docs/design.md", "docs/diagram.svg"]:
            self.assertTrue(changes.documentation(path), path)
        for path in ["src/main.cpp", "CMakeLists.txt", ".github/workflows/ci.yml",
                     "ci/cache/enable.py", "tests/cases/x/input.md", "data/library/library.json",
                     "ci/drift/fixtures/live.md", "new-build-script"]:
            self.assertFalse(changes.documentation(path), path)

    def test_full_diff_and_deleted_or_renamed_code(self):
        for paths, expected in [(b"README.md\0docs/x.md\0", False),
                                (b"docs/new.md\0src/old.cpp\0", True),
                                (b"README.md\0tests/removed.cpp\0", True),
                                (b"", True),
                                (b"docs/a.md\0" * 400 + b"src/x.cpp\0", True)]:
            with patch.object(changes.subprocess, "run"), patch.object(
                    changes.subprocess, "check_output", return_value=paths) as diff:
                self.assertEqual(changes.should_build("pull_request", "a" * 40), expected)
                self.assertIn("--no-renames", diff.call_args.args[0])

    def test_fail_open_and_unfiltered_manual_schedule(self):
        for event, base in [("workflow_dispatch", "a" * 40), ("schedule", "a" * 40),
                            ("push", "0" * 40), ("pull_request", ""), ("push", "--bad")]:
            with patch.object(changes.subprocess, "run") as fetch:
                self.assertTrue(changes.should_build(event, base))
                fetch.assert_not_called()
        with patch.object(changes.subprocess, "run", side_effect=subprocess.TimeoutExpired("git", 120)):
            self.assertTrue(changes.should_build("pull_request", "a" * 40))


class DownloadTests(unittest.TestCase):
    def test_cold_warm_corrupt_and_changed_checksum(self):
        with workspace() as root:
            path = root / "cache/asset"
            good = b"verified asset"
            digest = hashlib.sha256(good).hexdigest()
            for existing in [None, good, b"partial", b"old release"]:
                if existing is not None:
                    path.write_bytes(existing)
                with patch.object(common.urllib.request, "urlopen", return_value=io.BytesIO(good)) as url:
                    self.assertEqual(common.verified_download("https://example/asset", path, digest), path)
                    self.assertEqual(path.read_bytes(), good)
                    self.assertEqual(url.call_count, int(existing != good))

    def test_bad_network_bytes_fail_and_are_not_saved(self):
        with workspace() as root, patch.object(common.urllib.request, "urlopen", return_value=io.BytesIO(b"bad")):
            path = root / "asset"
            with self.assertRaisesRegex(RuntimeError, "SHA256 mismatch"):
                common.verified_download("https://example/asset", path, "a" * 64)
            self.assertFalse(path.exists())

    def test_acquire_single_and_split_always_fetches_checksums(self):
        for split in (False, True):
            with self.subTest(split=split), workspace() as root:
                archive = io.BytesIO()
                with tarfile.open(fileobj=archive, mode="w:xz") as tar:
                    for name in ["sdk/include/test.h", "sdk/lib/test.a"]:
                        member = tarfile.TarInfo(name)
                        member.size = 3
                        tar.addfile(member, io.BytesIO(b"abc"))
                data = archive.getvalue()
                name = "llvm-sdk-23.1.5-1-linux-x86_64.tar.xz"
                parts = ({name + ".part00": data[:len(data)//2], name + ".part01": data[len(data)//2:]}
                         if split else {name: data})
                sums = "".join(f"{hashlib.sha256(value).hexdigest()}  {key}\n" for key, value in parts.items()).encode()
                calls = []

                def fetch(url, **kwargs):
                    asset = url.rsplit("/", 1)[-1]
                    calls.append(asset)
                    return io.BytesIO(sums if asset == "SHA256SUMS" else parts[asset])

                env = {"GITHUB_REPOSITORY": "owner/repo", "DISTILL_SDK_CACHE": ".ci-cache/sdk"}
                args = ["acquire.py", "--source", "release", "--version", "23.1.5", "--rev", "1", "--platform", "linux-x86_64"]
                with patch.dict(os.environ, env), patch.object(sys, "argv", args), \
                     patch.dict(sys.modules, {"common": common}), patch.object(common.urllib.request, "urlopen", side_effect=fetch):
                    for attempt in range(4):
                        calls.clear()
                        if attempt == 2:
                            (root / ".ci-cache/sdk" / next(iter(parts))).write_bytes(b"corrupt")
                        if attempt == 3:
                            shutil.rmtree(root / ".ci-cache/sdk")
                            (root / ".ci-cache/sdk").write_bytes(b"unusable cache directory")
                        runpy.run_path(str(ROOT / "ci/llvm/acquire.py"), run_name="__main__")
                        self.assertEqual(calls.count("SHA256SUMS"), 1)
                        self.assertEqual(len(calls), 1 + (len(parts) if attempt in (0, 3) else int(attempt == 2)))
                        self.assertEqual((root / "spike-work/sdk/include/test.h").read_bytes(), b"abc")
                        self.assertFalse((root / "spike-work/downloads").exists())
                        if attempt != 3:
                            self.assertEqual(set(p.name for p in (root / ".ci-cache/sdk").iterdir()), set(parts))
                        shutil.rmtree(root / "spike-work")


class CompilerCacheTests(unittest.TestCase):
    def test_cache_binary_copy_failure_uses_plain_compiler(self):
        with workspace() as root:
            env = dict(CACHE_SDK="none", CACHE_INSTALLED="success", CACHE_RESTORED="success",
                       GITHUB_ENV=str(root / "env"))
            with patch.dict(os.environ, env), patch.object(enable.shutil, "which", return_value="sccache"), \
                 patch.object(enable.shutil, "copy2", side_effect=OSError("unavailable")):
                enable.enable()
            self.assertEqual((root / "env").read_text(), "")

    def test_restore_failure_discards_partial_cache_and_install_failure_uses_compiler(self):
        with workspace() as root:
            partial = root / ".ci-cache/compiler/partial"
            partial.parent.mkdir(parents=True)
            partial.write_text("partial restore")
            env = dict(CACHE_SDK="23.1.5-1-linux-x86_64", CACHE_INSTALLED="failure",
                       CACHE_RESTORED="failure", GITHUB_ENV=str(root / "env"))
            with patch.dict(os.environ, env):
                enable.enable()
            self.assertFalse(partial.exists())
            self.assertEqual((root / "env").read_text(), "DISTILL_SDK_CACHE=.ci-cache/sdk\n")

    def test_enables_only_cmake_launchers_not_probe_compilers(self):
        with workspace() as root:
            binary = root / "sccache"
            binary.write_bytes(b"cache executable")
            env = dict(CACHE_SDK="none", CACHE_INSTALLED="success", CACHE_RESTORED="success",
                       GITHUB_ENV=str(root / "env"))
            with patch.dict(os.environ, env), patch.object(enable.shutil, "which", return_value=str(binary)), \
                 patch.object(enable.subprocess, "run", return_value=subprocess.CompletedProcess([], 0)):
                enable.enable()
            values = dict(line.split("=", 1) for line in (root / "env").read_text().splitlines())
            self.assertEqual(values["SCCACHE_IGNORE_SERVER_IO_ERROR"], "1")
            self.assertEqual(values["SCCACHE_GHA_ENABLED"], "false")
            self.assertEqual(values["CMAKE_CXX_COMPILER_LAUNCHER"], values["CMAKE_C_COMPILER_LAUNCHER"])
            self.assertNotIn("CXX", values)
            self.assertNotIn("CC", values)

    def test_toolchain_key_changes_with_compiler_and_flags(self):
        with workspace() as root:
            binary = root / "g++"
            binary.write_bytes(b"compiler version 1")
            with patch.dict(os.environ, {"CACHE_CONTAINER": "", "CACHE_COMPILER": "g++"}), \
                 patch.object(identity.shutil, "which", return_value=str(binary)):
                original = identity.identity()
                binary.write_bytes(b"compiler version 2")
                self.assertNotEqual(original, identity.identity())
                original = identity.identity()
                with patch.dict(os.environ, {"CXXFLAGS": "-O0"}):
                    self.assertNotEqual(original, identity.identity())

    def test_docker_digest_pins_the_image_used_for_the_build(self):
        with workspace() as root:
            env = dict(CACHE_CONTAINER="example/image:latest", GITHUB_ENV=str(root / "env"))
            with patch.dict(os.environ, env), patch.object(identity.subprocess, "run") as pull, \
                 patch.object(identity.subprocess, "check_output", return_value="sha256:abc\n") as inspect:
                original = identity.identity()
                self.assertEqual(pull.call_args.args[0], ["docker", "pull", "example/image:latest"])
                self.assertEqual((root / "env").read_text(), "DISTILL_BUILD_IMAGE=sha256:abc\n")
                inspect.return_value = "sha256:def\n"
                self.assertNotEqual(original, identity.identity())


if __name__ == "__main__":
    unittest.main()
