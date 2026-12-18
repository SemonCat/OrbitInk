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
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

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
        doc_path = ROOT / "freeink-sdk-x4c/docs/xteink-x4c-support.md"
        if not doc_path.is_file():
            # X3-only checkout: the X4C SDK is optional there (release_x3_zh_tw.X3_UNUSED_SUBMODULES).
            self.skipTest("freeink-sdk-x4c not checked out (git submodule update --init --recursive)")
        doc = doc_path.read_text()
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


LATEST = "https://github.com/SemonCat/OrbitInk/releases/latest/download/"
NIGHTLY = "https://github.com/SemonCat/OrbitInk/releases/download/nightly/"


def ota_urls(env):
    urls = {}
    for line in ini_lines(env):
        m = re.match(r'-D(CROSSFADE_OTA_(?:[A-Z_]+_URL|RELEASE_PREFIX))=\\"([^"\\]+)\\"$', line)
        if m:
            urls[m.group(1)] = m.group(2)
    return urls


class SharedLatestEndpoints(unittest.TestCase):
    """Both boards read one Latest / nightly release, each its own manifest file (CrossPoint 2.1)."""

    def test_x3_reads_manifest_json_and_keeps_the_legacy_signed_prefix(self):
        self.assertEqual(ota_urls("x3_zh_tw_custom"), {
            "CROSSFADE_OTA_MANIFEST_URL": LATEST + "manifest.json",
            "CROSSFADE_OTA_RELEASE_PREFIX": "https://github.com/SemonCat/BookOrbit-X3/releases/download/",
        })
        header = (ROOT / "src/network/OtaChannel.h").read_text()
        nightly = re.search(r'#define CROSSFADE_OTA_NIGHTLY_MANIFEST_URL "([^"]+)"', header).group(1)
        self.assertEqual(nightly, NIGHTLY + "manifest.json")

    def test_x4c_reads_manifest_x4c_json_in_the_same_releases(self):
        urls = ota_urls("x4c_zh_tw_custom")
        self.assertEqual(urls, {
            "CROSSFADE_OTA_MANIFEST_URL": LATEST + "manifest-x4c.json",
            "CROSSFADE_OTA_NIGHTLY_MANIFEST_URL": NIGHTLY + "manifest-x4c.json",
            "CROSSFADE_OTA_RELEASE_PREFIX": "https://github.com/SemonCat/OrbitInk/releases/download/",
        })
        for url in urls.values():
            self.assertNotIn("BookOrbit-X3", url)
            self.assertFalse(url.endswith("/manifest.json"), url)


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
        good = ("40000000 R esp_app_desc\n40000010 T __wrap_panic_print_backtrace\n40000020 T __wrap_panic_abort\n"
                "40000040 T verifyRollbackLater\n")
        rel.verify_symbols(good)
        for bad in (good.replace(" R esp_app_desc", " W esp_app_desc"),
                    good + "40000030 T __wrap_bootloader_common_check_efuse_blk_validity\n",
                    good.replace("40000020 T __wrap_panic_abort\n", ""),
                    good.replace("T verifyRollbackLater", "W verifyRollbackLater"),  # Arduino weak default only
                    good.replace("40000040 T verifyRollbackLater\n", ""),
                    good + "40000050 T verifyRollbackLater\n"):
            with self.assertRaises(ReleaseError):
                rel.verify_symbols(bad)


