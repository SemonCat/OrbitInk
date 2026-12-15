#!/usr/bin/env python3
"""Static glyph coverage of the zh-TW UI strings against the embedded OrbitInk Kai asset.

    python3 scripts/check_zh_tw_embedded_glyphs.py --asset <OrbitInkKai-*.oief> [--since <git rev>]

Embedded-font images draw any zh-TW UI string the reader family cannot through the embedded asset
(SdCardFontSystem::ensureEmbeddedUiFallbacks). GfxRenderer::resolveTextFontId routes a CJK-bearing
string to that font as a whole, so every code point of the string -- digits, Latin and punctuation
included -- must have a glyph there. The asset is read in place, never copied.

The cmap is read the way lib/EpdFont/EmbeddedFontFormat.h reads it: "OIEF" magic, a 96-byte header
whose u32 at +32 is the cmap offset; the cmap is an 8192-byte BMP bitset (bit cp & 7 of byte cp >> 3).
Code points above the BMP are listed in the SMP table (u32 count at +68... read via the header's
smp offset at +40); none of the UI strings use them, so they are reported as missing if present.
"""
import argparse
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_zh_tw_ui_glyphs import REPO_ROOT, YAML, parse_strings  # noqa: E402


def bmp_cmap(path: Path) -> bytes:
    data = path.read_bytes()
    if data[:4] != b"OIEF":
        raise ValueError(f"{path}: not an OrbitInk embedded font asset")
    offset = struct.unpack_from("<I", data, 32)[0]
    cmap = data[offset:offset + 8192]
    if len(cmap) != 8192:
        raise ValueError(f"{path}: truncated cmap")
    return cmap


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--asset", required=True)
    ap.add_argument("--since", help="git revision: list the strings added or changed since it")
    ap.add_argument("--yaml", default=YAML)
    args = ap.parse_args()
    cmap = bmp_cmap(Path(args.asset))
    strings = parse_strings((REPO_ROOT / args.yaml).read_text(encoding="utf-8"))
    changed = set()
    if args.since:
        old = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f"{args.since}:{args.yaml}"], capture_output=True,
                             text=True, check=True).stdout
        before = parse_strings(old)
        changed = {k for k, v in strings.items() if before.get(k) != v}

    def has(cp: int) -> bool:
        return cp < 0x10000 and (cmap[cp >> 3] >> (cp & 7)) & 1 == 1

    failures = []
    for key, value in sorted(strings.items()):
        cps = sorted({ord(c) for c in value if ord(c) >= 0x20})
        if not any(0x2E80 <= cp <= 0x9FFF or 0xF900 <= cp <= 0xFFEF for cp in cps):
            continue  # no CJK: never routed to the embedded font, the built-in UI font draws it
        missing = [cp for cp in cps if not has(cp)]
        if missing:
            failures.append(f"{key}{' (new)' if key in changed else ''}: lacks "
                            + " ".join(f"U+{cp:04X}({chr(cp)})" for cp in missing))
    print(f"[embedded-glyphs] {len(strings)} zh-TW strings, {len(changed)} new or changed since {args.since or '-'}")
    if args.since:
        print("[embedded-glyphs] new or changed: " + " ".join(sorted(changed)))
    if failures:
        print("[embedded-glyphs] FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    print("[embedded-glyphs] PASS: every code point of every CJK zh-TW string has an embedded glyph")
    return 0


if __name__ == "__main__":
    sys.exit(main())
