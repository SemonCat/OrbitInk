#!/usr/bin/env python3
"""Pinned OrbitInk Kai inputs of the paired Nightly builds. Never commits, builds, signs or publishes.

The full ("base") asset is not generated here and never enters the source tree. It is extracted
from a public, immutable 1.4.0 release image that already embeds it (the reviewed X3 stable image
of release orbitink-b3501; the X4C stable image orbitink-x4c-b3 carries the same bytes):

    python3 scripts/orbitink_kai.py fetch --out-dir <dir outside the checkout>
    # or, offline, with a manually downloaded copy of the same file:
    python3 scripts/orbitink_kai.py extract --source OrbitInk-1.4.0-x3.bin --out-dir <dir>

Both verify the whole source image (size and SHA-256) before reading anything from it, then the
exact asset digest, and write OrbitInkKai-<sha12>.oief. Equivalent by hand:

    sha256sum OrbitInk-1.4.0-x3.bin   # must be SOURCE_SHA256
    dd if=OrbitInk-1.4.0-x3.bin of=OrbitInkKai-a6dffac61a87.oief bs=1 skip=259432 count=1092536
    sha256sum OrbitInkKai-a6dffac61a87.oief   # must be ASSET_SHA256

Nightlies after build 4501 embed only the UI subset of that asset (same family, same glyph streams,
probabilities and metrics, fewer glyphs), pinned in scripts/orbitink_kai_ui.json:

    python3 scripts/orbitink_kai.py subset --base <dir>/OrbitInkKai-a6dffac61a87.oief --out-dir <dir2>
    python3 scripts/orbitink_kai.py check-subset --asset <dir2>/OrbitInkKai-<sha12>.oief [--base <full>]
    # after a translation or fixed UI string changes the code point set:
    python3 scripts/orbitink_kai.py subset --base <full> --out-dir <dir2> --refresh   # rewrites the pin

`check-firmware` reports whether an image contains the full asset exactly once; with `--nightly`,
whether it contains the UI subset exactly once and no full asset (the release scripts and
scripts/orbitink_ci.py use the Nightly check before signing and at publication).
"""

import argparse
import configparser
import hashlib
import json
import os
import re
import struct
import subprocess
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
# The same full asset, published by itself for devices that fetch it at runtime (copy on the SD card:
# SD_BASE_PATH). It is the bytes of ASSET_SHA256; nothing here downloads or publishes it.
BASE_URL = f"https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-base-v1/{ASSET_NAME}"
SD_BASE_PATH = f"/fonts/{FAMILY}/{ASSET_NAME}"

# --- Nightly UI subset -------------------------------------------------------------------------
# Generated pin of the UI subset (subset --refresh writes it; never edit by hand). Also read by
# scripts/embedded_font_build.py, the only digest a release build links.
UI_PIN_PATH = "scripts/orbitink_kai_ui.json"
UI_GLYPH_LIMIT = 3000
UI_REPRODUCE = (f"{REPRODUCE}; python3 scripts/orbitink_kai.py subset --base <dir>/{ASSET_NAME} "
                "--out-dir <another dir outside the checkout>")
# The code point set, derived from the checkout (ui_candidates) and kept where the base has a glyph:
#   * every code point of every string of these translation files (the zh-TW UI, its language name,
#     and English, which gen_i18n.py substitutes for any key zh-TW lacks);
#   * every code point of every C/C++ string literal of the tracked files under UI_SOURCE_DIRS,
#     except UI_SOURCE_EXCLUDED (EPUB entity and text decoding: book content, not UI text);
#   * these whole blocks: ASCII, General Punctuation, CJK punctuation, fullwidth forms.
# A string with a code point the renderer treats as CJK (routes()) is drawn by the embedded font as
# a whole (GfxRenderer::resolveTextFontId), so every one of its code points must be in the base.
UI_TRANSLATIONS = ("lib/I18n/translations/chinese-traditional.yaml", "lib/I18n/translations/english.yaml")
UI_SOURCE_DIRS = ("src", "lib")
UI_SOURCE_EXCLUDED = ("lib/Epub/", "lib/I18n/translations/")
UI_SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".h", ".hpp", ".inc", ".ino")
UI_BLOCKS = ((0x0020, 0x007E), (0x2000, 0x206F), (0x3000, 0x303F), (0xFF00, 0xFFEF))