class BuildFailureDiagnostics(unittest.TestCase):
    """A failed guarded build reports its first real error and a short tail, bounded and inert."""

    NOISE = [f"Compiling .pio/build/x4c_zh_tw_custom/lib0{i}/x{i}.cpp.o" for i in range(60)]

    def lines(self, summary):
        return summary.splitlines()

    def test_first_compiler_error_with_context_not_the_later_scons_line(self):
        log = "\n".join(self.NOISE + [
            "In file included from src/main.cpp:4:",
            "lib/EpdFont/EpdFont.h:12:10: fatal error: freetype/ft2build.h: No such file or directory",
            "compilation terminated.",
            "*** [.pio/build/x4c_zh_tw_custom/src/main.cpp.o] Error 1",
            "========================= [FAILED] Took 68.21 seconds ========================="])
        summary = rel.build_failure_summary(log)
        self.assertIn("first error at log line 62 of 65:", summary)
        self.assertIn("  | lib/EpdFont/EpdFont.h:12:10: fatal error: freetype/ft2build.h", summary)
        self.assertIn("  | In file included from src/main.cpp:4:", summary)  # context before
        self.assertIn("[FAILED] Took 68.21 seconds", summary)
        self.assertNotIn("last ", summary)  # the tail is already inside the context: no repeats
        self.assertEqual(summary.count("fatal error"), 1)

    def test_platformio_linker_and_extra_script_failures_are_recognized(self):
        cases = {
            "Error: Unknown board ID 'esp32-s3-devkitc1-n16r8'": "Unknown board ID",
            "UnknownPackageError: Could not find the package with 'toolchain-xtensa-esp-elf' requirements":
                "UnknownPackageError",
            "/x/ld: firmware.elf: undefined reference to `verifyRollbackLater'": "undefined reference",
            "/x/ld: region `iram0_0_seg' overflowed by 12 bytes": "overflowed",
            "Traceback (most recent call last):": "Traceback",
            "[x4c-upload-guard] REFUSED: upload for [env:x4c_zh_tw_custom].": "REFUSED",
            "src/a.cpp:3:7: error: 'foo' was not declared in this scope": "'foo' was not declared",
        }
        for line, expected in cases.items():
            with self.subTest(line):
                summary = rel.build_failure_summary("\n".join(self.NOISE + [line, "after"]))
                first = self.lines(summary)[1]
                self.assertTrue(first.startswith("  | "), summary)
                self.assertIn(f"first error at log line 61 of 62:", summary)
                self.assertIn(expected, summary)

    def test_unrecognized_failure_still_shows_a_bounded_tail(self):
        summary = rel.build_failure_summary("\n".join(self.NOISE))
        lines = self.lines(summary)
        self.assertEqual(lines[0], "no compiler/PlatformIO error line recognized in 60 log lines")
        self.assertEqual(lines[1], f"last {rel.DIAG_TAIL} log lines:")
        self.assertEqual(lines[2:], ["  | " + line for line in self.NOISE[-rel.DIAG_TAIL:]])
        self.assertEqual(rel.build_failure_summary(""), "no compiler/PlatformIO error line recognized in 0 log lines")

    def test_output_is_bounded_and_cannot_issue_workflow_commands_or_leak_keys(self):
        hostile = [
            "::add-mask::x", "::set-output name=build::1", "::stop-commands::token", "##[error]fake",
            "\x1b[31msrc/a.cpp:1:1: error: red\x1b[0m", "carriage\rreturn ::warning::x", "bell\x07 and\x00nul",
            "token ghp_" + "A" * 36, "-----BEGIN EC PRIVATE KEY-----", "x" * 5000,
        ]
        log = "\n".join(hostile + ["y" * 5000] * 500)
        summary = rel.build_failure_summary(log)
        self.assertLessEqual(len(summary), rel.DIAG_TOTAL_CHARS + 200)
        self.assertLessEqual(len(self.lines(summary)), 2 + rel.DIAG_BEFORE + rel.DIAG_AFTER + 1 + rel.DIAG_TAIL + 1)
        for line in self.lines(summary):
            self.assertTrue(line.startswith(("  | ", "first error", "last ", "no compiler")), line)
            self.assertLessEqual(len(line), len(rel.DIAG_PREFIX) + rel.DIAG_LINE_CHARS)
            self.assertTrue(line.isprintable(), repr(line))
        self.assertIn("  | src/a.cpp:1:1: error: red", summary)  # ANSI colour removed before matching
        for secret in ("PRIVATE KEY", "ghp_AAAA", "##["):
            self.assertNotIn(secret, summary)
        self.assertIn("[redacted]", summary)

    def test_legacy_workflow_commands_are_neutralized_anywhere_in_a_line(self):
        log = "\n".join(self.NOISE + [
            "src/a.cpp:1:1: error: see ##[error]fake and ###[group]x",
            "note: \x1b[0m#\x1b[0m#[set-output name=a]b",  # becomes "##[" only after ANSI cleanup
            "tail ##[endgroup]"])
        summary = rel.build_failure_summary(log)
        self.assertNotIn("##[", summary)
        self.assertIn("see # #[error]fake", summary)
        self.assertIn("# #[set-output", summary)

    def test_private_key_blocks_are_masked_before_the_excerpt_is_chosen(self):
        body = [f"PLACEHOLDERKEYBODY{i:02d}" for i in range(30)]
        header, footer = "-----BEGIN EC PRIVATE KEY-----", "-----END EC PRIVATE KEY-----"
        cases = {
            # The key starts long before the context window; its body lines fall inside the window.
            "complete block before the error": self.NOISE + [header, *body, footer, "after footer",
                                                             "src/a.cpp:1:1: error: boom"],
            "block inside the tail": self.NOISE + ["src/a.cpp:1:1: error: boom", header, *body, footer],
            "missing footer": self.NOISE + ["src/a.cpp:1:1: error: boom", *self.NOISE, header, *body],
            "single line with prefix": self.NOISE + [f"echo {header}PLACEHOLDERKEYBODYXX{footer} done",
                                                     "src/a.cpp:1:1: error: boom"],
            "ANSI and NUL in the header": self.NOISE + ["\x1b[0m-----BEGIN\x00PRIVATE KEY-----", *body,
                                                        "-----END PRIVATE KEY-----", "src/a.cpp:1:1: error: boom"],
        }
        for name, lines in cases.items():
            with self.subTest(name):
                summary = rel.build_failure_summary("\n".join(lines))
                self.assertNotIn("PLACEHOLDERKEYBODY", summary)
                self.assertNotIn("PRIVATE KEY-----", summary)
                self.assertIn("[redacted private key]", summary)
        self.assertIn("  | echo [redacted private key] done",
                      rel.build_failure_summary("\n".join(cases["single line with prefix"])))
        summary = rel.build_failure_summary("\n".join(cases["complete block before the error"]))
        self.assertIn("  | after footer", summary)
        self.assertIn("first error at log line", summary)
        # Without a footer everything after the header stays masked, even a later error line.
        masked = rel.mask_private_keys(["ok", "", header, "x: error: hidden", "", "y"])
        self.assertEqual(masked, ["ok", "", *["[redacted private key]"] * 4])
        self.assertEqual(rel.mask_private_keys(["a", header, "b", footer, "", "c"]),
                         ["a", "[redacted private key]", "[redacted private key]", "[redacted private key]", "", "c"])

    def test_failed_build_raises_with_the_excerpt_and_keeps_the_full_log(self):
        with tempfile.TemporaryDirectory() as temporary:
            temp = Path(temporary)
            pio = temp / "pio"
            pio.write_text("#!/bin/sh\necho 'Compiling x.o'\n"
                           "echo 'src/main.cpp:9:1: error: expected unqualified-id before return'\n"
                           "echo '*** [x.o] Error 1'\nexit 1\n")
            pio.chmod(0o755)
            log = temp / "build.log"
            snap = {"head": HEAD}
            with patch.object(rel, "snapshot", return_value=snap), \
                    self.assertRaises(ReleaseError) as failure:
                rel.build(str(pio), temp, snap, log)
            message = str(failure.exception)
            self.assertTrue(message.startswith(f"pio run failed (exit 1); full log: {log}\n"))
            self.assertIn("  | src/main.cpp:9:1: error: expected unqualified-id", message)
            self.assertIn("Error 1", log.read_text())
            # A changed tree still wins over a build failure (no diagnostics for an untrusted build).
            with patch.object(rel, "snapshot", return_value={"head": "b" * 40}), \
                    self.assertRaisesRegex(ReleaseError, "changed during the build"):
                rel.build(str(pio), temp, snap, log)


