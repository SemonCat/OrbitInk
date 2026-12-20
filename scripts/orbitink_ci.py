#!/usr/bin/env python3
"""Trusted OrbitInk release workflow helpers. No keys are generated or stored in source."""

import argparse
import configparser
import contextlib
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
from pathlib import Path
from types import SimpleNamespace

import zipfile

import assemble_x3_ota as assembler
import lucide_assets
import make_ota_manifest as manifest
import orbitink_kai as kai
import prepare_x3_ota_source as source
import prepare_x4c_ota_source as x4c_source
import release_x3_zh_tw as release
import release_x4c_zh_tw as release_x4c

CHANNELS = {"stable": "bookorbit-x3", "nightly": "orbitink-x3-nightly"}
X4C_CHANNELS = {"stable": "orbitink-x4c", "nightly": "orbitink-x4c-nightly"}
REPOSITORY = "SemonCat/OrbitInk"
LEGACY_REPOSITORY = "SemonCat/BookOrbit-X3"
ROOT = Path(__file__).resolve().parent.parent
# Paired nightly: both boards from one commit and one allocated build, each in its own immutable
# release (the tag is part of the signed firmware URL), then one shared nightly pointer release.
BOARDS = {
    "x3": {"target": "x3-zh-TW", "channels": CHANNELS, "repo": LEGACY_REPOSITORY, "tag": "orbitink-b{}",
           "title": "nightly", "zip": "orbitink.zip", "readme": "docs/OrbitInk-README-zh-TW.md",
           "sdk": "freeink-sdk"},
    "x4c": {"target": "x4c-zh-TW", "channels": X4C_CHANNELS, "repo": REPOSITORY, "tag": "orbitink-x4c-b{}",
            "title": "nightly x4c", "zip": "orbitink-x4c.zip", "readme": "docs/OrbitInk-README-x4c-zh-TW.md",
            "sdk": "freeink-sdk-x4c"},
}
# lucide-icons.tar.gz: the SDK's nested Lucide submodule (icons + LICENSE), which `git archive` and
# therefore corresponding-source.tar.gz omit. Shipped beside each binary and inside each ZIP.
# OrbitInkKai-OFL.txt: every paired Nightly embeds OrbitInk Kai (scripts/orbitink_kai.py); its
# reviewed OFL text ships beside each binary, at the top of each ZIP and in the source archive.
STAGED_ASSETS = ("firmware.bin", "manifest.json", "corresponding-source.tar.gz", lucide_assets.NAME, "{zip}",
                 "README-zh-TW.md", kai.LICENSE_NAME)
# Fixed attribution appended to every Nightly release body after the maintainer's bullets. The same
# body also goes to the manifest-only nightly/x4c-nightly pointer releases, so it names the
# per-board build releases that actually carry the licence and the corresponding source.
KAI_NOTICE = (
    "\n---\n\n"
    f"內嵌字型 {kai.DISPLAY_NAME} 是 Tony Huang 的 GuanKiapTsingKhai 1.20 版經修改並改名的版本"
    "（原字型保留「原俠」與「GuanKiap」字型名稱），依 SIL Open Font License 1.1 散布，"
    "不得單獨販售。授權與著作權聲明 "
    f"`{kai.LICENSE_NAME}` 與對應原始碼 `corresponding-source.tar.gz`"
    "（重現步驟在其中的 `project/docs/zh-tw-embedded-font.md`）"
    "附在各機型同一 build 的發布頁：X3 為 `orbitink-b<build>`，X4C 為 `orbitink-x4c-b<build>`；"
    "`nightly` 與 `x4c-nightly` 頻道發布頁只放更新清單。\n")
# Corresponding-source members that make the Nightly font input (the UI subset of the pinned full
# asset) reproducible from the pins.
KAI_SOURCE_MEMBERS = ("project/scripts/orbitink_kai.py", f"project/{kai.UI_PIN_PATH}",
                      "project/docs/zh-tw-embedded-font.md")
X4C_REPORT = ROOT / "dist/x4c/last-release.json"
# X4C firmware 1.4.0 compiled .../releases/download/x4c-nightly/manifest.json; newer firmware reads
# nightly/manifest-x4c.json. Both carry the same signed bytes. X3 is updated last, so a failure
# before it never leaves a new X3 nightly without its X4C pair.
NIGHTLY_RELEASES = {"nightly": "OrbitInk nightly channel",
                    "x4c-nightly": "OrbitInk X4C nightly channel (firmware 1.4.0 compatibility mirror)"}
