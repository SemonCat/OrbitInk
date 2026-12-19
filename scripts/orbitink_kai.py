#!/usr/bin/env python3
"""Pinned OrbitInk Kai input of the paired Nightly builds. Never commits, builds, signs or publishes.

The asset is not generated here and never enters the source tree. It is extracted from a public,
immutable 1.4.0 release image that already embeds it (the reviewed X3 stable image of release
orbitink-b3501; the X4C stable image orbitink-x4c-b3 carries the same bytes):

    python3 scripts/orbitink_kai.py fetch --out-dir <dir outside the checkout>
    # or, offline, with a manually downloaded copy of the same file:
    python3 scripts/orbitink_kai.py extract --source OrbitInk-1.4.0-x3.bin --out-dir <dir>

Both verify the whole source image (size and SHA-256) before reading anything from it, then the
exact asset digest, and write OrbitInkKai-<sha12>.oief. Equivalent by hand:

    sha256sum OrbitInk-1.4.0-x3.bin   # must be SOURCE_SHA256
    dd if=OrbitInk-1.4.0-x3.bin of=OrbitInkKai-a6dffac61a87.oief bs=1 skip=259432 count=1092536
    sha256sum OrbitInkKai-a6dffac61a87.oief   # must be ASSET_SHA256

`check-firmware` reports whether an image contains the asset exactly once (the release scripts and
scripts/orbitink_ci.py use the same check before signing and at publication).
"""

import argparse
import configparser
import hashlib
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FAMILY = "OrbitInkKai"
DISPLAY_NAME = "OrbitInk Kai"
# Public, immutable input: an exact release tag and asset name, never a mutable "latest" URL.
SOURCE_URL = "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-b3501/OrbitInk-1.4.0-x3.bin"
SOURCE_SHA256 = "aa367b5ec95bf2e541dbb1ed7472a19f110bc568f409a62e061456394b0f3513"
SOURCE_SIZE = 6392896
SOURCE_OFFSET = 259432
ASSET_SHA256 = "a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9"
ASSET_SIZE = 1092536
ASSET_MAGIC = b"OIEF"
ASSET_NAME = f"{FAMILY}-{ASSET_SHA256[:12]}.oief"
# The reviewed OFL text (licence, copyright, Reserved Font Names, modified-version and renaming
# statement) shipped with the 1.4.0 embedded images. Any edit needs a new review and a new pin.
LICENSE_PATH = "licenses/OrbitInkKai-OFL.txt"
LICENSE_SHA256 = "7b837ae8c5b2068e163f90b89396d1ee5b2db550fd1fd3d87993abaf57074538"
LICENSE_NAME = "OrbitInkKai-OFL.txt"
# Corresponding-source member of the OFL text (project paths are archived under project/).
SOURCE_LICENSE = f"project/{LICENSE_PATH}"
# scripts/embedded_font_build.py honours the font variable during a guarded release build only
# together with this marker naming the pinned digest; the release scripts set both for
# --nightly-kai and strip the marker otherwise.
FONT_ENV = "ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET"
RELEASE_MARKER_ENV = "ORBITINK_NIGHTLY_KAI_SHA256"
NIGHTLY_CHANNELS = {"x3": "orbitink-x3-nightly", "x4c": "orbitink-x4c-nightly"}
REPRODUCE = "python3 scripts/orbitink_kai.py fetch --out-dir <dir outside the checkout>"


class KaiError(ValueError):
    """The pinned input, an asset file or a firmware image is not what this pin describes."""


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def locate(image):
    """Offsets at which `image` holds the exact pinned asset bytes."""
    offsets, start = [], 0
    while (index := image.find(ASSET_MAGIC, start)) >= 0:
        if sha256(image[index:index + ASSET_SIZE]) == ASSET_SHA256:
            offsets.append(index)
        start = index + 1
    return offsets


