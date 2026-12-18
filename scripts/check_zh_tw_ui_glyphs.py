#!/usr/bin/env python3
"""Static glyph coverage of the zh-TW UI strings against the packaged SD UI font.

    python3 scripts/check_zh_tw_ui_glyphs.py --fonts <dir with GuanKiapTsingKhai/*.cpfont> \
        [--since <git rev>] [--yaml lib/I18n/translations/chinese-traditional.yaml]

The X3 zh-TW product draws its UI with the GuanKiapTsingKhai .cpfont files on the SD card
(see scripts/sim_bookorbit_home_smoke.py). The font is not tracked in git and is read in place
only; nothing is copied or redistributed. Every code point of every zh-TW string must be in every
size's interval table of every style, else the device shows tofu. With --since, the strings added
or changed since that revision are listed separately (and must be covered, like the others).

The interval table is read the way lib/EpdFont/SdCardFont.cpp reads it: an 8-byte "CPFONT" magic,
a 32-byte header whose byte 12 is the style count, then 32-byte style TOC entries (byte 0 style
id, u32 interval count at +4, u32 data offset at +24) and, at that offset, 12-byte intervals
(u32 first, u32 last, u32 glyph offset).
"""
import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
YAML = "lib/I18n/translations/chinese-traditional.yaml"
LINE = re.compile(r'^(STR_[A-Z0-9_]+):\s*"(.*)"\s*$')


def parse_strings(text: str) -> "dict[str, str]":
    out = {}
    for line in text.splitlines():
        m = LINE.match(line)
        if m:
            out[m.group(1)] = m.group(2).encode().decode("unicode_escape").encode("latin-1").decode("utf-8")
    return out


def cpfont_styles(path: Path) -> "dict[int, list[tuple[int, int]]]":
    data = path.read_bytes()
    if data[:6] != b"CPFONT":
        raise ValueError(f"{path}: not a .cpfont")
    count = data[12]
    styles = {}
    for i in range(count):
        toc = data[32 + i * 32: 64 + i * 32]
        style = toc[0]
        intervals = struct.unpack_from("<I", toc, 4)[0]
        offset = struct.unpack_from("<I", toc, 24)[0]
        styles[style] = [struct.unpack_from("<II", data, offset + j * 12) for j in range(intervals)]
    return styles


def covered(intervals, cp: int) -> bool:
    lo, hi = 0, len(intervals) - 1
    while lo <= hi:
        mid = (lo + hi) // 2
        first, last = intervals[mid]
        if cp < first:
            hi = mid - 1
        elif cp > last:
            lo = mid + 1
        else:
            return True
    return False


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--fonts", required=True)
    ap.add_argument("--since", help="git revision: report strings added or changed since it")
    ap.add_argument("--yaml", default=YAML)
    args = ap.parse_args()
    fonts = sorted(Path(args.fonts).glob("GuanKiapTsingKhai/GuanKiapTsingKhai_*.cpfont"))
    if not fonts:
        print(f"[glyphs] FAIL: no GuanKiapTsingKhai_*.cpfont under {args.fonts}")
        return 1
    strings = parse_strings((REPO_ROOT / args.yaml).read_text(encoding="utf-8"))
    changed = set()
    if args.since:
        old = subprocess.run(["git", "-C", str(REPO_ROOT), "show", f"{args.since}:{args.yaml}"], capture_output=True,
                             text=True, check=True).stdout
        before = parse_strings(old)
        changed = {k for k, v in strings.items() if before.get(k) != v}
    failures = []
    tables = {f.name: cpfont_styles(f) for f in fonts}
    for key, value in sorted(strings.items()):
        cps = sorted({ord(c) for c in value if ord(c) >= 0x20})
        for name, styles in tables.items():
            for style, intervals in styles.items():
                missing = [cp for cp in cps if not covered(intervals, cp)]
                if missing:
                    failures.append(f"{key}{' (new)' if key in changed else ''}: {name} style {style} lacks "
                                    + " ".join(f"U+{cp:04X}({chr(cp)})" for cp in missing))
    sizes = ", ".join(f"{n}: styles {sorted(s)}" for n, s in tables.items())
    print(f"[glyphs] {len(strings)} zh-TW strings, {len(changed)} new or changed since {args.since or '-'}; fonts {sizes}")
    if args.since:
        print("[glyphs] new or changed: " + " ".join(sorted(changed)))
    if failures:
        print("[glyphs] FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    print("[glyphs] PASS: every code point of every zh-TW string is in every size and style")
    return 0


if __name__ == "__main__":
    sys.exit(main())