NIGHTLY_POINTERS = (("nightly", "manifest-x4c.json", "x4c"), ("x4c-nightly", "manifest.json", "x4c"),
                    ("nightly", "manifest.json", "x3"))
IMMUTABLE_TAG = re.compile(r"orbitink-(?:x4c-)?b([0-9]+)")
# One shared Latest release, one signed manifest per board (CrossPoint 2.1 OtaUpdater scheme), no
# cross-board fallback. Signed firmware URLs keep each board's existing repository prefix.
LATEST_ROOT = f"https://github.com/{REPOSITORY}/releases/latest/download/"
LATEST_MANIFESTS = {"x3-zh-TW": "manifest.json", "x4c-zh-TW": "manifest-x4c.json"}
SIGNED_REPOSITORIES = {"x3-zh-TW": LEGACY_REPOSITORY, "x4c-zh-TW": REPOSITORY}
# Compiled into X4C firmware 1.4.0 and older; must keep mirroring the current X4C stable manifest.
X4C_LEGACY_MANIFEST_URL = f"https://github.com/{REPOSITORY}/releases/download/x4c-stable/manifest.json"
PAIRED_STABLE_COMMAND = (
    "python3 scripts/orbitink_ci.py stage-latest --version <version> --x3-firmware <x3.bin> "
    "--x3-manifest <x3.json> --x4c-firmware <x4c.bin> --x4c-manifest <x4c.json> --directory <new dir>")
NOTES_SOURCE = "docs/release-notes.md"
# Keep in sync with orbitink.yml paths-ignore. None of these files enters the firmware.
EDITORIAL_PATHS = {
    NOTES_SOURCE, "docs/contributing/release-notes.md", "scripts/orbitink_ci.py",
    "scripts/test_orbitink_ci.py", ".github/workflows/orbitink.yml",
}


def notes_hash(head="HEAD"):
    """Bind notes to tracked source content/modes/gitlinks, independent of commit metadata."""
    entries = subprocess.check_output(["git", "ls-tree", "-rz", "--full-tree", head], cwd=ROOT)
    return hashlib.sha256(b"".join(
        entry + b"\0" for entry in entries.split(b"\0") if entry
        and entry.split(b"\t", 1)[1].decode() not in EDITORIAL_PATHS)).hexdigest()


def release_notes(head):
    try:
        text = subprocess.check_output(
            ["git", "show", f"{head}:{NOTES_SOURCE}"], cwd=ROOT, stderr=subprocess.PIPE).decode("utf-8")
    except (subprocess.CalledProcessError, UnicodeDecodeError) as error:
        raise ValueError(f"missing or invalid tracked {NOTES_SOURCE}") from error
    lines = text.splitlines()
    if not lines or lines[0] != f"<!-- source-sha256: {notes_hash(head)} -->":
        raise ValueError("missing/stale release notes source hash; run orbitink_ci.py notes-hash after committing source")
    bullets = [line for line in lines[1:] if line.strip()]
    if (not 1 <= len(bullets) <= 4 or any(
            not re.fullmatch(r"- \S(?:.{0,96}\S)?", line)
            or re.search(r"TODO|TBD|https?://|@[A-Z_]+@", line) for line in bullets)):
        raise ValueError("release notes must contain 1-4 short purpose-only bullets (at most 100 characters each)")
    return "\n".join(bullets) + "\n"


def release_body(head):
    """Nightly release body: the maintainer's bullets, then the fixed OrbitInk Kai attribution."""
    return release_notes(head) + KAI_NOTICE


def check_staged_notes(directory, head):
    if (directory / "RELEASE-NOTES.md").read_text() != release_body(head):
        raise ValueError("staged release notes differ from current tracked notes")


def require_nightly(args):
    if args.channel != "nightly":
        raise ValueError("CI stages, signs and publishes only the paired Nightly; "
                         f"stable uses the verified offline pair: {PAIRED_STABLE_COMMAND}")


def kai_source(data, what, firmware, offset):
    """The corresponding source (bytes) is for this image, names the pinned font input at the
    image's offset and carries the reviewed licence, the extraction script, the subset pin and the
    notes."""
    try:
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
            provenance = json.load(archive.extractfile("SOURCE-PROVENANCE.json"))
            license_text = archive.extractfile(kai.SOURCE_LICENSE).read()
            missing = [name for name in KAI_SOURCE_MEMBERS if not archive.getmember(name).isfile()]
    except (KeyError, AttributeError, ValueError) as error:
        raise ValueError(f"{what} corresponding source omits {kai.DISPLAY_NAME} licence/provenance/notes") from error
    if missing:
        raise ValueError(f"{what} corresponding source omits {missing}")
    if not isinstance(provenance, dict) or provenance.get("firmware_sha256") != hashlib.sha256(firmware).hexdigest():
        raise ValueError(f"{what} corresponding source is for another firmware image")
    kai.require_nightly_provenance(provenance, f"{what} SOURCE-PROVENANCE.json", offset)
    kai.require_license(license_text, f"{what} corresponding source {kai.SOURCE_LICENSE}")


