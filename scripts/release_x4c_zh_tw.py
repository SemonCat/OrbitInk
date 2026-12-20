#!/usr/bin/env python3
"""Build, verify and package the Xteink X4 Classic (X4C) zh-TW firmware locally.

    python3 scripts/release_x4c_zh_tw.py [--pio PATH] [--reproduce] [--nightly-kai ASSET]

Local only: no signing key, no upload, no network publication, no device access. The output is an
APP-ONLY package under dist/x4c/ -- firmware.bin + CHECKSUMS.sha256, never a bootloader or a
partition table -- for the manual SD / web install path or for a separately signed OTA manifest
(scripts/make_ota_manifest.py sign, parent-owned). See docs/x4c-zh-tw-custom.md.

The X3 release (scripts/release_x3_zh_tw.py, its private SDK cache and CI) is not touched: this
env has no custom_sdkconfig, so it builds against the stock prebuilt S3 Arduino libraries directly.

Verification (fails closed):
  * tree, both submodules and the pinned X4C SDK (f588436) are clean and unchanged during the build;
  * the image's ESP app descriptor equals `git describe` of the build-start HEAD (never -dirty) and
    the image embeds exactly one "CrossFade-HEAD:<full HEAD>" -- the final image names the clean
    commit it was built from;
  * ESP32-S3 chip_id, size <= 0x640000 (fits the generic AND the X4C stock 0x7E0000 slot),
    exactly one signed identity CrossFade-OTA/<orbitink-x4c|orbitink-x4c-nightly>/x4c-zh-TW/build=N,
    exactly the board tag "x4c", no X3 identity;
  * ELF: one strong project esp_app_desc, no C3 eFuse shim, Xtensa panic capture linked, and a
    strong verifyRollbackLater (OTA confirmation deferred to the end of setup());
  * --reproduce: a clean second build must produce a byte-identical firmware.bin;
  * --nightly-kai ASSET (paired Nightly CI only): the pinned OrbitInk Kai UI subset is verified
    before the build and must be linked exactly once, without the full asset, into an
    orbitink-x4c-nightly image; without it the image must contain neither (scripts/orbitink_kai.py).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_ota_manifest as manifest_tool  # noqa: E402
import orbitink_kai  # noqa: E402
from release_x3_zh_tw import (  # noqa: E402  (pure helpers shared with the X3 release, unchanged)
    ReleaseError,
    check_runtime_version_embedded,
    kai_gate,
    package_firmware,
    parse_app_descriptor,
    read_crosspoint_version,
    require_clean_release_tree,
    validate_descriptor_version,
)

ENV_NAME = "x4c_zh_tw_custom"
REPO_ROOT = Path(__file__).resolve().parent.parent
SDK_PATH = "freeink-sdk-x4c"
SDK_PIN = "f588436f25c226d4d9e9de53ab042d1871a885ac"  # CrossPoint 2.1.0's freeink-sdk gitlink
X3_SDK_PATH = "freeink-sdk"
RELEASE_CAP = 0x640000   # generic partitions.csv slot: the image must fit either layout
STOCK_SLOT = 0x7E0000    # X4C stock app0/app1 (partitions_x4c.csv)
ESP32S3_CHIP_ID = 0x0009
CHANNELS = ("orbitink-x4c", "orbitink-x4c-nightly")
TARGET = "x4c-zh-TW"
# X4C stock layout (freeink-sdk f588436 docs/xteink-x4c-support.md, unchanged since 5e94fe7).
STOCK_LAYOUT = [
    ("nvs", "data", "nvs", 0x9000, 0x5000),
    ("otadata", "data", "ota", 0xE000, 0x2000),
    ("app0", "app", "ota_0", 0x10000, 0x7E0000),
    ("app1", "app", "ota_1", 0x7F0000, 0x7E0000),
    ("spiffs", "data", "spiffs", 0xFD0000, 0x14000),
    ("coredump", "data", "coredump", 0xFE4000, 0x1C000),
]
FORBIDDEN_SYMBOLS = ("__wrap_bootloader_common_check_efuse_blk_validity",)
REQUIRED_SYMBOLS = ("__wrap_panic_print_backtrace", "__wrap_panic_abort")
# Strong (T) definitions that must override Arduino's weak defaults (src/platform/X4cOtaRollback.cpp):
# without it initArduino() confirms a pending OTA image before setup() runs.
REQUIRED_STRONG_TEXT = ("verifyRollbackLater",)


# --------------------------------------------------------------------------- pure checks (tested)


def env_section(ini_text: str, env: str = ENV_NAME) -> str:
    match = re.search(rf"^\[env:{re.escape(env)}\]\n(.*?)(?=^\[|\Z)", ini_text, re.MULTILINE | re.DOTALL)
    if not match:
        raise ReleaseError(f"[env:{env}] section not found in platformio.ini")
    return match.group(1)


def validate_x4c_ini(ini_text: str) -> None:
    """Static guard on the env text: the X4C build must stay isolated from the X3 SDK/pipeline."""
    section = env_section(ini_text)
    lines = [line.strip() for line in section.splitlines() if line.strip() and not line.strip().startswith(";")]
    keys = {line.split("=", 1)[0].strip() for line in lines if "=" in line and not line.startswith("-")}
    for forbidden in ("extends", "custom_sdkconfig", "custom_component_remove"):
        if forbidden in keys:
            raise ReleaseError(f"[env:{ENV_NAME}] must not set {forbidden} (rebuilds the Arduino core / inherits C3 config)")
    required = {
        "board_build.partitions = partitions_x4c.csv",
        "pre:scripts/x4c_upload_guard.py",
        "debug_load_mode = manual",
        "board_build.mcu = esp32s3",
        "board_build.arduino.memory_type = dio_opi",
        "board_build.flash_mode = dio",
        "-DFREEINK_DEVICE_X4CLASSIC=1",
        "-DORBITINK_TARGET_X4C=1",
        "-DCROSSFADE_CUSTOM_ZH_TW=1",
        "-DBOARD_HAS_PSRAM",
        '-DCROSSPOINT_VERSION=\\"${crosspoint.version}\\"',
        '-DCROSSFADE_OTA_TARGET=\\"x4c-zh-TW\\"',
    }
    missing = sorted(required - set(lines))
    if missing:
        raise ReleaseError(f"[env:{ENV_NAME}] is missing {missing}")
    devices = sorted(line for line in lines if line.startswith("-DFREEINK_DEVICE_"))
    if devices != ["-DFREEINK_DEVICE_X4CLASSIC=1"]:
        raise ReleaseError(f"[env:{ENV_NAME}] must compile exactly the X4C profile, found {devices}")
    if "-DFREEINK_CAP_USB_MSC=1" in lines:
        raise ReleaseError("USB MSC would replace the USB Serial/JTAG console; not part of this target")
    sdk_links = [line for line in lines if "symlink://" in line]
    if not sdk_links or any(f"symlink://{SDK_PATH}/" not in line for line in sdk_links):
        raise ReleaseError(f"[env:{ENV_NAME}] SDK libraries must all come from {SDK_PATH}/")


def parse_partitions(csv_text: str) -> list:
    rows = []
    for raw in csv_text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        cells = [c.strip() for c in line.split(",")]
        rows.append((cells[0], cells[1], cells[2], int(cells[3], 16), int(cells[4], 16)))
    return rows


def validate_partitions(csv_text: str) -> None:
    rows = parse_partitions(csv_text)
    if rows != STOCK_LAYOUT:
        raise ReleaseError(f"partitions_x4c.csv drifted from the X4C stock layout: {rows}")


def board_tags(binary: bytes) -> set:
    return {t.decode("ascii") for t in manifest_tool.BOARD_TAG_RE.findall(binary)}


def verify_x4c_image(binary: bytes, head: str, describe: str, version: str) -> dict:
    """Image-level checks. Returns the signed identity read back out of the image."""
    if len(binary) > RELEASE_CAP:
        raise ReleaseError(f"firmware.bin is {len(binary)} bytes, over the 0x{RELEASE_CAP:X} cross-layout cap")
    if len(binary) < 24 or binary[0] != 0xE9:
        raise ReleaseError("firmware.bin is not an ESP app image")
    chip = int.from_bytes(binary[12:14], "little")
    if chip != ESP32S3_CHIP_ID:
        raise ReleaseError(f"firmware chip_id 0x{chip:04x} is not ESP32-S3")
    descriptor = parse_app_descriptor(binary)
    validate_descriptor_version(descriptor.version, describe)
    check_runtime_version_embedded(binary, version)
    if binary.count(f"CrossFade-HEAD:{head}".encode() + b"\0") != 1:
        raise ReleaseError("firmware does not embed exactly one CrossFade-HEAD literal for the build-start HEAD")
    heads = set(re.findall(rb"CrossFade-HEAD:([0-9a-f]{40})\x00", binary))
    if heads != {head.encode()}:
        raise ReleaseError(f"firmware embeds other HEAD literals: {sorted(heads)}")
    try:
        ident = manifest_tool.read_identity(binary)
    except manifest_tool.ManifestError as error:
        raise ReleaseError(f"signed identity check failed: {error}") from error
    if ident["target"] != TARGET or ident["channel"] not in CHANNELS:
        raise ReleaseError(f"unexpected signed identity {ident}")
    if b"/x3-zh-TW/build=" in binary:
        raise ReleaseError("an X3 OTA identity is embedded in the X4C image")
    tags = board_tags(binary)
    if tags != {"x4c"}:
        raise ReleaseError(f"board tags {sorted(tags)} != {{'x4c'}}")
    return {"descriptor": descriptor.version, "identity": ident, "chip_id": chip, "board_tags": sorted(tags)}


def verify_symbols(nm_output: str) -> None:
    descs = re.findall(r"^[0-9a-f]+ ([A-Za-z]) esp_app_desc$", nm_output, re.M)
    if descs != ["R"]:
        raise ReleaseError(f"Expected exactly one strong project esp_app_desc, got {descs}")
    names = set(re.findall(r"^[0-9a-f]+ [A-Za-z] (\S+)$", nm_output, re.M))
    present = [s for s in FORBIDDEN_SYMBOLS if s in names]
    if present:
        raise ReleaseError(f"C3/X3-only symbols linked into the X4C image: {present}")
    absent = [s for s in REQUIRED_SYMBOLS if s not in names]
    if absent:
        raise ReleaseError(f"Crash-capture hooks missing from the X4C image: {absent}")
    for symbol in REQUIRED_STRONG_TEXT:
        kinds = re.findall(rf"^[0-9a-f]+ ([A-Za-z]) {re.escape(symbol)}$", nm_output, re.M)
        if kinds != ["T"]:
            raise ReleaseError(f"{symbol} must be exactly one strong text symbol (Arduino's weak default "
                               f"would confirm OTA images before setup()), got {kinds}")


def artifact_basename(version: str, short_sha: str) -> str:
    return f"orbitink-x4c-zh-tw-v{version}-{short_sha}"


# Build-failure diagnostics: the full `pio run` log stays in a file; the error message carries the
# first real error with a little context and a short tail, so a CI job log shows the cause.
FIRST_ERROR_RE = re.compile(
    r"(?:^|[\s:])(?:fatal )?error:\s"          # GCC/Clang/as/ld: "src/a.cpp:3:7: error: ..."
    r"|undefined reference to |collect2: error|ld returned \d+ exit status|region `[^']*' overflowed"
    r"|^Error:\s|^[A-Za-z]*Error: "            # PlatformIO ("Error: ...", "UnknownPackageError: ...")
    r"|^\*\*\* \[[^\]]*\] Error \d+"            # SCons target failure (only if nothing earlier matched)
    r"|^Traceback \(most recent call last\):"  # a pre/post extra_script raised
    r"|^\[x4c-upload-guard\] REFUSED|^embedded_font_build: ")
ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
SECRET_RE = re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----|\b(?:gh[opsur]|github_pat)_[A-Za-z0-9_]{20,}")
PEM_BEGIN_RE = re.compile(r"-{2,}\s*BEGIN [A-Z0-9 ]*PRIVATE KEY")
PEM_END_RE = re.compile(r"-{2,}\s*END [A-Z0-9 ]*PRIVATE KEY-*")
PEM_MASK = "[redacted private key]"
DIAG_BEFORE, DIAG_AFTER, DIAG_TAIL = 4, 12, 20
DIAG_LINE_CHARS, DIAG_TOTAL_CHARS = 240, 6000
DIAG_PREFIX = "  | "  # never let log text start a line: Actions treats "::cmd" / "##[cmd]" lines as commands


def mask_private_keys(lines: list) -> list:
    """Mask whole PEM private-key blocks (header, payload, footer) across lines, before any excerpt
    is chosen, so a window starting inside a key never shows its payload. A block without a footer
    is masked to the end of the log. Line count is kept so line numbers stay meaningful."""
    out, inside = [], False
    for line in lines:
        kept, masked = "", inside
        while True:
            if not inside:
                begin = PEM_BEGIN_RE.search(line)
                if not begin:
                    kept += line
                    break
                kept += line[:begin.start()] + PEM_MASK
                line, inside, masked = line[begin.end():], True, True
            end = PEM_END_RE.search(line)
            if not end:
                break
            line, inside = line[end.end():], False
        out.append(PEM_MASK if masked and not kept else kept)
    return out


def _neutralize_commands(line: str) -> str:
    # Legacy "##[command]" workflow commands are recognized anywhere in a line, not only at its start.
    while "##[" in line:
        line = line.replace("##[", "# #[")
    return line


def _clean(line: str) -> str:
    line = ANSI_RE.sub("", line)
    return "".join(ch if ch.isprintable() else " " for ch in line).rstrip()


def _diagnostic_line(line: str) -> str:
    line = _clean(line)
    line = _neutralize_commands(SECRET_RE.sub("[redacted]", line))
    if len(line) > DIAG_LINE_CHARS:
        line = line[:DIAG_LINE_CHARS - 1] + "…"
    return DIAG_PREFIX + line


def build_failure_summary(log_text: str) -> str:
    """Bounded, sanitized excerpt of a failed build log: first recognized error + context, then the tail."""
    lines = mask_private_keys([_clean(line) for line in log_text.splitlines()])
    first = next((i for i, line in enumerate(lines) if FIRST_ERROR_RE.search(line)), None)
    sections, shown_until = [], 0
    if first is None:
        sections.append(f"no compiler/PlatformIO error line recognized in {len(lines)} log lines")
    else:
        start, shown_until = max(0, first - DIAG_BEFORE), min(len(lines), first + DIAG_AFTER + 1)
        sections.append(f"first error at log line {first + 1} of {len(lines)}:")
        sections.extend(_diagnostic_line(line) for line in lines[start:shown_until])
    tail_start = max(shown_until, len(lines) - DIAG_TAIL)
    if tail_start < len(lines):
        sections.append(f"last {len(lines) - tail_start} log lines:")
        sections.extend(_diagnostic_line(line) for line in lines[tail_start:])
    out, used = [], 0
    for line in sections:
        if used + len(line) + 1 > DIAG_TOTAL_CHARS:
            out.append(DIAG_PREFIX + "… (diagnostics truncated; see the full log)")
            break
        out.append(line)
        used += len(line) + 1
    return "\n".join(out)


# --------------------------------------------------------------------------- plumbing


def git(root: Path, *args: str) -> str:
    result = subprocess.run(["git", *args], cwd=root, capture_output=True, text=True)
    if result.returncode != 0:
        raise ReleaseError(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result.stdout.strip()


def snapshot(root: Path) -> dict:
    require_clean_release_tree(root)
    head = git(root, "rev-parse", "HEAD")
    describe = git(root, "describe", "--always", "--tags", "--dirty")
    if git(root, "rev-parse", describe + "^{commit}") != head:
        raise ReleaseError("git describe does not resolve to build-start HEAD")
    pointers = {}
    for path in (X3_SDK_PATH, SDK_PATH):
        pointer = git(root, "rev-parse", f"HEAD:{path}")
        checkout = git(root / path, "rev-parse", "HEAD")
        if pointer != checkout:
            raise ReleaseError(f"{path} checkout {checkout} differs from recorded pointer {pointer}")
        require_clean_release_tree(root / path)
        pointers[path] = pointer
    if pointers[SDK_PATH] != SDK_PIN:
        raise ReleaseError(f"{SDK_PATH} is {pointers[SDK_PATH]}, expected the reviewed pin {SDK_PIN}")
    submodules = git(root, "submodule", "status", "--recursive")
    if any(line.startswith(("+", "-", "U")) for line in submodules.splitlines()):
        raise ReleaseError("Submodule checkout mismatch or uninitialized submodule")
    configs = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
               for p in sorted(root.glob("platformio*.ini")) + [root / "partitions_x4c.csv"] if p.is_file()}
    return {"head": head, "describe": describe, "pointers": pointers, "configs": configs}


def find_pio(explicit: str | None) -> str:
    for candidate in (explicit, os.environ.get("ORBITINK_PIO"), shutil.which("pio"),
                      str(Path.home() / ".platformio/penv/bin/pio")):
        if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
            return candidate
    raise ReleaseError("Could not locate pio (use --pio or ORBITINK_PIO)")


def core_dir() -> Path:
    return Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))


def find_nm() -> Path:
    for name in ("toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm", "toolchain-xtensa-esp-elf/bin/xtensa-esp-elf-nm",
                 "toolchain-xtensa-esp32s3/bin/xtensa-esp32s3-elf-nm"):
        path = core_dir() / "packages" / name
        if path.is_file():
            return path
    raise ReleaseError(f"Xtensa nm not found under {core_dir() / 'packages'}")


def build(pio: str, root: Path, snap: dict, log_path: Path, kai: Path | None = None) -> float:
    env = dict(os.environ, CROSSFADE_RELEASE_ROOT=str(root), CROSSFADE_RELEASE_HEAD=snap["head"],
               SOURCE_DATE_EPOCH="0", TZ="UTC", PYTHONDONTWRITEBYTECODE="1")
    # The marker exists only with the explicit opt-in; without it a stray font variable still fails.
    env = orbitink_kai.build_environment(env, kai)
    start = time.monotonic()
    with log_path.open("w") as log:
        proc = subprocess.run([pio, "run", "-e", ENV_NAME], cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT)
    if snapshot(root) != snap:
        raise ReleaseError("HEAD, configuration or submodules changed during the build")
    if proc.returncode:
        try:
            summary = build_failure_summary(log_path.read_text(encoding="utf-8", errors="replace"))
        except OSError as error:
            summary = f"build log unreadable: {error.strerror}"
        raise ReleaseError(f"pio run failed (exit {proc.returncode}); full log: {log_path}\n{summary}")
    return time.monotonic() - start


def release(root: Path, pio: str, reproduce: bool, kai: Path | None = None) -> dict:
    """kai: path of the pinned OrbitInk Kai UI subset (paired Nightly only, scripts/orbitink_kai.py)."""
    started = time.monotonic()
    snap = snapshot(root)
    version = read_crosspoint_version(root)
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ReleaseError("Product version must be plain X.Y.Z")
    validate_x4c_ini((root / "platformio.ini").read_text(encoding="utf-8"))
    validate_partitions((root / "partitions_x4c.csv").read_text(encoding="utf-8"))
    if kai is not None:
        # Before any build: the exact pinned UI subset bytes, outside the checkout, with a pin that
        # is current for this checkout's zh-TW strings, for the Nightly channel.
        kai = kai_gate(orbitink_kai.verify_nightly_asset, Path(kai), root)[0]
        kai_gate(orbitink_kai.require_nightly_config, root, "x4c")
    out = root / "dist" / "x4c"
    out.mkdir(parents=True, exist_ok=True)
    build_dir = root / ".pio" / "build" / ENV_NAME
    seconds = build(pio, root, snap, out / "build.log", kai)
    binary = (build_dir / "firmware.bin").read_bytes()
    elf = build_dir / "firmware.elf"
    checks = verify_x4c_image(binary, snap["head"], snap["describe"], version)
    embedded_font = kai_gate(orbitink_kai.release_check, binary, "x4c", kai is not None)
    if binary[32 + 144:32 + 176] != hashlib.sha256(elf.read_bytes()).digest():
        raise ReleaseError("Embedded ELF SHA256 does not match firmware.elf")
    verify_symbols(subprocess.check_output([str(find_nm()), "-g", "--defined-only", str(elf)], text=True))
    firmware_sha = hashlib.sha256(binary).hexdigest()
    reproduced = None
    if reproduce:
        shutil.rmtree(build_dir)
        build(pio, root, snap, out / "build-reproduce.log", kai)
        second = hashlib.sha256((build_dir / "firmware.bin").read_bytes()).hexdigest()
        if second != firmware_sha:
            raise ReleaseError(f"Clean rebuild is not byte-identical: {firmware_sha} != {second}")
        reproduced = second
    tar_path = out / (artifact_basename(version, snap["head"][:7]) + ".tar.gz")
    package_firmware(tar_path, binary)  # firmware.bin + CHECKSUMS.sha256 only (app-only), re-verified
    if snapshot(root) != snap:
        raise ReleaseError("Tree changed while packaging")
    report = {
        "env": ENV_NAME, "commit": snap["head"], "describe": snap["describe"], "runtime_version": version,
        "sdk_pointers": snap["pointers"], **checks,
        "firmware_size": len(binary), "release_cap": RELEASE_CAP, "stock_slot": STOCK_SLOT,
        "firmware_sha256": firmware_sha, "reproduced_sha256": reproduced,
        "tar": str(tar_path), "tar_sha256": hashlib.sha256(tar_path.read_bytes()).hexdigest(),
        "build_seconds": round(seconds, 1), "total_seconds": round(time.monotonic() - started, 1),
        "delivery": "app-only (no bootloader, no partition table)", "signed": False,
    }
    if embedded_font is not None:
        report["embedded_font"] = embedded_font
    (out / "last-release.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    return report


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pio", help="pio executable (default: ORBITINK_PIO, PATH, ~/.platformio)")
    parser.add_argument("--reproduce", action="store_true", help="clean rebuild and require identical bytes")
    parser.add_argument("--nightly-kai", type=Path, metavar="ASSET",
                        help="paired Nightly only: embed the pinned OrbitInk Kai UI subset "
                             "(from scripts/orbitink_kai.py subset; never for stable or ordinary builds)")
    args = parser.parse_args(argv)
    try:
        release(REPO_ROOT, find_pio(args.pio), args.reproduce, args.nightly_kai)
        return 0
    except (ReleaseError, OSError, subprocess.CalledProcessError) as error:
        print(f"[release-x4c] ERROR: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