class UploadGuard(unittest.TestCase):
    """USB flashing is refused for the X4C env (scripts/x4c_upload_guard.py)."""

    def setUp(self):
        import x4c_upload_guard as guard
        self.guard = guard

    def test_flashing_targets_are_refused_by_default(self):
        g = self.guard
        for target in ("upload", "uploadfs", "uploadfsota", "erase", "erase_upload"):
            self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", ["buildprog", target], {}), [target])
        # `pio test` / `pio debug` preload ask for "upload" alongside their own targets.
        self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", ["upload", "__test"], {}), ["upload"])
        self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", ["__debug", "upload"], {}), ["upload"])

    def test_builds_other_envs_and_exact_override_pass(self):
        g = self.guard
        self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", [], {}), [])
        self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", ["buildprog", "size", "download_fs"], {}), [])
        self.assertEqual(g.blocked_targets("x3_zh_tw_custom", ["upload"], {}), [])
        self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", ["upload"], {g.OVERRIDE_ENV: g.OVERRIDE_VALUE}), [])
        for wrong in ("1", "yes", g.OVERRIDE_VALUE.upper(), g.OVERRIDE_VALUE + " "):
            self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", ["upload"], {g.OVERRIDE_ENV: wrong}), ["upload"])

    def test_selftest_takes_the_refusal_path_without_a_flashing_target(self):
        g = self.guard
        self.assertEqual(g.blocked_targets("x4c_zh_tw_custom", [], {g.SELFTEST_ENV: "1"}), ["<selftest>"])

    def test_guard_runs_first_in_the_x4c_env(self):
        lines = ini_lines("x4c_zh_tw_custom")
        scripts = lines[lines.index("extra_scripts =") + 1:]
        self.assertEqual(scripts[0], "pre:scripts/x4c_upload_guard.py")
        self.assertIn("debug_load_mode = manual", lines)
        self.assertNotIn("x4c_upload_guard", rel.env_section(INI, "x3_zh_tw_custom"))