def kai_public(board, directory, firmware):
    """OrbitInk Kai checks on the public release assets only (image, OFL text, source archive);
    shared by signing and publication. Returns the image offset and the ZIP companions."""
    offset = kai.require_nightly_embedded(firmware, f"{board} Nightly image")
    staged = directory / kai.LICENSE_NAME
    license_text = staged.read_bytes() if staged.is_file() else None
    kai.require_license(license_text, f"{board} staged {kai.LICENSE_NAME}")
    source_archive = (directory / "corresponding-source.tar.gz").read_bytes()
    kai_source(source_archive, board, firmware, offset)
    return offset, {kai.LICENSE_NAME: license_text}


def build_number(run_number, attempt):
    """One workflow allocates both channels. Attempts have disjoint slots; never wrap uint32."""
    if not 1 <= run_number <= 9_999_980 or not 1 <= attempt <= 99:
        raise ValueError("CI build sequence exhausted or invalid")
    return 1000 + run_number * 100 + attempt


def require_event(env):
    if (env.get("GITHUB_REPOSITORY") != REPOSITORY or env.get("GITHUB_REF") != "refs/heads/main"
            or env.get("GITHUB_EVENT_NAME") not in {"push", "workflow_dispatch"}):
        raise ValueError("signing/publication only supports trusted OrbitInk main events")


def configure(args):
    require_event(os.environ)
    channel = "nightly" if os.environ["GITHUB_EVENT_NAME"] == "push" else args.channel
    version = release.read_crosspoint_version(ROOT)
    if channel == "stable":
        if (os.environ.get("GITHUB_ACTOR") != "SemonCat" or args.confirm != "RELEASE"
                or args.version != version):
            raise ValueError("stable requires owner dispatch, RELEASE, and the committed runtime version")
        # Stop before a build number, runner build or signing is spent: this workflow builds only
        # the X3 half of the shared Latest release. publish() keeps the same guard.
        raise ValueError("automated X3-only stable is obsolete; sign X3 and X4C separately, then stage "
                         f"the verified pair offline: {PAIRED_STABLE_COMMAND}")
    release_notes(os.environ["GITHUB_SHA"])
    number = build_number(int(os.environ["GITHUB_RUN_NUMBER"]), int(os.environ["GITHUB_RUN_ATTEMPT"]))
    local = ROOT / "platformio.local.ini"
    # CI has no personal overrides. Refuse to replace an operator's local configuration.
    # Each board's job allocates the same number from the same run/attempt.
    board = getattr(args, "board", "x3")
    with local.open("x") as output:
        output.write(f"[crosspoint]\n{board}_ota_build = {number}\n"
                     f"{board}_ota_channel = {BOARDS[board]['channels'][channel]}\n")
    with open(os.environ["GITHUB_OUTPUT"], "a") as output:
        output.write(f"channel={channel}\nbuild={number}\n")


def stage(args):
    record_path = ROOT / ".release-sdk/last-release.json"
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    notes = release_body(head)
    require_nightly(args)
    firmware, record = assembler.load_firmware(record_path, head)
    ident = manifest.read_identity(firmware)
    if ident["channel"] != CHANNELS[args.channel] or ident["build"] != args.build:
        raise ValueError("guarded image does not match allocated channel/build")
    # Nothing is staged for an image without the pinned font (an ordinary build fails here).
    offset = kai.require_nightly_embedded(firmware, "guarded X3 Nightly image")
    kai.require_nightly_provenance(record, "X3 release record", offset)
    license_text = kai.license_bytes(ROOT)
    args.directory.mkdir(parents=True, exist_ok=False)
    source.prepare(ROOT, record_path, head, args.directory / "corresponding-source.tar.gz")
    lucide_assets.capture(ROOT, BOARDS["x3"]["sdk"], args.directory / lucide_assets.NAME)
    # Bind the relocatable artifact to the unchanged guarded hash. Rechecked in the signing job.
    shutil.copyfile(record["artifact"], args.directory / "guarded.tar.gz")
    record["artifact"] = "guarded.tar.gz"
    (args.directory / "record.json").write_text(json.dumps(record, indent=2) + "\n")
    (args.directory / "firmware.bin").write_bytes(firmware)
    (args.directory / kai.LICENSE_NAME).write_bytes(license_text)
    (args.directory / "RELEASE-NOTES.md").write_text(notes)


