#!/usr/bin/env python3
"""Capture X4C corresponding source/build inputs right after the guarded X4C build.

Runs in the same fresh checkout as scripts/release_x4c_zh_tw.py. Never builds, signs or publishes.
Includes the committed project and pinned freeink-sdk-x4c sources, the exact (patched) library
dependencies, the Arduino core and the ESP32-S3 part of the prebuilt framework libraries, and the
effective build configuration (including CI's platformio.local.ini build allocation). The X3 release
inputs (x3_ota_source_inputs.PROJECT_PATHS, release_sdk) are read, never changed.
"""

import gzip
import hashlib
import io
import json
import os
import subprocess
import tarfile
from pathlib import Path

import assemble_x3_ota as assembler
import release_x3_zh_tw as release
import release_x4c_zh_tw as x4c
from export_orbitink_source import X4C_PATHS
from release_sdk import digest, sha
from x3_ota_source_inputs import BINARY_SUFFIXES, PROJECT_PATHS, source_files

ENV = x4c.ENV_NAME
CHIP_LIBS = "esp32s3"
# Same notice set as the X3 delivery; the SDK notices come from the X4C SDK pin instead.
REQUIRED_NOTICES = {name.replace("freeink-sdk/", f"{x4c.SDK_PATH}/", 1) for name in assembler.REQUIRED_NOTICES} | {
    # X4C-only: SdFat (MIT) and FreeType, linked through FreeInkFont under the FreeType License.
    "dependencies/SdFat/LICENSE.md",
    f"{x4c.SDK_PATH}/libs/font/FreeInkFont/third_party/freetype/LICENSE.TXT",
    f"{x4c.SDK_PATH}/libs/font/FreeInkFont/third_party/freetype/FTL.TXT",
}
BUILD_INPUTS = ("platformio.ini", "platformio.local.ini", "partitions_x4c.csv")


def core_dir():
    return Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))


def tracked_sources(root):
    """Committed project and X4C SDK members, exactly as `git archive HEAD` exports them."""
    for cwd, prefix, paths in ((root, "project", [*PROJECT_PATHS, *X4C_PATHS]),
                               (root / x4c.SDK_PATH, x4c.SDK_PATH, [])):
        archive = subprocess.check_output(["git", "archive", "HEAD", *paths], cwd=cwd)
        with tarfile.open(fileobj=io.BytesIO(archive)) as tracked:
            for member in tracked:
                if member.isfile():
                    yield f"{prefix}/{member.name}", tracked.extractfile(member).read()


def input_files(root, core):
    """Generated/downloaded inputs of [env:x4c_zh_tw_custom]. Missing required inputs fail closed."""
    files = {}
    packages = core / "packages"
    roots = {"dependencies": root / ".pio/libdeps" / ENV,
             "packages/framework-arduinoespressif32": packages / "framework-arduinoespressif32",
             f"packages/framework-arduinoespressif32-libs/{CHIP_LIBS}":
                 packages / "framework-arduinoespressif32-libs" / CHIP_LIBS}
    for prefix, base in roots.items():
        if not base.is_dir():
            raise ValueError(f"missing built source input: {base}")
        for name, path in source_files(base.resolve()):
            files[f"{prefix}/{name}"] = path
    # ESP-IDF component manager output, when the build created it (ignored by Git).
    if (root / "managed_components").is_dir():
        for name, path in source_files((root / "managed_components").resolve()):
            files[f"managed_components/{name}"] = path
    # Top-level package metadata (versions, licenses); other chips' libraries are not linked.
    for path in sorted((packages / "framework-arduinoespressif32-libs").iterdir()):
        if path.is_file() and not path.is_symlink() and path.suffix not in BINARY_SUFFIXES:
            files[f"packages/framework-arduinoespressif32-libs/{path.name}"] = path
    for name in BUILD_INPUTS:
        path = root / name
        if path.is_file():
            files[f"build-inputs/project/{name}"] = path
        elif name != "platformio.local.ini":
            raise ValueError(f"missing effective build input: {path}")
    return files


def capture(root, core):
    files = {name: sha(path) for name, path in sorted(input_files(root, core).items())}
    files.update({name: hashlib.sha256(data).hexdigest() for name, data in tracked_sources(root)})
    return {"schema": 1, "files": files}


