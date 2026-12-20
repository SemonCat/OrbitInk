"""Pinned OrbitInk Kai inputs of the paired Nightly (the full asset and its UI subset): offline,
synthetic pins, never a firmware build.

Optional real-data checks (skipped unless set): ORBITINK_KAI_SOURCE=<OrbitInk-1.4.0-x3.bin>,
ORBITINK_KAI_X4C_SOURCE=<OrbitInk-1.4.0-x4c.bin>, ORBITINK_KAI_REFERENCE=<OrbitInkKai-a6dffac61a87.oief>
(the last one also runs the UI subset checks: repeated derivation, the committed pin, glyph by glyph
equality with the full asset, and, with a host C++ compiler, the firmware parser and decoder).
"""

import contextlib
import hashlib
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import orbitink_kai as kai
import release_x3_zh_tw as release_x3
import release_x4c_zh_tw as release_x4c
import x3_ota_source_inputs
from test_make_ota_manifest import fake_firmware, fake_x4c_firmware

ROOT = Path(__file__).resolve().parent.parent
REAL_UI_PIN = json.loads((ROOT / kai.UI_PIN_PATH).read_text(encoding="utf-8"))
META = {"master_ppem": 44, "upem": 1000, "ascender": 880, "descender": -120, "line_height": 1000,
        "name": b"OrbitInkKai".ljust(16, b"\0")}
PROBS = struct.pack("<4096H", *((i * 7) % 4094 + 1 for i in range(4096)))
BASE_CODEPOINTS = (0x20, *range(0x41, 0x5B), 0x3002, 0x5B9A, 0x66F8, 0x8A2D, 0xFF0C, 0x1F600)


def synthetic_glyphs():
    """Glyphs of a small stand-in for the 1 MB asset: blank space, varied boxes and advances, one
    supplementary-plane glyph, and a second magic inside a stream (several candidates in an image)."""
    glyphs = {}
    for n, cp in enumerate(BASE_CODEPOINTS):
        if cp == 0x20:
            glyphs[cp] = (0, 0, 0, 0, 250, b"")
            continue
        w, h = 8 + n % 30, 10 + n % 25
        stream = bytes((cp * 31 + i * 17) & 0xFF for i in range(20 + n)) + (b"OIEF" if cp == 0x5B9A else b"")
        glyphs[cp] = (w, h, n % 5 - 2, h - 3, 500 + 100 * (n % 4), stream)
    return glyphs


ASSET = kai.build_oief(META, PROBS, synthetic_glyphs())
ASSET_SHA256 = hashlib.sha256(ASSET).hexdigest()
# Its UI subset: what the fixture translations (write_ui_sources) derive.
# (the ASCII, CJK punctuation and fullwidth blocks as far as the base has them, plus 設): not 定, 書
# or the supplementary-plane glyph.
UI_CODEPOINTS = (0x20, *range(0x41, 0x5B), 0x3002, 0x8A2D, 0xFF0C)
UI_ASSET = kai.subset_asset(ASSET, UI_CODEPOINTS)
UI_ASSET_SHA256 = hashlib.sha256(UI_ASSET).hexdigest()
UI_ASSET_NAME = f"OrbitInkKai-{UI_ASSET_SHA256[:12]}.oief"
SOURCE = b"\xe9" + b"\0" * 999 + b"OIEF not the asset" + b"\0" * 2000 + ASSET + b"\xff" * 3000
SOURCE_OFFSET = SOURCE.index(ASSET)
REAL_ASSET_SHA256 = "a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9"


def synthetic_pin():
    """Point every pinned constant at ASSET/SOURCE and the UI pin at UI_ASSET (the licence pin stays
    the real one)."""
    return patch.multiple(kai, ASSET_SHA256=ASSET_SHA256, ASSET_SIZE=len(ASSET),
                          ASSET_NAME=f"OrbitInkKai-{ASSET_SHA256[:12]}.oief",
                          SOURCE_SHA256=hashlib.sha256(SOURCE).hexdigest(), SOURCE_SIZE=len(SOURCE),
                          SOURCE_OFFSET=SOURCE_OFFSET, UI_ASSET_SHA256=UI_ASSET_SHA256,
                          UI_ASSET_SIZE=len(UI_ASSET), UI_ASSET_NAME=UI_ASSET_NAME, UI_CODEPOINTS=UI_CODEPOINTS)


def write_ui_sources(root, zh='STR_SETTINGS_TITLE: "設AB"\n', en='STR_SETTINGS_TITLE: "Settings"\n'):
    """Translation files of a fixture checkout; with no src/ or lib/ they alone add to the blocks."""
    for name, text in zip(kai.UI_TRANSLATIONS, (zh, en)):
        (Path(root) / name).parent.mkdir(parents=True, exist_ok=True)
        (Path(root) / name).write_text(text, encoding="utf-8")


def flip(data, index=-1):
    data = bytearray(data)
    data[index] ^= 1
    return bytes(data)


def with_asset(image, offset=60000, asset=ASSET):
    image = bytearray(image)
    image[offset:offset + len(asset)] = asset
    return bytes(image)


def with_ui_asset(image, offset=60000):
    return with_asset(image, offset, UI_ASSET)


def nightly_image(board, build=1801, embedded=True):
    """A Nightly identity image; embedded: with the UI subset (never the full asset)."""
    image = (fake_x4c_firmware(build=build, channel="orbitink-x4c-nightly") if board == "x4c"
             else fake_firmware(build=build).replace(b"bookorbit-x3", b"orbitink-x3-nightly"))
    return with_ui_asset(image) if embedded else image