def stage_x4c(args):
    """X4C half of the unsigned build artifact, in its own job and fresh checkout."""
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    notes = release_body(head)
    require_nightly(args)
    report = json.loads(X4C_REPORT.read_text())
    firmware, _ = x4c_source.guarded_firmware(ROOT, report, head, release_x4c.snapshot(ROOT))
    ident = manifest.read_identity(firmware)
    if (ident["target"], ident["channel"], ident["build"]) != ("x4c-zh-TW", X4C_CHANNELS[args.channel], args.build):
        raise ValueError("guarded X4C image does not match allocated channel/build")
    offset = kai.require_nightly_embedded(firmware, "guarded X4C Nightly image")
    kai.require_nightly_provenance(report, "X4C release report", offset)
    license_text = kai.license_bytes(ROOT)
    directory = args.x4c_directory
    directory.mkdir(parents=True, exist_ok=False)
    record = x4c_source.prepare(ROOT, X4C_REPORT, head, directory / "corresponding-source.tar.gz")
    lucide_assets.capture(ROOT, BOARDS["x4c"]["sdk"], directory / lucide_assets.NAME)
    shutil.copyfile(record["artifact"], directory / "guarded.tar.gz")
    record["artifact"] = "guarded.tar.gz"
    (directory / "record.json").write_text(json.dumps(record, indent=2) + "\n")
    (directory / "firmware.bin").write_bytes(firmware)
    (directory / kai.LICENSE_NAME).write_bytes(license_text)
    (directory / "RELEASE-NOTES.md").write_text(notes)


def require_pair(args):
    # Both jobs derive the build from one run/attempt; a partial rerun allocates another number.
    if getattr(args, "x4c_build", None) != args.build:
        raise ValueError("X3 and X4C builds differ or X4C is missing; re-run all jobs, never one board")


def sdk_gitlink(head, path):
    """The SDK commit recorded by `head` itself (the release job's own checkout, no submodules)."""
    commit = subprocess.check_output(["git", "rev-parse", f"{head}:{path}"], cwd=ROOT, text=True).strip()
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError(f"{path} is not a gitlink at {head}")
    return commit


def committed_version(head):
    """[crosspoint] version of platformio.ini as committed at `head`, independent of the working tree."""
    config = configparser.ConfigParser(interpolation=None)
    config.read_string(subprocess.check_output(["git", "show", f"{head}:platformio.ini"], cwd=ROOT, text=True))
    return config.get("crosspoint", "version").strip()


def lucide_files(board, directory, head):
    """Verify the staged Lucide archive against the SDK gitlink of `head`; return its bytes and LICENSE."""
    sdk = BOARDS[board]["sdk"]
    path = directory / lucide_assets.NAME
    files = lucide_assets.verify(path, sdk, sdk_gitlink(head, sdk))
    return {lucide_assets.NAME: path.read_bytes(),
            f"licenses/{sdk}/{lucide_assets.LUCIDE_PATH}/LICENSE": files["LICENSE"]}


def require_versions(versions, head):
    """Both boards carry exactly the runtime version committed at `head`."""
    committed = committed_version(head)
    for board, version in versions.items():
        if version != committed:
            raise ValueError(f"{board} runtime version {version!r} differs from committed {committed!r}")


def staged_firmware(board, directory, head, channel, build):
    """Recheck one board's unsigned artifact against the guarded tar, HEAD and allocation."""
    record = json.loads((directory / "record.json").read_text())
    if record["artifact"] != "guarded.tar.gz" or record.get("board", "x3") != board:
        raise ValueError("invalid staged artifact path")
    record["artifact"] = str((directory / "guarded.tar.gz").resolve())
    # Work on a separate record; preserve the unsigned artifact receipt.
    signing_record = directory / "signing-record.json"
    signing_record.write_text(json.dumps(record, indent=2) + "\n")
    firmware, _ = assembler.load_firmware(signing_record, head)
    ident = manifest.read_identity(firmware)
    spec = BOARDS[board]
    if (ident["target"] != spec["target"] or ident["channel"] != spec["channels"][channel]
            or ident["build"] != build):
        raise ValueError("staged channel/build mismatch")
    if firmware != (directory / "firmware.bin").read_bytes():
        raise ValueError("staged firmware differs from guarded image")
    if board == "x4c" and record.get("sdk_pointers", {}).get(BOARDS[board]["sdk"]) != sdk_gitlink(
            head, BOARDS[board]["sdk"]):
        raise ValueError("X4C record SDK pointer differs from the committed gitlink")
    offset, kai_companions = kai_public(board, directory, firmware)
    # Before signing only: the private build record must name the pin at exactly this offset.
    kai.require_nightly_provenance(record, f"{board} release record", offset)
    companions = {**lucide_files(board, directory, head), **kai_companions}
    return firmware, ident, signing_record, companions


