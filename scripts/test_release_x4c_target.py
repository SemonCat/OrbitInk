#!/usr/bin/env python3
"""Guards for the Xteink X4 Classic (X4C) target and its isolation from the X3 build.

    python3 -m unittest scripts/test_release_x4c_target.py

Static (no compiler): platformio.ini env text, partitions, the pinned X4C SDK and its documented
stock layout, host-test defines kept in sync with the env, and the image/ELF checks of
scripts/release_x4c_zh_tw.py on synthetic images.
"""

import configparser
import re
import struct
import subprocess
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import release_x4c_zh_tw as rel  # noqa: E402
from release_x3_zh_tw import ReleaseError  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
INI = (ROOT / "platformio.ini").read_text(encoding="utf-8")
HEAD = "a" * 40


def ini_lines(env):
    return [l.strip() for l in rel.env_section(INI, env).splitlines() if l.strip() and not l.strip().startswith(";")]


def fake_image(chip=0x0009, tags=(b"x4c",), channel=b"orbitink-x4c", target=b"x4c-zh-TW", head=HEAD,
               describe="v1-1-gaaaaaaa", version=b"1.3.3", size=300_000, extra=b""):
    img = bytearray(size)
    img[0] = 0xE9
    img[12:14] = struct.pack("<H", chip)
    img[32:36] = struct.pack("<I", 0xABCD5432)
    img[32 + 16:32 + 16 + len(describe)] = describe.encode()
    pos = 4096
    for lit in [b"CrossFade-OTA/" + channel + b"/" + target + b"/build=1100\0",
                b"CrossFade-ESP32-" + version + b"\0", b"CrossFade-HEAD:" + head.encode() + b"\0", extra] + \
               [b"CROSSPOINT-BOARD-V1:" + t + b";\0" for t in tags]:
        img[pos:pos + len(lit)] = lit
        pos += 256
    return bytes(img)


class EnvIsolation(unittest.TestCase):
    def test_committed_x4c_env_passes(self):
        rel.validate_x4c_ini(INI)

    def test_env_mutations_are_rejected(self):
        section = rel.env_section(INI)
        mutations = [
            ("board_build.mcu = esp32s3", "board_build.mcu = esp32s3\nextends = base"),
            ("board_build.mcu = esp32s3", "board_build.mcu = esp32s3\ncustom_sdkconfig = CONFIG_X=y"),
            ("-DFREEINK_DEVICE_X4CLASSIC=1", "-DFREEINK_DEVICE_X4CLASSIC=1\n  -DFREEINK_DEVICE_X3=1"),
            ("symlink://freeink-sdk-x4c/libs/hardware/BoardConfig", "symlink://freeink-sdk/libs/hardware/BoardConfig"),
            ("-DBOARD_HAS_PSRAM", "-DBOARD_HAS_PSRAM\n  -DFREEINK_CAP_USB_MSC=1"),
            ("board_build.partitions = partitions_x4c.csv", "board_build.partitions = partitions.csv"),
            ('-DCROSSFADE_OTA_TARGET=\\"x4c-zh-TW\\"', '-DCROSSFADE_OTA_TARGET=\\"x3-zh-TW\\"'),
        ]
        for old, new in mutations:
            self.assertIn(old, section, old)
            with self.assertRaises(ReleaseError, msg=new):
                rel.validate_x4c_ini(INI.replace(section, section.replace(old, new, 1)))

    def test_x3_env_is_untouched_by_the_port(self):
        lines = ini_lines("x3_zh_tw_custom")
        self.assertIn("extends = base", lines)
        self.assertIn("-DFREEINK_DEVICE_X3=1", lines)
        self.assertFalse(any("ORBITINK_TARGET_X4C" in l or "freeink-sdk-x4c" in l or "x4c" in l.lower() for l in lines))
        base = rel.env_section(INI.replace("[base]", "[env:base]"), "base")
        self.assertNotIn("freeink-sdk-x4c", base)
        self.assertIn("board_build.partitions = partitions.csv", base)
        self.assertIn("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y", base)
        cfg = configparser.ConfigParser(interpolation=None)
        cfg.read_string(INI)
        self.assertEqual(cfg.get("crosspoint", "x3_ota_channel"), "bookorbit-x3")
        self.assertEqual(cfg.get("crosspoint", "x4c_ota_channel"), "orbitink-x4c")

    def test_upload_bound_is_the_stock_slot(self):
        self.assertIn("board_upload.maximum_size = %d" % rel.STOCK_SLOT, ini_lines("x4c_zh_tw_custom"))


class Partitions(unittest.TestCase):
    def test_x4c_table_is_the_documented_stock_layout(self):
        rel.validate_partitions((ROOT / "partitions_x4c.csv").read_text())
        doc = (ROOT / "freeink-sdk-x4c/docs/xteink-x4c-support.md").read_text()
        for name, off in (("app0", 0x10000), ("app1", 0x7F0000), ("spiffs", 0xFD0000), ("coredump", 0xFE4000)):
            self.assertRegex(doc, rf"`{name}`\s+@\s+0x{off:X}\b")
        rows = rel.parse_partitions((ROOT / "partitions_x4c.csv").read_text())
        for prev, cur in zip(rows, rows[1:]):
            self.assertEqual(prev[3] + prev[4], cur[3], (prev, cur))  # contiguous, no overlap
        self.assertEqual(rows[-1][3] + rows[-1][4], 16 * 1024 * 1024)

    def test_generic_table_differs_and_is_unchanged(self):
        rows = rel.parse_partitions((ROOT / "partitions.csv").read_text())
        apps = {r[0]: (r[3], r[4]) for r in rows if r[1] == "app"}
        self.assertEqual(apps, {"app0": (0x10000, 0x640000), "app1": (0x650000, 0x640000)})
        self.assertNotEqual(apps["app1"][0], 0x7F0000)
        # The release cap is the smaller (generic) slot so one image fits either layout.
        self.assertEqual(rel.RELEASE_CAP, apps["app1"][1])
        self.assertLess(rel.RELEASE_CAP, rel.STOCK_SLOT)

    def test_firmware_never_writes_partition_table_or_hardcodes_offsets(self):
        for path in list((ROOT / "src").rglob("*.cpp")) + list((ROOT / "lib").rglob("*.cpp")):
            if "builtinFonts" in path.parts:
                continue
            text = path.read_text(errors="replace")
            for needle in ("0x8000", "0x7F0000", "0x650000", "esp_flash_write(", "spi_flash_write(",
                           "ESP_PARTITION_TYPE_ANY", "esp_efuse_write", "esp_efuse_burn"):
                if needle == "0x8000" and "esp_partition" not in text:
                    continue
                self.assertNotIn(needle, text, f"{path.relative_to(ROOT)} contains {needle}")