# OIEF v1 layout (lib/EpdFont/EmbeddedFontFormat.h; the packer is scripts/embedded_font/EmbeddedFontPacker.h).
OIEF_VERSION = 1
HEADER_BYTES = 96
CMAP_BYTES = 8192
RANK_BLOCK_CPS = 512
RANK_BLOCKS = 0x10000 // RANK_BLOCK_CPS
RECORD_BYTES = 8
CONTEXTS = 4096
PROB_ONE = 4096
MAX_MASTER_DIM = 160
NAME_BYTES = 16


class KaiError(ValueError):
    """The pinned input, an asset file or a firmware image is not what this pin describes."""


def format_codepoints(codepoints):
    """Pin notation: one entry per run, "XXXX-YYYY" for a run, "XXXX c" (with the character, for
    review) for a single code point."""
    entries, ordered = [], sorted(set(codepoints))
    i = 0
    while i < len(ordered):
        j = i
        while j + 1 < len(ordered) and ordered[j + 1] == ordered[j] + 1:
            j += 1
        first, last = ordered[i], ordered[j]
        if first != last:
            entries.append(f"{first:04X}-{last:04X}")
        else:
            char = chr(first)
            entries.append(f"{first:04X} {char}" if char.isprintable() and not char.isspace() else f"{first:04X}")
        i = j + 1
    return entries


def parse_codepoints(entries):
    """Inverse of format_codepoints (only its exact canonical output is accepted)."""
    codepoints = []
    for entry in entries:
        match = re.fullmatch(r"([0-9A-F]{4,6})(?:-([0-9A-F]{4,6})| .)?", entry)
        if not match:
            raise ValueError(f"bad code point entry {entry!r}")
        first, last = int(match.group(1), 16), int(match.group(2) or match.group(1), 16)
        codepoints.extend(range(first, last + 1))
    if format_codepoints(codepoints) != list(entries):
        raise ValueError("code points are not in canonical sorted, merged form")
    return codepoints


def load_ui_pin(root=None):
    """The committed UI subset pin, or None when there is none yet (then every Nightly step refuses)."""
    path = Path(root or ROOT) / UI_PIN_PATH
    try:
        pin = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return None
    except (OSError, ValueError) as error:
        raise KaiError(f"{UI_PIN_PATH} is unreadable: {error}") from error
    try:
        codepoints = parse_codepoints(pin["codepoints"])
        checked = (pin["family"] == FAMILY and pin["base_asset"] == ASSET_NAME and pin["base_sha256"] == ASSET_SHA256
                   and re.fullmatch(r"[0-9a-f]{64}", pin["asset_sha256"])
                   and pin["asset"] == f"{FAMILY}-{pin['asset_sha256'][:12]}.oief"
                   and isinstance(pin["asset_size"], int) and pin["glyph_count"] == len(codepoints)
                   and 0 < len(codepoints) < UI_GLYPH_LIMIT)
    except (KeyError, TypeError, ValueError) as error:
        raise KaiError(f"{UI_PIN_PATH} is not a valid UI subset pin: {error}") from error
    if not checked:
        raise KaiError(f"{UI_PIN_PATH} does not describe a {FAMILY} UI subset of {ASSET_NAME}")
    return {**pin, "codepoints": codepoints}


_UI_PIN = load_ui_pin()
UI_ASSET_SHA256 = _UI_PIN and _UI_PIN["asset_sha256"]
UI_ASSET_SIZE = _UI_PIN and _UI_PIN["asset_size"]
UI_ASSET_NAME = _UI_PIN and _UI_PIN["asset"]
UI_CODEPOINTS = _UI_PIN and tuple(_UI_PIN["codepoints"])


def require_ui_pin():
    if not UI_ASSET_SHA256:
        raise KaiError(f"no {UI_PIN_PATH}: create it with `subset --refresh` before a Nightly build")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def locate(image, digest=None, size=None):
    """Offsets at which `image` holds the exact pinned asset bytes (default: the full asset)."""
    digest, size = digest or ASSET_SHA256, size or ASSET_SIZE
    offsets, start = [], 0
    while (index := image.find(ASSET_MAGIC, start)) >= 0:
        if sha256(image[index:index + size]) == digest:
            offsets.append(index)
        start = index + 1
    return offsets


def locate_ui(image):
    """Offsets at which `image` holds the exact pinned UI subset."""
    require_ui_pin()
    return locate(image, UI_ASSET_SHA256, UI_ASSET_SIZE)


def require_embedded(image, what="firmware"):
    """The image links the pinned full asset exactly once; returns its offset (the 1.4.0 images and
    the Nightlies up to build 4501)."""
    offsets = locate(image)
    if len(offsets) != 1:
        raise KaiError(f"{what} does not contain the pinned {DISPLAY_NAME} asset {ASSET_NAME} exactly once "
                       f"(found {len(offsets)}); it is not a Nightly {DISPLAY_NAME} image")
    return offsets[0]


