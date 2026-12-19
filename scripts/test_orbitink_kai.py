"""Pinned OrbitInk Kai input of the paired Nightly: offline, synthetic pins, never a firmware build.

Optional real-data checks (skipped unless set): ORBITINK_KAI_SOURCE=<OrbitInk-1.4.0-x3.bin>,
ORBITINK_KAI_X4C_SOURCE=<OrbitInk-1.4.0-x4c.bin>, ORBITINK_KAI_REFERENCE=<OrbitInkKai-a6dffac61a87.oief>.
"""

import contextlib
import hashlib
import io
import json
import os
import re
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
# A small stand-in for the 1 MB asset: the real magic, a second magic inside (several candidates).
ASSET = b"OIEF\x01\x00" + bytes(range(256)) * 8 + b"OIEF" + bytes(range(255, -1, -1)) * 8
ASSET_SHA256 = hashlib.sha256(ASSET).hexdigest()
SOURCE = b"\xe9" + b"\0" * 999 + b"OIEF not the asset" + b"\0" * 2000 + ASSET + b"\xff" * 3000
SOURCE_OFFSET = SOURCE.index(ASSET)
REAL_ASSET_SHA256 = "a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9"


def synthetic_pin():
    """Point every pinned constant at ASSET/SOURCE (the licence pin stays the real one)."""
    return patch.multiple(kai, ASSET_SHA256=ASSET_SHA256, ASSET_SIZE=len(ASSET),
                          ASSET_NAME=f"OrbitInkKai-{ASSET_SHA256[:12]}.oief",
                          SOURCE_SHA256=hashlib.sha256(SOURCE).hexdigest(), SOURCE_SIZE=len(SOURCE),
                          SOURCE_OFFSET=SOURCE_OFFSET)


def flip(data, index=-1):
    data = bytearray(data)
    data[index] ^= 1
    return bytes(data)


def with_asset(image, offset=60000, asset=ASSET):
    image = bytearray(image)
    image[offset:offset + len(asset)] = asset
    return bytes(image)