def package(args):
    require_event(os.environ)
    head = os.environ["GITHUB_SHA"]
    check_staged_notes(args.directory, head)
    require_nightly(args)
    require_pair(args)
    check_staged_notes(args.x4c_directory, head)
    directories = {"x3": args.directory, "x4c": args.x4c_directory}
    # Validate both boards completely before the key is written anywhere.
    staged = {board: staged_firmware(board, directory, head, args.channel, args.build)
              for board, directory in directories.items()}
    if staged["x3"][1]["version"] != staged["x4c"][1]["version"]:
        raise ValueError("X3 and X4C images carry different runtime versions")
    require_versions({board: item[1]["version"] for board, item in staged.items()}, head)
    with tempfile.TemporaryDirectory() as temporary:
        key = Path(temporary) / "signing.pem"
        # The secret is supplied to this step only, never to the build, PRs, artifacts or argv.
        key_data = os.environ.pop("OTA_SIGNING_KEY_PEM")
        fd = os.open(key, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
        with os.fdopen(fd, "w") as output:
            output.write(key_data)
        del key_data
        for board, directory in directories.items():
            manifest.cmd_sign(SimpleNamespace(
                firmware=str(directory / "firmware.bin"), key=str(key),
                tag=BOARDS[board]["tag"].format(args.build), repo=BOARDS[board]["repo"],
                out=str(directory / "manifest.json"), pubkey_header=str(manifest.PUBKEY_HEADER)))
    for board, directory in directories.items():
        spec, (firmware, _, signing_record, companions) = BOARDS[board], staged[board]
        notices = x4c_source.REQUIRED_NOTICES if board == "x4c" else assembler.REQUIRED_NOTICES
        assembler.assemble(SimpleNamespace(
            release_record=signing_record, head=head, manifest=directory / "manifest.json",
            source=directory / "corresponding-source.tar.gz", readme=ROOT / spec["readme"],
            implementation=ROOT / "docs/contributing/orbitink-channels.md",
            out=directory / spec["zip"], repo=spec["repo"], extra_files=companions,
            required_notices={*notices, kai.SOURCE_LICENSE}))
        readme = (ROOT / spec["readme"]).read_text()
        readme = readme.replace("@HEAD@", head).replace("@BUILD@", str(args.build)).replace(
            "@SHA256@", hashlib.sha256(firmware).hexdigest())
        (directory / "README-zh-TW.md").write_text(readme)
        names = [name.format(zip=spec["zip"]) for name in STAGED_ASSETS]
        (directory / "SHA256SUMS").write_text("".join(
            f"{hashlib.sha256((directory / name).read_bytes()).hexdigest()}  {name}\n" for name in names))


def gh(*args):
    return subprocess.check_output(["gh", *args], text=True)


def assert_new_build(number, releases):
    # Immutable tags (drafts included) bind build ordering across both channels and both boards,
    # including older workflow reruns and a pair whose publication failed halfway.
    builds = [int(m.group(1)) for item in releases if (m := IMMUTABLE_TAG.fullmatch(item["tagName"]))]
    if builds and number <= max(builds):
        raise ValueError("stale/repeated workflow cannot publish or move a channel pointer backwards")


def verified_stable(firmware_path, manifest_path, target, version, point):
    """Read each input once and verify exactly those bytes against the pinned public key."""
    firmware = Path(firmware_path).read_bytes()
    raw = Path(manifest_path).read_bytes()
    if len(raw) > manifest.MAX_MANIFEST_BYTES:
        raise ValueError(f"{target} manifest exceeds the device's {manifest.MAX_MANIFEST_BYTES}-byte limit")
    signed = json.loads(raw)
    if not isinstance(signed, dict):
        raise ValueError(f"{target} manifest is not a JSON object")
    manifest.verify_manifest(signed, firmware, point)
    stable = manifest.TARGETS[target]["channels"][0]
    if (signed["target"], signed["channel"], signed["version"]) != (target, stable, version):
        raise ValueError(f"{target} input must be the signed {stable} build of version {version}")
    if manifest.manifest_repo(signed["url"]) != SIGNED_REPOSITORIES[target]:
        raise ValueError(f"{target} firmware URL must stay under {SIGNED_REPOSITORIES[target]}")
    return firmware, raw, signed


def stage_latest(args):
    """Stage the shared Latest assets from an independently signed X3 + X4C stable pair.

    Offline: never signs, downloads or publishes. Writes only bytes that passed verification."""
    point = manifest.header_point(manifest.PUBKEY_HEADER.read_text())
    x3, x3_raw, x3_signed = verified_stable(args.x3_firmware, args.x3_manifest, "x3-zh-TW", args.version, point)
    x4c, x4c_raw, x4c_signed = verified_stable(args.x4c_firmware, args.x4c_manifest, "x4c-zh-TW", args.version, point)
    # Both repository names resolve to one release set, and a tag holds a single firmware.bin.
    if manifest.manifest_tag(x3_signed["url"]) == manifest.manifest_tag(x4c_signed["url"]):
        raise ValueError("X3 and X4C manifests must name different immutable release tags")
    files = {"firmware.bin": x3, LATEST_MANIFESTS["x3-zh-TW"]: x3_raw,
             f"OrbitInk-{args.version}-x3.bin": x3, f"OrbitInk-{args.version}-x4c.bin": x4c,
             LATEST_MANIFESTS["x4c-zh-TW"]: x4c_raw}
    args.directory.mkdir(parents=True, exist_ok=False)
    for name, data in files.items():
        (args.directory / name).write_bytes(data)
    (args.directory / f"OrbitInk-{args.version}-SHA256SUMS").write_text("".join(
        f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in files.items()))
    # Same signed bytes for the x4c-stable release that older X4C firmware polls.
    mirror = args.directory / X4C_LEGACY_MANIFEST_URL.rsplit("/", 2)[1]
    mirror.mkdir()
    (mirror / "manifest.json").write_bytes(x4c_raw)


def publish(args):
    require_event(os.environ)
    if args.channel == "stable":
        # Latest also serves manifest-x4c.json; this job has only the X3 half of the pair.
        raise ValueError("automated X3-only stable cannot advance the shared Latest release; "
                         f"stage a verified X3+X4C pair instead: {PAIRED_STABLE_COMMAND}")
    head = os.environ["GITHUB_SHA"]
    check_staged_notes(args.directory, head)
    require_pair(args)
    check_staged_notes(args.x4c_directory, head)
    # Re-read and re-verify every byte that will be published before any GitHub call.
    point = manifest.header_point(manifest.PUBKEY_HEADER.read_text())
    staged = {board: publishable(board, directory, head, args.channel, args.build, point)
              for board, directory in (("x3", args.directory), ("x4c", args.x4c_directory))}
    if staged["x3"]["signed"]["version"] != staged["x4c"]["signed"]["version"]:
        raise ValueError("X3 and X4C manifests carry different runtime versions")
    require_versions({board: item["signed"]["version"] for board, item in staged.items()}, head)
    # gh list paginates up to this explicit bound; refuse at the limit rather than silently omit.
    releases = json.loads(gh("release", "list", "--repo", REPOSITORY, "--limit", "10000",
                            "--json", "tagName"))
    if len(releases) >= 10000:
        raise ValueError("release inventory limit reached; parent must archive/adjust safely")
    assert_new_build(args.build, releases)
    existing = {item["tagName"] for item in releases}
    previous = read_pointers(existing, args.build)
    notes = args.directory / "RELEASE-NOTES.md"
    publish_immutable(staged, head, notes)
    update_pointers(staged, existing, previous, head, notes)


def publishable(board, directory, head, channel, build, point):
    """One board's staged release: checksums, pinned-key signature and exact signed identity."""
    spec = BOARDS[board]
    names = [name.format(zip=spec["zip"]) for name in STAGED_ASSETS]
    sums = {}
    for line in (directory / "SHA256SUMS").read_text().splitlines():
        digest, _, name = line.partition("  ")
        sums[name] = digest
    if list(sums) != names or any(hashlib.sha256((directory / name).read_bytes()).hexdigest() != digest
                                  for name, digest in sums.items()):
        raise ValueError(f"{board} staged assets do not match SHA256SUMS")
    firmware = (directory / "firmware.bin").read_bytes()
    raw = (directory / "manifest.json").read_bytes()
    if len(raw) > manifest.MAX_MANIFEST_BYTES:
        raise ValueError(f"{board} manifest exceeds the device's {manifest.MAX_MANIFEST_BYTES}-byte limit")
    signed = json.loads(raw)
    if not isinstance(signed, dict):
        raise ValueError(f"{board} manifest is not a JSON object")
    manifest.verify_manifest(signed, firmware, point)
    tag = spec["tag"].format(build)
    if ((signed["target"], signed["channel"], signed["build"], signed["url"])
            != (spec["target"], spec["channels"][channel], build, manifest.release_url(spec["repo"], tag))):
        raise ValueError(f"{board} manifest is not the {channel} build {build} at {tag}")
    if firmware.count(f"CrossFade-HEAD:{head}".encode() + b"\0") != 1:
        raise ValueError(f"{board} firmware is not built from {head}")
    # Only the public asset set (the files listed in SHA256SUMS), never the private staging record.
    _, kai_companions = kai_public(board, directory, firmware)
    companions = {**lucide_files(board, directory, head), **kai_companions,
                  f"licenses/{kai.SOURCE_LICENSE}": kai.license_bytes(ROOT),
                  "corresponding-source.tar.gz": (directory / "corresponding-source.tar.gz").read_bytes()}
    with zipfile.ZipFile(directory / spec["zip"]) as archive:
        names_in_zip = set(archive.namelist())
        if (not {"firmware.bin", "manifest.json", *companions} <= names_in_zip
                or archive.read("firmware.bin") != firmware or archive.read("manifest.json") != raw
                or any(archive.read(name) != data for name, data in companions.items())):
            raise ValueError(f"{board} delivery archive differs from the staged firmware/manifest/"
                             f"Lucide/{kai.LICENSE_NAME}/source files")
    return {"tag": tag, "title": spec["title"], "firmware": firmware, "raw": raw, "signed": signed,
            "assets": [directory / name for name in [*names, "SHA256SUMS"]]}


def download(tag, name):
    with tempfile.TemporaryDirectory() as temporary:
        gh("release", "download", tag, "--repo", REPOSITORY, "--pattern", name, "--dir", temporary)
        return (Path(temporary) / name).read_bytes()


def release_view(tag):
    return json.loads(gh("release", "view", tag, "--repo", REPOSITORY,
                         "--json", "assets,isDraft,isPrerelease,tagName,targetCommitish"))


def check_release(item, head, draft):
    info = release_view(item["tag"])
    if (info["tagName"], info["isDraft"], info["isPrerelease"], info["targetCommitish"]) != (
            item["tag"], draft, True, head):
        raise ValueError(f"{item['tag']} is not the expected {'draft ' if draft else ''}prerelease at {head}")
    if {a["name"]: a["size"] for a in info["assets"]} != {p.name: p.stat().st_size for p in item["assets"]}:
        raise ValueError(f"{item['tag']} assets differ from the staged files")
    if not draft and (download(item["tag"], "firmware.bin") != item["firmware"]
                      or download(item["tag"], "manifest.json") != item["raw"]):
        raise ValueError(f"{item['tag']} published firmware/manifest read-back mismatch")


def publish_immutable(staged, head, notes):
    """Upload both boards as drafts, verify, then publish X4C before X3. No pointer moves here.

    A draft has no tag and no public asset, so a failure before publication deletes it. Once
    published, a release is never deleted; the next run uses a higher build."""
    order = ("x4c", "x3")
    drafts, published = [], []
    try:
        for board in order:
            item = staged[board]
            drafts.append(item["tag"])  # before create: a failed asset upload can leave a draft
            gh("release", "create", item["tag"], *map(str, item["assets"]), "--repo", REPOSITORY,
               "--target", head, "--title", item["title"], "--notes-file", str(notes),
               "--draft", "--prerelease", "--latest=false")
            check_release(item, head, draft=True)
        for board in order:
            item = staged[board]
            gh("release", "edit", item["tag"], "--repo", REPOSITORY, "--draft=false", "--prerelease",
               "--latest=false")
            published.append(item["tag"])
            check_release(item, head, draft=False)
    except Exception as error:
        for tag in drafts:
            # Delete only what is still an unpublished draft; never a public release.
            with contextlib.suppress(Exception):
                if release_view(tag)["isDraft"]:
                    gh("release", "delete", tag, "--repo", REPOSITORY, "--yes")
        raise ValueError(f"immutable nightly publication failed ({error}); published: {published or 'none'}; "
                         "no channel pointer was changed") from error


def pointer_build(data, where):
    try:
        current = json.loads(data)
        number = current["build"]
        if isinstance(number, bool) or not isinstance(number, int):
            raise TypeError
    except (ValueError, KeyError, TypeError) as error:
        raise ValueError(f"existing {where} is not a readable manifest; parent must inspect it") from error
    return number


def put_pointer(tag, name, data, temporary):
    path = Path(tempfile.mkdtemp(dir=temporary)) / name
    path.write_bytes(data)
    gh("release", "upload", tag, str(path), "--clobber", "--repo", REPOSITORY)
    if download(tag, name) != data:
        raise ValueError(f"{tag}/{name} read-back mismatch")


def asset_names(tag):
    return {asset["name"] for asset in release_view(tag)["assets"]}


def read_pointers(existing, build):
    """Current pointer bytes (None if absent). Runs before any write: a pointer at or above this
    build means a stale or repeated run, refused before anything is published."""
    previous = {}
    for tag, name, _ in NIGHTLY_POINTERS:
        data = download(tag, name) if tag in existing and name in asset_names(tag) else None
        if data is not None and pointer_build(data, f"{tag}/{name}") >= build:
            raise ValueError("stale/repeated workflow cannot move a channel pointer backwards")
        previous[(tag, name)] = data
    return previous


def restore_target(data):
    """Unambiguous manual restore instruction for one pointer's previous state."""
    if data is None:
        return "absent (delete the asset; keep the release)"
    digest = hashlib.sha256(data).hexdigest()
    try:
        tag = manifest.manifest_tag(json.loads(data)["url"])
    except (ValueError, KeyError, TypeError, manifest.ManifestError):
        return f"the previous bytes with sha256 {digest}"
    return f"a copy of {tag}/manifest.json (sha256 {digest})"


def update_pointers(staged, existing, previous, head, notes):
    """Move all three nightly pointers or restore the previous bytes, verified by read-back."""
    for tag, title in NIGHTLY_RELEASES.items():
        if tag not in existing:
            gh("release", "create", tag, "--repo", REPOSITORY, "--target", head, "--title", title,
               "--notes-file", str(notes), "--prerelease", "--latest=false")
    with tempfile.TemporaryDirectory() as temporary:
        touched = []
        try:
            for tag, name, board in NIGHTLY_POINTERS:
                touched.append((tag, name))
                put_pointer(tag, name, staged[board]["raw"], temporary)
        except Exception as error:
            failed = []
            for tag, name in reversed(touched):
                try:
                    if previous[(tag, name)] is not None:
                        put_pointer(tag, name, previous[(tag, name)], temporary)
                    else:
                        if name in asset_names(tag):
                            gh("release", "delete-asset", tag, name, "--repo", REPOSITORY, "--yes")
                        if name in asset_names(tag):
                            raise ValueError("asset still present")
                except Exception:
                    failed.append(f"{tag}/{name} must be {restore_target(previous[(tag, name)])}")
            state = (f"RESTORE FAILED: {'; '.join(failed)}. Set exactly these by hand before the next run"
                     if failed else "previous nightly pointers restored and verified")
            raise ValueError(f"nightly pointer update failed ({error}); {state}") from error
    for tag in NIGHTLY_RELEASES:
        gh("release", "edit", tag, "--repo", REPOSITORY, "--notes-file", str(notes))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["configure", "stage", "stage-x4c", "package", "publish",
                                            "notes-hash", "stage-latest"])
    parser.add_argument("--channel", choices=CHANNELS, default="nightly")
    parser.add_argument("--board", choices=BOARDS, default="x3", help="configure: board of this build job")
    parser.add_argument("--build", type=int)
    parser.add_argument("--x4c-build", type=int, help="package/publish: the X4C job's allocated build")
    parser.add_argument("--version", default="")
    parser.add_argument("--confirm", default="")
    parser.add_argument("--directory", type=Path, default=ROOT / "dist/ci")
    parser.add_argument("--x4c-directory", type=Path, default=ROOT / "dist/ci-x4c")
    for board in ("x3", "x4c"):
        parser.add_argument(f"--{board}-firmware", type=Path)
        parser.add_argument(f"--{board}-manifest", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "notes-hash":
            print(notes_hash())
            return 0
        if args.command == "stage-latest" and None in (args.x3_firmware, args.x3_manifest,
                                                        args.x4c_firmware, args.x4c_manifest):
            raise ValueError(f"stage-latest needs both signed inputs: {PAIRED_STABLE_COMMAND}")
        globals()[args.command.replace("-", "_")](args)
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError, manifest.ManifestError,
            release.ReleaseError, zipfile.BadZipFile, tarfile.TarError, configparser.Error) as error:
        print(f"orbitink_ci: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