class PinnedInput(unittest.TestCase):
    def setUp(self):
        pin = synthetic_pin()
        pin.start()
        self.addCleanup(pin.stop)
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name)

    def test_real_pin_is_the_public_immutable_release_asset(self):
        pin = {name: getattr(kai, name) for name in ("SOURCE_URL",)}
        self.assertEqual(pin["SOURCE_URL"], "https://github.com/SemonCat/OrbitInk/releases/download/"
                                            "orbitink-b3501/OrbitInk-1.4.0-x3.bin")
        self.assertNotIn("latest", pin["SOURCE_URL"])
        text = (ROOT / "scripts/orbitink_kai.py").read_text()
        for value in ("aa367b5ec95bf2e541dbb1ed7472a19f110bc568f409a62e061456394b0f3513",
                      REAL_ASSET_SHA256, "SOURCE_SIZE = 6392896", "ASSET_SIZE = 1092536",
                      "SOURCE_OFFSET = 259432"):
            self.assertIn(value, text)

    def test_extract_verifies_the_whole_source_first_then_the_exact_asset(self):
        self.assertEqual(kai.extract(SOURCE), ASSET)
        corrupt = bytearray(SOURCE)
        corrupt[-1] ^= 1  # outside the asset: the whole-file digest still refuses it
        for bad in (bytes(corrupt), SOURCE[:-1], SOURCE + b"\0", b""):
            with self.subTest(size=len(bad)), self.assertRaisesRegex(kai.KaiError, "not the pinned"):
                kai.extract(bad)

    def test_source_whose_asset_moved_or_differs_is_refused(self):
        for source in (b"\0" + SOURCE[:-1], SOURCE.replace(ASSET, flip(ASSET))):
            with self.subTest(), patch.object(kai, "SOURCE_SHA256", hashlib.sha256(source).hexdigest()), \
                    self.assertRaisesRegex(kai.KaiError, "holds the asset at"):
                kai.extract(source)

    def test_cli_extract_and_fetch_write_only_the_verified_asset_outside_the_checkout(self):
        source = self.temp / "OrbitInk-1.4.0-x3.bin"
        source.write_bytes(SOURCE)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(kai.main(["extract", "--source", str(source), "--out-dir", str(self.temp / "a")]), 0)
        written = Path(out.getvalue().strip())
        self.assertEqual((written.name, written.read_bytes()), (kai.ASSET_NAME, ASSET))
        # Idempotent with identical bytes; a different file at that name is refused.
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(kai.main(["extract", "--source", str(source), "--out-dir", str(self.temp / "a")]), 0)
        written.write_bytes(flip(ASSET))
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(kai.main(["extract", "--source", str(source), "--out-dir", str(self.temp / "a")]), 1)
        with patch.object(kai, "download", return_value=SOURCE), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(kai.main(["fetch", "--out-dir", str(self.temp / "b")]), 0)
        self.assertEqual((self.temp / "b" / kai.ASSET_NAME).read_bytes(), ASSET)
        error = io.StringIO()
        with patch.object(kai, "download", return_value=SOURCE[:-1] + b"\1"), contextlib.redirect_stderr(error):
            self.assertEqual(kai.main(["fetch", "--out-dir", str(self.temp / "c")]), 1)
        self.assertIn("nothing extracted", error.getvalue())
        self.assertFalse((self.temp / "c").exists())
        with contextlib.redirect_stderr(io.StringIO()):  # never into the source tree
            self.assertEqual(kai.main(["extract", "--source", str(source), "--out-dir", str(ROOT / "dist/kai")]), 1)
        self.assertFalse((ROOT / "dist/kai").exists())

    def test_download_refuses_a_non_https_redirect(self):
        response = SimpleNamespace(geturl=lambda: "http://example.invalid/x3.bin", read=lambda n: SOURCE)

        class Response:
            def __enter__(self):
                return response

            def __exit__(self, *exc):
                return False

        with patch.object(kai.urllib.request, "urlopen", return_value=Response()) as urlopen, \
                self.assertRaisesRegex(kai.KaiError, "non-HTTPS"):
            kai.download()
        self.assertEqual(urlopen.call_args.args[0].full_url, kai.SOURCE_URL)

    def test_asset_file_must_be_exact_named_and_outside_the_checkout(self):
        good = kai.write_asset(ASSET, self.temp / "assets", ROOT)
        self.assertEqual(kai.verify_asset_file(good, ROOT)[1], ASSET)
        renamed = self.temp / "OrbitInkKai-000000000000.oief"
        renamed.write_bytes(ASSET)
        corrupt = self.temp / "corrupt" / kai.ASSET_NAME
        corrupt.parent.mkdir()
        corrupt.write_bytes(flip(ASSET))
        truncated = self.temp / "truncated" / kai.ASSET_NAME
        truncated.parent.mkdir()
        truncated.write_bytes(ASSET[:-1])
        for path in (renamed, corrupt, truncated, self.temp / "missing" / kai.ASSET_NAME):
            with self.subTest(path=path), self.assertRaises(kai.KaiError):
                kai.verify_asset_file(path, ROOT)
        with self.assertRaisesRegex(kai.KaiError, "inside"):
            kai.verify_asset_file(good, self.temp)

    def test_firmware_must_contain_the_asset_exactly_once(self):
        image = with_asset(nightly_image("x3", embedded=False))  # the full asset (1.4.0, Nightly <= 4501)
        self.assertEqual(kai.require_embedded(image), 60000)
        twice = with_asset(image, 120000)
        corrupt = bytearray(image)
        corrupt[60000 + len(ASSET) // 2] ^= 1
        truncated = image[:60000 + len(ASSET) - 1]
        for name, bad in (("plain", nightly_image("x3", embedded=False)), ("twice", twice),
                          ("corrupt", bytes(corrupt)), ("truncated", truncated), ("empty", b""),
                          ("UI subset only", nightly_image("x3"))):
            with self.subTest(name), self.assertRaisesRegex(kai.KaiError, "exactly once"):
                kai.require_embedded(bad)
        kai.require_plain(nightly_image("x3", embedded=False))
        for name, bad in (("full asset", image), ("UI subset", nightly_image("x3"))):
            with self.subTest(name), self.assertRaisesRegex(kai.KaiError, "without the deliberate"):
                kai.require_plain(bad)
        firmware = self.temp / "firmware.bin"
        firmware.write_bytes(nightly_image("x4c", embedded=False))
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(kai.main(["check-firmware", "--firmware", str(firmware)]), 1)

    def test_nightly_firmware_holds_the_ui_subset_exactly_once_and_never_the_full_asset(self):
        image = nightly_image("x3")
        self.assertEqual(kai.require_nightly_embedded(image), 60000)
        corrupt = bytearray(image)
        corrupt[60000 + len(UI_ASSET) // 2] ^= 1
        for name, bad, message in (
                ("plain", nightly_image("x3", embedded=False), "exactly once"),
                ("twice", with_ui_asset(image, 120000), "exactly once"),
                ("corrupt", bytes(corrupt), "exactly once"),
                ("truncated", image[:60000 + len(UI_ASSET) - 1], "exactly once"),
                ("full asset only", with_asset(nightly_image("x3", embedded=False)), "exactly once"),
                ("full asset as well", with_asset(image, 120000), "links the full")):
            with self.subTest(name), self.assertRaisesRegex(kai.KaiError, message):
                kai.require_nightly_embedded(bad)
        firmware = self.temp / "firmware.bin"
        for data, code in ((image, 0), (with_asset(image, 120000), 1), (nightly_image("x3", embedded=False), 1)):
            firmware.write_bytes(data)
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(kai.main(["check-firmware", "--nightly", "--firmware", str(firmware)]), code)

    def test_release_check_is_nightly_only_and_plain_builds_stay_plain(self):
        for board in ("x3", "x4c"):
            record = kai.release_check(nightly_image(board), board, True)
            self.assertEqual(record, kai.nightly_provenance(60000))
            kai.require_nightly_provenance({"embedded_font": record}, "record")
            self.assertIsNone(kai.release_check(nightly_image(board, embedded=False), board, False))
            stable = (with_ui_asset(fake_x4c_firmware()) if board == "x4c" else with_ui_asset(fake_firmware()))
            other = "x4c" if board == "x3" else "x3"
            full_only = with_asset(nightly_image(board, embedded=False))
            for name, image, check_board in (("stable identity", stable, board),
                                             ("other board", nightly_image(other), board),
                                             ("plain nightly", nightly_image(board, embedded=False), board),
                                             ("full asset instead of the subset", full_only, board),
                                             ("full asset as well", with_asset(nightly_image(board), 120000), board)):
                with self.subTest(board=board, case=name), self.assertRaises(kai.KaiError):
                    kai.release_check(image, check_board, True)
            for image in (nightly_image(board), full_only):
                with self.assertRaises(kai.KaiError):
                    kai.release_check(image, board, False)

    def test_provenance_records_the_pin_and_nothing_else(self):
        for record in (None, {}, {"embedded_font": None},
                       {"embedded_font": {**kai.provenance(), "source_sha256": "0" * 64}},
                       {"embedded_font": {**kai.provenance(), "extra": 1}}):
            with self.subTest(record=record), self.assertRaises(kai.KaiError):
                kai.require_provenance(record, "record")
        record = kai.provenance(7)
        kai.require_provenance({"embedded_font": record}, "record", 7)
        for offset in (8, None):
            if offset is None:  # an offset-free record does not satisfy an offset check
                stated = {"embedded_font": kai.provenance()}
                with self.assertRaises(kai.KaiError):
                    kai.require_provenance(stated, "record", 7)
            else:
                with self.assertRaises(kai.KaiError):
                    kai.require_provenance({"embedded_font": record}, "record", offset)
        self.assertNotIn("latest", json.dumps(record))
        self.assertEqual(record["reproduce"], kai.REPRODUCE)

    def test_nightly_provenance_names_the_subset_and_its_base(self):
        record = kai.nightly_provenance(7)
        self.assertEqual((record["asset"], record["asset_sha256"], record["asset_size"], record["glyph_count"]),
                         (UI_ASSET_NAME, UI_ASSET_SHA256, len(UI_ASSET), len(UI_CODEPOINTS)))
        self.assertEqual(record["base"], {k: v for k, v in kai.provenance().items() if k in record["base"]})
        self.assertEqual(set(record["base"]), {"asset", "asset_sha256", "asset_size", "source_url",
                                               "source_sha256", "source_size", "source_offset"})
        self.assertEqual((record["subset_pin"], record["reproduce"]), (kai.UI_PIN_PATH, kai.UI_REPRODUCE))
        kai.require_nightly_provenance({"embedded_font": record}, "record", 7)
        for bad in ({"embedded_font": kai.provenance(7)},  # the full-asset record of earlier Nightlies
                    {"embedded_font": {**record, "asset_sha256": ASSET_SHA256}},
                    {"embedded_font": {**record, "base": {**record["base"], "source_offset": 0}}},
                    {"embedded_font": {**record, "glyph_count": 1}}):
            with self.subTest(bad=bad), self.assertRaises(kai.KaiError):
                kai.require_nightly_provenance(bad, "record", 7)
        with self.assertRaises(kai.KaiError):
            kai.require_nightly_provenance({"embedded_font": record}, "record", 8)
        self.assertNotIn("latest", json.dumps(record))

    def test_license_pin_matches_the_reviewed_text_and_tamper_is_refused(self):
        data = kai.license_bytes(ROOT)
        text = data.decode()
        for required in ("OrbitInk Kai is a Modified Version of GuanKiapTsingKhai Version 1.20",
                         "Copyright 2022-2025 Tony Huang", 'Reserved Font Names "原俠" and "GuanKiap"',
                         "SIL OPEN FONT LICENSE Version 1.1", "renamed"):
            self.assertIn(required, text)
        root = self.temp / "root"
        (root / "licenses").mkdir(parents=True)
        with self.assertRaisesRegex(kai.KaiError, "missing"):
            kai.license_bytes(root)
        (root / kai.LICENSE_PATH).write_bytes(data.replace(b"Tony Huang", b"Someone Else"))
        with self.assertRaisesRegex(kai.KaiError, "reviewed licence"):
            kai.license_bytes(root)
        for bad in (None, b"", data + b"\n"):
            with self.assertRaises(kai.KaiError):
                kai.require_license(bad, "delivery")

    def test_nightly_channel_is_required_before_any_build(self):
        root = self.temp / "cfg"
        root.mkdir()
        (root / "platformio.ini").write_text("[crosspoint]\nx3_ota_channel = bookorbit-x3\n"
                                             "x4c_ota_channel = orbitink-x4c\n")
        for board in ("x3", "x4c"):
            with self.assertRaisesRegex(kai.KaiError, "only the"):
                kai.require_nightly_config(root, board)
        (root / "platformio.local.ini").write_text("[crosspoint]\nx3_ota_channel = orbitink-x3-nightly\n"
                                                   "x4c_ota_channel = orbitink-x4c-nightly\n")
        for board in ("x3", "x4c"):
            kai.require_nightly_config(root, board)

    def test_build_environment_marker_only_with_the_opt_in(self):
        stray = {"PATH": "/bin", kai.RELEASE_MARKER_ENV: kai.UI_ASSET_SHA256, kai.FONT_ENV: "/tmp/x.oief"}
        self.assertEqual(kai.build_environment(stray), {"PATH": "/bin", kai.FONT_ENV: "/tmp/x.oief"})
        # The marker names the UI subset's digest, never the full asset's.
        self.assertEqual(kai.build_environment({"PATH": "/bin"}, Path("/a/b.oief")),
                         {"PATH": "/bin", kai.FONT_ENV: "/a/b.oief", kai.RELEASE_MARKER_ENV: UI_ASSET_SHA256})

    @unittest.skipUnless(os.environ.get("ORBITINK_KAI_SOURCE"), "set ORBITINK_KAI_SOURCE to the public x3.bin")
    def test_real_public_image_yields_the_reference_asset(self):
        with patch.multiple(kai, **{name: getattr(REAL, name) for name in vars(REAL)}):
            asset = kai.extract(Path(os.environ["ORBITINK_KAI_SOURCE"]).read_bytes())
            self.assertEqual((len(asset), hashlib.sha256(asset).hexdigest()), (1092536, REAL_ASSET_SHA256))
            if os.environ.get("ORBITINK_KAI_REFERENCE"):
                self.assertEqual(asset, Path(os.environ["ORBITINK_KAI_REFERENCE"]).read_bytes())
            if os.environ.get("ORBITINK_KAI_X4C_SOURCE"):
                kai.require_embedded(Path(os.environ["ORBITINK_KAI_X4C_SOURCE"]).read_bytes(), "x4c 1.4.0")


# The real constants, captured before any test patches them.
REAL = SimpleNamespace(**{name: getattr(kai, name) for name in (
    "ASSET_SHA256", "ASSET_SIZE", "ASSET_NAME", "SOURCE_SHA256", "SOURCE_SIZE", "SOURCE_OFFSET")})


class FakeSconsEnv(dict):
    """Just enough of the PlatformIO SCons env for scripts/embedded_font_build.py."""

    def __init__(self, pioenv, project):
        super().__init__(PIOENV=pioenv, PROJECT_DIR=str(project))
        self.defines = []

    def Exit(self, code):  # noqa: N802
        raise SystemExit(code)

    def Append(self, CPPDEFINES):  # noqa: N802,N803
        self.defines.extend(CPPDEFINES)

    @staticmethod
    def StringifyMacro(value):  # noqa: N802
        return f'\\"{value}\\"'


class BuildScriptGuard(unittest.TestCase):
    """Run the real pre-script with a fake SCons env; the project's pin names the synthetic UI subset."""

    SCRIPT = (ROOT / "scripts/embedded_font_build.py").read_text()

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name)
        self.project = self.temp / "release-root" / ".release-sdk/project"
        self.pin = self.project / kai.UI_PIN_PATH
        self.pin.parent.mkdir(parents=True)
        self.pin.write_text(json.dumps({"asset_sha256": UI_ASSET_SHA256}))
        self.asset = self.temp / "kai" / UI_ASSET_NAME
        self.asset.parent.mkdir()
        self.asset.write_bytes(UI_ASSET)
        self.full = self.temp / "kai" / f"OrbitInkKai-{ASSET_SHA256[:12]}.oief"
        self.full.write_bytes(ASSET)
        other = b"OIEF" + b"another asset"
        self.other = self.temp / "kai" / f"OrbitInkKai-{hashlib.sha256(other).hexdigest()[:12]}.oief"
        self.other.write_bytes(other)

    def run_script(self, asset=None, release=False, marker=None, pioenv="x3_zh_tw_custom"):
        env = {"PATH": os.environ.get("PATH", "")}
        if asset is not None:
            env[kai.FONT_ENV] = str(asset)
        if release:
            env["CROSSFADE_RELEASE_ROOT"] = str(self.temp / "release-root")
        if marker is not None:
            env[kai.RELEASE_MARKER_ENV] = marker
        scons = FakeSconsEnv(pioenv, self.project)
        with patch.dict(os.environ, env, clear=True), contextlib.redirect_stdout(io.StringIO()), \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            try:
                exec(compile(self.SCRIPT, "embedded_font_build.py", "exec"),
                     {"Import": lambda name: None, "env": scons})
            except SystemExit:
                return None, errors.getvalue()
        return scons.defines, errors.getvalue()

    def test_pin_matches_the_kai_module(self):
        # One pin: the digest comes from the committed subset pin, never a second literal here.
        self.assertIn(f'NIGHTLY_PIN = "{kai.UI_PIN_PATH}"', self.SCRIPT)
        self.assertIsNone(re.search(r"[0-9a-f]{64}", self.SCRIPT))
        self.assertEqual(REAL_UI_PIN["asset_sha256"], kai.load_ui_pin(ROOT)["asset_sha256"])

    def test_plain_and_local_builds_are_unchanged(self):
        self.assertEqual(self.run_script()[0], [])
        self.assertEqual(self.run_script(release=True)[0], [])  # ordinary release: no asset
        for asset in (self.other, self.full, self.asset):  # local test image: any valid asset, full included
            defines, _ = self.run_script(asset=asset)
            self.assertEqual(defines[0], ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1))
        self.pin.unlink()  # local builds never need the pin
        self.assertEqual(self.run_script(asset=self.full)[0][0], ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1))

    def test_release_accepts_only_the_marked_pinned_asset(self):
        defines, _ = self.run_script(asset=self.asset, release=True, marker=UI_ASSET_SHA256)
        self.assertEqual(defines[0], ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1))
        defines, _ = self.run_script(asset=self.asset, release=True, marker=UI_ASSET_SHA256, pioenv="x4c_zh_tw_custom")
        self.assertIsNotNone(defines)
        inside = self.temp / "release-root" / "dist" / self.asset.name
        inside.parent.mkdir(parents=True)
        inside.write_bytes(UI_ASSET)
        cases = {
            "no marker (the ordinary release guard)": dict(asset=self.asset, release=True),
            "wrong marker": dict(asset=self.asset, release=True, marker="0" * 64),
            "other asset": dict(asset=self.other, release=True, marker=UI_ASSET_SHA256),
            "full asset under the subset marker": dict(asset=self.full, release=True, marker=UI_ASSET_SHA256),
            "full asset under its own marker": dict(asset=self.full, release=True, marker=ASSET_SHA256),
            "asset inside the release checkout": dict(asset=inside, release=True, marker=UI_ASSET_SHA256),
            "simulator env": dict(asset=self.asset, release=True, marker=UI_ASSET_SHA256, pioenv="simulator_x3_zh_tw"),
            "missing asset": dict(asset=self.temp / "kai/missing.oief", release=True, marker=UI_ASSET_SHA256),
        }
        for name, case in cases.items():
            with self.subTest(name):
                defines, errors = self.run_script(**case)
                self.assertIsNone(defines)
                self.assertIn("embedded_font_build:", errors)
        for name, text in (("malformed pin", "{"), ("pin without a digest", "{}"),
                           ("pin with a short digest", json.dumps({"asset_sha256": UI_ASSET_SHA256[:12]})),
                           ("no pin", None)):
            if text is None:
                self.pin.unlink()
            else:
                self.pin.write_text(text)
            with self.subTest(name):
                defines, errors = self.run_script(asset=self.asset, release=True, marker=UI_ASSET_SHA256)
                self.assertIsNone(defines)
                self.assertIn("embedded_font_build:", errors)


