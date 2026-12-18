"""Channel CI safety and real throwaway-key assembly; never invokes GitHub or a release build."""

import contextlib
import fnmatch
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import orbitink_ci as ci
import make_ota_manifest as manifest
import test_assemble_x3_ota as fixtures
from test_make_ota_manifest import Keys, fake_firmware, fake_x4c_firmware

ENV = {"GITHUB_REPOSITORY": ci.REPOSITORY, "GITHUB_REF": "refs/heads/main",
       "GITHUB_EVENT_NAME": "workflow_dispatch", "GITHUB_ACTOR": "SemonCat",
       "GITHUB_SHA": fixtures.HEAD, "GITHUB_RUN_NUMBER": "8", "GITHUB_RUN_ATTEMPT": "1"}
NOTES = "- Recover interrupted downloads without abandoning a temporary empty continuation.\n"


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

    def test_signing_job_rechecks_guarded_artifact_and_source_and_omits_fonts(self):
        fixture = fixtures.Assembly()
        fixture.setUp()
        try:
            directory = fixture.root / "ci"
            directory.mkdir()
            (directory / "guarded.tar.gz").write_bytes(fixture.tar.read_bytes())
            record = json.loads(fixture.record.read_text())
            record["artifact"] = "guarded.tar.gz"
            (directory / "record.json").write_text(json.dumps(record))
            (directory / "firmware.bin").write_bytes(fixture.fw)
            (directory / "RELEASE-NOTES.md").write_text(NOTES)
            (directory / "corresponding-source.tar.gz").write_bytes(fixture.src.read_bytes())
            docs = fixture.root / "docs"
            (docs / "contributing").mkdir(parents=True)
            (docs / "OrbitInk-README-zh-TW.md").write_text("@HEAD@ @BUILD@ @SHA256@")
            (docs / "contributing/orbitink-channels.md").write_text("fixture documentation")
            args = SimpleNamespace(directory=directory, channel="stable", build=2)
            env = {**ENV, "OTA_SIGNING_KEY_PEM": fixture.key.priv.read_text()}
            with patch.dict(os.environ, env, clear=True), patch.object(ci, "ROOT", fixture.root), \
                    patch.object(ci, "release_notes", return_value=NOTES):
                ci.package(args)
                self.assertNotIn("OTA_SIGNING_KEY_PEM", os.environ)
            signed = json.loads((directory / "manifest.json").read_text())
            manifest.verify_manifest(signed, fixture.fw, fixture.key.point)
            self.assertTrue(signed["url"].startswith("https://github.com/SemonCat/BookOrbit-X3/"))
            with zipfile.ZipFile(directory / "orbitink.zip") as archive:
                self.assertFalse(any(name.endswith(".cpfont") for name in archive.namelist()))
                self.assertIn("licenses/dependencies/Arduino-wolfSSL/COPYING", archive.namelist())
                self.assertEqual(archive.read("README-zh-TW.md").decode(),
                                 f"{fixtures.HEAD} 2 {hashlib.sha256(fixture.fw).hexdigest()}")
            self.assertEqual((directory / "README-zh-TW.md").read_text(),
                             f"{fixtures.HEAD} 2 {hashlib.sha256(fixture.fw).hexdigest()}")
            self.assertEqual((directory / "RELEASE-NOTES.md").read_text(), NOTES)
            self.assertNotIn("RELEASE-NOTES.md", (directory / "SHA256SUMS").read_text())
            (directory / "firmware.bin").write_bytes(b"tampered")
            with patch.dict(os.environ, ENV, clear=True), patch.object(ci, "release_notes", return_value=NOTES), \
                    self.assertRaisesRegex(ValueError, "differs"):
                ci.package(args)
        finally:
            fixture.tearDown()

    def test_publish_contract_uses_prerelease_and_legacy_signed_url(self):
        calls = []
        def fake_gh(*args):
            calls.append(args)
            return "[]" if args[:2] == ("release", "list") else ""
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "RELEASE-NOTES.md").write_text(NOTES)
            args = SimpleNamespace(directory=directory, channel="nightly", build=1101)
            with patch.dict(os.environ, ENV, clear=True), patch.object(ci, "gh", fake_gh), \
                    patch.object(ci, "release_notes", return_value=NOTES):
                ci.publish(args)
        create = next(call for call in calls if call[:3] == ("release", "create", "orbitink-b1101"))
        self.assertIn("--prerelease", create)
        self.assertIn("--latest=false", create)
        self.assertEqual(create[create.index("--title") + 1], "nightly")
        for call in calls:
            if call[:2] in {("release", "create"), ("release", "edit")}:
                self.assertEqual(Path(call[call.index("--notes-file") + 1]).name, "RELEASE-NOTES.md")
                self.assertNotIn("--notes", call)
        self.assertTrue(any(call[:3] == ("release", "edit", "nightly") for call in calls))
        self.assertTrue(any(Path(arg).name == "README-zh-TW.md" for arg in create))
        self.assertTrue(any(call[:3] == ("release", "upload", "nightly") for call in calls))
        with patch.dict(os.environ, {**ENV, "GITHUB_ACTOR": "other"}, clear=True), self.assertRaises(ValueError):
            ci.publish(SimpleNamespace(channel="stable"))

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
            firmware = fake_firmware()
            with patch.object(ci.subprocess, "check_output", return_value=fixtures.HEAD), \
                    patch.object(ci, "release_notes", return_value=NOTES) as notes, \
                    patch.object(ci.assembler, "load_firmware", return_value=(firmware, {"artifact": str(tar)})), \
                    patch.object(ci.source, "prepare"):
                ci.stage(SimpleNamespace(directory=directory, channel="stable", build=2))
            notes.assert_called_once_with(fixtures.HEAD)
            self.assertEqual((directory / "RELEASE-NOTES.md").read_text(), NOTES)
            self.assertEqual((directory / "firmware.bin").read_bytes(), firmware)

    def test_missing_or_tampered_staged_notes_block_signing_and_publication(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            args = SimpleNamespace(directory=directory, channel="nightly", build=1101)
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
        args = SimpleNamespace(channel="nightly", build=1101, directory=directory)
        with patch.dict(os.environ, env, clear=True), patch.object(ci, "gh") as github, \
                patch.object(ci.manifest, "cmd_sign") as sign, \
                patch.object(ci.release, "read_crosspoint_version", return_value="1.3.3"):
            for operation in (ci.configure, ci.stage, ci.package, ci.publish):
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