def package_versions(core):
    versions = {}
    for name in ("framework-arduinoespressif32", "framework-arduinoespressif32-libs"):
        try:
            versions[name] = json.loads((core / "packages" / name / "package.json").read_text()).get("version")
        except (OSError, ValueError):
            versions[name] = None
    return versions


def guarded_firmware(root, report, head, snap):
    """Re-verify the X4C build report, its tar and the image against the unchanged checkout."""
    if snap["head"] != head or report["commit"] != head:
        raise ValueError("checkout/X4C release report does not match the frozen HEAD")
    if report["sdk_pointers"] != snap["pointers"] or snap["pointers"][x4c.SDK_PATH] != x4c.SDK_PIN:
        raise ValueError("X4C release report SDK pointers differ from the checkout")
    tar = Path(report["tar"])
    if sha(tar) != report["tar_sha256"]:
        raise ValueError("guarded X4C release tar hash mismatch")
    release.verify_release_tarball(tar, report["firmware_sha256"])
    with tarfile.open(tar, "r:gz") as archive:
        firmware = archive.extractfile("firmware.bin").read()
    x4c.verify_x4c_image(firmware, head, snap["describe"], release.read_crosspoint_version(root))
    return firmware, tar


def prepare(root, report_path, head, output, core=None):
    """Write the X4C corresponding-source archive; return the guarded record that binds it."""
    core = core or core_dir()
    snap = x4c.snapshot(root)
    report = json.loads(report_path.read_text())
    firmware, tar = guarded_firmware(root, report, head, snap)
    expected = capture(root, core)
    sdk_key = digest(snap["pointers"])
    sums = []

    def add(archive, name, data):
        entry = tarfile.TarInfo(name)
        entry.size, entry.mode, entry.mtime = len(data), 0o644, 0
        archive.addfile(entry, io.BytesIO(data))
        sums.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")

    output.parent.mkdir(parents=True, exist_ok=True)
    raw = output.open("xb")
    try:
        with raw, gzip.GzipFile(fileobj=raw, mode="wb", filename="", mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode="w|") as archive:
                for name, data in tracked_sources(root):
                    if hashlib.sha256(data).hexdigest() != expected["files"].get(name):
                        raise ValueError(f"tracked source changed during capture: {name}")
                    add(archive, name, data)
                for name, path in sorted(input_files(root, core).items()):
                    data = path.read_bytes()
                    if hashlib.sha256(data).hexdigest() != expected["files"].get(name):
                        raise ValueError(f"source changed during capture: {name}")
                    add(archive, name, data)
                provenance = {
                    "board": "x4c", "target": x4c.TARGET, "env": ENV,
                    "commit": head, "sdk_key": sdk_key, "sdk_pointers": snap["pointers"],
                    "firmware_sha256": report["firmware_sha256"],
                    "project_paths": [*PROJECT_PATHS, *X4C_PATHS],
                    "packages": package_versions(core),
                    "source_inputs_sha256": digest(expected),
                    "note": "Source snapshot, no private Git history. The prebuilt ESP32-S3 framework "
                            "libraries are identified by packages/framework-arduinoespressif32-libs. "
                            "Inspect licenses before publication.",
                }
                if "embedded_font" in report:
                    # The pinned public font input (not its bytes) and how to reproduce it.
                    provenance["embedded_font"] = report["embedded_font"]
                add(archive, "SOURCE-PROVENANCE.json", (json.dumps(provenance, indent=2) + "\n").encode())
                add(archive, "SOURCE-SHA256SUMS", "".join(sums).encode())
        if capture(root, core) != expected or x4c.snapshot(root) != snap:
            raise ValueError("X4C source inputs or checkout changed during capture")
    except Exception:
        # A partial or invalid archive must not masquerade as a prepared source delivery.
        output.unlink(missing_ok=True)
        raise
    return {"commit": head, "artifact": str(tar), "tar_sha256": report["tar_sha256"],
            "firmware_sha256": hashlib.sha256(firmware).hexdigest(), "sdk_key": sdk_key,
            "sdk_pointers": snap["pointers"], "source_inputs": expected, "board": "x4c",
            **({"embedded_font": report["embedded_font"]} if "embedded_font" in report else {})}
