# SPDX-License-Identifier: GPL-3.0-or-later
"""Cache correctness and conservative change detection; no network or SDK needed."""
import contextlib
import hashlib
import importlib.util
import io
import json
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
resolver_groups = load("resolver_groups", "ci/llvm/resolver-groups.py")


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
    def test_settings_ignore_runtime_files_but_include_all_tracked_inputs(self):
        with workspace() as root:
            paths = ["CMakeLists.txt", "sub/CMakeLists.txt", "cmake/flags.cmake",
                     "ci/cache/enable.py", ".github/workflows/ci.yml",
                     ".github/actions/build-cache/action.yml"]
            for name in paths:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("original")
            with patch.object(identity.subprocess, "check_output", return_value="\0".join(paths) + "\0"):
                original = identity.settings()
                runtime = root / "ci/__pycache__/enable.pyc"
                runtime.parent.mkdir()
                runtime.write_bytes(b"timestamped bytecode")
                self.assertEqual(original, identity.settings())
                for name in paths:
                    path = root / name
                    path.write_text("changed")
                    self.assertNotEqual(original, identity.settings(), name)
                    path.write_text("original")
                (root / paths[0]).unlink()
                self.assertNotEqual(original, identity.settings())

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


class ContainerCacheTests(unittest.TestCase):
    def test_bind_mount_environment_server_fallback_and_exit_status(self):
        # Execute the real wrapper through a Docker stand-in. It models only
        # explicit -e forwarding and /work relocation, never inherits launchers.
        with workspace() as root:
            binary_dir = root / "bin"
            binary_dir.mkdir()
            docker = binary_dir / "docker"
            docker.write_text(f"#!{sys.executable}\n" + '''import os, subprocess, sys
args = sys.argv[1:]
assert args.pop(0) == 'run'
env = dict(PATH=os.environ['PATH'], BASH_ENV='')
while args[0].startswith('-'):
    flag = args.pop(0)
    if flag == '--rm': continue
    value = args.pop(0)
    if flag == '-v': assert value == os.getcwd() + ':/work'
    elif flag == '-w': assert value == '/work'
    elif flag == '-e':
        key, sep, val = value.partition('=')
        if sep: env[key] = val
        elif key in os.environ: env[key] = os.environ[key]
    else: raise AssertionError(flag)
assert args.pop(0) == 'sha256:fixture'
args = [arg.replace('/work', os.getcwd()) for arg in args]
sys.exit(subprocess.run(args, env=env).returncode)
''')
            docker.chmod(0o755)
            scripts = {
                "bin/python3": 'echo "pip $*" >> calls',
                "bin/chown": 'echo "chown $*" >> calls',
                ".ci-cache/bin/sccache": '''echo "sccache $*" >> calls
if [[ -f unavailable && $1 == --start-server ]]; then exit 1; fi''',
            }
            for name, body in scripts.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("#!/usr/bin/env bash\nset -eu\n" + body + "\n")
                path.chmod(0o755)
            environment = root / "ci/llvm/environment.sh"
            environment.parent.mkdir(parents=True)
            environment.write_text("# fixture: no system toolset required\n")
            env = dict(os.environ, PATH=str(binary_dir) + os.pathsep + os.environ["PATH"],
                       BASH_ENV="", DISTILL_BUILD_IMAGE="sha256:fixture", DISTILL_COMPILER_CACHE="true",
                       DISTILL_SDK_CACHE=".ci-cache/sdk", CMAKE_CXX_COMPILER_LAUNCHER="/host/sccache")
            command = '''[[ $SCCACHE_DIR == "$PWD/.ci-cache/compiler" && $SCCACHE_CACHE_SIZE == 500M ]]
[[ $SCCACHE_IGNORE_SERVER_IO_ERROR == 1 && $SCCACHE_GHA_ENABLED == false && $SCCACHE_IDLE_TIMEOUT == 0 ]]
[[ $CMAKE_C_COMPILER_LAUNCHER == "$PWD/.ci-cache/bin/sccache" ]]
[[ $CMAKE_CXX_COMPILER_LAUNCHER == "$CMAKE_C_COMPILER_LAUNCHER" ]]
[[ $DISTILL_SDK_CACHE == .ci-cache/sdk ]]
exit 17'''
            args = ["bash", str(ROOT / "ci/llvm/in-container.sh"), "floating-tag", "bash", "-euc"]
            result = subprocess.run([*args, command], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 17, result.stderr)
            calls = (root / "calls").read_text()
            self.assertIn("sccache --start-server", calls)
            self.assertLess(calls.index("sccache --show-stats"), calls.index("sccache --stop-server"))
            self.assertLess(calls.index("sccache --stop-server"), calls.index("chown"))
            (root / "unavailable").touch()
            result = subprocess.run([*args, '[[ -z ${CMAKE_CXX_COMPILER_LAUNCHER:-} && -z ${CMAKE_C_COMPILER_LAUNCHER:-} && $DISTILL_COMPILER_CACHE == false ]]'],
                                    env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("using a clean compiler", result.stdout)


class ResolverGroupsTests(unittest.TestCase):
    def test_real_ctest_inventory_survives_tar_and_each_group_runs_once(self):
        if not shutil.which("ctest") or "--tests-from-file" not in subprocess.check_output(
                ["ctest", "--help"], text=True):
            self.skipTest("CTest 3.29+ is required for the artifact fixture")
        with workspace() as root:
            (root / "ci").mkdir()
            (root / "ci/llvm").symlink_to(ROOT / "ci/llvm", target_is_directory=True)
            build = root / "build-resolver"
            build.mkdir()
            binary = build / "fixture"
            binary.write_text('#!/usr/bin/env bash\nprintf "%s\\n" "$1" >> "' + str(root / "executed") + '"\n')
            binary.chmod(0o755)
            names = ["unit", "new_future_assertion", "caide_fixture", "discarded_arms",
                     "pipeline_cli", "pipeline_clang", "prune_extract_models"]
            (build / "CTestTestfile.cmake").write_text("\n".join(
                f'add_test({name} "{binary}" {name})\nset_tests_properties({name} PROPERTIES TIMEOUT 120)'
                for name in names) + "\n")
            subprocess.run([sys.executable, str(ROOT / "ci/llvm/resolver-groups.py"), "write"],
                           check=True, capture_output=True)
            with tarfile.open(root / "resolver-build.tar.gz", "w:gz") as archive:
                archive.add(build, arcname="build-resolver")
            shutil.rmtree(build)
            for group in resolver_groups.GROUPS:
                result = subprocess.run(["bash", str(ROOT / "ci/llvm/linux-resolver.sh"), "test", group],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertFalse(build.exists())
            self.assertCountEqual((root / "executed").read_text().splitlines(), names)

    def test_build_handoff_and_test_failures_keep_original_commands(self):
        with workspace() as root:
            bin_dir = root / "bin"
            bin_dir.mkdir()
            scripts = {
                "cmake": 'echo "cmake $*" >> calls; mkdir -p build-resolver; touch build-resolver/binary',
                "python3": '''echo "python3 $*" >> calls
if [[ $1 == ci/measure.py && $* == *measurements/adversarial* ]]; then
  exit "${MEASURE_STATUS:-0}"
fi''',
                "ctest": '''echo "ctest $*" >> calls
if [[ $* != *" -V "* ]]; then exit "${CTEST_STATUS:-0}"; fi''',
            }
            for name, body in scripts.items():
                path = bin_dir / name
                path.write_text("#!/usr/bin/env bash\nset -eu\n" + body + "\n")
                path.chmod(0o755)
            env = dict(os.environ, PATH=str(bin_dir) + os.pathsep + os.environ["PATH"],
                       BASH_ENV="", DISTILL_COMPILER_CACHE="false", CTEST_STATUS="0", MEASURE_STATUS="0")

            def run(*args, **overrides):
                return subprocess.run(["bash", str(ROOT / "ci/llvm/linux-resolver.sh"), *args],
                                      env=dict(env, **overrides), capture_output=True, text=True)

            result = run("build")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertFalse((root / "build-resolver").exists())
            self.assertTrue((root / "resolver-build.tar.gz").is_file())
            self.assertNotIn("ctest", (root / "calls").read_text())
            (root / "calls").write_text("")
            result = run("test", "core", CTEST_STATUS="9")
            self.assertEqual(result.returncode, 9, result.stderr)
            calls = (root / "calls").read_text()
            self.assertIn("--output-on-failure --timeout 120 -j1 --tests-from-file", calls)
            self.assertIn("-R caide_|prune_extract|pipeline|checker|cli_options --output-on-failure -V --timeout 120 -j1", calls)
            self.assertNotIn("cmake", calls)
            self.assertNotIn("ci/measure.py", calls)
            self.assertFalse((root / "build-resolver").exists())
            (root / "calls").write_text("")
            result = run("test", "measurements", MEASURE_STATUS="7")
            self.assertEqual(result.returncode, 1, result.stderr)
            calls = (root / "calls").read_text()
            self.assertIn("--root tests/cases/prune --root tests/cases/pipeline --output measurements/adversarial", calls)
            self.assertIn("--root tests/corpus/caide --output measurements/caide", calls)
            self.assertNotIn("ctest", calls)
            self.assertEqual(run(CTEST_STATUS="9").returncode, 9)

    def test_required_check_blocks_failures_and_only_skips_verified_docs(self):
        import yaml
        workflow = yaml.safe_load((ROOT / ".github/workflows/ci.yml").read_text())
        jobs = workflow["jobs"]
        groups = jobs["resolver-tests"]["strategy"]["matrix"]["group"]
        self.assertCountEqual(groups, [*resolver_groups.GROUPS, "measurements"])
        self.assertFalse(jobs["resolver-tests"]["strategy"]["fail-fast"])
        summary = jobs["resolver"]
        self.assertEqual(summary["name"], "resolver (linux, clang)")
        self.assertEqual(set(summary["needs"]), {"changes", "resolver-build", "resolver-tests"})
        self.assertEqual(summary["if"], "${{ !cancelled() }}")
        with workspace() as root:
            for decision, detection, build, tests, success in [
                    ("false", "success", "skipped", "skipped", True),
                    ("true", "success", "success", "success", True),
                    ("false", "failure", "skipped", "skipped", False),
                    ("", "success", "skipped", "skipped", False),
                    ("true", "success", "failure", "skipped", False),
                    ("true", "success", "success", "failure", False),
                    ("true", "success", "success", "cancelled", False),
                    ("true", "success", "success", "skipped", False)]:
                env = dict(os.environ, DECISION=decision, DETECTION=detection,
                           BUILD=build, TESTS=tests, GITHUB_STEP_SUMMARY=str(root / "summary"))
                result = subprocess.run(["bash", "-e", "-c", summary["steps"][0]["run"]], env=env)
                self.assertEqual(result.returncode == 0, success, (decision, detection, build, tests))

    def test_every_assertion_is_assigned_once_including_new_tests(self):
        caide = ["caide_" + path.parent.name for path in
                 (ROOT / "tests/corpus/caide").glob("*/expect.txt")]
        self.assertEqual(len(caide), 81)
        names = caide + ["caide_assertion_tokens", "unit", "pipeline_cli",
                         "pipeline_cli_d3c", "cli_options", "pipeline_pruning",
                         "pipeline_clang", "discarded_arms", "prune_extract_models",
                         "new_future_assertion"]
        groups = resolver_groups.partition([{"name": name} for name in names])
        flat = [name for group in groups.values() for name in group]
        self.assertCountEqual(flat, names)
        self.assertEqual(len(flat), len(set(flat)))
        self.assertIn("new_future_assertion", groups["core"])
        self.assertTrue(set(caide).issubset(groups["caide-arms"]))
        for invalid in [[], [{"name": "unit"}] * 2, [{"name": "two\nlines"}]]:
            with self.assertRaises(ValueError):
                resolver_groups.partition(invalid)

    def test_handoff_rejects_missing_tests_and_changed_commands_or_timeouts(self):
        tests = [{"name": name, "command": ["/work/test", name],
                  "properties": [{"name": "TIMEOUT", "value": 120}]} for name in
                 ["unit", "caide_case", "pipeline_cli", "pipeline_clang", "prune_extract_models"]]
        with workspace() as root, patch.object(resolver_groups, "inventory", return_value=tests):
            (root / "build-resolver").mkdir()
            with patch.object(sys, "argv", ["resolver-groups.py", "write"]):
                resolver_groups.main()
            manifest = root / "build-resolver/test-groups.json"
            original = manifest.read_text()
            with patch.object(sys, "argv", ["resolver-groups.py", "check", "core"]):
                resolver_groups.main()
                self.assertEqual((root / "build-resolver/selected-tests.txt").read_text(), "unit\n")
                for mutation in ("missing", "command", "timeout", "group"):
                    data = json.loads(original)
                    if mutation == "missing":
                        data["tests"].pop()
                    elif mutation == "command":
                        data["tests"][0]["command"].append("--skip-assertions")
                    elif mutation == "timeout":
                        data["tests"][0]["properties"][0]["value"] = 1
                    else:
                        data["groups"]["core"] = []
                    manifest.write_text(json.dumps(data))
                    with self.assertRaises(ValueError):
                        resolver_groups.main()


if __name__ == "__main__":
    unittest.main()