def require_nightly_embedded(image, what="firmware"):
    """A Nightly image links the pinned UI subset exactly once and never the full asset; returns the
    subset's offset."""
    offsets = locate_ui(image)
    if len(offsets) != 1:
        raise KaiError(f"{what} does not contain the pinned {DISPLAY_NAME} UI subset {UI_ASSET_NAME} exactly once "
                       f"(found {len(offsets)}); it is not a Nightly {DISPLAY_NAME} image")
    if locate(image):
        raise KaiError(f"{what} links the full {DISPLAY_NAME} asset {ASSET_NAME}; a Nightly embeds only the "
                       f"UI subset {UI_ASSET_NAME}")
    return offsets[0]


def require_plain(image, what="firmware"):
    """An ordinary build: neither the full asset nor the UI subset. (Any other asset is refused by
    embedded_font_build.py.)"""
    if locate(image) or (UI_ASSET_SHA256 and locate_ui(image)):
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


def _write_once(data, out_dir, name, root):
    """out_dir/name with exactly `data` (outside the checkout); an existing file is kept as found and
    left to the caller's verification."""
    out_dir = outside(out_dir, root)
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / name
    try:
        with path.open("xb") as output:
            output.write(data)
    except FileExistsError:
        pass
    return path


def write_asset(asset, out_dir, root=ROOT):
    """Write the verified asset as out_dir/ASSET_NAME; an existing file must be the same bytes."""
    if sha256(asset) != ASSET_SHA256:
        raise KaiError("refusing to write an unverified asset")
    return verify_asset_file(_write_once(asset, out_dir, ASSET_NAME, root), root)[0]


# --- OIEF v1 reader and writer (byte-exact mirror of the firmware parser and the host packer) ---