def nightly_image(board, build=1801, embedded=True):
    image = (fake_x4c_firmware(build=build, channel="orbitink-x4c-nightly") if board == "x4c"
             else fake_firmware(build=build).replace(b"bookorbit-x3", b"orbitink-x3-nightly"))
    return with_asset(image) if embedded else image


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
        image = nightly_image("x3")
        self.assertEqual(kai.require_embedded(image), 60000)
        twice = with_asset(image, 120000)
        corrupt = bytearray(image)
        corrupt[60000 + len(ASSET) // 2] ^= 1
        truncated = image[:60000 + len(ASSET) - 1]
        for name, bad in (("plain", nightly_image("x3", embedded=False)), ("twice", twice),
                          ("corrupt", bytes(corrupt)), ("truncated", truncated), ("empty", b"")):
            with self.subTest(name), self.assertRaisesRegex(kai.KaiError, "exactly once"):
                kai.require_embedded(bad)
        kai.require_plain(nightly_image("x3", embedded=False))
        with self.assertRaisesRegex(kai.KaiError, "without the deliberate"):
            kai.require_plain(image)
        firmware = self.temp / "firmware.bin"
        firmware.write_bytes(nightly_image("x4c", embedded=False))
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(kai.main(["check-firmware", "--firmware", str(firmware)]), 1)

    def test_release_check_is_nightly_only_and_plain_builds_stay_plain(self):
        for board in ("x3", "x4c"):
            record = kai.release_check(nightly_image(board), board, True)
            self.assertEqual(record, kai.provenance(60000))
            kai.require_provenance({"embedded_font": record}, "record")
            self.assertIsNone(kai.release_check(nightly_image(board, embedded=False), board, False))
            stable = (with_asset(fake_x4c_firmware()) if board == "x4c" else with_asset(fake_firmware()))
            other = "x4c" if board == "x3" else "x3"
            for name, image, check_board in (("stable identity", stable, board),
                                             ("other board", nightly_image(other), board),
                                             ("plain nightly", nightly_image(board, embedded=False), board)):
                with self.subTest(board=board, case=name), self.assertRaises(kai.KaiError):
                    kai.release_check(image, check_board, True)
            with self.assertRaises(kai.KaiError):
                kai.release_check(nightly_image(board), board, False)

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
        stray = {"PATH": "/bin", kai.RELEASE_MARKER_ENV: kai.ASSET_SHA256, kai.FONT_ENV: "/tmp/x.oief"}
        self.assertEqual(kai.build_environment(stray), {"PATH": "/bin", kai.FONT_ENV: "/tmp/x.oief"})
        self.assertEqual(kai.build_environment({"PATH": "/bin"}, Path("/a/b.oief")),
                         {"PATH": "/bin", kai.FONT_ENV: "/a/b.oief", kai.RELEASE_MARKER_ENV: kai.ASSET_SHA256})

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
    """Run the real pre-script with a fake SCons env (the pin swapped for the synthetic asset)."""

    SCRIPT = (ROOT / "scripts/embedded_font_build.py").read_text()

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name)
        self.project = self.temp / "release-root" / ".release-sdk/project"
        self.project.mkdir(parents=True)
        self.asset = self.temp / "kai" / f"OrbitInkKai-{ASSET_SHA256[:12]}.oief"
        self.asset.parent.mkdir()
        self.asset.write_bytes(ASSET)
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
        text = self.SCRIPT.replace(REAL_ASSET_SHA256, ASSET_SHA256)
        with patch.dict(os.environ, env, clear=True), contextlib.redirect_stdout(io.StringIO()), \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            try:
                exec(compile(text, "embedded_font_build.py", "exec"), {"Import": lambda name: None, "env": scons})
            except SystemExit:
                return None, errors.getvalue()
        return scons.defines, errors.getvalue()

    def test_pin_matches_the_kai_module(self):
        self.assertIn(f'NIGHTLY_KAI_SHA256 = "{REAL.ASSET_SHA256}"', self.SCRIPT)

    def test_plain_and_local_builds_are_unchanged(self):
        self.assertEqual(self.run_script()[0], [])
        self.assertEqual(self.run_script(release=True)[0], [])  # ordinary release: no asset
        defines, _ = self.run_script(asset=self.other)  # local test image: any valid asset
        self.assertEqual(defines[0], ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1))

    def test_release_accepts_only_the_marked_pinned_asset(self):
        defines, _ = self.run_script(asset=self.asset, release=True, marker=ASSET_SHA256)
        self.assertEqual(defines[0], ("ORBITINK_EMBEDDED_ZH_TW_FONT", 1))
        defines, _ = self.run_script(asset=self.asset, release=True, marker=ASSET_SHA256, pioenv="x4c_zh_tw_custom")
        self.assertIsNotNone(defines)
        inside = self.temp / "release-root" / "dist" / self.asset.name
        inside.parent.mkdir(parents=True)
        inside.write_bytes(ASSET)
        cases = {
            "no marker (the ordinary release guard)": dict(asset=self.asset, release=True),
            "wrong marker": dict(asset=self.asset, release=True, marker="0" * 64),
            "other asset": dict(asset=self.other, release=True, marker=ASSET_SHA256),
            "asset inside the release checkout": dict(asset=inside, release=True, marker=ASSET_SHA256),
            "simulator env": dict(asset=self.asset, release=True, marker=ASSET_SHA256, pioenv="simulator_x3_zh_tw"),
            "missing asset": dict(asset=self.temp / "kai/missing.oief", release=True, marker=ASSET_SHA256),
        }
        for name, case in cases.items():
            with self.subTest(name):
                defines, errors = self.run_script(**case)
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
        self.asset = kai.write_asset(ASSET, self.temp / "kai", self.root)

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
        self.assertEqual(report["embedded_font"], kai.provenance(60000))
        self.assertEqual(self.built, [self.asset.resolve()])
        saved = json.loads((self.root / "dist/x4c/last-release.json").read_text())
        self.assertEqual(saved["embedded_font"]["asset_sha256"], ASSET_SHA256)
        # Plain local release build: still supported, still without the font.
        report = self.x4c_release(nightly_image("x4c", embedded=False), None)
        self.assertNotIn("embedded_font", report)

    def test_x4c_refusals(self):
        with self.assertRaisesRegex(release_x4c.ReleaseError, "exactly once"):
            self.x4c_release(nightly_image("x4c", embedded=False), self.asset)
        with self.assertRaisesRegex(release_x4c.ReleaseError, "without the deliberate"):
            self.x4c_release(nightly_image("x4c"), None)
        corrupt = self.temp / "corrupt" / kai.ASSET_NAME
        corrupt.parent.mkdir()
        corrupt.write_bytes(flip(ASSET))
        inside = self.root / "kai" / kai.ASSET_NAME
        inside.parent.mkdir()
        inside.write_bytes(ASSET)
        for name, path in (("corrupt asset", corrupt), ("asset inside the checkout", inside),
                           ("missing asset", self.temp / "none" / kai.ASSET_NAME)):
            with self.subTest(name), self.assertRaises(release_x4c.ReleaseError):
                self.x4c_release(nightly_image("x4c"), path)
            self.assertEqual(self.built, [], name)  # refused before any build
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
                patch.dict(os.environ, {kai.RELEASE_MARKER_ENV: ASSET_SHA256}):
            release_x4c.build("pio", self.root, snap, self.temp / "a.log")
            release_x4c.build("pio", self.root, snap, self.temp / "b.log", self.asset)
        self.assertNotIn(kai.RELEASE_MARKER_ENV, runs[0])  # a stray marker never reaches a plain build
        self.assertEqual((runs[1][kai.FONT_ENV], runs[1][kai.RELEASE_MARKER_ENV]), (str(self.asset), ASSET_SHA256))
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
        self.assertEqual((app[kai.FONT_ENV], app[kai.RELEASE_MARKER_ENV]), (str(self.asset), ASSET_SHA256))
        self.assertEqual(report["embedded_font"], kai.provenance(60000))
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


