"""X4C corresponding-source capture on a fixture checkout; no PlatformIO, build or network."""

import hashlib
import json
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import assemble_x3_ota as assembler  # noqa: E402
import prepare_x4c_ota_source as x4c_source  # noqa: E402
import release_x3_zh_tw as release  # noqa: E402
from test_release_x4c_target import HEAD, fake_image  # noqa: E402

DESCRIBE = "v1-1-gaaaaaaa"


def git(cwd, *args):
    return subprocess.check_output(["git", *args], cwd=cwd, text=True).strip()


def commit(cwd):
    git(cwd, "add", ".")
    git(cwd, "-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "fixture")


def write(root, files):
    for name, data in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode())


class Capture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        base = Path(self.temp.name)
        self.root, self.core = base / "checkout", base / "core"
        self.root.mkdir()
        git(self.root, "init", "-q")
        write(self.root, {"src/main.cpp": "app", "LICENSE": "project license",
                          "platformio.ini": "[crosspoint]\nversion = 1.3.3\n", "partitions_x4c.csv": "table"})
        commit(self.root)
        sdk = self.root / x4c_source.x4c.SDK_PATH
        sdk.mkdir()
        git(sdk, "init", "-q")
        write(sdk, {"LICENSE": "sdk license", "NOTICE": "sdk notice", "libs/driver.cpp": "driver"})
        commit(sdk)
        write(self.root, {
            "platformio.local.ini": "[crosspoint]\nx4c_ota_build = 1801\n",
            ".pio/libdeps/x4c_zh_tw_custom/Lib/LICENSE": "dependency license",
            ".pio/libdeps/x4c_zh_tw_custom/Lib/src/lib.cpp": "patched dependency",
            ".pio/libdeps/x4c_zh_tw_custom/BoardConfig.pio-link": "link"})
        write(self.core / "packages", {
            "framework-arduinoespressif32/package.json": '{"version": "3.3.0"}',
            "framework-arduinoespressif32/cores/esp32/main.cpp": "core",
            "framework-arduinoespressif32-libs/package.json": '{"version": "5.5.0"}',
            "framework-arduinoespressif32-libs/versions.txt": "esp-idf: v5.5",
            "framework-arduinoespressif32-libs/esp32s3/include/sdkconfig.h": "s3 config",
            "framework-arduinoespressif32-libs/esp32s3/lib/libesp.a": "binary",
            "framework-arduinoespressif32-libs/esp32c3/include/sdkconfig.h": "c3 config"})
        self.firmware = fake_image(channel=b"orbitink-x4c-nightly")
        self.tar = base / "x4c.tar.gz"
        release.package_firmware(self.tar, self.firmware)
        self.pointers = {"freeink-sdk": "1" * 40, x4c_source.x4c.SDK_PATH: x4c_source.x4c.SDK_PIN}
        self.report = base / "last-release.json"
        self.write_report()
        self.snap = {"head": HEAD, "describe": DESCRIBE, "pointers": dict(self.pointers), "configs": {}}
        for patcher in (patch.object(x4c_source, "PROJECT_PATHS", ["src", "LICENSE", "platformio.ini"]),
                        patch.object(x4c_source, "X4C_PATHS", ["partitions_x4c.csv"]),
                        patch.object(x4c_source.x4c, "snapshot", side_effect=lambda root: dict(self.snap))):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.out = base / "out/corresponding-source.tar.gz"

    def write_report(self, **change):
        self.report.write_text(json.dumps({
            "commit": HEAD, "sdk_pointers": self.pointers, "tar": str(self.tar),
            "tar_sha256": hashlib.sha256(self.tar.read_bytes()).hexdigest(),
            "firmware_sha256": hashlib.sha256(self.firmware).hexdigest(), **change}))

    def prepare(self):
        return x4c_source.prepare(self.root, self.report, HEAD, self.out, self.core)

    def test_archive_holds_exact_inputs_and_binds_to_the_guarded_image(self):
        record = self.prepare()
        with tarfile.open(self.out) as archive:
            names = set(archive.getnames())
            provenance = json.load(archive.extractfile("SOURCE-PROVENANCE.json"))
        for name in ("project/src/main.cpp", "project/partitions_x4c.csv", "freeink-sdk-x4c/libs/driver.cpp",
                     "dependencies/Lib/src/lib.cpp", "build-inputs/project/platformio.local.ini",
                     "packages/framework-arduinoespressif32/cores/esp32/main.cpp",
                     "packages/framework-arduinoespressif32-libs/versions.txt",
                     "packages/framework-arduinoespressif32-libs/esp32s3/include/sdkconfig.h"):
            self.assertIn(name, names)
        for name in ("packages/framework-arduinoespressif32-libs/esp32s3/lib/libesp.a",
                     "packages/framework-arduinoespressif32-libs/esp32c3/include/sdkconfig.h",
                     "dependencies/BoardConfig.pio-link"):
            self.assertNotIn(name, names)
        self.assertFalse(any(name.startswith("freeink-sdk/") for name in names))
        self.assertEqual((provenance["board"], provenance["target"], provenance["commit"]), ("x4c", "x4c-zh-TW", HEAD))
        self.assertEqual(provenance["sdk_pointers"], self.pointers)
        self.assertEqual(provenance["packages"]["framework-arduinoespressif32-libs"], "5.5.0")
        self.assertEqual((record["commit"], record["board"], record["firmware_sha256"]),
                         (HEAD, "x4c", hashlib.sha256(self.firmware).hexdigest()))
        # The X4C delivery assembler accepts exactly this archive with this record.
        notices = assembler.source_notices(self.out, HEAD, record, required={
            "freeink-sdk-x4c/LICENSE", "freeink-sdk-x4c/NOTICE", "dependencies/Lib/LICENSE", "project/LICENSE"})
        self.assertEqual(notices["licenses/freeink-sdk-x4c/NOTICE"], b"sdk notice")
        with self.assertRaisesRegex(ValueError, "missing source license"):
            assembler.source_notices(self.out, HEAD, record, required=x4c_source.REQUIRED_NOTICES)

    def test_required_notices_follow_the_x4c_sdk_pin(self):
        self.assertIn("freeink-sdk-x4c/LICENSE", x4c_source.REQUIRED_NOTICES)
        self.assertFalse(any(name.startswith("freeink-sdk/") for name in x4c_source.REQUIRED_NOTICES))
        x4c_only = {"dependencies/SdFat/LICENSE.md",
                    "freeink-sdk-x4c/libs/font/FreeInkFont/third_party/freetype/LICENSE.TXT",
                    "freeink-sdk-x4c/libs/font/FreeInkFont/third_party/freetype/FTL.TXT"}
        self.assertTrue(x4c_only <= x4c_source.REQUIRED_NOTICES)
        self.assertEqual(len(x4c_source.REQUIRED_NOTICES), len(assembler.REQUIRED_NOTICES) + len(x4c_only))
        # The SDK notices exist at the pinned X4C SDK revision (checked when the submodule is present).
        sdk = Path(__file__).resolve().parent.parent / x4c_source.x4c.SDK_PATH
        if (sdk / ".git").exists():
            tracked = set(subprocess.check_output(["git", "ls-tree", "-r", "--name-only", "HEAD"], cwd=sdk,
                                                  text=True).splitlines())
            for name in x4c_source.REQUIRED_NOTICES:
                if name.startswith("freeink-sdk-x4c/"):
                    self.assertIn(name.split("/", 1)[1], tracked)

    def test_ftl_is_copied_into_the_delivery_licenses_despite_its_name(self):
        write(self.root / x4c_source.x4c.SDK_PATH, {"third_party/freetype/FTL.TXT": "FreeType License"})
        commit(self.root / x4c_source.x4c.SDK_PATH)
        record = self.prepare()
        notices = assembler.source_notices(self.out, HEAD, record,
                                           required={"freeink-sdk-x4c/third_party/freetype/FTL.TXT"})
        self.assertEqual(notices["licenses/freeink-sdk-x4c/third_party/freetype/FTL.TXT"], b"FreeType License")
        # The generic X3 notice scan alone would not have picked it up.
        self.assertNotIn("licenses/freeink-sdk-x4c/third_party/freetype/FTL.TXT",
                         assembler.source_notices(self.out, HEAD, record, required=set()))

    def test_stale_or_foreign_inputs_write_nothing(self):
        cases = {
            "report for another commit": lambda: self.write_report(commit="b" * 40),
            "other X4C SDK pin": lambda: self.snap["pointers"].update({x4c_source.x4c.SDK_PATH: "2" * 40}),
            "tar replaced after the build": lambda: self.write_report(tar_sha256="0" * 64),
            "missing dependency tree": lambda: subprocess.run(
                ["rm", "-rf", str(self.root / ".pio/libdeps")], check=True),
        }
        for name, mutate in cases.items():
            with self.subTest(name):
                mutate()
                with self.assertRaises((ValueError, release.ReleaseError)):
                    self.prepare()
                self.assertFalse(self.out.exists())
            self.setUp()

    def test_input_changing_during_capture_removes_the_archive(self):
        captures = iter([{"schema": 1, "files": {}}])
        real = x4c_source.capture
        with patch.object(x4c_source, "capture", side_effect=lambda root, core: next(captures, None)
                          or real(root, core)):
            with self.assertRaisesRegex(ValueError, "changed during capture"):
                self.prepare()
        self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()
