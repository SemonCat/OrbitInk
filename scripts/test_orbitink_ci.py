"""Channel CI safety and real throwaway-key assembly; never invokes GitHub or a release build."""

import contextlib
import fnmatch
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import orbitink_ci as ci
import make_ota_manifest as manifest
import test_assemble_x3_ota as fixtures
import test_orbitink_kai as kai_fixtures
import test_orbitink_lucide as lucide_fixtures
from test_make_ota_manifest import Keys, fake_firmware, fake_x4c_firmware

ENV = {"GITHUB_REPOSITORY": ci.REPOSITORY, "GITHUB_REF": "refs/heads/main",
       "GITHUB_EVENT_NAME": "workflow_dispatch", "GITHUB_ACTOR": "SemonCat",
       "GITHUB_SHA": fixtures.HEAD, "GITHUB_RUN_NUMBER": "8", "GITHUB_RUN_ATTEMPT": "1"}
NOTES = "- Recover interrupted downloads without abandoning a temporary empty continuation.\n"
BODY = NOTES + ci.KAI_NOTICE  # staged release body: the bullets, then the fixed OrbitInk Kai notice
BUILD = 1801
LUCIDE = {}  # sdk path -> (sdk commit, lucide-icons.tar.gz bytes) from a fixture Git checkout
KAI_LICENSE = (Path(__file__).resolve().parent.parent / ci.kai.LICENSE_PATH).read_bytes()


def setUpModule():
    # Every Nightly carries the OrbitInk Kai UI subset: small synthetic assets stand in for the pinned
    # full asset and its pinned UI subset.
    pin = kai_fixtures.synthetic_pin()
    pin.start()
    LUCIDE["_pin"] = pin
    temporary = tempfile.TemporaryDirectory()
    LUCIDE["_temp"] = temporary
    base = Path(temporary.name)
    root, pins, _ = lucide_fixtures.lucide_checkout(base)
    for sdk, pin in pins.items():
        out = ci.lucide_assets.capture(root, sdk, base / sdk / ci.lucide_assets.NAME)
        LUCIDE[sdk] = (pin, out.read_bytes())


def tearDownModule():
    LUCIDE.pop("_temp").cleanup()
    LUCIDE.pop("_pin").stop()


def fixture_gitlink(head, path):
    return LUCIDE[path][0]


def board_firmware(board, build=BUILD, channel="nightly", head=fixtures.HEAD, embedded=True):
    if board == "x4c":
        image = bytearray(fake_x4c_firmware(build=build, channel=ci.X4C_CHANNELS[channel]))
    else:
        image = bytearray(fake_firmware(build=build).replace(b"bookorbit-x3", ci.CHANNELS[channel].encode()))
    marker = f"CrossFade-HEAD:{head}\0".encode()
    image[30000:30000 + len(marker)] = marker
    return kai_fixtures.with_ui_asset(bytes(image)) if embedded else bytes(image)


def kai_source_members():
    """Corresponding-source members of a Kai Nightly: OFL text, reproduction script, subset pin and notes."""
    return {ci.kai.SOURCE_LICENSE: KAI_LICENSE,
            **{name: f"fixture {name}\n".encode() for name in ci.KAI_SOURCE_MEMBERS}}


def stage_board(directory, board, firmware, head=fixtures.HEAD, source_members=None, provenance=None):
    """Unsigned CI artifact for one board, shaped like stage/stage-x4c output (fake source/notices).

    source_members: overrides of corresponding-source members (None removes one);
    provenance: extra SOURCE-PROVENANCE.json fields (embedded_font=None removes the font record)."""
    directory.mkdir(parents=True)
    fixtures.release.package_firmware(directory / "guarded.tar.gz", firmware)
    generated = {"build-inputs/project/platformio.ini": b"effective config\n",
                 "project/src/main.cpp": b"application source fixture\n"}
    inputs = {"schema": 1, "files": {name: fixtures.a.sha(data) for name, data in generated.items()}}
    offsets = ci.kai.locate_ui(firmware)
    font = {"embedded_font": ci.kai.nightly_provenance(offsets[0])} if len(offsets) == 1 else {}
    record = {"commit": head, "artifact": "guarded.tar.gz", "sdk_key": f"{board}-sdk",
              "tar_sha256": fixtures.a.sha((directory / "guarded.tar.gz").read_bytes()),
              "firmware_sha256": fixtures.a.sha(firmware), "source_inputs": inputs,
              **({"board": "x4c", "sdk_pointers": {"freeink-sdk-x4c": LUCIDE["freeink-sdk-x4c"][0]}}
                 if board == "x4c" else {}), **font}
    notices = ci.x4c_source.REQUIRED_NOTICES if board == "x4c" else fixtures.a.REQUIRED_NOTICES
    stated = {"commit": head, "sdk_key": f"{board}-sdk", "firmware_sha256": fixtures.a.sha(firmware),
              "source_inputs_sha256": fixtures.a.digest(inputs), **font, **(provenance or {})}
    members = {"SOURCE-PROVENANCE.json": json.dumps({k: v for k, v in stated.items() if v is not None}).encode(),
               **generated, **kai_source_members()}
    members.update({name: f"actual {board} notice: {name}\n".encode() for name in notices})
    members.update(source_members or {})
    with tarfile.open(directory / "corresponding-source.tar.gz", "w:gz") as tar:
        for name, content in sorted(members.items()):
            if content is None:
                continue
            info = tarfile.TarInfo(name)
            info.size = len(content)
            tar.addfile(info, io.BytesIO(content))
    (directory / "record.json").write_text(json.dumps(record))
    (directory / ci.lucide_assets.NAME).write_bytes(LUCIDE[ci.BOARDS[board]["sdk"]][1])
    (directory / "firmware.bin").write_bytes(firmware)
    (directory / ci.kai.LICENSE_NAME).write_bytes(KAI_LICENSE)
    (directory / "RELEASE-NOTES.md").write_text(BODY)
    return directory


def write_docs(root):
    docs = root / "docs"
    (docs / "contributing").mkdir(parents=True, exist_ok=True)
    (docs / "OrbitInk-README-zh-TW.md").write_text("X3 @HEAD@ @BUILD@ @SHA256@")
    (docs / "OrbitInk-README-x4c-zh-TW.md").write_text("X4C @HEAD@ @BUILD@ @SHA256@")
    (docs / "contributing/orbitink-channels.md").write_text("fixture documentation")
    (root / "licenses").mkdir(exist_ok=True)
    (root / ci.kai.LICENSE_PATH).write_bytes(KAI_LICENSE)


class FakeGitHub:
    """In-memory `gh release` for one repository; `fail(args)` returning True injects a failure."""

    def __init__(self, releases=None, fail=None):
        self.releases = releases or {}
        self.calls = []
        self.fail = fail or (lambda args: False)

    @staticmethod
    def release(assets=None, draft=False, target="0" * 40):
        return {"draft": draft, "prerelease": True, "target": target, "assets": dict(assets or {})}

    def __call__(self, *args):
        self.calls.append(args)
        assert args[0] == "release" and args[args.index("--repo") + 1] == ci.REPOSITORY, args
        assert not any(arg.startswith("--latest") and arg != "--latest=false" for arg in args), args
        if self.fail(args):
            raise subprocess.CalledProcessError(1, ["gh", *args])
        command, rest = args[1], args[2:]
        option = lambda name: rest[rest.index(name) + 1]
        if command == "list":
            return json.dumps([{"tagName": tag} for tag in self.releases])
        tag = rest[0]
        if command == "create":
            if tag in self.releases:
                raise subprocess.CalledProcessError(1, ["gh", *args])
            files = rest[1:rest.index("--repo")]
            self.releases[tag] = self.release({Path(f).name: Path(f).read_bytes() for f in files},
                                              draft="--draft" in rest, target=option("--target"))
            self.releases[tag]["prerelease"] = "--prerelease" in rest
            return ""
        if tag not in self.releases:
            raise subprocess.CalledProcessError(1, ["gh", *args])
        release = self.releases[tag]
        if command == "view":
            return json.dumps({"tagName": tag, "isDraft": release["draft"], "isPrerelease": release["prerelease"],
                               "targetCommitish": release["target"],
                               "assets": [{"name": n, "size": len(d)} for n, d in release["assets"].items()]})
        if command == "edit":
            if "--draft=false" in rest:
                release["draft"] = False
            return ""
        if command == "upload":
            path = Path(rest[1])
            release["assets"][path.name] = path.read_bytes()
            return ""
        if command == "download":
            name = option("--pattern")
            if name not in release["assets"]:
                raise subprocess.CalledProcessError(1, ["gh", *args])
            (Path(option("--dir")) / name).write_bytes(release["assets"][name])
            return ""
        if command == "delete":
            del self.releases[tag]
            return ""
        if command == "delete-asset":
            del release["assets"][rest[1]]
            return ""
        raise AssertionError(args)

    def writes(self):
        return [call for call in self.calls if call[1] in {"create", "edit", "upload", "delete", "delete-asset"}]