class SourceAndWorkflow(unittest.TestCase):
    WORKFLOW = (ROOT / ".github/workflows/orbitink.yml").read_text()

    def job(self, name):
        body = self.WORKFLOW.split("\njobs:\n", 1)[1]
        parts = re.split(r"^  ([A-Za-z0-9_-]+):\n", body, flags=re.M)
        return dict(zip(parts[1::2], parts[2::2]))[name]

    def test_corresponding_source_carries_licence_and_reproduction_notes(self):
        for path in ("licenses", "docs/zh-tw-embedded-font.md", "scripts"):
            self.assertIn(path, x3_ota_source_inputs.PROJECT_PATHS)
        notes = (ROOT / "docs/zh-tw-embedded-font.md").read_text()
        for text in (kai.REPRODUCE, kai.SOURCE_URL, REAL.SOURCE_SHA256, REAL_ASSET_SHA256, "skip=259432",
                     "count=1092536", "4002"):
            self.assertTrue(text in notes, f"docs/zh-tw-embedded-font.md lacks {text!r}")

    def test_both_nightly_builds_fetch_the_pin_and_opt_in_explicitly(self):
        for job, command in (("build", "python scripts/release_x3_zh_tw.py --cold --nightly-kai \"$KAI_ASSET\""),
                             ("build-x4c", "python scripts/release_x4c_zh_tw.py --nightly-kai \"$KAI_ASSET\"")):
            text = self.job(job)
            fetch = 'asset="$(python scripts/orbitink_kai.py fetch --out-dir "$RUNNER_TEMP/orbitink-kai")"'
            self.assertIn(fetch, text)
            self.assertIn(command, text)
            self.assertLess(text.index(fetch), text.index(command))
            self.assertIn("KAI_ASSET: ${{ steps.kai.outputs.asset }}", text)
            glyphs = 'python scripts/check_zh_tw_embedded_glyphs.py --asset "$asset"'
            self.assertIn(glyphs, text)
            self.assertLess(text.index(fetch), text.index(glyphs))
            self.assertLess(text.index(glyphs), text.index(command))
            self.assertNotIn("secrets.", text)
        self.assertNotIn("orbitink_kai.py", self.job("release"))  # the signing job never downloads


if __name__ == "__main__":
    unittest.main()
