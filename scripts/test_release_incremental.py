"""Git/process/cache integration tests; fixtures never edit the real repository."""
import configparser
import copy
import hashlib
import json
import os
import subprocess
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import project_app_descriptor as descriptor
import release_sdk as sdk
import release_x3_zh_tw as rel
from project_app_descriptor import descriptor_source
from test_release_x3_zh_tw import _init_git_repo, make_app_desc_blob


def git(root, *args):
    return subprocess.check_output(["git", *args], cwd=root, text=True).strip()


class GitIntegrationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / "root"
        self.root.mkdir()
        _init_git_repo(self.root)
        sub = Path(self.tmp.name) / "sub"
        sub.mkdir()
        _init_git_repo(sub)
        (sub / "source").write_text("submodule input")
        git(sub, "add", ".")
        git(sub, "commit", "-qm", "initial sub")
        git(self.root, "-c", "protocol.file.allow=always", "submodule", "add", "-q", str(sub), "freeink-sdk")
        (self.root / "platformio.ini").write_text("[crosspoint]\nversion = 1.3.3\n")
        (self.root / ".gitignore").write_text("sdkconfig*\n.release-sdk/\n")
        (self.root / "source.cpp").write_text("source")
        git(self.root, "add", ".")
        git(self.root, "commit", "-qm", "initial root")
        self.snapshot = rel.release_snapshot(self.root)

    def test_same_head_and_allowed_untracked_host_tree(self):
        path = self.root / "test/build_host"
        path.mkdir(parents=True)
        (path / "cache").write_text("preserved")
        rel.verify_snapshot(self.root, self.snapshot)

    def test_empty_commit_changes_identity(self):
        git(self.root, "commit", "--allow-empty", "-qm", "identity only")
        with self.assertRaises(rel.ReleaseError):
            rel.verify_snapshot(self.root, self.snapshot)

    def test_ordinary_source_commit_changes_identity(self):
        (self.root / "source.cpp").write_text("new source")
        git(self.root, "commit", "-qam", "source change")
        with self.assertRaises(rel.ReleaseError):
            rel.verify_snapshot(self.root, self.snapshot)

    def test_exact_tag_and_detached_head(self):
        git(self.root, "tag", "v1.3.3")
        git(self.root, "checkout", "--detach", "-q")
        current = rel.release_snapshot(self.root)
        self.assertEqual(current["describe"], "v1.3.3")
        rel.verify_snapshot(self.root, current)

    def test_dirty_source_and_untracked_source(self):
        for path in ("source.cpp", "injected.cpp"):
            with self.subTest(path=path):
                (self.root / path).write_text("dirty")
                with self.assertRaises(rel.ReleaseError):
                    rel.release_snapshot(self.root)
                if path == "source.cpp":
                    git(self.root, "restore", path)

    def test_tracked_modification_under_host_whitelist_rejected(self):
        path = self.root / "test/build_host/tracked"
        path.parent.mkdir(parents=True)
        path.write_text("tracked")
        git(self.root, "add", ".")
        git(self.root, "commit", "-qm", "tracked fixture")
        path.write_text("modified")
        with self.assertRaises(rel.ReleaseError):
            rel.release_snapshot(self.root)

    def test_submodule_dirty_and_pointer_mismatch(self):
        sub = self.root / "freeink-sdk"
        (sub / "source").write_text("changed")
        with self.assertRaises(rel.ReleaseError):
            rel.release_snapshot(self.root)
        git(sub, "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
            "commit", "-qam", "sub change")
        with self.assertRaises(rel.ReleaseError):
            rel.release_snapshot(self.root)

    def test_ignored_config_changed_during_build(self):
        (self.root / "sdkconfig.defaults").write_text("CONFIG_NEW=y")
        with self.assertRaises(rel.ReleaseError):
            rel.verify_snapshot(self.root, self.snapshot)

    def test_process_guard_rejects_mid_build_head_config_submodule_changes(self):
        # A real child process and Git operations exercise both watcher and final guard.
        for change in ("head", "config", "submodule"):
            with self.subTest(change=change):
                before = rel.release_snapshot(self.root)
                program = Path(self.tmp.name) / "fake-pio"
                program.write_text("#!/bin/sh\nsleep 2\n")
                program.chmod(0o755)
                def mutate():
                    time.sleep(.2)
                    if change == "head":
                        git(self.root, "commit", "--allow-empty", "-qm", "during build")
                    elif change == "config":
                        (self.root / "sdkconfig.defaults").write_text("changed")
                    else:
                        (self.root / "freeink-sdk/source").write_text("changed")
                worker = threading.Thread(target=mutate)
                worker.start()
                with self.assertRaises(rel.ReleaseError):
                    rel.run_build(str(program), self.root, {}, self.root, before,
                                  Path(self.tmp.name) / "build.log")
                worker.join()