def require_embedded(image, what="firmware"):
    """The image links the pinned asset exactly once; returns its offset."""
    offsets = locate(image)
    if len(offsets) != 1:
        raise KaiError(f"{what} does not contain the pinned {DISPLAY_NAME} asset {ASSET_NAME} exactly once "
                       f"(found {len(offsets)}); it is not a Nightly {DISPLAY_NAME} image")
    return offsets[0]


def require_plain(image, what="firmware"):
    """An ordinary build: no pinned asset. (Any other asset is refused by embedded_font_build.py.)"""
    if locate(image):
        raise KaiError(f"{what} embeds {DISPLAY_NAME} without the deliberate --nightly-kai opt-in")


def extract(source):
    """Return the asset from the pinned public image, verified whole first, then exactly."""
    if len(source) != SOURCE_SIZE or sha256(source) != SOURCE_SHA256:
        raise KaiError(f"source image is not the pinned {SOURCE_URL} (expected {SOURCE_SIZE} bytes, "
                       f"sha256 {SOURCE_SHA256}); nothing extracted")
    offsets = locate(source)
    if offsets != [SOURCE_OFFSET]:
        raise KaiError(f"pinned source image holds the asset at {offsets}, expected [{SOURCE_OFFSET}]")
    asset = source[SOURCE_OFFSET:SOURCE_OFFSET + ASSET_SIZE]
    if len(asset) != ASSET_SIZE or sha256(asset) != ASSET_SHA256 or asset[:4] != ASSET_MAGIC:
        raise KaiError("extracted asset digest mismatch")
    return asset


def outside(path, root):
    path, root = Path(path).resolve(), Path(root).resolve()
    if path == root or root in path.parents:
        raise KaiError(f"{path} is inside {root}; the asset is never part of the source tree")
    return path


def verify_asset_file(path, root=ROOT):
    """Read an asset file once and verify it is exactly the pinned asset, outside the checkout."""
    path = outside(path, root)
    if path.name != ASSET_NAME or not path.is_file():
        raise KaiError(f"expected the pinned asset file {ASSET_NAME}, got {path}")
    data = path.read_bytes()
    if len(data) != ASSET_SIZE or sha256(data) != ASSET_SHA256 or data[:4] != ASSET_MAGIC:
        raise KaiError(f"{path} is not the pinned {DISPLAY_NAME} asset (sha256 {ASSET_SHA256})")
    return path, data


def write_asset(asset, out_dir, root=ROOT):
    """Write the verified asset as out_dir/ASSET_NAME; an existing file must be the same bytes."""
    if sha256(asset) != ASSET_SHA256:
        raise KaiError("refusing to write an unverified asset")
    out_dir = outside(out_dir, root)
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / ASSET_NAME
    try:
        with path.open("xb") as output:
            output.write(asset)
    except FileExistsError:
        pass
    return verify_asset_file(path, root)[0]


def download(url=SOURCE_URL, timeout=120):
    """The pinned public image over HTTPS only, bounded to its exact size."""
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "orbitink-ci"}),
                                timeout=timeout) as response:
        if not response.geturl().startswith("https://"):
            raise KaiError(f"refusing non-HTTPS redirect for {url}")
        data = response.read(SOURCE_SIZE + 1)
    return data


def license_bytes(root=ROOT):
    """The reviewed OFL text from the checkout, refused if missing or edited."""
    path = Path(root) / LICENSE_PATH
    try:
        data = path.read_bytes()
    except OSError as error:
        raise KaiError(f"missing {LICENSE_PATH}: the {DISPLAY_NAME} licence must ship with the image") from error
    if sha256(data) != LICENSE_SHA256:
        raise KaiError(f"{LICENSE_PATH} differs from the reviewed licence text (sha256 {LICENSE_SHA256})")
    return data


def require_license(data, what):
    if data is None or sha256(data) != LICENSE_SHA256:
        raise KaiError(f"{what} is missing or is not the reviewed {LICENSE_NAME}")