class ReleaseScripts(unittest.TestCase):
    """--nightly-kai in both release scripts, with the build itself replaced by fixtures."""

    def setUp(self):
        pin = synthetic_pin()
        pin.start()
        self.addCleanup(pin.stop)
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name)
        self.root = self.temp / "root"
        self.root.mkdir()
        (self.root / "platformio.ini").write_text("[crosspoint]\nversion = 1.3.3\nx3_ota_channel = bookorbit-x3\n"
                                                  "x4c_ota_channel = orbitink-x4c\n")
        (self.root / "partitions_x4c.csv").write_text("fixture (validation is patched)\n")
        self.nightly()
        write_ui_sources(self.root)
        self.asset = kai.write_ui_asset(UI_ASSET, self.temp / "kai", self.root)

    def nightly(self, enabled=True):
        local = self.root / "platformio.local.ini"
        if enabled:
            local.write_text("[crosspoint]\nx3_ota_channel = orbitink-x3-nightly\n"
                             "x4c_ota_channel = orbitink-x4c-nightly\n")
        else:
            local.unlink(missing_ok=True)

    def x4c_release(self, image, kai_path):
        build_dir = self.root / ".pio/build" / release_x4c.ENV_NAME
        elf = b"fixture elf"
        image = bytearray(image)
        image[176:208] = hashlib.sha256(elf).digest()

        def build(pio, root, snap, log_path, kai_arg=None):
            build_dir.mkdir(parents=True, exist_ok=True)
            (build_dir / "firmware.bin").write_bytes(bytes(image))
            (build_dir / "firmware.elf").write_bytes(elf)
            self.built.append(kai_arg)
            return 1.0

        self.built = []
        snap = {"head": "a" * 40, "describe": "fixture", "pointers": {}, "configs": {}}
        with patch.object(release_x4c, "snapshot", return_value=snap), \
                patch.object(release_x4c, "validate_x4c_ini"), patch.object(release_x4c, "validate_partitions"), \
                patch.object(release_x4c, "read_crosspoint_version", return_value="1.3.3"), \
                patch.object(release_x4c, "build", side_effect=build), \
                patch.object(release_x4c, "verify_x4c_image", return_value={"identity": {}}), \
                patch.object(release_x4c, "verify_symbols"), patch.object(release_x4c, "find_nm"), \
                patch.object(release_x4c.subprocess, "check_output", return_value=""), \
                contextlib.redirect_stdout(io.StringIO()):
            return release_x4c.release(self.root, "pio", False, kai_path)

    def test_x4c_nightly_kai_and_plain_builds(self):
        report = self.x4c_release(nightly_image("x4c"), self.asset)
        self.assertEqual(report["embedded_font"], kai.nightly_provenance(60000))
        self.assertEqual(self.built, [self.asset.resolve()])
        saved = json.loads((self.root / "dist/x4c/last-release.json").read_text())
        self.assertEqual(saved["embedded_font"]["asset_sha256"], UI_ASSET_SHA256)
        self.assertEqual(saved["embedded_font"]["base"]["asset_sha256"], ASSET_SHA256)
        # Plain local release build: still supported, still without the font.
        report = self.x4c_release(nightly_image("x4c", embedded=False), None)
        self.assertNotIn("embedded_font", report)

    def test_x4c_refusals(self):
        with self.assertRaisesRegex(release_x4c.ReleaseError, "exactly once"):
            self.x4c_release(nightly_image("x4c", embedded=False), self.asset)
        with self.assertRaisesRegex(release_x4c.ReleaseError, "without the deliberate"):
            self.x4c_release(nightly_image("x4c"), None)
        with self.assertRaisesRegex(release_x4c.ReleaseError, "links the full"):
            self.x4c_release(with_asset(nightly_image("x4c"), 120000), self.asset)
        with self.assertRaisesRegex(release_x4c.ReleaseError, "without the deliberate"):
            self.x4c_release(with_asset(nightly_image("x4c", embedded=False)), None)
        corrupt = self.temp / "corrupt" / kai.UI_ASSET_NAME
        corrupt.parent.mkdir()
        corrupt.write_bytes(flip(UI_ASSET))
        inside = self.root / "kai" / kai.UI_ASSET_NAME
        inside.parent.mkdir()
        inside.write_bytes(UI_ASSET)
        full = kai.write_asset(ASSET, self.temp / "full", self.root)
        for name, path in (("corrupt asset", corrupt), ("asset inside the checkout", inside),
                           ("missing asset", self.temp / "none" / kai.UI_ASSET_NAME),
                           ("the full asset instead of the subset", full)):
            with self.subTest(name), self.assertRaises(release_x4c.ReleaseError):
                self.x4c_release(nightly_image("x4c"), path)
            self.assertEqual(self.built, [], name)  # refused before any build
        # A translation change the pin does not hold yet (定 is in the base, not in the subset):
        # refused before the build, with the refresh command.
        write_ui_sources(self.root, zh='STR_SETTINGS_TITLE: "設AB"\nSTR_OK: "定"\n')
        with self.assertRaisesRegex(release_x4c.ReleaseError, "stale.*U\\+5B9A.*--refresh"):
            self.x4c_release(nightly_image("x4c"), self.asset)
        self.assertEqual(self.built, [])
        write_ui_sources(self.root, zh='STR_SETTINGS_TITLE: "AB"\n')  # 設 no longer used: stale too
        with self.assertRaisesRegex(release_x4c.ReleaseError, "stale"):
            self.x4c_release(nightly_image("x4c"), self.asset)
        (self.root / kai.UI_TRANSLATIONS[0]).unlink()
        with self.assertRaisesRegex(release_x4c.ReleaseError, "missing translation"):
            self.x4c_release(nightly_image("x4c"), self.asset)
        self.assertEqual(self.built, [])
        write_ui_sources(self.root)
        self.nightly(False)
        with self.assertRaisesRegex(release_x4c.ReleaseError, "only the orbitink-x4c-nightly"):
            self.x4c_release(nightly_image("x4c"), self.asset)
        self.assertEqual(self.built, [])

    def test_x4c_build_environment(self):
        runs = []

        def run(command, cwd, env, stdout, stderr):
            runs.append(env)
            return SimpleNamespace(returncode=0)

        snap = {"head": "a" * 40}
        with patch.object(release_x4c.subprocess, "run", side_effect=run), \
                patch.object(release_x4c, "snapshot", return_value=snap), \
                patch.dict(os.environ, {kai.RELEASE_MARKER_ENV: UI_ASSET_SHA256}):
            release_x4c.build("pio", self.root, snap, self.temp / "a.log")
            release_x4c.build("pio", self.root, snap, self.temp / "b.log", self.asset)
        self.assertNotIn(kai.RELEASE_MARKER_ENV, runs[0])  # a stray marker never reaches a plain build
        self.assertEqual((runs[1][kai.FONT_ENV], runs[1][kai.RELEASE_MARKER_ENV]), (str(self.asset), UI_ASSET_SHA256))
        self.assertEqual(runs[1]["CROSSFADE_RELEASE_ROOT"], str(self.root))

    def test_x3_only_the_app_build_sees_the_opt_in(self):
        calls = []
        image = nightly_image("x3")
        cache = SimpleNamespace(
            project=self.temp / "project", core=self.temp / "core", state=self.temp / "state",
            inputs=lambda: {"sdk": 1}, load=lambda: {}, artifacts=lambda: {}, prepare_cold=lambda: None,
            prepare_app=lambda: None, seal=lambda key, inputs: None,
            environment=lambda: {"PATH": "/bin", kai.FONT_ENV: "/stray.oief", kai.RELEASE_MARKER_ENV: "x"},
            digests=SimpleNamespace(save=lambda: None))
        cache.state.mkdir()
        build_dir = cache.project / ".pio/build" / release_x3.ENV_NAME
        build_dir.mkdir(parents=True)
        (build_dir / "firmware.bin").write_bytes(image)

        def run_build(pio, project, environment, root, snapshot, log_path):
            calls.append((log_path.name, environment))
            return "Copied compiled IDF libraries to Arduino framework", 0

        def build(kai_path, cold=True):
            calls.clear()
            with patch.object(release_x3, "release_snapshot", return_value={"head": "b" * 40}), \
                    patch.object(release_x3, "verify_snapshot"), \
                    patch.object(release_x3, "read_crosspoint_version", return_value="1.3.3"), \
                    patch.object(release_x3, "validate_x3_zh_tw_build_flag"), \
                    patch.object(release_x3, "find_pio", return_value="pio"), \
                    patch.object(release_x3, "effective_config", return_value={}), \
                    patch.object(release_x3, "SdkCache", return_value=cache), \
                    patch.object(release_x3, "trusted", return_value=True), \
                    patch.object(release_x3, "run_build", side_effect=run_build), \
                    patch.object(release_x3, "verify_firmware", return_value=SimpleNamespace(version="d")), \
                    patch.object(release_x3.ota_sources, "capture", return_value={}), \
                    contextlib.redirect_stdout(io.StringIO()):
                return release_x3.build_release(self.root, cold, kai_path)

        report = build(self.asset)
        self.assertEqual([name for name, _ in calls], ["cold.log", "app.log"])
        cold, app = calls[0][1], calls[1][1]
        self.assertNotIn(kai.FONT_ENV, cold)
        self.assertNotIn(kai.RELEASE_MARKER_ENV, cold)
        self.assertEqual((app[kai.FONT_ENV], app[kai.RELEASE_MARKER_ENV]), (str(self.asset), UI_ASSET_SHA256))
        self.assertEqual(report["embedded_font"], kai.nightly_provenance(60000))
        # Without the opt-in a stray font variable reaches the build unchanged (and the build script
        # refuses it as before); the stray marker never does.
        (build_dir / "firmware.bin").write_bytes(nightly_image("x3", embedded=False))
        report = build(None)
        self.assertNotIn("embedded_font", report)
        for _, environment in calls:
            self.assertEqual(environment[kai.FONT_ENV], "/stray.oief")
            self.assertNotIn(kai.RELEASE_MARKER_ENV, environment)
        with self.assertRaisesRegex(release_x3.ReleaseError, "exactly once"):
            build(self.asset)
        (build_dir / "firmware.bin").write_bytes(with_asset(image, 120000))
        with self.assertRaisesRegex(release_x3.ReleaseError, "links the full"):
            build(self.asset)
        (build_dir / "firmware.bin").write_bytes(with_asset(nightly_image("x3", embedded=False)))
        with self.assertRaisesRegex(release_x3.ReleaseError, "without the deliberate"):
            build(None)
        self.nightly(False)
        with self.assertRaisesRegex(release_x3.ReleaseError, "only the orbitink-x3-nightly"):
            build(self.asset)
        self.assertEqual(calls, [])