class StaticWiring(unittest.TestCase):
    def test_web_ota_and_recheck_chip_delegate_to_the_strict_flasher_value(self):
        info = (ROOT / "src/network/FirmwareDeviceInfo.cpp").read_text()
        self.assertRegex(info, r"uint16_t deviceChipId\(\)\s*\{\s*return firmware_flash::runningPartitionChipId\(\);\s*\}")
        flasher = (ROOT / "src/network/FirmwareFlasher.cpp").read_text()
        self.assertIn("esp_image::expectedChip(id, CONFIG_IDF_FIRMWARE_CHIP_ID, STRICT_CHIP)", flasher)
        for path in ("src/network/FirmwareStaging.cpp", "src/network/OtaUpdater.cpp", "src/network/CrossPointWebServer.cpp"):
            text = (ROOT / path).read_text()
            self.assertNotIn("ANY_CHIP", text, path)
            self.assertNotIn("runningPartitionChipId", text, path)  # one source: deviceChipId()

    def test_rollback_hook_is_strong_c_linkage_and_x4c_only(self):
        text = (ROOT / "src/platform/X4cOtaRollback.cpp").read_text()
        self.assertIn('extern "C" bool verifyRollbackLater() { return true; }', text)
        code = "\n".join(l for l in text.splitlines() if not l.startswith("//"))
        self.assertTrue(code.strip().startswith("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C"))
        main = (ROOT / "src/main.cpp").read_text()
        # setup()'s own confirmation stays the only one: pending-verify only, never on a panic boot.
        self.assertRegex(main, r"if \(!HalSystem::isRebootFromPanic\(\)\) \{[^}]*ESP_OTA_IMG_PENDING_VERIFY")
        self.assertEqual(main.count("esp_ota_mark_app_valid_cancel_rollback()"), 1)


if __name__ == "__main__":
    unittest.main()