def fnv1a(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def parse_oief(data, what="asset"):
    """Validate `data` the way embedded_font::Asset::parse (with the hash) and Asset::record do, for
    every glyph. Returns {"meta", "max", "probs", "glyphs": {cp: (w, h, left, top, advance, stream)}}."""
    def bad(reason):
        raise KaiError(f"{what} is not a valid OIEF v{OIEF_VERSION} asset: {reason}")

    if len(data) < HEADER_BYTES or data[:4] != ASSET_MAGIC:
        bad("size or magic")
    if struct.unpack_from("<HH", data, 4) != (OIEF_VERSION, HEADER_BYTES):
        bad("version")
    (ppem, upem, asc, desc, line, advance_count, glyph_count, bmp_count, smp_count, cmap_off, rank_off, smp_off,
     rec_off, adv_off, prob_off, stream_off, stream_size, total, content_hash) = struct.unpack_from(
        "<HHhhHHIIIIIIIIIIIII", data, 8)
    max_w, max_h = data[88], data[89]
    if total != len(data):
        bad("total size")
    if (not ppem or not upem or not line or not advance_count or not glyph_count
            or bmp_count + smp_count != glyph_count or glyph_count > 0x1000000
            or not 0 < max_w <= MAX_MASTER_DIM or not 0 < max_h <= MAX_MASTER_DIM):
        bad("counts")
    for offset, length in ((cmap_off, CMAP_BYTES), (rank_off, RANK_BLOCKS * 2), (smp_off, smp_count * 4),
                           (rec_off, glyph_count * RECORD_BYTES), (adv_off, advance_count * 2),
                           (prob_off, CONTEXTS * 2), (stream_off, stream_size)):
        if offset < HEADER_BYTES or offset + length > total:
            bad("bounds")
    if stream_size > 0xFFFFFF:
        bad("stream size")
    name = bytes(data[72:72 + NAME_BYTES])
    if name[0] == 0 or name[-1] != 0:
        bad("name")
    cmap = data[cmap_off:cmap_off + CMAP_BYTES]
    rank = struct.unpack_from(f"<{RANK_BLOCKS}H", data, rank_off)
    bmp, running = [], 0
    for block in range(RANK_BLOCKS):
        if rank[block] != running:
            bad("rank table")
        for cp in range(block * RANK_BLOCK_CPS, (block + 1) * RANK_BLOCK_CPS):
            if cmap[cp >> 3] >> (cp & 7) & 1:
                bmp.append(cp)
                running += 1
    if running != bmp_count:
        bad("rank total")
    smp = list(struct.unpack_from(f"<{smp_count}I", data, smp_off))
    if any(cp <= previous or cp > 0x10FFFF for previous, cp in zip([0xFFFF, *smp], smp)):
        bad("smp list")
    probs = bytes(data[prob_off:prob_off + CONTEXTS * 2])
    if any(not 0 < p < PROB_ONE for p in struct.unpack(f"<{CONTEXTS}H", probs)):
        bad("probabilities")
    if fnv1a(memoryview(data)[HEADER_BYTES:]) != content_hash:
        bad("content hash")
    advances = struct.unpack_from(f"<{advance_count}H", data, adv_off)
    stream = data[stream_off:stream_off + stream_size]
    glyphs = {}
    records = [struct.unpack_from("<BBbbB", data, rec_off + RECORD_BYTES * i)
               + (int.from_bytes(data[rec_off + RECORD_BYTES * i + 5:rec_off + RECORD_BYTES * (i + 1)], "little"),)
               for i in range(glyph_count)]
    for i, cp in enumerate(bmp + smp):
        w, h, left, top, advance_class, begin = records[i]
        end = records[i + 1][5] if i + 1 < glyph_count else stream_size
        if (advance_class >= advance_count or not begin <= end <= stream_size or (w == 0) != (h == 0)
                or w > max_w or h > max_h):
            bad(f"record of U+{cp:04X}")
        glyphs[cp] = (w, h, left, top, advances[advance_class], bytes(stream[begin:end]))
    meta = {"master_ppem": ppem, "upem": upem, "ascender": asc, "descender": desc, "line_height": line,
            "name": name}
    return {"meta": meta, "max": (max_w, max_h), "probs": probs, "glyphs": glyphs}


def build_oief(meta, probs, glyphs):
    """The asset of `glyphs` ({cp: (w, h, left, top, advance, stream)}) in exactly the layout of
    EmbeddedFontPacker.h packAsset, with the given (already trained) probability table."""
    cps = sorted(glyphs)
    advances = sorted({glyphs[cp][4] for cp in cps})
    if not cps or cps[-1] > 0x10FFFF or len(advances) > 256 or len(probs) != CONTEXTS * 2:
        raise KaiError("cannot pack: no glyphs, code point out of range, >256 advances or a bad probability table")
    advance_class = {advance: index for index, advance in enumerate(advances)}
    bmp = [cp for cp in cps if cp < 0x10000]
    smp = [cp for cp in cps if cp >= 0x10000]
    cmap = bytearray(CMAP_BYTES)
    for cp in bmp:
        cmap[cp >> 3] |= 1 << (cp & 7)
    rank, running = [], 0
    for block in range(RANK_BLOCKS):
        rank.append(running)
        running += sum(1 for cp in bmp if block * RANK_BLOCK_CPS <= cp < (block + 1) * RANK_BLOCK_CPS)
    stream, offsets = bytearray(), []
    for cp in cps:
        offsets.append(len(stream))
        stream += glyphs[cp][5]
    if len(stream) > 0xFFFFFF:
        raise KaiError("cannot pack: stream exceeds 16 MiB")
    out = bytearray(HEADER_BYTES)

    def align():
        out.extend(b"\0" * (-len(out) % 4))

    cmap_off = len(out)
    out += cmap
    rank_off = len(out)
    out += struct.pack(f"<{RANK_BLOCKS}H", *rank)
    align()
    smp_off = len(out)
    out += struct.pack(f"<{len(smp)}I", *smp)
    rec_off = len(out)
    for cp, offset in zip(cps, offsets):
        w, h, left, top, advance, _ = glyphs[cp]
        out += struct.pack("<BBbbB", w, h, left, top, advance_class[advance]) + offset.to_bytes(3, "little")
    align()
    adv_off = len(out)
    out += struct.pack(f"<{len(advances)}H", *advances)
    align()
    prob_off = len(out)
    out += probs
    stream_off = len(out)
    out += stream
    align()
    struct.pack_into("<4sHHHHhhHH", out, 0, ASSET_MAGIC, OIEF_VERSION, HEADER_BYTES, meta["master_ppem"],
                     meta["upem"], meta["ascender"], meta["descender"], meta["line_height"], len(advances))
    struct.pack_into("<12I", out, 20, len(cps), len(bmp), len(smp), cmap_off, rank_off, smp_off, rec_off, adv_off,
                     prob_off, stream_off, len(stream), len(out))
    out[72:72 + NAME_BYTES] = meta["name"]
    out[88] = max([1, *(glyphs[cp][0] for cp in cps)])
    out[89] = max([1, *(glyphs[cp][1] for cp in cps)])
    struct.pack_into("<I", out, 68, fnv1a(memoryview(out)[HEADER_BYTES:]))
    return bytes(out)


def subset_asset(base, codepoints, what="base asset"):
    """The OIEF holding exactly `codepoints` of `base` (bytes or parse_oief output): same name, master
    size, line metrics and probability table; each glyph's box, advance and coded bits copied
    verbatim, so every glyph decodes and renders bit for bit as in the base. Re-parsed and compared
    glyph by glyph before it is returned."""
    parsed = parse_oief(base, what) if isinstance(base, (bytes, bytearray)) else base
    wanted = sorted(set(codepoints))
    missing = [cp for cp in wanted if cp not in parsed["glyphs"]]
    if missing:
        raise KaiError(f"{what} has no glyph for " + " ".join(f"U+{cp:04X}" for cp in missing[:16]))
    glyphs = {cp: parsed["glyphs"][cp] for cp in wanted}
    out = build_oief(parsed["meta"], parsed["probs"], glyphs)
    check = parse_oief(out, "UI subset")
    if check["meta"] != parsed["meta"] or check["probs"] != parsed["probs"] or check["glyphs"] != glyphs:
        raise KaiError("UI subset round trip differs from the base glyphs")
    return out


# --- UI code point set, derived from the checkout -------------------------------------------------

_TRANSLATION = re.compile(r'^(_language_name|STR_[A-Z0-9_]+):\s*"(.*)"\s*$')
_C_TOKENS = re.compile(
    r"//[^\n]*|/\*.*?\*/"
    r'|(?:u8|[uUL])?R"(?P<delim>[^ ()\\\t\n"]{0,16})\((?P<raw>.*?)\)(?P=delim)"'
    r'|(?:u8|[uUL])?"(?P<text>(?:[^"\\\n]|\\.)*)"'
    r"|'(?:[^'\\\n]|\\.)*'|\w+", re.S)
_C_ESCAPE = re.compile(r"\\(x[0-9A-Fa-f]+|[0-7]{1,3}|u[0-9A-Fa-f]{4}|U[0-9A-Fa-f]{8}|\n|.)|[^\\]+", re.S)
_C_SIMPLE = {"n": b"\n", "t": b"\t", "r": b"\r", "a": b"\a", "b": b"\b", "f": b"\f", "v": b"\v", "e": b"\x1b"}
# Build outputs that gitignore keeps out of the tracked tree (used only without git metadata).
_GENERATED = re.compile(r"(^|/)(I18nKeys\.h|I18nStrings\.h|I18nStrings\.cpp)$|\.generated\.h$")


def routes(cp):
    """utf8IsCjkCodepoint (lib/Utf8/Utf8.h) or the CJK test of check_zh_tw_embedded_glyphs.py: a string
    holding such a code point is drawn with the embedded font as a whole."""
    return (0x1100 <= cp <= 0x11FF or 0x2E80 <= cp <= 0x9FFF or 0xA960 <= cp <= 0xA97F or 0xAC00 <= cp <= 0xD7FF
            or 0xF900 <= cp <= 0xFFEF or 0x20000 <= cp <= 0x2EBEF or 0x2F800 <= cp <= 0x2FA1F
            or 0x30000 <= cp <= 0x323AF)


def translation_strings(path):
    """Values of a lib/I18n translation file, decoded like scripts/check_zh_tw_ui_glyphs.py."""
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError as error:
        raise KaiError(f"missing translation file {path}: the UI subset is derived from it") from error
    values = []
    for line in text.splitlines():
        match = _TRANSLATION.match(line)
        if match:
            try:
                values.append(match.group(2).encode().decode("unicode_escape").encode("latin-1").decode("utf-8"))
            except UnicodeError as error:
                raise KaiError(f"{path}: undecodable {match.group(1)}") from error
    return values


def c_string_literals(text):
    """The text of each C/C++ string literal of `text` (comments and character literals skipped,
    escapes decoded). A literal whose bytes are not UTF-8 (binary data) is left out."""
    for match in _C_TOKENS.finditer(text):
        if match.group("raw") is not None:
            yield match.group("raw")
            continue
        body = match.group("text")
        if body is None:
            continue
        data = bytearray()
        for part in _C_ESCAPE.finditer(body):
            escape = part.group(1)
            if escape is None:
                data += part.group(0).encode()
            elif escape[0] == "x":
                data.append(int(escape[1:], 16) & 0xFF)
            elif escape[0] in "01234567":
                data.append(int(escape, 8) & 0xFF)
            elif escape[0] in "uU" and len(escape) > 1:
                data += chr(int(escape[1:], 16)).encode()
            elif escape != "\n":  # a backslash-newline continues the literal
                data += _C_SIMPLE.get(escape, escape.encode())
        try:
            yield data.decode("utf-8")
        except UnicodeDecodeError:
            continue


def ui_source_files(root):
    """Tracked C/C++ files under UI_SOURCE_DIRS (git when the root is a checkout; otherwise, as in an
    unpacked corresponding-source archive, every file except the gitignored generated ones)."""
    root = Path(root)
    if (root / ".git").exists():
        listed = subprocess.run(["git", "ls-files", "-z", "--", *UI_SOURCE_DIRS], cwd=root, capture_output=True)
        if listed.returncode:
            raise KaiError(f"git ls-files failed in {root}: {listed.stderr.decode(errors='replace').strip()}")
        names = [name for name in listed.stdout.decode().split("\0") if name]
    else:
        names = []
        for directory in UI_SOURCE_DIRS:
            for current, dirs, files in os.walk(root / directory):
                dirs[:] = sorted(d for d in dirs if not d.startswith(".") and d not in {"build", "__pycache__"})
                names += [(Path(current) / f).relative_to(root).as_posix() for f in files]
        names = [name for name in names if not _GENERATED.search(name)]
    return sorted(name for name in names if name.endswith(UI_SOURCE_SUFFIXES)
                  and not name.startswith(UI_SOURCE_EXCLUDED) and (root / name).is_file())


def ui_candidates(root=ROOT):
    """(required, candidates): every code point the UI subset may hold (candidates), and those it must
    hold, the code points of every string with a code point that routes() (required)."""
    root = Path(root)
    texts = [text for name in UI_TRANSLATIONS for text in translation_strings(root / name)]
    for name in ui_source_files(root):
        try:
            texts += c_string_literals((root / name).read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError) as error:
            raise KaiError(f"cannot read {name} for the UI subset: {error}") from error
    required, candidates = set(), set()
    for text in texts:
        cps = {ord(c) for c in text if ord(c) >= 0x20}
        candidates |= cps
        if any(routes(cp) for cp in cps):
            required |= cps
    for first, last in UI_BLOCKS:
        candidates.update(range(first, last + 1))
    return required, candidates


def ui_codepoints(root, available):
    """The UI subset's code points: the candidates the base has (`available`); fails when the base
    lacks a required one or the set reaches UI_GLYPH_LIMIT."""
    required, candidates = ui_candidates(root)
    missing = sorted(required - set(available))
    if missing:
        raise KaiError(f"{ASSET_NAME} lacks zh-TW UI code points {show_codepoints(missing)}; "
                       f"no {DISPLAY_NAME} subset can draw that UI")
    selected = sorted(candidates & set(available))
    if len(selected) >= UI_GLYPH_LIMIT:
        raise KaiError(f"UI subset would hold {len(selected)} glyphs, not fewer than {UI_GLYPH_LIMIT}")
    return selected


def show_codepoints(cps, limit=24):
    cps = sorted(cps)
    return " ".join(f"U+{cp:04X}({chr(cp)})" for cp in cps[:limit]) + (" ..." if len(cps) > limit else "")


def describe_change(old, new):
    added, removed = set(new) - set(old), set(old) - set(new)
    return f"adds {len(added)} [{show_codepoints(added)}], removes {len(removed)} [{show_codepoints(removed)}]"


REFRESH = (f"python3 scripts/orbitink_kai.py subset --base <dir>/{ASSET_NAME} --out-dir <another dir> --refresh")


def require_current_ui_pin(root=ROOT):
    """Without the base: the pinned code points still hold every required one of this checkout and
    nothing that is no longer a candidate (a translation change needs `subset --refresh`)."""
    require_ui_pin()
    required, candidates = ui_candidates(root)
    pinned = set(UI_CODEPOINTS)
    if not required <= pinned or not pinned <= candidates:
        raise KaiError(f"{UI_PIN_PATH} is stale for this checkout: the zh-TW UI now needs "
                       f"{show_codepoints(required - pinned) or 'nothing new'}, and no string uses "
                       f"{show_codepoints(pinned - candidates) or 'nothing stale'}; refresh it: {REFRESH}")


def make_ui_subset(base_path, root=ROOT):
    """(code points, bytes) of the UI subset derived from the verified full asset and this checkout."""
    _, base = verify_asset_file(base_path, root)
    parsed = parse_oief(base, ASSET_NAME)
    codepoints = ui_codepoints(root, parsed["glyphs"])
    return codepoints, subset_asset(parsed, codepoints)


def ui_pin_record(data, codepoints):
    digest = sha256(data)
    return {"_comment": "Generated by `python3 scripts/orbitink_kai.py subset --refresh`; never edit by hand. "
                        "See docs/zh-tw-embedded-font.md.",
            "family": FAMILY, "base_asset": ASSET_NAME, "base_sha256": ASSET_SHA256,
            "asset": f"{FAMILY}-{digest[:12]}.oief", "asset_sha256": digest, "asset_size": len(data),
            "glyph_count": len(codepoints), "codepoints": format_codepoints(codepoints)}


def ui_pin_text(record):
    return json.dumps(record, ensure_ascii=False, indent=2) + "\n"


def write_ui_asset(data, out_dir, root=ROOT):
    """Write a UI subset as out_dir/OrbitInkKai-<sha12>.oief; an existing file must be the same bytes."""
    path = _write_once(data, out_dir, f"{FAMILY}-{sha256(data)[:12]}.oief", root)
    if path.read_bytes() != data:
        raise KaiError(f"{path} exists with other bytes")
    return path


def verify_nightly_asset(path, root=ROOT):
    """--nightly-kai input: exactly the pinned UI subset, outside the checkout, a valid OIEF of exactly
    the pinned code points, and a pin that is current for this checkout."""
    require_ui_pin()
    path = outside(path, root)
    if path.name != UI_ASSET_NAME or not path.is_file():
        raise KaiError(f"expected the pinned UI subset file {UI_ASSET_NAME}, got {path}")
    data = path.read_bytes()
    if len(data) != UI_ASSET_SIZE or sha256(data) != UI_ASSET_SHA256:
        raise KaiError(f"{path} is not the pinned {DISPLAY_NAME} UI subset (sha256 {UI_ASSET_SHA256})")
    if sorted(parse_oief(data, UI_ASSET_NAME)["glyphs"]) != list(UI_CODEPOINTS):
        raise KaiError(f"{UI_PIN_PATH} code points differ from the glyphs of {UI_ASSET_NAME}")
    require_current_ui_pin(root)
    return path, data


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


def _require_record(record, what, offset, expected):
    stated = record.get("embedded_font") if isinstance(record, dict) else None
    if offset is None and isinstance(stated, dict):
        stated = {k: v for k, v in stated.items() if k != "firmware_offset"}
    if not isinstance(stated, dict) or stated != expected(offset):
        raise KaiError(f"{what} does not record the pinned {DISPLAY_NAME} input of this image")


def require_provenance(record, what, offset=None):
    """A release record/report or SOURCE-PROVENANCE names exactly the full-asset pin (and, given the
    offset found in the image, exactly that firmware offset)."""
    _require_record(record, what, offset, provenance)


def nightly_provenance(offset=None):
    """Reproducible description of the UI subset linked into a Nightly image (no binary data): the
    subset pin, the full asset it is cut from and that asset's public origin."""
    require_ui_pin()
    record = {"family": FAMILY, "display_name": DISPLAY_NAME, "asset": UI_ASSET_NAME,
              "asset_sha256": UI_ASSET_SHA256, "asset_size": UI_ASSET_SIZE, "glyph_count": len(UI_CODEPOINTS),
              "subset_pin": UI_PIN_PATH,
              "base": {"asset": ASSET_NAME, "asset_sha256": ASSET_SHA256, "asset_size": ASSET_SIZE,
                       "source_url": SOURCE_URL, "source_sha256": SOURCE_SHA256, "source_size": SOURCE_SIZE,
                       "source_offset": SOURCE_OFFSET},
              "license": LICENSE_PATH, "license_sha256": LICENSE_SHA256,
              "reproduce": UI_REPRODUCE, "documentation": "docs/zh-tw-embedded-font.md"}
    if offset is not None:
        record["firmware_offset"] = offset
    return record


def require_nightly_provenance(record, what, offset=None):
    """As require_provenance, for the UI subset pin of a Nightly image."""
    _require_record(record, what, offset, nightly_provenance)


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
    """Post-build gate of a guarded release image. Opt-in: the UI subset exactly once, no full asset,
    in the board's Nightly identity (returns the provenance record). Otherwise: an ordinary image
    without either."""
    if not requested:
        require_plain(image, f"{board} release image")
        return None
    offset = require_nightly_embedded(image, f"{board} release image")
    import make_ota_manifest  # local: keeps this module importable by itself for `fetch`

    try:
        channel = make_ota_manifest.read_identity(image)["channel"]
    except make_ota_manifest.ManifestError as error:
        raise KaiError(f"{board} release image has no readable OTA identity: {error}") from error
    if channel != NIGHTLY_CHANNELS[board]:
        raise KaiError(f"{board} image identity {channel!r} is not {NIGHTLY_CHANNELS[board]}; "
                       f"{DISPLAY_NAME} is enabled by default only in the paired Nightly")
    return nightly_provenance(offset)


def build_environment(environment, asset_path=None):
    """Copy of a build environment: the opt-in adds the UI subset and the marker naming its pinned
    digest; otherwise the marker is removed and the font variable is left as the caller set it (the
    build script then refuses it)."""
    environment = {k: v for k, v in environment.items() if k != RELEASE_MARKER_ENV}
    if asset_path is not None:
        require_ui_pin()
        environment[FONT_ENV] = str(asset_path)
        environment[RELEASE_MARKER_ENV] = UI_ASSET_SHA256
    return environment


def subset_report(data, codepoints):
    return {"asset": f"{FAMILY}-{sha256(data)[:12]}.oief", "asset_sha256": sha256(data), "asset_size": len(data),
            "glyph_count": len(codepoints), "base_asset": ASSET_NAME, "base_size": ASSET_SIZE,
            "saved_bytes": ASSET_SIZE - len(data), "size_ratio": round(len(data) / ASSET_SIZE, 4)}


def cmd_subset(args, root=ROOT):
    """Derive the UI subset; without --refresh it must be exactly the pinned one."""
    codepoints, data = make_ui_subset(args.base, root)
    if args.refresh:
        old = load_ui_pin(root)
        record = ui_pin_record(data, codepoints)
        (Path(root) / UI_PIN_PATH).parent.mkdir(parents=True, exist_ok=True)
        (Path(root) / UI_PIN_PATH).write_text(ui_pin_text(record), encoding="utf-8")
        change = describe_change(old["codepoints"] if old else [], codepoints)
        print(f"orbitink_kai: wrote {UI_PIN_PATH} ({change}); commit it", file=sys.stderr)
    else:
        require_ui_pin()
        if codepoints != list(UI_CODEPOINTS):
            raise KaiError(f"the UI code points of this checkout differ from {UI_PIN_PATH} "
                           f"({describe_change(UI_CODEPOINTS, codepoints)}); refresh it: {REFRESH}")
        if len(data) != UI_ASSET_SIZE or sha256(data) != UI_ASSET_SHA256:
            raise KaiError(f"the derived UI subset (sha256 {sha256(data)}) is not the pinned {UI_ASSET_SHA256}")
    path = write_ui_asset(data, args.out_dir, root)
    print(json.dumps(subset_report(data, codepoints)), file=sys.stderr)
    print(path)


def cmd_check_subset(args, root=ROOT):
    """The pinned UI subset file, current for this checkout; with --base also rebuilt byte for byte."""
    path, data = verify_nightly_asset(args.asset, root)
    if args.base is not None:
        _, rebuilt = make_ui_subset(args.base, root)
        if rebuilt != data:
            raise KaiError(f"{path} is not what {ASSET_NAME} and this checkout derive")
    print(json.dumps({**subset_report(data, UI_CODEPOINTS), "rebuilt_from_base": args.base is not None}))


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
    check.add_argument("--nightly", action="store_true",
                       help="require the UI subset exactly once and no full asset (a Nightly after 4501)")
    subset = commands.add_parser("subset", help="derive the pinned UI subset from the verified full asset")
    subset.add_argument("--base", type=Path, required=True, help=f"the verified full asset {ASSET_NAME}")
    subset.add_argument("--out-dir", type=Path, required=True)
    subset.add_argument("--refresh", action="store_true",
                        help=f"rewrite {UI_PIN_PATH} for the current translations and UI strings")
    check_subset = commands.add_parser("check-subset", help="verify a UI subset file against the pin and checkout")
    check_subset.add_argument("--asset", type=Path, required=True)
    check_subset.add_argument("--base", type=Path, help="also rebuild it from the full asset and compare")
    args = parser.parse_args(argv)
    try:
        if args.command == "check-firmware":
            image = args.firmware.read_bytes()
            if args.nightly:
                offset = require_nightly_embedded(image, str(args.firmware))
                print(f"{args.firmware}: {UI_ASSET_NAME} at offset {offset}")
            else:
                print(f"{args.firmware}: {ASSET_NAME} at offset {require_embedded(image, str(args.firmware))}")
            return 0
        if args.command == "subset":
            cmd_subset(args, ROOT)
            return 0
        if args.command == "check-subset":
            cmd_check_subset(args, ROOT)
            return 0
        source = download() if args.command == "fetch" else args.source.read_bytes()
        print(write_asset(extract(source), args.out_dir))
        return 0
    except (KaiError, OSError) as error:
        print(f"orbitink_kai: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