class ChannelCi(unittest.TestCase):
    def test_global_sequence_and_bounds(self):
        self.assertGreater(ci.build_number(2, 1), ci.build_number(1, 99))
        self.assertGreater(ci.build_number(1, 2), ci.build_number(1, 1))
        self.assertLess(ci.build_number(9_999_980, 99), 1_000_000_000)
        for run, attempt in [(0, 1), (1, 0), (1, 100), (9_999_981, 1)]:
            with self.assertRaises(ValueError):
                ci.build_number(run, attempt)

    def test_event_boundary(self):
        ci.require_event(ENV)
        for key, value in [("GITHUB_REPOSITORY", "other/fork"), ("GITHUB_EVENT_NAME", "pull_request"),
                           ("GITHUB_REF", "refs/heads/topic"), ("GITHUB_EVENT_NAME", "push_target")]:
            with self.assertRaises(ValueError):
                ci.require_event({**ENV, key: value})

    def test_stable_requires_owner_deliberate_request_and_committed_version(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            args = SimpleNamespace(channel="stable", version="1.3.3", confirm="RELEASE")
            env_out = {**ENV, "GITHUB_OUTPUT": str(root / "output")}
            with patch.object(ci, "ROOT", root), patch.object(ci.release, "read_crosspoint_version", return_value="1.3.3"), \
                    patch.object(ci, "release_notes", return_value=NOTES) as notes:
                # The owner/RELEASE/version gates still fire first, with their own error.
                for env, version, confirm in [({**env_out, "GITHUB_ACTOR": "other"}, "1.3.3", "RELEASE"),
                                               (env_out, "1.3.4", "RELEASE"), (env_out, "1.3.3", "")]:
                    args.version, args.confirm = version, confirm
                    with patch.dict(os.environ, env, clear=True), \
                            self.assertRaisesRegex(ValueError, "owner dispatch, RELEASE"):
                        ci.configure(args)
                    self.assertFalse((root / "platformio.local.ini").exists())
                # A fully authorized X3-only stable is obsolete: refused before any allocation.
                args.version, args.confirm = "1.3.3", "RELEASE"
                with patch.dict(os.environ, env_out, clear=True), \
                        self.assertRaisesRegex(ValueError, "X3-only stable is obsolete.*stage-latest"):
                    ci.configure(args)
                notes.assert_not_called()
            self.assertFalse((root / "platformio.local.ini").exists())
            self.assertFalse((root / "output").exists())  # no channel/build step outputs

    def test_push_can_only_allocate_nightly(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            args = SimpleNamespace(channel="stable", version="", confirm="")
            env = {**ENV, "GITHUB_EVENT_NAME": "push", "GITHUB_OUTPUT": str(root / "output")}
            with patch.object(ci, "ROOT", root), patch.dict(os.environ, env, clear=True), \
                    patch.object(ci.release, "read_crosspoint_version", return_value="1.3.3"), \
                    patch.object(ci, "release_notes", return_value=NOTES):
                ci.configure(args)
                # An operator's existing local configuration is never replaced.
                with self.assertRaises(FileExistsError):
                    ci.configure(args)
            self.assertIn("x3_ota_channel = orbitink-x3-nightly", (root / "platformio.local.ini").read_text())
            self.assertIn("channel=nightly\n", (root / "output").read_text())

    def test_x4c_job_allocates_the_same_build_for_its_own_identity(self):
        outputs = {}
        for board in ("x3", "x4c"):
            with tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                env = {**ENV, "GITHUB_EVENT_NAME": "push", "GITHUB_OUTPUT": str(root / "output")}
                with patch.object(ci, "ROOT", root), patch.dict(os.environ, env, clear=True), \
                        patch.object(ci.release, "read_crosspoint_version", return_value="1.3.3"), \
                        patch.object(ci, "release_notes", return_value=NOTES):
                    ci.configure(SimpleNamespace(channel="nightly", version="", confirm="", board=board))
                outputs[board] = (root / "output").read_text()
                local = (root / "platformio.local.ini").read_text()
            channel = ci.BOARDS[board]["channels"]["nightly"]
            self.assertEqual(local, f"[crosspoint]\n{board}_ota_build = 1801\n{board}_ota_channel = {channel}\n")
        self.assertEqual(outputs["x3"], outputs["x4c"])
        self.assertEqual(outputs["x4c"], "channel=nightly\nbuild=1801\n")

    def test_missing_notes_stop_configuration_before_allocating_build(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            env = {**ENV, "GITHUB_EVENT_NAME": "push"}
            with patch.object(ci, "ROOT", root), patch.dict(os.environ, env, clear=True), \
                    patch.object(ci.release, "read_crosspoint_version", return_value="1.3.3"), \
                    patch.object(ci, "release_notes", side_effect=ValueError("missing notes")):
                with self.assertRaisesRegex(ValueError, "missing notes"):
                    ci.configure(SimpleNamespace(channel="nightly"))
            self.assertFalse((root / "platformio.local.ini").exists())

    def test_repeated_or_older_release_cannot_regress_channel(self):
        releases = [{"tagName": "orbitink-b1901"}, {"tagName": "nightly"}, {"tagName": "x3-ota-b1"}]
        ci.assert_new_build(1902, releases)
        for number in (1901, 1802):
            with self.assertRaises(ValueError):
                ci.assert_new_build(number, releases)

    def test_nightly_identity_and_uint32_build_are_not_relabelled(self):
        firmware = fake_firmware(build=4_000_000_001).replace(b"bookorbit-x3", b"orbitink-x3-nightly")
        identity = manifest.read_identity(firmware)
        self.assertEqual(identity["channel"], ci.CHANNELS["nightly"])
        self.assertEqual(identity["build"], 4_000_000_001)
        with self.assertRaises(manifest.ManifestError):
            manifest.read_identity(fake_firmware(build=4_294_967_296))

    def test_compiled_nightly_literal_matches_signer(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as temporary:
            cpp, binary = Path(temporary) / "identity.cpp", Path(temporary) / "identity"
            cpp.write_text('#define CROSSFADE_OTA_CHANNEL "orbitink-x3-nightly"\n'
                           '#define CROSSFADE_OTA_BUILD 1101\n#include "src/network/OtaChannel.h"\n'
                           '#include <cstdio>\nint main(){ puts(ota_channel::IDENTITY); }\n')
            subprocess.run(["c++", "-std=c++17", "-I", str(root), str(cpp), "-o", str(binary)], check=True)
            self.assertEqual(subprocess.check_output([str(binary)]).strip(),
                             b"CrossFade-OTA/orbitink-x3-nightly/x3-zh-TW/build=1101")

    def test_nightly_signature_covers_channel_and_build(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            key = Keys(root)
            firmware = fake_firmware(build=1101).replace(b"bookorbit-x3", b"orbitink-x3-nightly")
            (root / "firmware.bin").write_bytes(firmware)
            args = SimpleNamespace(firmware=str(root / "firmware.bin"), key=str(key.priv),
                                   tag="orbitink-b1101", repo=ci.LEGACY_REPOSITORY,
                                   out=str(root / "manifest.json"), pubkey_header=str(key.header))
            manifest.cmd_sign(args)
            signed = json.loads((root / "manifest.json").read_text())
            manifest.verify_manifest(signed, firmware, key.point)
            for field, value in [("channel", "bookorbit-x3"), ("build", 1102)]:
                with self.assertRaises(manifest.ManifestError):
                    manifest.verify_manifest({**signed, field: value}, firmware, key.point)

    def test_stable_publish_is_still_refused_before_any_github_call(self):
        with patch.dict(os.environ, {**ENV, "GITHUB_ACTOR": "other"}, clear=True), \
                patch.object(ci, "gh") as github, self.assertRaises(ValueError):
            ci.publish(SimpleNamespace(channel="stable"))
        github.assert_not_called()

    def test_x3_only_stable_cannot_replace_shared_latest(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "RELEASE-NOTES.md").write_text(NOTES)
            for name in ("firmware.bin", "manifest.json"):
                (directory / name).write_bytes(b"signed X3 stable fixture")
            args = SimpleNamespace(directory=directory, channel="stable", build=1201)
            with patch.dict(os.environ, ENV, clear=True), patch.object(ci, "gh") as github, \
                    patch.object(ci, "release_notes", return_value=NOTES), \
                    self.assertRaisesRegex(ValueError, "X3-only stable.*stage-latest"):
                ci.publish(args)
            github.assert_not_called()

    def test_stage_carries_dedicated_notes(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary) / "ci"
            tar = Path(temporary) / "guarded.tar.gz"
            tar.write_bytes(b"guarded fixture")
            firmware = board_firmware("x3", build=2)
            record = {"artifact": str(tar), "embedded_font": ci.kai.nightly_provenance(60000)}
            with patch.object(ci.subprocess, "check_output", return_value=fixtures.HEAD), \
                    patch.object(ci, "release_notes", return_value=NOTES) as notes, \
                    patch.object(ci.assembler, "load_firmware", return_value=(firmware, record)), \
                    patch.object(ci.source, "prepare"), patch.object(ci.lucide_assets, "capture") as capture:
                ci.stage(SimpleNamespace(directory=directory, channel="nightly", build=2))
            notes.assert_called_once_with(fixtures.HEAD)
            capture.assert_called_once_with(ci.ROOT, "freeink-sdk", directory / "lucide-icons.tar.gz")
            self.assertEqual((directory / "RELEASE-NOTES.md").read_text(), BODY)
            self.assertEqual((directory / "firmware.bin").read_bytes(), firmware)
            self.assertEqual((directory / "OrbitInkKai-OFL.txt").read_bytes(), KAI_LICENSE)

    def test_kai_notice_points_to_the_per_board_build_releases(self):
        # The same body goes to the manifest-only nightly/x4c-nightly pointer releases.
        for text in ("OrbitInk Kai", "GuanKiapTsingKhai 1.20", "SIL Open Font License 1.1", "不得單獨販售",
                     "`OrbitInkKai-OFL.txt`", "`corresponding-source.tar.gz`",
                     "`project/docs/zh-tw-embedded-font.md`", "`orbitink-b<build>`", "`orbitink-x4c-b<build>`",
                     "`nightly` 與 `x4c-nightly` 頻道發布頁只放更新清單"):
            self.assertIn(text, ci.KAI_NOTICE)
        self.assertNotIn("本版本", ci.KAI_NOTICE)
        self.assertNotRegex(ci.KAI_NOTICE, r"https?://|@[A-Z_]+@")

    def test_stage_refuses_plain_or_stable_images_and_writes_nothing(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary) / "ci"
            tar = Path(temporary) / "guarded.tar.gz"
            tar.write_bytes(b"guarded fixture")
            font = {"embedded_font": ci.kai.nightly_provenance(60000)}
            full = kai_fixtures.with_asset(board_firmware("x3", build=2), 120000)
            cases = {
                "plain nightly image": ("nightly", board_firmware("x3", build=2, embedded=False), font),
                "nightly image with the full asset as well": ("nightly", full, font),
                "nightly image with only the full asset": (
                    "nightly", kai_fixtures.with_asset(board_firmware("x3", build=2, embedded=False)),
                    {"embedded_font": ci.kai.provenance(60000)}),
                "record without the font": ("nightly", board_firmware("x3", build=2), {}),
                "stable channel": ("stable", board_firmware("x3", build=2, channel="stable"), font),
            }
            for name, (channel, firmware, extra) in cases.items():
                with self.subTest(name), patch.object(ci.subprocess, "check_output", return_value=fixtures.HEAD), \
                        patch.object(ci, "release_notes", return_value=NOTES), \
                        patch.object(ci.assembler, "load_firmware", return_value=(firmware, {"artifact": str(tar), **extra})), \
                        patch.object(ci.source, "prepare") as prepare, \
                        patch.object(ci.lucide_assets, "capture") as capture, \
                        self.assertRaisesRegex(ValueError, "OrbitInk Kai|paired Nightly"):
                    ci.stage(SimpleNamespace(directory=directory, channel=channel, build=2))
                prepare.assert_not_called()
                capture.assert_not_called()
                self.assertFalse(directory.exists(), name)

    def test_missing_or_tampered_staged_notes_block_signing_and_publication(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            args = SimpleNamespace(directory=directory, channel="nightly", build=1101,
                                   x4c_directory=directory, x4c_build=1101)
            with patch.dict(os.environ, ENV, clear=True), patch.object(ci, "release_notes", return_value=NOTES), \
                    patch.object(ci, "gh") as github, patch.object(ci.manifest, "cmd_sign") as sign:
                for body in (None, "Generic installation instructions\n"):
                    if body is not None:
                        (directory / "RELEASE-NOTES.md").write_text(body)
                    for operation in (ci.package, ci.publish):
                        with self.assertRaises((ValueError, FileNotFoundError)):
                            operation(args)
                github.assert_not_called()
                sign.assert_not_called()


class PairedNightly(unittest.TestCase):
    """X3 + X4C nightly from one commit and build: real throwaway-key signing, fake GitHub."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.key = Keys(self.root)
        write_docs(self.root)
        for patcher in (patch.object(ci.manifest, "PUBKEY_HEADER", self.key.header),
                        patch.object(ci, "ROOT", self.root),
                        patch.object(ci, "release_notes", return_value=NOTES),
                        patch.object(ci, "sdk_gitlink", side_effect=fixture_gitlink),
                        patch.object(ci, "committed_version", return_value="1.3.3")):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.firmware = {board: board_firmware(board) for board in ci.BOARDS}
        self.x3 = stage_board(self.root / "ci", "x3", self.firmware["x3"])
        self.x4c = stage_board(self.root / "ci-x4c", "x4c", self.firmware["x4c"])
        self.args = SimpleNamespace(directory=self.x3, x4c_directory=self.x4c, channel="nightly",
                                    build=BUILD, x4c_build=BUILD)

    def package(self, args=None):
        with patch.dict(os.environ, {**ENV, "OTA_SIGNING_KEY_PEM": self.key.priv.read_text()}, clear=True):
            ci.package(args or self.args)
            self.assertNotIn("OTA_SIGNING_KEY_PEM", os.environ)

    def publish(self, github, args=None, env=None):
        with patch.dict(os.environ, env or ENV, clear=True), patch.object(ci, "gh", github):
            ci.publish(args or self.args)

    def signed(self, board, build=1701, tag=None, key=None):
        """A separately signed manifest for this board, e.g. an older pointer."""
        key = key or self.key
        directory = self.root / f"signed-{board}-{build}-{tag}-{key.priv.parent.name}"
        if directory.exists():  # ECDSA signatures differ per call; reuse the same bytes
            return (directory / "manifest.json").read_bytes()
        directory.mkdir()
        (directory / "firmware.bin").write_bytes(board_firmware(board, build=build))
        manifest.cmd_sign(SimpleNamespace(
            firmware=str(directory / "firmware.bin"), key=str(key.priv),
            tag=tag or ci.BOARDS[board]["tag"].format(build), repo=ci.BOARDS[board]["repo"],
            out=str(directory / "manifest.json"), pubkey_header=str(key.header)))
        return (directory / "manifest.json").read_bytes()

    def raw(self, board):
        return ((self.x3 if board == "x3" else self.x4c) / "manifest.json").read_bytes()

    def rewrite_sums(self, directory, board):
        names = [name.format(zip=ci.BOARDS[board]["zip"]) for name in ci.STAGED_ASSETS]
        (directory / "SHA256SUMS").write_text("".join(
            f"{hashlib.sha256((directory / name).read_bytes()).hexdigest()}  {name}\n" for name in names))

    def github(self, fail=None, **pointers):
        """Existing state: one older paired nightly and the X3 nightly pointer."""
        releases = {"orbitink-b1701": FakeGitHub.release(), "orbitink-x4c-b3": FakeGitHub.release(),
                    "nightly": FakeGitHub.release({"manifest.json": self.signed("x3")})}
        for tag, assets in pointers.items():
            releases[tag.replace("_", "-")] = FakeGitHub.release(assets)
        return FakeGitHub(releases, fail)

    def test_package_signs_both_boards_and_assembles_each_delivery(self):
        self.package()
        for board, directory in (("x3", self.x3), ("x4c", self.x4c)):
            spec, firmware = ci.BOARDS[board], self.firmware[board]
            signed = json.loads((directory / "manifest.json").read_text())
            manifest.verify_manifest(signed, firmware, self.key.point)
            self.assertEqual((signed["target"], signed["channel"], signed["build"], signed["url"]), (
                spec["target"], spec["channels"]["nightly"], BUILD,
                f"https://github.com/{spec['repo']}/releases/download/{spec['tag'].format(BUILD)}/firmware.bin"))
            readme = f"{board.upper()} {fixtures.HEAD} {BUILD} {hashlib.sha256(firmware).hexdigest()}"
            self.assertEqual((directory / "README-zh-TW.md").read_text(), readme)
            with zipfile.ZipFile(directory / spec["zip"]) as archive:
                names = archive.namelist()
                self.assertEqual(archive.read("firmware.bin"), firmware)
                self.assertEqual(archive.read("README-zh-TW.md").decode(), readme)
                self.assertFalse(any(name.endswith(".cpfont") for name in names))
                self.assertIn("licenses/dependencies/Arduino-wolfSSL/COPYING", names)
                sdk = "freeink-sdk-x4c" if board == "x4c" else "freeink-sdk"
                self.assertIn(f"licenses/{sdk}/LICENSE", names)
                self.assertEqual(f"licenses/freeink-sdk/LICENSE" in names, board == "x3")
                # Lucide: the verified companion archive and its actual notice, bound to this SDK.
                self.assertEqual(archive.read("lucide-icons.tar.gz"), LUCIDE[sdk][1])
                self.assertEqual(archive.read(f"licenses/{sdk}/libs/assets/Icons/lucide/LICENSE"),
                                 lucide_fixtures.LICENSE)
                # OrbitInk Kai: the reviewed OFL text at the top and from the corresponding source.
                self.assertEqual(archive.read("OrbitInkKai-OFL.txt"), KAI_LICENSE)
                self.assertEqual(archive.read("licenses/project/licenses/OrbitInkKai-OFL.txt"), KAI_LICENSE)
                if board == "x4c":
                    for notice in ("dependencies/SdFat/LICENSE.md",
                                   "freeink-sdk-x4c/libs/font/FreeInkFont/third_party/freetype/FTL.TXT",
                                   "freeink-sdk-x4c/libs/font/FreeInkFont/third_party/freetype/LICENSE.TXT"):
                        self.assertEqual(archive.read("licenses/" + notice), f"actual x4c notice: {notice}\n".encode())
            self.assertEqual([line.split("  ")[1] for line in (directory / "SHA256SUMS").read_text().splitlines()],
                             [name.format(zip=spec["zip"]) for name in ci.STAGED_ASSETS])
        self.assertEqual(json.loads(self.raw("x4c"))["url"],
                         "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-x4c-b1801/firmware.bin")
        self.assertEqual(json.loads(self.raw("x3"))["url"],
                         "https://github.com/SemonCat/BookOrbit-X3/releases/download/orbitink-b1801/firmware.bin")
        # A tampered staged image is still caught on a later run of the signing step.
        (self.x4c / "firmware.bin").write_bytes(b"tampered")
        with patch.dict(os.environ, ENV, clear=True), self.assertRaisesRegex(ValueError, "differs"):
            ci.package(self.args)

    def test_package_refuses_partial_mismatched_or_swapped_pairs_before_signing(self):
        other = stage_board(self.root / "other-build", "x4c", board_firmware("x4c", build=BUILD + 1))
        stable = stage_board(self.root / "stable", "x4c", board_firmware("x4c", channel="stable"))
        empty = self.root / "empty"
        empty.mkdir()
        (empty / "RELEASE-NOTES.md").write_text(NOTES)
        no_notes = stage_board(self.root / "no-notes", "x4c", self.firmware["x4c"])
        (no_notes / "RELEASE-NOTES.md").unlink()
        foreign_lucide = stage_board(self.root / "foreign-lucide", "x4c", self.firmware["x4c"])
        (foreign_lucide / "lucide-icons.tar.gz").write_bytes(LUCIDE["freeink-sdk"][1])
        no_lucide = stage_board(self.root / "no-lucide", "x4c", self.firmware["x4c"])
        (no_lucide / "lucide-icons.tar.gz").unlink()
        other_pin = stage_board(self.root / "other-pin", "x4c", self.firmware["x4c"])
        record = json.loads((other_pin / "record.json").read_text())
        record["sdk_pointers"]["freeink-sdk-x4c"] = "2" * 40
        (other_pin / "record.json").write_text(json.dumps(record))
        cases = {
            "X4C build missing": dict(x4c_build=None),
            "X4C job allocated another build": dict(x4c_build=BUILD + 1),
            "X4C image of another build": dict(x4c_directory=other),
            "X4C stable image": dict(x4c_directory=stable),
            "boards swapped": dict(directory=self.x4c, x4c_directory=self.x3),
            "X3 artifact twice": dict(x4c_directory=self.x3),
            "X4C artifact missing": dict(x4c_directory=empty),
            "X4C notes missing": dict(x4c_directory=no_notes),
            "X4C Lucide archive of the X3 SDK": dict(x4c_directory=foreign_lucide),
            "X4C Lucide archive missing": dict(x4c_directory=no_lucide),
            "X4C record from another SDK pin": dict(x4c_directory=other_pin),
            "both images differ from the committed version": dict(committed="1.3.4"),
        }
        for name, change in cases.items():
            committed = change.pop("committed", "1.3.3")
            args = SimpleNamespace(**{**vars(self.args), **change})
            with self.subTest(name), patch.object(ci.manifest, "cmd_sign") as sign, \
                    patch.object(ci, "committed_version", return_value=committed), \
                    patch.dict(os.environ, {**ENV, "OTA_SIGNING_KEY_PEM": "not used"}, clear=True), \
                    self.assertRaises((ValueError, OSError, manifest.ManifestError)):
                ci.package(args)
            sign.assert_not_called()
            self.assertFalse((self.x3 / "manifest.json").exists(), name)

    def test_package_refuses_nightlies_without_the_pinned_font_or_its_licence_before_signing(self):
        firmware = self.firmware["x4c"]
        corrupt = bytearray(firmware)
        corrupt[60000 + 100] ^= 1

        def staged(name, image=firmware, **kwargs):
            return stage_board(self.root / name, "x4c", image, **kwargs)

        cases = {
            "plain X4C image": staged("plain", board_firmware("x4c", embedded=False)),
            "corrupt asset in the image": staged("corrupt", bytes(corrupt)),
            "asset twice in the image": staged("twice", kai_fixtures.with_ui_asset(firmware, 120000)),
            "full asset linked as well": staged("full-too", kai_fixtures.with_asset(firmware, 120000)),
            "full asset instead of the subset": staged("full-only", kai_fixtures.with_asset(
                board_firmware("x4c", embedded=False))),
            "staged OFL missing": staged("ofl-missing"),
            "staged OFL tampered": staged("ofl-tampered"),
            "source archive without the OFL": staged("src-ofl", source_members={ci.kai.SOURCE_LICENSE: None}),
            "source archive OFL tampered": staged("src-ofl-t", source_members={
                ci.kai.SOURCE_LICENSE: KAI_LICENSE.replace(b"Tony Huang", b"Someone Else")}),
            "source archive without reproduction notes": staged("src-doc", source_members={
                "project/docs/zh-tw-embedded-font.md": None}),
            "source archive without the extraction script": staged("src-script", source_members={
                "project/scripts/orbitink_kai.py": None}),
            "source archive without the subset pin": staged("src-pin", source_members={
                f"project/{ci.kai.UI_PIN_PATH}": None}),
            "source provenance naming the full asset": staged("prov-full", provenance={
                "embedded_font": ci.kai.provenance(60000)}),
            "source provenance without the font": staged("prov-none", provenance={"embedded_font": None}),
            "source provenance of another input": staged("prov-other", provenance={"embedded_font": {
                **ci.kai.nightly_provenance(60000), "base": {**ci.kai.nightly_provenance()["base"],
                "source_url": "https://github.com/SemonCat/OrbitInk/releases/latest"}}}),
            "source provenance of another subset": staged("prov-subset", provenance={"embedded_font": {
                **ci.kai.nightly_provenance(60000), "asset_sha256": ci.kai.ASSET_SHA256}}),
            "source provenance for another image": staged("prov-image", provenance={"firmware_sha256": "0" * 64}),
            "release record without the font": staged("record"),
            "release record at another offset": staged("record-offset"),
            "release body without the font notice": staged("body"),
        }
        (cases["staged OFL missing"] / "OrbitInkKai-OFL.txt").unlink()
        (cases["staged OFL tampered"] / "OrbitInkKai-OFL.txt").write_bytes(KAI_LICENSE + b"edited\n")
        record = json.loads((cases["release record without the font"] / "record.json").read_text())
        del record["embedded_font"]
        (cases["release record without the font"] / "record.json").write_text(json.dumps(record))
        record = json.loads((cases["release record at another offset"] / "record.json").read_text())
        record["embedded_font"]["firmware_offset"] += 1
        (cases["release record at another offset"] / "record.json").write_text(json.dumps(record))
        (cases["release body without the font notice"] / "RELEASE-NOTES.md").write_text(NOTES)
        plain_x3 = stage_board(self.root / "plain-x3", "x3", board_firmware("x3", embedded=False))
        for name, change in {**{name: dict(x4c_directory=d) for name, d in cases.items()},
                             "plain X3 image": dict(directory=plain_x3)}.items():
            args = SimpleNamespace(**{**vars(self.args), **change})
            with self.subTest(name), patch.object(ci.manifest, "cmd_sign") as sign, \
                    patch.dict(os.environ, {**ENV, "OTA_SIGNING_KEY_PEM": "not used"}, clear=True), \
                    self.assertRaises((ValueError, OSError)):
                ci.package(args)
            sign.assert_not_called()
            self.assertFalse((self.x3 / "manifest.json").exists(), name)
        # Stable is never packaged here, even when everything else matches.
        with patch.object(ci.manifest, "cmd_sign") as sign, patch.dict(os.environ, ENV, clear=True), \
                self.assertRaisesRegex(ValueError, "only the paired Nightly"):
            ci.package(SimpleNamespace(**{**vars(self.args), "channel": "stable"}))
        sign.assert_not_called()

    def resigned_x4c(self, name, firmware=None, staged=None, zip_members=None):
        """A packaged X4C copy changed as given, then re-signed and re-summed with the pinned test key,
        so that only the OrbitInk Kai checks can refuse it at publication."""
        directory = self.root / name
        shutil.copytree(self.x4c, directory)
        if firmware is not None:
            (directory / "firmware.bin").write_bytes(firmware)
            manifest.cmd_sign(SimpleNamespace(
                firmware=str(directory / "firmware.bin"), key=str(self.key.priv),
                tag=ci.BOARDS["x4c"]["tag"].format(BUILD), repo=ci.BOARDS["x4c"]["repo"],
                out=str(directory / "manifest.json"), pubkey_header=str(self.key.header)))
        for staged_name, data in (staged or {}).items():
            (directory / staged_name).write_bytes(data)
        members = {"firmware.bin": (directory / "firmware.bin").read_bytes(),
                   "manifest.json": (directory / "manifest.json").read_bytes(), **(zip_members or {})}
        with zipfile.ZipFile(self.x4c / "orbitink-x4c.zip") as source, \
                zipfile.ZipFile(directory / "orbitink-x4c.zip", "w") as target:
            for item in source.namelist():
                data = members.get(item, source.read(item))
                if data is not None:
                    target.writestr(item, data)
        self.rewrite_sums(directory, "x4c")
        return directory

    def test_publication_rechecks_the_pinned_font_and_licence_before_any_github_call(self):
        self.package()
        other_image = stage_board(self.root / "other-image", "x4c", self.firmware["x4c"],
                                  provenance={"firmware_sha256": "0" * 64})
        no_provenance = stage_board(self.root / "no-provenance", "x4c", self.firmware["x4c"],
                                    provenance={"embedded_font": None})
        tampered = KAI_LICENSE.replace(b"Tony Huang", b"Someone Else")
        ofl, source_ofl = "OrbitInkKai-OFL.txt", "licenses/project/licenses/OrbitInkKai-OFL.txt"
        cases = {
            "plain image, validly signed": dict(x4c_directory=self.resigned_x4c(
                "plain", firmware=board_firmware("x4c", embedded=False))),
            "staged OFL tampered": dict(x4c_directory=self.resigned_x4c("ofl", staged={ofl: tampered})),
            "OFL missing from the ZIP": dict(x4c_directory=self.resigned_x4c("zip-ofl", zip_members={ofl: None})),
            "OFL tampered in the ZIP": dict(x4c_directory=self.resigned_x4c("zip-ofl-t", zip_members={ofl: tampered})),
            "source OFL missing from the ZIP": dict(x4c_directory=self.resigned_x4c(
                "zip-src", zip_members={source_ofl: None})),
            "source archive without font provenance": dict(x4c_directory=self.resigned_x4c(
                "source", staged={"corresponding-source.tar.gz":
                                  (no_provenance / "corresponding-source.tar.gz").read_bytes()})),
            "source archive for another image": dict(x4c_directory=self.resigned_x4c(
                "source-image", staged={"corresponding-source.tar.gz":
                                        (other_image / "corresponding-source.tar.gz").read_bytes()})),
            "ZIP source archive without font provenance": dict(x4c_directory=self.resigned_x4c(
                "zip-source", zip_members={"corresponding-source.tar.gz":
                                           (no_provenance / "corresponding-source.tar.gz").read_bytes()})),
            "release body without the font notice": dict(x4c_directory=self.resigned_x4c(
                "body", staged={"RELEASE-NOTES.md": NOTES.encode()})),
        }
        for name, change in cases.items():
            github = self.github()
            with self.subTest(name), self.assertRaises((ValueError, KeyError)):
                self.publish(github, SimpleNamespace(**{**vars(self.args), **change}))
            self.assertEqual(github.calls, [], name)
        # The untouched pair still publishes.
        github = self.github()
        self.publish(github)
        self.assertIn("orbitink-x4c-b1801", github.releases)

    def test_publication_needs_only_the_public_release_assets(self):
        """publish() reads the files it uploads (plus the body), never the private staging record."""
        self.package()
        public = {}
        for board, directory in (("x3", self.x3), ("x4c", self.x4c)):
            target = self.root / f"public-{board}"
            target.mkdir()
            names = [name.format(zip=ci.BOARDS[board]["zip"]) for name in ci.STAGED_ASSETS]
            for name in [*names, "SHA256SUMS", "RELEASE-NOTES.md"]:
                shutil.copyfile(directory / name, target / name)
            public[board] = target
        self.assertFalse(any((public["x4c"] / name).exists()
                             for name in ("record.json", "signing-record.json", "guarded.tar.gz")))
        github = self.github()
        self.publish(github, SimpleNamespace(**{**vars(self.args), "directory": public["x3"],
                                                "x4c_directory": public["x4c"]}))
        for board in ("x3", "x4c"):
            assets = github.releases[ci.BOARDS[board]["tag"].format(BUILD)]["assets"]
            self.assertEqual(assets["OrbitInkKai-OFL.txt"], KAI_LICENSE)
            self.assertEqual(ci.kai.require_nightly_embedded(assets["firmware.bin"]), 60000)
            self.assertEqual(ci.kai.locate(assets["firmware.bin"]), [])  # never the full asset

    def test_publish_stages_both_immutable_releases_before_moving_all_pointers(self):
        self.package()
        github = self.github()
        self.publish(github)
        for board in ("x3", "x4c"):
            release = github.releases[ci.BOARDS[board]["tag"].format(BUILD)]
            self.assertEqual((release["draft"], release["prerelease"], release["target"]), (False, True, fixtures.HEAD))
            zip_name = ci.BOARDS[board]["zip"]
            self.assertEqual(sorted(release["assets"]), sorted(["firmware.bin", "manifest.json", "SHA256SUMS",
                                                                "corresponding-source.tar.gz", zip_name,
                                                                "README-zh-TW.md", "lucide-icons.tar.gz",
                                                                "OrbitInkKai-OFL.txt"]))
            self.assertEqual(release["assets"]["OrbitInkKai-OFL.txt"], KAI_LICENSE)
            self.assertEqual(release["assets"]["lucide-icons.tar.gz"], LUCIDE[ci.BOARDS[board]["sdk"]][1])
            self.assertEqual(release["assets"]["firmware.bin"], self.firmware[board])
        nightly, mirror = github.releases["nightly"], github.releases["x4c-nightly"]
        self.assertEqual(nightly["assets"], {"manifest.json": self.raw("x3"), "manifest-x4c.json": self.raw("x4c")})
        # Byte-identical compatibility mirror for X4C firmware 1.4.0.
        self.assertEqual(mirror["assets"], {"manifest.json": self.raw("x4c")})
        self.assertEqual((mirror["draft"], mirror["prerelease"]), (False, True))
        writes = [call[1:3] + ((Path(call[3]).name,) if call[1] == "upload" else ()) for call in github.writes()]
        self.assertEqual(writes, [
            ("create", "orbitink-x4c-b1801"), ("create", "orbitink-b1801"),
            ("edit", "orbitink-x4c-b1801"), ("edit", "orbitink-b1801"), ("create", "x4c-nightly"),
            ("upload", "nightly", "manifest-x4c.json"), ("upload", "x4c-nightly", "manifest.json"),
            ("upload", "nightly", "manifest.json"), ("edit", "nightly"), ("edit", "x4c-nightly")])
        for call in github.writes():
            if call[1] == "create" and call[2].startswith("orbitink-"):
                self.assertIn("--draft", call)
                self.assertIn("--prerelease", call)
                self.assertIn("--latest=false", call)
            if "--notes-file" in call:
                notes_file = Path(call[call.index("--notes-file") + 1])
                self.assertEqual(notes_file.name, "RELEASE-NOTES.md")
                self.assertEqual(notes_file.read_text(), BODY)
        create = next(call for call in github.calls if call[1:3] == ("create", "orbitink-b1801"))
        self.assertEqual(create[create.index("--title") + 1], "nightly")
        self.assertIn("README-zh-TW.md", [Path(arg).name for arg in create])
        # The same run cannot publish again: the pair now exists.
        before = json.loads(json.dumps(github.releases, default=lambda data: data.hex()))
        github.calls.clear()
        with self.assertRaisesRegex(ValueError, "stale/repeated"):
            self.publish(github)
        self.assertEqual(github.writes(), [])
        self.assertEqual(json.loads(json.dumps(github.releases, default=lambda data: data.hex())), before)

    def test_replayed_or_stale_runs_change_nothing(self):
        self.package()
        cases = {
            "X4C half already published": self.github(orbitink_x4c_b1801={}),
            "newer X3 build exists": self.github(orbitink_b1901={}),
            "leftover draft of this build": self.github(fail=None, orbitink_b1801={}),
            "pointer already at this build": self.github(nightly={"manifest.json": self.signed("x3", build=BUILD)}),
            "newer X4C mirror": self.github(x4c_nightly={"manifest.json": self.signed("x4c", build=2001)}),
            "unreadable X4C pointer": self.github(nightly={"manifest.json": self.signed("x3"),
                                                           "manifest-x4c.json": b"not json"}),
        }
        for name, github in cases.items():
            with self.subTest(name), self.assertRaisesRegex(ValueError, "stale/repeated|not a readable"):
                self.publish(github)
            self.assertEqual(github.writes(), [], name)

    def test_wrong_inputs_are_refused_before_any_github_call(self):
        self.package()
        (self.root / "other").mkdir()
        other_key = Keys(self.root / "other")
        signed = json.loads(self.raw("x4c"))

        def x4c_copy(name, manifest_bytes=None, firmware=None, zip_members=None):
            directory = self.root / name
            directory.mkdir()
            for path in self.x4c.iterdir():
                if path.is_file():
                    (directory / path.name).write_bytes(path.read_bytes())
            if manifest_bytes is not None or zip_members is not None:
                members = {"manifest.json": manifest_bytes} if manifest_bytes is not None else zip_members
                for staged_name in ("manifest.json", "lucide-icons.tar.gz"):
                    if members.get(staged_name) is not None:
                        (directory / staged_name).write_bytes(members[staged_name])
                # Keep the delivery archive consistent so only the intended check can fire.
                with zipfile.ZipFile(self.x4c / "orbitink-x4c.zip") as source, \
                        zipfile.ZipFile(directory / "orbitink-x4c.zip", "w") as target:
                    for item in source.namelist():
                        data = members.get(item, source.read(item))
                        if data is not None:
                            target.writestr(item, data)
            if firmware is not None:
                (directory / "firmware.bin").write_bytes(firmware)
                return directory  # SHA256SUMS left stale
            self.rewrite_sums(directory, "x4c")
            return directory

        tampered = bytearray(self.firmware["x4c"])
        tampered[100] ^= 1
        cases = {
            "unsigned build change": dict(x4c_directory=x4c_copy(
                "build", json.dumps({**signed, "build": BUILD + 1}).encode())),
            "altered signature": dict(x4c_directory=x4c_copy(
                "sig", manifest.serialize({**signed, "sig": signed["sig"][::-1]}))),
            "signed for another tag": dict(x4c_directory=x4c_copy(
                "tag", self.signed("x4c", build=BUILD, tag="orbitink-x4c-b1802"))),
            "signed by another key": dict(x4c_directory=x4c_copy(
                "key", self.signed("x4c", build=BUILD, key=other_key))),
            "firmware changed after SHA256SUMS": dict(x4c_directory=x4c_copy("fw", firmware=bytes(tampered))),
            "X3 manifest as X4C": dict(x4c_directory=x4c_copy("x3", self.raw("x3"))),
            "X3 SDK Lucide asset in the X4C release": dict(x4c_directory=x4c_copy(
                "lucide", zip_members={"lucide-icons.tar.gz": LUCIDE["freeink-sdk"][1]})),
            "Lucide notice missing from the X4C ZIP": dict(x4c_directory=x4c_copy(
                "notice", zip_members={"licenses/freeink-sdk-x4c/libs/assets/Icons/lucide/LICENSE": None})),
            "X4C build mismatch": dict(x4c_build=BUILD + 1),
            "X4C half missing": dict(x4c_build=None),
            "boards swapped": dict(directory=self.x4c, x4c_directory=self.x3),
        }
        for name, change in cases.items():
            github = self.github()
            with self.subTest(name), self.assertRaises((ValueError, OSError, manifest.ManifestError)):
                self.publish(github, SimpleNamespace(**{**vars(self.args), **change}))
            self.assertEqual(github.calls, [], name)
        github = self.github()
        with self.assertRaisesRegex(ValueError, "not built from"):
            self.publish(github, env={**ENV, "GITHUB_SHA": "b" * 40})
        self.assertEqual(github.calls, [])
        with patch.object(ci, "committed_version", return_value="1.3.4"), \
                self.assertRaisesRegex(ValueError, "differs from committed '1.3.4'"):
            self.publish(github)
        self.assertEqual(github.calls, [])

    def test_failed_draft_upload_deletes_drafts_and_publishes_nothing(self):
        self.package()
        github = self.github(fail=lambda args: args[1:3] == ("create", "orbitink-b1801"))
        before = {tag: dict(release["assets"]) for tag, release in github.releases.items()}
        with self.assertRaisesRegex(ValueError, "published: none; no channel pointer"):
            self.publish(github)
        self.assertEqual({tag: release["assets"] for tag, release in github.releases.items()}, before)

    def test_failed_x3_publication_keeps_public_x4c_release_and_moves_no_pointer(self):
        self.package()
        github = self.github(fail=lambda args: args[1:4] == ("edit", "orbitink-b1801", "--repo"))
        with self.assertRaisesRegex(ValueError, "published: \\['orbitink-x4c-b1801'\\]; no channel pointer"):
            self.publish(github)
        self.assertFalse(github.releases["orbitink-x4c-b1801"]["draft"])
        self.assertNotIn("orbitink-b1801", github.releases)  # unpublished draft removed
        self.assertEqual(github.releases["nightly"]["assets"], {"manifest.json": self.signed("x3")})
        self.assertNotIn("x4c-nightly", github.releases)

    def test_pointer_failure_restores_previous_bytes(self):
        self.package()
        old = {"manifest.json": self.signed("x3"), "manifest-x4c.json": self.signed("x4c")}
        new_x3 = self.raw("x3")
        github = self.github(
            fail=lambda args: args[1] == "upload" and Path(args[3]).read_bytes() == new_x3, nightly=old)
        with self.assertRaisesRegex(ValueError, "previous nightly pointers restored and verified"):
            self.publish(github)
        self.assertEqual(github.releases["nightly"]["assets"], old)
        self.assertEqual(github.releases["x4c-nightly"]["assets"], {})  # absent before, removed again
        # Both immutable releases stay; the next run must use a higher build.
        self.assertFalse(github.releases["orbitink-b1801"]["draft"])

    def test_corrupt_read_back_restores_and_failed_restore_is_reported(self):
        self.package()
        old = {"manifest.json": self.signed("x3"), "manifest-x4c.json": self.signed("x4c")}

        class Truncating(FakeGitHub):
            def __call__(inner, *args):
                result = super().__call__(*args)
                if args[1:3] == ("upload", "x4c-nightly"):
                    inner.releases["x4c-nightly"]["assets"]["manifest.json"] = b"{}"
                return result

        github = Truncating(self.github(nightly=old).releases)
        with self.assertRaisesRegex(ValueError, "read-back mismatch.*restored and verified"):
            self.publish(github)
        self.assertEqual(github.releases["nightly"]["assets"], old)
        old_x4c = old["manifest-x4c.json"]
        github = self.github(
            fail=lambda args: args[1] == "upload" and Path(args[3]).read_bytes() in (self.raw("x3"), old_x4c),
            nightly=old)
        with self.assertRaisesRegex(ValueError, "RESTORE FAILED") as failure:
            self.publish(github)
        message = str(failure.exception)
        self.assertIn("nightly/manifest-x4c.json must be a copy of orbitink-x4c-b1701/manifest.json "
                      f"(sha256 {hashlib.sha256(old_x4c).hexdigest()})", message)
        self.assertNotIn("nightly/manifest.json must", message)  # the X3 pointer was restored
        self.assertNotIn("x4c-nightly/", message)  # absent before; its removal was verified

    def test_partial_pointer_states_complete_or_restore_exactly(self):
        """Real-world starting points: X3 pointer only, X4C pointer without its 1.4.0 mirror, etc."""
        self.package()
        old_x3, old_x4c = self.signed("x3"), self.signed("x4c")
        new = {"nightly": {"manifest.json": self.raw("x3"), "manifest-x4c.json": self.raw("x4c")},
               "x4c-nightly": {"manifest.json": self.raw("x4c")}}
        starts = {
            "X3 pointer only (current production)": {},
            "X4C pointer but empty mirror release": dict(
                nightly={"manifest.json": old_x3, "manifest-x4c.json": old_x4c}, x4c_nightly={}),
            "mirror only, no nightly release yet": dict(x4c_nightly={"manifest.json": old_x4c}),
        }
        for name, pointers in starts.items():
            with self.subTest(name):
                github = self.github(**pointers)
                if "nightly" not in pointers and "x4c_nightly" in pointers:
                    del github.releases["nightly"]
                before = {tag: dict(github.releases[tag]["assets"]) for tag in ci.NIGHTLY_RELEASES
                          if tag in github.releases}
                self.publish(github)
                self.assertEqual({tag: github.releases[tag]["assets"] for tag in ci.NIGHTLY_RELEASES}, new)
                created = [call[2] for call in github.writes() if call[1] == "create"]
                self.assertEqual(sorted(tag for tag in created if tag in ci.NIGHTLY_RELEASES),
                                 sorted(set(ci.NIGHTLY_RELEASES) - set(before)))
                # Same partial start, failing at the last (X3) pointer: every pointer returns to it.
                new_x3 = self.raw("x3")
                github = self.github(fail=lambda args: args[1] == "upload" and Path(args[3]).read_bytes() == new_x3,
                                     **pointers)
                if "nightly" not in pointers and "x4c_nightly" in pointers:
                    del github.releases["nightly"]
                with self.assertRaisesRegex(ValueError, "restored and verified"):
                    self.publish(github)
                after = {tag: github.releases[tag]["assets"] for tag in ci.NIGHTLY_RELEASES}
                self.assertEqual(after, {tag: before.get(tag, {}) for tag in ci.NIGHTLY_RELEASES})

    def test_stage_x4c_refuses_another_allocation_and_writes_nothing(self):
        directory = self.root / "staged-x4c"
        args = SimpleNamespace(channel="nightly", build=BUILD, x4c_directory=directory)
        with patch.object(ci.subprocess, "check_output", return_value=fixtures.HEAD), \
                patch.object(ci.release_x4c, "snapshot", return_value={}), \
                patch.object(ci.x4c_source, "prepare") as prepare, \
                patch.object(ci.lucide_assets, "capture") as capture, \
                patch.object(ci, "X4C_REPORT", self.x4c / "record.json"):
            for firmware in (board_firmware("x4c", build=BUILD + 1), board_firmware("x4c", channel="stable"),
                             board_firmware("x3"), board_firmware("x4c", embedded=False)):
                with patch.object(ci.x4c_source, "guarded_firmware", return_value=(firmware, None)), \
                        self.assertRaises((ValueError, manifest.ManifestError)):
                    ci.stage_x4c(args)
                self.assertFalse(directory.exists())
            prepare.assert_not_called()
            capture.assert_not_called()
            record = {"artifact": str(self.x4c / "guarded.tar.gz"), "board": "x4c"}
            with patch.object(ci.x4c_source, "guarded_firmware", return_value=(self.firmware["x4c"], None)):
                prepare.return_value = record
                ci.stage_x4c(args)
            capture.assert_called_once_with(self.root, "freeink-sdk-x4c", directory / "lucide-icons.tar.gz")
        self.assertEqual(json.loads((directory / "record.json").read_text())["artifact"], "guarded.tar.gz")
        self.assertEqual((directory / "firmware.bin").read_bytes(), self.firmware["x4c"])
        self.assertEqual((directory / "RELEASE-NOTES.md").read_text(), BODY)
        self.assertEqual((directory / "OrbitInkKai-OFL.txt").read_bytes(), KAI_LICENSE)


class WorkflowContract(unittest.TestCase):
    """Text-level checks of orbitink.yml (no YAML dependency)."""

    WORKFLOW = (Path(__file__).resolve().parent.parent / ".github/workflows/orbitink.yml").read_text()
    # sha256 of the one-shot dual-stable-140 job text, unchanged since its review.
    DUAL_STABLE_SHA256 = "1364492c4dd2883d0a7ac74242c968eb9d5fa872f41f6356b6d4df6eed7695e8"

    def jobs(self):
        body = self.WORKFLOW.split("\njobs:\n", 1)[1]
        parts = re.split(r"^  ([A-Za-z0-9_-]+):\n", body, flags=re.M)
        return dict(zip(parts[1::2], parts[2::2]))

    def test_both_boards_build_separately_and_release_needs_both(self):
        jobs = self.jobs()
        self.assertEqual(set(jobs), {"build", "build-x4c", "release", "dual-stable-140"})
        condition = lambda job: re.search(r"^    if: (.*)$", jobs[job], re.M).group(1)
        self.assertEqual(condition("build"), condition("build-x4c"))
        self.assertIn("needs: [build, build-x4c]", jobs["release"])
        self.assertIn("configure --board x4c", jobs["build-x4c"])
        self.assertIn("python scripts/release_x4c_zh_tw.py", jobs["build-x4c"])
        self.assertIn("stage-x4c", jobs["build-x4c"])
        self.assertIn("name: unsigned-x4c-${{ github.run_id }}-${{ github.run_attempt }}", jobs["build-x4c"])
        self.assertIn("name: unsigned-x4c-${{ github.run_id }}-${{ github.run_attempt }}", jobs["release"])
        for command in ("package", "publish"):
            self.assertRegex(jobs["release"], rf"orbitink_ci.py {command} .*--x4c-build \"\$X4C_BUILD\"")
        self.assertIn("group: orbitink-channels", jobs["release"])
        self.assertIn("cancel-in-progress: false", jobs["release"])

    def test_signing_key_reaches_only_signing_steps(self):
        jobs = self.jobs()
        for job in ("build", "build-x4c"):
            self.assertNotIn("secrets.", jobs[job])
            self.assertNotIn("contents: write", jobs[job])
            self.assertIn("persist-credentials: false", jobs[job])
        steps = re.split(r"^      - ", jobs["release"], flags=re.M)
        with_key = [step for step in steps if "OTA_SIGNING_KEY_PEM" in step]
        self.assertEqual(len(with_key), 1)
        self.assertIn("orbitink_ci.py package", with_key[0])
        self.assertNotIn("GH_TOKEN", with_key[0])
        self.assertEqual(self.WORKFLOW.count("secrets.OTA_SIGNING_KEY_PEM"), 2)  # + the one-shot stable job
        self.assertIn("permissions:\n  contents: read\n", self.WORKFLOW)

    def test_one_shot_stable_job_is_unchanged(self):
        block = self.jobs()["dual-stable-140"]
        self.assertEqual(hashlib.sha256(block.encode()).hexdigest(), self.DUAL_STABLE_SHA256)


class SharedLatest(unittest.TestCase):
    """Paired X3 + X4C Latest staging with throwaway keys; never calls GitHub or downloads."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.key = Keys(self.root)
        pinned = patch.object(ci.manifest, "PUBKEY_HEADER", self.key.header)
        pinned.start()
        self.addCleanup(pinned.stop)
        self.x3 = self.signed("x3", fake_firmware(build=3501), "orbitink-b3501", ci.LEGACY_REPOSITORY)
        self.x4c = self.signed("x4c", fake_x4c_firmware(build=3), "orbitink-x4c-b3", ci.REPOSITORY)

    def signed(self, name, firmware, tag, repo, key=None):
        key = key or self.key
        firmware_path, manifest_path = self.root / f"{name}.bin", self.root / f"{name}.json"
        firmware_path.write_bytes(firmware)
        manifest.cmd_sign(SimpleNamespace(firmware=str(firmware_path), key=str(key.priv), tag=tag, repo=repo,
                                          out=str(manifest_path), pubkey_header=str(key.header)))
        return firmware_path, manifest_path

    def copy(self, name, data):
        path = self.root / name
        path.write_bytes(data)
        return path

    def stage(self, x3=None, x4c=None, version="1.3.3", directory=None):
        x3, x4c = x3 or self.x3, x4c or self.x4c
        args = SimpleNamespace(x3_firmware=x3[0], x3_manifest=x3[1], x4c_firmware=x4c[0], x4c_manifest=x4c[1],
                               version=version, directory=directory or self.root / "latest")
        ci.stage_latest(args)
        return args.directory

    def test_pair_stages_only_verified_bytes_with_checksums(self):
        with patch.object(ci, "gh") as github:
            directory = self.stage()
        github.assert_not_called()
        x3, x4c = self.x3[0].read_bytes(), self.x4c[0].read_bytes()
        expected = {"firmware.bin": x3, "manifest.json": self.x3[1].read_bytes(),
                    "OrbitInk-1.3.3-x3.bin": x3, "OrbitInk-1.3.3-x4c.bin": x4c,
                    "manifest-x4c.json": self.x4c[1].read_bytes()}
        for name, data in expected.items():
            self.assertEqual((directory / name).read_bytes(), data, name)
        self.assertEqual((directory / "OrbitInk-1.3.3-SHA256SUMS").read_text(), "".join(
            f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in expected.items()))
        # Old X4C firmware polls x4c-stable/manifest.json: the mirror carries the same signed bytes.
        self.assertEqual(ci.X4C_LEGACY_MANIFEST_URL,
                         "https://github.com/SemonCat/OrbitInk/releases/download/x4c-stable/manifest.json")
        self.assertEqual((directory / "x4c-stable/manifest.json").read_bytes(), expected["manifest-x4c.json"])
        self.assertEqual(sorted(p.relative_to(directory).as_posix() for p in directory.rglob("*") if p.is_file()),
                         sorted([*expected, "OrbitInk-1.3.3-SHA256SUMS", "x4c-stable/manifest.json"]))

    def test_staged_names_are_the_files_each_board_requests(self):
        ini = (Path(__file__).resolve().parent.parent / "platformio.ini").read_text()
        for env, target in (("x3_zh_tw_custom", "x3-zh-TW"), ("x4c_zh_tw_custom", "x4c-zh-TW")):
            section = re.search(rf"^\[env:{env}\]\n(.*?)(?=^\[)", ini, re.M | re.S).group(1)
            url = re.search(r'^\s*-DCROSSFADE_OTA_MANIFEST_URL=\\"([^"\\]+)\\"', section, re.M).group(1)
            self.assertEqual(url, ci.LATEST_ROOT + ci.LATEST_MANIFESTS[target])
        self.assertNotEqual(ci.LATEST_MANIFESTS["x3-zh-TW"], ci.LATEST_MANIFESTS["x4c-zh-TW"])

    def test_mismatched_or_tampered_pairs_stage_nothing(self):
        (self.root / "other").mkdir()
        other = Keys(self.root / "other")
        x4c_fw, x4c_man = self.x4c
        signed = json.loads(x4c_man.read_text())
        tampered_fw = bytearray(x4c_fw.read_bytes())
        tampered_fw[100] ^= 1
        cases = {
            "boards swapped": dict(x3=self.x4c, x4c=self.x3),
            "X3 manifest for the X4C image": dict(x3=(x4c_fw, self.x3[1])),
            "other X3 version": dict(x3=self.signed(
                "v", fake_firmware(build=3502, version="1.3.4"), "orbitink-b3502", ci.LEGACY_REPOSITORY)),
            "other requested version": dict(version="1.3.4"),
            "X3 nightly": dict(x3=self.signed(
                "n3", fake_firmware(build=3503).replace(b"bookorbit-x3", b"orbitink-x3-nightly"),
                "orbitink-b3503", ci.LEGACY_REPOSITORY)),
            "X4C nightly": dict(x4c=self.signed(
                "n4", fake_x4c_firmware(build=4, channel="orbitink-x4c-nightly"), "orbitink-x4c-b4", ci.REPOSITORY)),
            "X3 URL outside the legacy prefix": dict(x3=self.signed(
                "r", fake_firmware(build=3504), "orbitink-b3504", ci.REPOSITORY)),
            "one tag for both boards": dict(x3=self.signed(
                "t", fake_firmware(build=3505), "orbitink-x4c-b3", ci.LEGACY_REPOSITORY)),
            "key other than the pinned one": dict(x4c=self.signed(
                "k", fake_x4c_firmware(build=5), "orbitink-x4c-b5", ci.REPOSITORY, other)),
            "tampered manifest": dict(x4c=(x4c_fw, self.copy("m.json", json.dumps(
                {**signed, "build": signed["build"] + 1}).encode()))),
            "tampered firmware": dict(x4c=(self.copy("f.bin", bytes(tampered_fw)), x4c_man)),
            "oversized manifest": dict(x4c=(x4c_fw, self.copy("o.json", x4c_man.read_bytes() + b" " * 2048))),
        }
        for index, (name, case) in enumerate(cases.items()):
            directory = self.root / f"out-{index}"
            with self.subTest(name), self.assertRaises((ValueError, manifest.ManifestError)):
                self.stage(**case, directory=directory)
            self.assertFalse(directory.exists(), name)

    def test_cli_without_the_x4c_half_fails_closed_with_the_paired_command(self):
        directory = self.root / "latest"
        argv = ["orbitink_ci.py", "stage-latest", "--version", "1.3.3", "--x3-firmware", str(self.x3[0]),
                "--x3-manifest", str(self.x3[1]), "--directory", str(directory)]
        error = io.StringIO()
        with patch.object(sys, "argv", argv), contextlib.redirect_stderr(error):
            self.assertEqual(ci.main(), 1)
        self.assertIn("--x4c-manifest", error.getvalue())
        self.assertFalse(directory.exists())


class ReleaseNotes(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.patch = patch.object(ci, "ROOT", self.root)
        self.patch.start()
        self.addCleanup(self.patch.stop)
        self.git("init", "-q")
        (self.root / "src").mkdir()
        (self.root / "src/main.cpp").write_text("firmware v1\n")
        self.commit()

    def git(self, *args):
        return subprocess.check_output(["git", *args], cwd=self.root, stderr=subprocess.PIPE).decode().strip()

    def commit(self):
        self.git("add", ".")
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "fixture")

    def write_notes(self, body=NOTES, marker=None):
        path = self.root / ci.NOTES_SOURCE
        path.parent.mkdir(exist_ok=True)
        path.write_text(f"<!-- source-sha256: {marker or ci.notes_hash()} -->\n\n{body}")
        self.commit()

    def test_missing_and_stale_notes_fail_then_current_notes_pass(self):
        with self.assertRaisesRegex(ValueError, "missing"):
            ci.release_notes("HEAD")
        self.write_notes()
        self.assertEqual(ci.release_notes("HEAD"), NOTES)
        (self.root / "src/main.cpp").write_text("firmware v2\n")
        self.commit()
        with self.assertRaisesRegex(ValueError, "stale"):
            ci.release_notes("HEAD")
        self.write_notes("- Improve the new version's reading behavior.\n")
        self.assertIn("new version", ci.release_notes("HEAD"))

    def test_uncommitted_notes_cannot_mask_stale_source(self):
        self.write_notes()
        (self.root / "src/main.cpp").write_text("firmware v2\n")
        self.commit()
        (self.root / ci.NOTES_SOURCE).write_text(f"<!-- source-sha256: {ci.notes_hash()} -->\n\n{NOTES}")
        with self.assertRaisesRegex(ValueError, "stale"):
            ci.release_notes("HEAD")

    def test_stale_notes_block_every_ci_entrypoint_before_external_effects(self):
        self.write_notes()
        directory = self.root / "staged"
        directory.mkdir()
        (directory / "RELEASE-NOTES.md").write_text(NOTES)
        (self.root / "src/main.cpp").write_text("firmware v2\n")
        self.commit()
        env = {**ENV, "GITHUB_SHA": self.git("rev-parse", "HEAD")}
        args = SimpleNamespace(channel="nightly", build=1101, directory=directory,
                               x4c_build=1101, x4c_directory=directory)
        with patch.dict(os.environ, env, clear=True), patch.object(ci, "gh") as github, \
                patch.object(ci.manifest, "cmd_sign") as sign, \
                patch.object(ci.release, "read_crosspoint_version", return_value="1.3.3"):
            for operation in (ci.configure, ci.stage, ci.stage_x4c, ci.package, ci.publish):
                with self.subTest(operation=operation.__name__), self.assertRaisesRegex(ValueError, "stale"):
                    operation(args)
            github.assert_not_called()
            sign.assert_not_called()
        self.assertFalse((self.root / "platformio.local.ini").exists())

    def test_concise_bullets_required(self):
        for body in ("", "Installation and licensing paragraphs\n", "- TODO\n", "- https://example.invalid\n",
                     "- " + "x" * 99 + "\n", NOTES * 5):
            self.write_notes(body)
            with self.subTest(body=body), self.assertRaisesRegex(ValueError, "1-4"):
                ci.release_notes("HEAD")
        self.write_notes("- " + "中" * 98 + "\n")
        self.assertEqual(ci.release_notes("HEAD"), "- " + "中" * 98 + "\n")

    def test_editorial_only_changes_keep_binding_but_mixed_firmware_invalidates_it(self):
        self.write_notes()
        before = ci.notes_hash()
        for name in ci.EDITORIAL_PATHS - {ci.NOTES_SOURCE}:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("editorial change\n")
        self.commit()
        self.assertEqual(ci.notes_hash(), before)
        self.assertEqual(ci.release_notes("HEAD"), NOTES)
        (self.root / "src/main.cpp").write_text("firmware v2\n")
        self.commit()
        self.assertNotEqual(ci.notes_hash(), before)

    def test_sdk_gitlink_change_requires_fresh_notes(self):
        self.git("update-index", "--add", "--cacheinfo", "160000," + "a" * 40 + ",freeink-sdk")
        (self.root / "freeink-sdk").mkdir()
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "sdk v1")
        self.write_notes()
        self.git("update-index", "--cacheinfo", "160000," + "b" * 40 + ",freeink-sdk")
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "sdk v2")
        with self.assertRaisesRegex(ValueError, "stale"):
            ci.release_notes("HEAD")

    def test_workflow_ignores_only_editorial_pushes_not_mixed_firmware_changes(self):
        workflow = (Path(__file__).resolve().parent.parent / ".github/workflows/orbitink.yml").read_text()
        block = workflow.split("    paths-ignore:\n", 1)[1].split("  workflow_dispatch:", 1)[0]
        patterns = {line.strip()[2:] for line in block.splitlines() if line.strip().startswith("- ")}
        self.assertEqual(patterns, ci.EDITORIAL_PATHS)
        def triggers(paths):
            return any(not any(fnmatch.fnmatchcase(path, pattern) for pattern in patterns) for path in paths)
        self.assertFalse(triggers(sorted(ci.EDITORIAL_PATHS)))
        for firmware in ("src/main.cpp", "lib/FirmwareUpdate/OtaHttp.h", "platformio.ini", "freeink-sdk"):
            self.assertTrue(triggers([ci.NOTES_SOURCE, firmware]))


if __name__ == "__main__":
    unittest.main()