def provenance(offset=None):
    """Reproducible description of the asset linked into a Nightly image (no binary data)."""
    record = {"family": FAMILY, "display_name": DISPLAY_NAME, "asset": ASSET_NAME,
              "asset_sha256": ASSET_SHA256, "asset_size": ASSET_SIZE,
              "source_url": SOURCE_URL, "source_sha256": SOURCE_SHA256, "source_size": SOURCE_SIZE,
              "source_offset": SOURCE_OFFSET, "license": LICENSE_PATH, "license_sha256": LICENSE_SHA256,
              "reproduce": REPRODUCE, "documentation": "docs/zh-tw-embedded-font.md"}
    if offset is not None:
        record["firmware_offset"] = offset
    return record


def require_provenance(record, what, offset=None):
    """A release record/report or SOURCE-PROVENANCE names exactly this pin (and, given the offset
    found in the image, exactly that firmware offset)."""
    stated = record.get("embedded_font") if isinstance(record, dict) else None
    if offset is None and isinstance(stated, dict):
        stated = {k: v for k, v in stated.items() if k != "firmware_offset"}
    if not isinstance(stated, dict) or stated != provenance(offset):
        raise KaiError(f"{what} does not record the pinned {DISPLAY_NAME} input of this image")


def configured_channel(root, board):
    """[crosspoint] <board>_ota_channel after platformio.local.ini (PlatformIO extra_configs) overrides."""
    config = configparser.ConfigParser(interpolation=None)
    config.read([Path(root) / "platformio.ini", Path(root) / "platformio.local.ini"], encoding="utf-8")
    return config.get("crosspoint", f"{board}_ota_channel", fallback="").strip()


def require_nightly_config(root, board):
    """Fail before any build: the opt-in is only for the board's Nightly channel."""
    channel = configured_channel(root, board)
    if channel != NIGHTLY_CHANNELS[board]:
        raise KaiError(f"--nightly-kai builds only the {NIGHTLY_CHANNELS[board]} channel, not {channel!r}; "
                       "stable images keep their own reviewed release path")


def release_check(image, board, requested):
    """Post-build gate of a guarded release image. Opt-in: the asset exactly once in the board's
    Nightly identity (returns the provenance record). Otherwise: an ordinary image without it."""
    if not requested:
        require_plain(image, f"{board} release image")
        return None
    offset = require_embedded(image, f"{board} release image")
    import make_ota_manifest  # local: keeps this module importable by itself for `fetch`

    try:
        channel = make_ota_manifest.read_identity(image)["channel"]
    except make_ota_manifest.ManifestError as error:
        raise KaiError(f"{board} release image has no readable OTA identity: {error}") from error
    if channel != NIGHTLY_CHANNELS[board]:
        raise KaiError(f"{board} image identity {channel!r} is not {NIGHTLY_CHANNELS[board]}; "
                       f"{DISPLAY_NAME} is enabled by default only in the paired Nightly")
    return provenance(offset)


def build_environment(environment, asset_path=None):
    """Copy of a build environment: the opt-in adds the asset and marker; otherwise the marker is
    removed and the font variable is left as the caller set it (the build script then refuses it)."""
    environment = {k: v for k, v in environment.items() if k != RELEASE_MARKER_ENV}
    if asset_path is not None:
        environment[FONT_ENV] = str(asset_path)
        environment[RELEASE_MARKER_ENV] = ASSET_SHA256
    return environment


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    fetch = commands.add_parser("fetch", help="download the pinned public image and extract the asset")
    fetch.add_argument("--out-dir", type=Path, required=True)
    local = commands.add_parser("extract", help="extract the asset from a local copy of the pinned image")
    local.add_argument("--source", type=Path, required=True)
    local.add_argument("--out-dir", type=Path, required=True)
    check = commands.add_parser("check-firmware", help="require the asset exactly once in an image")
    check.add_argument("--firmware", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        if args.command == "check-firmware":
            offset = require_embedded(args.firmware.read_bytes(), str(args.firmware))
            print(f"{args.firmware}: {ASSET_NAME} at offset {offset}")
            return 0
        source = download() if args.command == "fetch" else args.source.read_bytes()
        print(write_asset(extract(source), args.out_dir))
        return 0
    except (KaiError, OSError) as error:
        print(f"orbitink_kai: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