class CacheTests(unittest.TestCase):
    def test_cold_preparation_uses_untrusted_target_seed_without_reinstall_stamp(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            seed = root / "seed"
            (seed / "platforms/espressif32").mkdir(parents=True)
            libs = seed / "packages/framework-arduinoespressif32-libs"
            for target in ("esp32c3", "esp32s3"):
                (libs / target).mkdir(parents=True)
                (libs / target / "vendor.a").write_text(target)
            (libs / "sdkconfig").write_text("untrusted old stamp")
            (seed / "packages/toolchain").mkdir()
            (seed / "packages/toolchain/gcc").write_text("compiler")
            (root / "partitions.csv").write_text("partitions")
            cache = sdk.SdkCache(root, "pio", {"env:" + sdk.ENV: {}})
            cache.seed = seed
            cache.prepare_cold()
            private_libs = cache.core / "packages/framework-arduinoespressif32-libs"
            self.assertTrue((private_libs / "esp32c3/vendor.a").is_file())
            self.assertFalse((private_libs / "esp32s3").exists())
            self.assertFalse((private_libs / "sdkconfig").exists())
            self.assertEqual((libs / "sdkconfig").read_text(), "untrusted old stamp")
            self.assertFalse(cache.manifest_path.exists())
            if sdk.sys.platform == "darwin":
                self.assertTrue((cache.core / "packages/toolchain").is_symlink())

    @unittest.skipUnless(sdk.sys.platform == "darwin", "macOS shared-tool protection")
    def test_shared_package_write_is_denied_through_symlink(self):
        with tempfile.TemporaryDirectory() as tmp:
            protected = Path(tmp) / "protected"
            protected.mkdir()
            original = protected / "source"
            original.write_text("unchanged")
            alias = Path(tmp) / "alias"
            alias.symlink_to(protected, target_is_directory=True)
            command = sdk.protected_command(
                [sdk.sys.executable, "-c", "import pathlib,sys;pathlib.Path(sys.argv[1]).write_text('changed')",
                 str(alias / "source")], [protected])
            result = subprocess.run(command, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(original.read_text(), "unchanged")

    def test_private_core_satisfies_builder_path_gate_and_overrides_global_routes(self):
        with tempfile.TemporaryDirectory() as tmp:
            cache = sdk.SdkCache(Path(tmp), "pio", {})
            with patch.dict(sdk.os.environ, {"PLATFORMIO_PACKAGES_DIR": "/global/packages"}):
                environment = cache.environment()
            self.assertEqual(cache.core, Path(tmp) / ".release-sdk/.platformio")
            self.assertEqual(environment["PLATFORMIO_PACKAGES_DIR"], str(cache.core / "packages"))
            self.assertEqual(environment["PLATFORMIO_CORE_DIR"], str(cache.core))

    def test_no_baseline_incomplete_and_corrupt_manifest(self):
        artifacts = {"lib.a": "abc"}
        for manifest in (None, {}, {"key": "key"}, {"schema": 1, "key": "key", "artifacts": artifacts}):
            self.assertFalse(sdk.trusted(manifest, "key", artifacts))

    def test_warm_key_change_and_stale_archive_injection(self):
        artifacts = {"lib.a": "abc"}
        manifest = dict(schema=sdk.SCHEMA, key="key", controlled_build=True, artifacts=artifacts)
        self.assertTrue(sdk.trusted(manifest, "key", artifacts))
        self.assertFalse(sdk.trusted(manifest, "toolchain changed", artifacts))
        self.assertFalse(sdk.trusted(manifest, "key", {"lib.a": "injected"}))
        self.assertFalse(sdk.trusted(manifest, "key", {}))

    def test_sdkconfig_and_toolchain_content_changes_invalidate_key(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "sdkconfig").write_text("CONFIG_TEST=y")
            (root / "gcc").write_text("toolchain 1")
            original = sdk.digest(sdk.inventory(root))
            for filename in ("sdkconfig", "gcc"):
                (root / filename).write_text("changed")
                self.assertNotEqual(sdk.digest(sdk.inventory(root)), original)

    def test_product_version_does_not_change_sdk_options(self):
        options = {"build_flags": ['-DCROSSPOINT_VERSION=\\"1.3.3\\"', '-DFREEINK_DEVICE_X3=1'],
                   "custom_sdkconfig": "CONFIG_TEST=y", "board": "esp32-c3-devkitm-1"}
        config = {"env:" + sdk.ENV: options}
        baseline = sdk.sdk_options(config)
        options["build_flags"][0] = '-DCROSSPOINT_VERSION=\\"1.3.4\\"'
        self.assertEqual(sdk.sdk_options(config), baseline)
        options["custom_sdkconfig"] = "CONFIG_TEST=n"
        self.assertNotEqual(sdk.sdk_options(config), baseline)

    def test_descriptor_source_changes_only_with_identity(self):
        a = descriptor_source("a" * 40, "v1.0.0", "5.5.2")
        self.assertEqual(a, descriptor_source("a" * 40, "v1.0.0", "5.5.2"))
        self.assertNotEqual(a, descriptor_source("b" * 40, "v1.0.0", "5.5.2"))
        self.assertNotEqual(a, descriptor_source("a" * 40, "v1.0.1", "5.5.2"))
        with self.assertRaises(ValueError):
            descriptor_source("a" * 40, "x" * 32, "5.5.2")

    def test_deterministic_tar_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            paths = [Path(tmp) / name for name in ("a.tar.gz", "b.tar.gz")]
            for path in paths:
                rel.package_firmware(path, b"firmware")
            self.assertEqual(paths[0].read_bytes(), paths[1].read_bytes())

    def test_stale_descriptor_and_elf_cache_rejected(self):
        head = "a" * 40
        snapshot = dict(head=head, describe="v1.3.3")
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "firmware.elf"
            elf.write_bytes(b"ELF")
            binary = bytearray(make_app_desc_blob(version="v1.3.3"))
            binary[176:208] = hashlib.sha256(b"ELF").digest()
            binary += b"CrossFade-ESP32-1.3.3\0CrossFade-HEAD:" + head.encode() + b"\0"
            with patch.object(rel.subprocess, "check_output", return_value="3c000020 R esp_app_desc\n"):
                rel.verify_firmware(binary, elf, snapshot, "1.3.3", "nm")
                elf.write_bytes(b"stale ELF")
                with self.assertRaises(rel.ReleaseError):
                    rel.verify_firmware(binary, elf, snapshot, "1.3.3", "nm")
            with self.assertRaises(rel.ReleaseError):
                rel.validate_descriptor_version("v1.3.2", snapshot["describe"])


class FakePlatform:
    def __init__(self, packages):
        self.packages = packages

    def get_package_dir(self, name):
        return self.packages.get(name)


class FakeBoard:
    def __init__(self, mcu):
        self.mcu = mcu

    def get(self, key, default=None):
        return self.mcu if key == "build.mcu" else default


class FakeEnv(dict):
    """The SCons calls install() makes, recorded."""

    def __init__(self, pioenv, mcu, packages, project, build_dir):
        super().__init__(PIOENV=pioenv, PROJECT_DIR=str(project))
        self.mcu, self.packages, self.build_dir, self.calls = mcu, packages, build_dir, []

    def PioPlatform(self):
        return FakePlatform(self.packages)

    def BoardConfig(self):
        return FakeBoard(self.mcu)

    def subst(self, value):
        return value.replace("$BUILD_DIR", str(self.build_dir))

    def Append(self, **kwargs):
        self.calls.append(("Append", kwargs))

    def Prepend(self, **kwargs):
        self.calls.append(("Prepend", kwargs))

    def BuildLibrary(self, *args):
        self.calls.append(("BuildLibrary", args))
        return "descriptor-lib"


class DescriptorIdfVersion(unittest.TestCase):
    """esp_app_desc_t.idf_ver comes from the SDK each env links: full IDF (X3) or prebuilt S3 (X4C)."""

    PREBUILT = "v5.5.2-729-g87912cd291"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)
        libs = self.base / "packages/framework-arduinoespressif32-libs"
        # Same shape as the real file: one line of space-separated flags, quotes escaped once.
        self.defines = libs / "esp32s3/flags/defines"
        self.defines.parent.mkdir(parents=True)
        self.write_defines(f'-DESP_PLATFORM -DIDF_VER=\\"{self.PREBUILT}\\" -DMBEDTLS_CONFIG_FILE='
                           '\\"mbedtls/esp_config.h\\" -DSOC_MMU_PAGE_SIZE=CONFIG_MMU_PAGE_SIZE\n')
        (libs / "esp32c3/flags").mkdir(parents=True)
        (libs / "esp32c3/flags/defines").write_text('-DIDF_VER=\\"v9.9.9-c3-only\\"\n')
        self.espidf = self.base / "packages/framework-espidf"
        self.espidf.mkdir(parents=True)
        (self.espidf / "version.txt").write_text("v5.5.1-stale-full-sdk\n")
        self.packages = {"framework-arduinoespressif32-libs": str(libs)}

    def write_defines(self, text):
        self.defines.write_text(text)

    def env(self, pioenv="x4c_zh_tw_custom", mcu="esp32s3", packages=None):
        return FakeEnv(pioenv, mcu, self.packages if packages is None else packages, self.base,
                       self.base / "build")

    def version(self, **kwargs):
        env = self.env(**kwargs)
        return descriptor.idf_version(env, env.PioPlatform())

    def test_x4c_reads_prebuilt_s3_defines_without_the_full_sdk(self):
        self.assertEqual(self.version(), self.PREBUILT)

    def test_stale_full_sdk_cannot_affect_x4c(self):
        packages = {**self.packages, "framework-espidf": str(self.espidf)}
        self.assertEqual(self.version(packages=packages), self.PREBUILT)

    def test_x3_keeps_the_full_sdk_version_and_needs_it(self):
        packages = {**self.packages, "framework-espidf": str(self.espidf)}
        self.assertEqual(self.version(pioenv="x3_zh_tw_custom", mcu="esp32c3", packages=packages),
                         "v5.5.1-stale-full-sdk")
        with self.assertRaisesRegex(RuntimeError, "framework-espidf is not installed"):
            self.version(pioenv="x3_zh_tw_custom", mcu="esp32c3")

    def test_x4c_fails_closed_without_its_own_prebuilt_metadata(self):
        with self.assertRaisesRegex(RuntimeError, "framework-arduinoespressif32-libs is not installed"):
            self.version(packages={"framework-espidf": str(self.espidf)})
        with self.assertRaisesRegex(RuntimeError, "must build for esp32s3"):
            self.version(mcu="esp32c3")  # would otherwise read the c3 file
        self.defines.unlink()
        with self.assertRaises(FileNotFoundError):
            self.version()

    def test_malformed_defines_are_refused(self):
        cases = {
            "no IDF_VER": "-DESP_PLATFORM -DMBEDTLS_CONFIG_FILE=\\\"x\\\"\n",
            "two IDF_VER": f'-DIDF_VER=\\"{self.PREBUILT}\\" -DIDF_VER=\\"v5.5.3\\"\n',
            "unescaped quotes": f'-DIDF_VER="{self.PREBUILT}"\n',
            "empty": '-DIDF_VER=\\"\\"\n',
            "not a version": '-DIDF_VER=\\"main\\"\n',
            "quote break-out": '-DIDF_VER=\\"v5.5\\";int_x=1;\\"\\"\n',
            "C escape": '-DIDF_VER=\\"v5.5\\\\n\\"\n',
            "glued to other flag": f'-DXIDF_VER=\\"{self.PREBUILT}\\"\n',
        }
        for name, text in cases.items():
            with self.subTest(name):
                self.write_defines(text)
                with self.assertRaises(ValueError):
                    self.version()

    def test_version_over_the_descriptor_field_is_refused(self):
        long_version = "v5.5.2-729-g87912cd291-" + "a" * 9  # 32 bytes: no room for the NUL
        self.write_defines(f'-DIDF_VER=\\"{long_version}\\"\n')
        self.assertEqual(self.version(), long_version)
        with self.assertRaisesRegex(ValueError, "31-byte ABI limit"):
            descriptor_source("a" * 40, "v1.0.0", long_version)

    def test_install_writes_the_prebuilt_version_into_the_descriptor(self):
        env = self.env()
        head = "c" * 40
        outputs = {("rev-parse", "HEAD"): head, ("describe", "--always", "--tags", "--dirty"): "v1.4.0-2-gccccccc"}
        with patch.object(descriptor.subprocess, "check_output",
                          side_effect=lambda argv, **_: outputs[tuple(argv[1:])]), \
                patch.dict(os.environ, {"CROSSFADE_RELEASE_HEAD": head}):
            descriptor.install(env)
        source = (self.base / "build/project_descriptor_source/project_app_descriptor.c").read_text()
        self.assertEqual(source, descriptor_source(head, "v1.4.0-2-gccccccc", self.PREBUILT))
        self.assertIn(f'.idf_ver = "{self.PREBUILT}",', source)
        self.assertIn('_Static_assert(sizeof(esp_app_desc_t) == 256, "unsupported descriptor ABI");', source)
        self.assertIn(("Append", {"LINKFLAGS": ["-Wl,-u,crossfade_release_head"]}), env.calls)
        self.assertIn(("Prepend", {"LIBS": ["descriptor-lib"]}), env.calls)
        # Other envs are untouched.
        other = self.env(pioenv="default")
        descriptor.install(other)
        self.assertEqual(other.calls, [])


class SdkLinkTests(unittest.TestCase):
    """The guarded app build must link SDK libraries by a path whose lexical and real forms agree."""
    LIBS = {"BoardConfig": "libs/hardware/BoardConfig",
            "BleKeyboardHost": "libs/network/BleKeyboardHost"}
    DEPS = ["BoardConfig=symlink://freeink-sdk/libs/hardware/BoardConfig",
            "bblanchon/ArduinoJson @ 7.4.2",
            "BleKeyboardHost = symlink://freeink-sdk/libs/network/BleKeyboardHost",
            "Other=symlink://freeink-sdk-x4c/libs/hardware/BoardConfig",
            "h2zero/NimBLE-Arduino@2.5.1"]
    EXPECTED = ["BoardConfig=symlink://../../freeink-sdk/libs/hardware/BoardConfig",
                "bblanchon/ArduinoJson @ 7.4.2",
                "BleKeyboardHost = symlink://../../freeink-sdk/libs/network/BleKeyboardHost",
                "Other=symlink://freeink-sdk-x4c/libs/hardware/BoardConfig",
                "h2zero/NimBLE-Arduino@2.5.1"]

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        base = Path(self.tmp.name)
        self.root = base / "root"
        for path in self.LIBS.values():
            (self.root / "freeink-sdk" / path).mkdir(parents=True)
        (self.root / "src").mkdir()
        (self.root / "partitions.csv").write_text("partitions")
        seed = base / "seed"
        (seed / "platforms/espressif32").mkdir(parents=True)
        (seed / "packages").mkdir()
        self.config = {"env:" + sdk.ENV: {"extends": "base", "board": "esp32-c3-devkitm-1",
                                          "lib_deps": list(self.DEPS)}}
        self.original = copy.deepcopy(self.config)
        self.cache = sdk.SdkCache(self.root, "pio", self.config)
        self.cache.seed = seed
        # The real layout: the project's freeink-sdk entry is an alias of the pinned SDK.
        self.cache.prepare_cold()
        self.ini = self.cache.project / "platformio.ini"

    def written_deps(self):
        parser = configparser.ConfigParser(interpolation=None)
        parser.read_string(self.ini.read_text())
        return parser["env:" + sdk.ENV]["lib_deps"].strip().splitlines()

    def test_rebased_sdk_deps_have_equal_lexical_and_real_paths(self):
        self.assertTrue((self.cache.project / "freeink-sdk").is_symlink())
        self.cache.prepare_app()
        cwd = os.path.realpath(self.cache.project)  # What os.getcwd() reports inside pio.
        rebased = {dep.split("=", 1)[0].strip(): dep.split("symlink://", 1)[1]
                   for dep in self.written_deps() if "symlink://../" in dep}
        self.assertEqual(set(rebased), set(self.LIBS))
        for name, path in self.LIBS.items():
            with self.subTest(name=name):
                old = os.path.join(cwd, "freeink-sdk", path)
                self.assertNotEqual(os.path.abspath(old), os.path.realpath(old))  # The failure.
                self.assertNotIn("\\", rebased[name])
                lexical = os.path.normpath(os.path.join(cwd, rebased[name]))
                self.assertTrue(os.path.isdir(lexical))
                self.assertEqual(lexical, os.path.realpath(lexical))
                self.assertEqual(lexical, os.path.realpath(old))

    def test_unrelated_deps_order_cold_stub_and_config_are_untouched(self):
        self.assertNotIn("lib_deps", self.ini.read_text())  # Cold SDK build links no libraries.
        self.cache.prepare_app()
        self.assertEqual(self.written_deps(), self.EXPECTED)
        self.assertNotIn("extends", self.ini.read_text())
        self.assertEqual(self.config, self.original)

    def test_string_lib_deps_stay_a_string(self):
        rebased = sdk.rebase_sdk_deps("\n".join(self.DEPS), self.cache.project,
                                      self.root / "freeink-sdk")
        self.assertEqual(rebased, "\n".join(self.EXPECTED))

    def test_repeated_warm_prepare_is_stable(self):
        self.cache.prepare_app()
        text, mtime = self.ini.read_text(), self.ini.stat().st_mtime_ns
        self.cache.prepare_app()
        self.assertEqual(self.ini.read_text(), text)
        self.assertEqual(self.ini.stat().st_mtime_ns, mtime)  # write_changed left it alone.
        self.assertEqual(self.written_deps(), self.EXPECTED)
        self.assertTrue((self.cache.project / "src").is_symlink())
        self.assertEqual(self.config, self.original)


if __name__ == "__main__":
    unittest.main()