class EmbeddedGlyphGate(unittest.TestCase):
    """The CI glyph gate (scripts/check_zh_tw_embedded_glyphs.py) on synthetic cmaps, offline."""

    def run_check(self, missing=()):
        cmap = bytearray(b"\xff" * 8192)
        for cp in missing:
            cmap[cp >> 3] &= ~(1 << (cp & 7)) & 0xFF
        header = bytearray(96)
        header[:4] = b"OIEF"
        header[32:36] = (96).to_bytes(4, "little")
        with tempfile.TemporaryDirectory() as temporary:
            asset = Path(temporary) / "OrbitInkKai-test.oief"
            asset.write_bytes(bytes(header) + bytes(cmap))
            return subprocess.run([sys.executable, "-I", str(ROOT / "scripts/check_zh_tw_embedded_glyphs.py"),
                                   "--asset", str(asset)], capture_output=True, text=True)

    def test_full_coverage_passes_and_a_missing_ui_glyph_fails(self):
        self.assertEqual(self.run_check().returncode, 0)
        import check_zh_tw_ui_glyphs as ui
        strings = ui.parse_strings((ROOT / ui.YAML).read_text(encoding="utf-8"))
        cp = next(ord(c) for value in strings.values() for c in value if 0x4E00 <= ord(c) <= 0x9FFF)
        result = self.run_check(missing=(cp,))
        self.assertEqual(result.returncode, 1)
        self.assertIn(f"U+{cp:04X}", result.stdout)