class SdkPin(unittest.TestCase):
    def test_gitmodules_and_gitlinks(self):
        modules = (ROOT / ".gitmodules").read_text()
        self.assertIn('[submodule "freeink-sdk-x4c"]', modules)
        self.assertEqual(modules.count("url = https://github.com/Free-Ink/freeink-sdk.git"), 2)
        try:
            tree = subprocess.check_output(["git", "ls-tree", "HEAD", "freeink-sdk", "freeink-sdk-x4c"], cwd=ROOT,
                                           text=True, stderr=subprocess.DEVNULL)
        except (OSError, subprocess.CalledProcessError):
            self.skipTest("not a git checkout")
        links = dict(reversed(line.split()[2:4]) for line in tree.splitlines())
        if "freeink-sdk-x4c" not in links:
            self.skipTest("gitlink not committed yet")
        self.assertEqual(links["freeink-sdk-x4c"], rel.SDK_PIN)
        self.assertEqual(links["freeink-sdk"], "566fce3d4fe45fdcf76853be788e4d497547b592")  # X3 pin unchanged


class HostDefinesInSync(unittest.TestCase):
    def test_cmake_x4c_test_uses_the_env_ota_values(self):
        cmake = (ROOT / "test/firmware_update/CMakeLists.txt").read_text()
        block = cmake.split("target_compile_definitions(FirmwareUpdateX4cTest", 1)[1].split(")", 1)[0]
        cmake_defs = dict(re.findall(r'(CROSSFADE_OTA_[A-Z_]+)=(\S+)', block))
        cfg = configparser.ConfigParser(interpolation=None)
        cfg.read_string(INI)
        env_defs = {}
        for line in ini_lines("x4c_zh_tw_custom"):
            m = re.match(r'-D(CROSSFADE_OTA_[A-Z_]+)=(.+)$', line)
            if m:
                value = m.group(2).replace('\\"', '"')
                value = value.replace("${crosspoint.x4c_ota_build}", cfg.get("crosspoint", "x4c_ota_build"))
                value = value.replace("${crosspoint.x4c_ota_channel}", '"%s"' % cfg.get("crosspoint", "x4c_ota_channel")
                                      if not value.startswith('"') else cfg.get("crosspoint", "x4c_ota_channel"))
                env_defs[m.group(1)] = value
        self.assertEqual(cmake_defs, env_defs)
        self.assertIn("ORBITINK_TARGET_X4C=1", block)


class ImageChecks(unittest.TestCase):
    def check(self, img, describe="v1-1-gaaaaaaa"):
        return rel.verify_x4c_image(img, HEAD, describe, "1.3.3")

    def test_good_image(self):
        info = self.check(fake_image())
        self.assertEqual(info["identity"]["target"], "x4c-zh-TW")
        self.assertEqual(info["board_tags"], ["x4c"])
        self.assertEqual(self.check(fake_image(channel=b"orbitink-x4c-nightly"))["identity"]["channel"],
                         "orbitink-x4c-nightly")

    def test_rejections(self):
        bad = [
            fake_image(chip=0x0005),                       # C3 image
            fake_image(tags=()),                           # board tag missing (linker GC'd it)
            fake_image(tags=(b"x4c", b"x4pro")),          # conflicting tags
            fake_image(tags=(b"x4pro",)),                  # other S3 board
            fake_image(channel=b"bookorbit-x3", target=b"x3-zh-TW"),
            fake_image(extra=b"CrossFade-OTA/bookorbit-x3/x3-zh-TW/build=2\0"),
            fake_image(head="b" * 40),                     # built from another commit
            fake_image(extra=b"CrossFade-HEAD:" + b"c" * 40 + b"\0"),
            fake_image(version=b"1.3.3-x4c"),              # suffixed runtime version
            fake_image(size=rel.RELEASE_CAP + 1),          # does not fit the generic slot
        ]
        for i, img in enumerate(bad):
            with self.assertRaises(ReleaseError, msg=i):
                self.check(img)
        with self.assertRaises(ReleaseError):
            self.check(fake_image(describe="v1-1-gaaaaaaa-dirty"), describe="v1-1-gaaaaaaa-dirty")

    def test_symbols(self):
        good = "40000000 R esp_app_desc\n40000010 T __wrap_panic_print_backtrace\n40000020 T __wrap_panic_abort\n"
        rel.verify_symbols(good)
        for bad in (good.replace(" R esp_app_desc", " W esp_app_desc"),
                    good + "40000030 T __wrap_bootloader_common_check_efuse_blk_validity\n",
                    good.replace("40000020 T __wrap_panic_abort\n", "")):
            with self.assertRaises(ReleaseError):
                rel.verify_symbols(bad)


if __name__ == "__main__":
    unittest.main()