class UiSubsetFormat(unittest.TestCase):
    """The OIEF writer and the subset on the synthetic base (no pin needed)."""

    def test_writer_reproduces_the_base_from_all_of_its_glyphs(self):
        self.assertEqual(kai.subset_asset(ASSET, BASE_CODEPOINTS), ASSET)

    def test_subset_keeps_every_glyph_stream_metric_and_table(self):
        base, ui = kai.parse_oief(ASSET), kai.parse_oief(UI_ASSET)
        self.assertEqual(sorted(ui["glyphs"]), list(UI_CODEPOINTS))
        self.assertEqual((ui["meta"], ui["probs"]), (base["meta"], base["probs"]))
        for cp in UI_CODEPOINTS:
            self.assertEqual(ui["glyphs"][cp], base["glyphs"][cp], f"U+{cp:04X}")
        glyphs = [base["glyphs"][cp] for cp in UI_CODEPOINTS]
        self.assertEqual(ui["max"], (max(g[0] for g in glyphs), max(g[1] for g in glyphs)))
        self.assertLess(len(UI_ASSET), len(ASSET))
        # Supplementary-plane glyphs are carried like BMP ones.
        with_smp = kai.parse_oief(kai.subset_asset(ASSET, (0x41, 0x1F600)))
        self.assertEqual(with_smp["glyphs"][0x1F600], base["glyphs"][0x1F600])

    def test_subset_is_deterministic(self):
        runs = {kai.subset_asset(ASSET, reversed(UI_CODEPOINTS)) for _ in range(5)}
        self.assertEqual(runs, {UI_ASSET})

    def test_subset_refuses_code_points_the_base_lacks(self):
        with self.assertRaisesRegex(kai.KaiError, "U\\+4E00"):
            kai.subset_asset(ASSET, (0x41, 0x4E00))

    def test_parser_refuses_damaged_assets(self):
        def patched(offset, value):
            data = bytearray(UI_ASSET)
            struct.pack_into("<I", data, offset, value)
            return bytes(data)

        cases = {"body byte": flip(UI_ASSET), "truncated": UI_ASSET[:-4], "extended": UI_ASSET + b"\0" * 4,
                 "magic": b"OIEX" + UI_ASSET[4:], "glyph count": patched(20, len(UI_CODEPOINTS) + 1),
                 "stream size": patched(60, 0x1000000), "empty": b""}
        for name, data in cases.items():
            with self.subTest(name), self.assertRaises(kai.KaiError):
                kai.parse_oief(data)

    def test_code_point_notation_round_trips_and_is_canonical(self):
        cps = [0x20, 0x21, 0x22, 0xB7, 0x3000, 0x8A2D, 0x8A2E]
        entries = kai.format_codepoints(cps)
        self.assertEqual(entries, ["0020-0022", "00B7 ·", "3000", "8A2D-8A2E"])
        self.assertEqual(kai.parse_codepoints(entries), cps)
        for bad in (["0021", "0020"], ["0020", "0021"], ["0020-0021", "0022"], ["8A2D"], ["zz"]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                kai.parse_codepoints(bad)


class UiDerivation(unittest.TestCase):
    """The code point set from translations and fixed UI strings, on fixture checkouts."""

    def setUp(self):
        pin = synthetic_pin()
        pin.start()
        self.addCleanup(pin.stop)
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name)
        self.root = self.temp / "root"
        self.root.mkdir()
        write_ui_sources(self.root)

    def source(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_string_literals_skip_comments_and_decode_escapes(self):
        text = ('// "註解" not code\n/* "區塊" */ const char* a = "\\xe2\\x80\\xa6"; char q = \'"\';\n'
                'auto b = u8"設定 \\u300C"; auto c = R"x(原始)x"; auto d = "\\xff\\xd8"; auto e = "A\\\n'
                'B";')
        self.assertEqual(list(kai.c_string_literals(text)), ["\u2026", "設定 「", "原始", "AB"])

    def test_candidates_and_required_code_points(self):
        write_ui_sources(self.root, zh='_language_name: "繁中"\nSTR_A: "設定 (%d)"\nSTR_B: "Wi\u2011Fi \u00b7"\n',
                         en='STR_A: "Set \u00b0"\n')
        self.source("src/Home.cpp", 'draw("書庫\u00d7"); // "略"\nlabel("Plain \u2192");\n')
        self.source("lib/Epub/Entities.cpp", 'map("λ", "測");\n')  # book content: never UI text
        self.source("lib/I18n/I18nStrings.cpp", '"生成"\n')  # gitignored build output
        self.source("src/notes.txt", '"文字"\n')
        required, candidates = kai.ui_candidates(self.root)
        for char in "繁中設定 (%d)書庫\u00d7":
            self.assertIn(ord(char), required, char)
        for char in "\u2011\u00b7\u00b0\u2192":  # strings without CJK: optional, drawn by the built-in font
            self.assertIn(ord(char), candidates, char)
            self.assertNotIn(ord(char), required, char)
        for char in "略λ測生成文字":
            self.assertNotIn(ord(char), candidates, char)
        for first, last in kai.UI_BLOCKS:
            self.assertLessEqual(set(range(first, last + 1)), candidates)

    def test_selection_fails_without_a_required_glyph_or_over_the_limit(self):
        write_ui_sources(self.root, zh='STR_A: "設AB書"\n')  # 書 U+66F8 is in the base
        self.assertIn(0x66F8, kai.ui_codepoints(self.root, kai.parse_oief(ASSET)["glyphs"]))
        write_ui_sources(self.root, zh='STR_A: "設AB亮"\n')  # 亮 is not
        with self.assertRaisesRegex(kai.KaiError, "U\\+4EAE"):
            kai.ui_codepoints(self.root, kai.parse_oief(ASSET)["glyphs"])
        write_ui_sources(self.root)
        with patch.object(kai, "UI_GLYPH_LIMIT", len(UI_CODEPOINTS)), \
                self.assertRaisesRegex(kai.KaiError, "fewer than"):
            kai.ui_codepoints(self.root, kai.parse_oief(ASSET)["glyphs"])

    def run_cli(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with patch.object(kai, "ROOT", self.root), contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = kai.main(list(argv))
        return code, out.getvalue().strip(), err.getvalue()

    def test_cli_subset_check_and_refresh(self):
        base = kai.write_asset(ASSET, self.temp / "base", self.root)
        # The pinned subset, derived and verified; written outside the checkout only.
        code, path, _ = self.run_cli("subset", "--base", str(base), "--out-dir", str(self.temp / "ui"))
        self.assertEqual((code, Path(path).name, Path(path).read_bytes()), (0, UI_ASSET_NAME, UI_ASSET))
        code, report, _ = self.run_cli("check-subset", "--asset", path, "--base", str(base))
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(report)["glyph_count"], len(UI_CODEPOINTS))
        for argv in (("subset", "--base", str(base), "--out-dir", str(self.root / "dist")),
                     ("check-subset", "--asset", str(kai.write_ui_asset(flip(UI_ASSET), self.temp / "bad",
                                                                       self.root))),
                     ("subset", "--base", path, "--out-dir", str(self.temp / "x"))):  # the subset is no base
            with self.subTest(argv=argv):
                self.assertEqual(self.run_cli(*argv)[0], 1)
        self.assertFalse((self.root / "dist").exists())
        # A new translation needs a refresh: the plain run refuses and names the change.
        write_ui_sources(self.root, zh='STR_SETTINGS_TITLE: "設AB"\nSTR_OK: "書"\n')
        code, _, err = self.run_cli("subset", "--base", str(base), "--out-dir", str(self.temp / "ui2"))
        self.assertEqual(code, 1)
        self.assertRegex(err, "adds 1 \\[U\\+66F8\\(書\\)\\].*--refresh")
        self.assertEqual(self.run_cli("check-subset", "--asset", path)[0], 1)
        # --refresh writes the canonical pin for the new set; the new subset then verifies.
        code, new_path, err = self.run_cli("subset", "--base", str(base), "--out-dir", str(self.temp / "ui3"),
                                           "--refresh")
        self.assertEqual(code, 0)
        self.assertIn(f"wrote {kai.UI_PIN_PATH}", err)
        pin_text = (self.root / kai.UI_PIN_PATH).read_text(encoding="utf-8")
        pin = kai.load_ui_pin(self.root)
        self.assertEqual(pin_text, kai.ui_pin_text(json.loads(pin_text)))
        self.assertEqual(pin["codepoints"], sorted({*UI_CODEPOINTS, 0x66F8}))
        self.assertEqual(pin["asset_sha256"], hashlib.sha256(Path(new_path).read_bytes()).hexdigest())
        with patch.multiple(kai, UI_ASSET_SHA256=pin["asset_sha256"], UI_ASSET_SIZE=pin["asset_size"],
                            UI_ASSET_NAME=pin["asset"], UI_CODEPOINTS=tuple(pin["codepoints"])):
            self.assertEqual(self.run_cli("check-subset", "--asset", new_path, "--base", str(base))[0], 0)
            code, again, _ = self.run_cli("subset", "--base", str(base), "--out-dir", str(self.temp / "ui4"))
            self.assertEqual((code, Path(again).read_bytes()), (0, Path(new_path).read_bytes()))

    def test_pin_loader_refuses_edited_pins(self):
        record = kai.ui_pin_record(UI_ASSET, UI_CODEPOINTS)
        cases = {"glyph count": {**record, "glyph_count": 1},
                 "name": {**record, "asset": "OrbitInkKai-000000000000.oief"},
                 "base": {**record, "base_sha256": "0" * 64},
                 "family": {**record, "family": "GuanKiap"},
                 "order": {**record, "codepoints": list(reversed(record["codepoints"]))},
                 "missing field": {k: v for k, v in record.items() if k != "asset_size"}}
        (self.root / "scripts").mkdir()
        for name, bad in cases.items():
            (self.root / kai.UI_PIN_PATH).write_text(json.dumps(bad))
            with self.subTest(name), self.assertRaises(kai.KaiError):
                kai.load_ui_pin(self.root)
        (self.root / kai.UI_PIN_PATH).write_text(kai.ui_pin_text(record))
        self.assertEqual(kai.load_ui_pin(self.root)["codepoints"], list(UI_CODEPOINTS))


class CommittedUiPin(unittest.TestCase):
    """The committed scripts/orbitink_kai_ui.json against this checkout, offline. Fails when a zh-TW
    translation or fixed UI string adds a code point without `subset --refresh`."""

    def test_pin_is_canonical_small_and_names_the_full_asset(self):
        text = (ROOT / kai.UI_PIN_PATH).read_text(encoding="utf-8")
        self.assertEqual(text, kai.ui_pin_text(json.loads(text)))
        pin = kai.load_ui_pin(ROOT)
        self.assertEqual((pin["base_asset"], pin["base_sha256"]), (REAL.ASSET_NAME, REAL_ASSET_SHA256))
        self.assertLess(pin["glyph_count"], 3000)
        self.assertLess(pin["asset_size"], REAL.ASSET_SIZE // 10)
        self.assertEqual((kai.UI_ASSET_SHA256, kai.UI_CODEPOINTS), (pin["asset_sha256"], tuple(pin["codepoints"])))

    def test_pin_is_current_for_this_checkout(self):
        kai.require_current_ui_pin(ROOT)
        required, _ = kai.ui_candidates(ROOT)
        pinned = set(kai.UI_CODEPOINTS)
        self.assertLessEqual(set(range(0x20, 0x7F)), pinned)
        import check_zh_tw_ui_glyphs as ui
        strings = ui.parse_strings((ROOT / ui.YAML).read_text(encoding="utf-8"))
        for key, value in strings.items():
            if any(kai.routes(ord(c)) for c in value):
                self.assertLessEqual({ord(c) for c in value if ord(c) >= 0x20}, pinned, key)
        self.assertLessEqual(required, pinned)


@unittest.skipUnless(os.environ.get("ORBITINK_KAI_REFERENCE"), "set ORBITINK_KAI_REFERENCE to the full asset")
class RealUiSubset(unittest.TestCase):
    """The committed pin from the real full asset (OrbitInkKai-a6dffac61a87.oief)."""

    @classmethod
    def setUpClass(cls):
        cls.base_path = Path(os.environ["ORBITINK_KAI_REFERENCE"])
        cls.base = cls.base_path.read_bytes()

    def test_writer_reproduces_the_real_asset_byte_for_byte(self):
        parsed = kai.parse_oief(self.base, REAL.ASSET_NAME)
        self.assertEqual(len(parsed["glyphs"]), 16313)
        self.assertEqual(kai.subset_asset(parsed, parsed["glyphs"]), self.base)

    def test_five_derivations_give_the_pinned_bytes(self):
        runs = [kai.make_ui_subset(self.base_path) for _ in range(5)]
        self.assertEqual(len({data for _, data in runs}), 1)
        codepoints, data = runs[0]
        self.assertEqual((hashlib.sha256(data).hexdigest(), len(data)), (kai.UI_ASSET_SHA256, kai.UI_ASSET_SIZE))
        self.assertEqual(codepoints, list(kai.UI_CODEPOINTS))
        self.assertLess(len(codepoints), 3000)
        print(f"\n[ui-subset] {len(codepoints)} glyphs, {len(data)} bytes vs {len(self.base)} "
              f"({len(self.base) - len(data)} saved, {len(data) / len(self.base):.2%})", file=sys.stderr)

    def test_every_glyph_matches_the_full_asset_and_the_glyph_gate_passes(self):
        base, ui = kai.parse_oief(self.base), kai.parse_oief(kai.make_ui_subset(self.base_path)[1])
        self.assertEqual((ui["meta"], ui["probs"], ui["max"]), (base["meta"], base["probs"], base["max"]))
        self.assertEqual(ui["glyphs"], {cp: base["glyphs"][cp] for cp in kai.UI_CODEPOINTS})
        with tempfile.TemporaryDirectory() as temporary:
            asset = kai.write_ui_asset(kai.make_ui_subset(self.base_path)[1], temporary)
            result = subprocess.run([sys.executable, "-I", str(ROOT / "scripts/check_zh_tw_embedded_glyphs.py"),
                                     "--asset", str(asset)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(shutil.which(os.environ.get("CXX", "g++")), "needs a host C++ compiler")
    def test_firmware_parser_and_decoder_see_identical_glyphs(self):
        program = r"""
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
#include "EmbeddedFontCodec.h"
using namespace embedded_font;
static std::vector<uint8_t> load(const char* p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
int main(int, char** argv) {
  const auto full = load(argv[1]), ui = load(argv[2]);
  Asset a, b;
  if (a.parse(full.data(), full.size()) != Asset::Error::None) return 2;
  if (b.parse(ui.data(), ui.size()) != Asset::Error::None) return 3;
  if (a.masterPpem() != b.masterPpem() || a.upem() != b.upem() || a.ascenderUnits() != b.ascenderUnits() ||
      a.descenderUnits() != b.descenderUnits() || a.lineHeightUnits() != b.lineHeightUnits() ||
      std::strcmp(a.name(), b.name()) != 0)
    return 4;
  std::vector<uint8_t> x(rowStride(a.maxMasterWidth()) * a.maxMasterHeight()), y(x.size());
  uint32_t checked = 0;
  for (uint32_t cp = 0; cp < 0x110000; ++cp) {
    const int32_t ib = b.glyphIndex(cp);
    if (ib < 0) continue;
    const int32_t ia = a.glyphIndex(cp);
    GlyphRecord ra, rb;
    if (ia < 0 || !a.record(ia, ra) || !b.record(ib, rb)) return 5;
    if (ra.width != rb.width || ra.height != rb.height || ra.left != rb.left || ra.top != rb.top ||
        ra.advanceUnits != rb.advanceUnits)
      return 6;
    if (ra.width != 0) {
      decodeGlyph(a.stream() + ra.streamBegin, ra.streamEnd - ra.streamBegin, ra.width, ra.height, a.probs(), x.data());
      decodeGlyph(b.stream() + rb.streamBegin, rb.streamEnd - rb.streamBegin, rb.width, rb.height, b.probs(), y.data());
      if (std::memcmp(x.data(), y.data(), rowStride(ra.width) * ra.height) != 0) return 7;
    }
    ++checked;
  }
  std::printf("%u\n", checked);
  return checked == b.glyphCount() ? 0 : 8;
}
"""
        with tempfile.TemporaryDirectory() as temporary:
            temp = Path(temporary)
            (temp / "check.cpp").write_text(program)
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-I", str(ROOT / "lib/EpdFont"),
                            str(temp / "check.cpp"), "-o", str(temp / "check")], check=True)
            asset = kai.write_ui_asset(kai.make_ui_subset(self.base_path)[1], temp / "ui")
            result = subprocess.run([str(temp / "check"), str(self.base_path), str(asset)], capture_output=True,
                                    text=True)
        self.assertEqual((result.returncode, result.stdout.strip()), (0, str(len(kai.UI_CODEPOINTS))))


class SourceAndWorkflow(unittest.TestCase):
    WORKFLOW = (ROOT / ".github/workflows/orbitink.yml").read_text()

    def job(self, name):
        body = self.WORKFLOW.split("\njobs:\n", 1)[1]
        parts = re.split(r"^  ([A-Za-z0-9_-]+):\n", body, flags=re.M)
        return dict(zip(parts[1::2], parts[2::2]))[name]

    def test_corresponding_source_carries_licence_and_reproduction_notes(self):
        for path in ("licenses", "docs/zh-tw-embedded-font.md", "scripts"):
            self.assertIn(path, x3_ota_source_inputs.PROJECT_PATHS)
        self.assertTrue(kai.UI_PIN_PATH.startswith("scripts/"))
        notes = (ROOT / "docs/zh-tw-embedded-font.md").read_text()
        for text in (kai.REPRODUCE, kai.SOURCE_URL, REAL.SOURCE_SHA256, REAL_ASSET_SHA256, "skip=259432",
                     "count=1092536", "4002", "4501", kai.UI_PIN_PATH, REAL_UI_PIN["asset_sha256"],
                     f"{REAL_UI_PIN['asset_size']:,}", "subset --base", "--refresh", "check-subset",
                     kai.BASE_URL, kai.SD_BASE_PATH):
            self.assertTrue(text in notes, f"docs/zh-tw-embedded-font.md lacks {text!r}")

    def test_both_nightly_builds_fetch_the_pin_cut_the_subset_and_opt_in_explicitly(self):
        for job, command in (("build", "python scripts/release_x3_zh_tw.py --cold --nightly-kai \"$KAI_ASSET\""),
                             ("build-x4c", "python scripts/release_x4c_zh_tw.py --nightly-kai \"$KAI_ASSET\"")):
            text = self.job(job)
            fetch = 'base="$(python scripts/orbitink_kai.py fetch --out-dir "$RUNNER_TEMP/orbitink-kai")"'
            subset = ('asset="$(python scripts/orbitink_kai.py subset --base "$base" '
                      '--out-dir "$RUNNER_TEMP/orbitink-kai-ui")"')
            glyphs = 'python scripts/check_zh_tw_embedded_glyphs.py --asset "$asset"'
            steps = [fetch, subset, glyphs, 'echo "asset=$asset" >> "$GITHUB_OUTPUT"', command]
            for step in steps:
                self.assertEqual(text.count(step), 1, step)
            self.assertEqual([text.index(step) for step in steps], sorted(text.index(step) for step in steps))
            # CI never rewrites the pin; a stale pin stops the job.
            self.assertFalse([line for line in text.splitlines() if "orbitink_kai.py" in line and "--refresh" in line])
            self.assertIn("KAI_ASSET: ${{ steps.kai.outputs.asset }}", text)
            self.assertNotIn("secrets.", text)
        self.assertNotIn("orbitink_kai.py", self.job("release"))  # the signing job never downloads


if __name__ == "__main__":
    unittest.main()
