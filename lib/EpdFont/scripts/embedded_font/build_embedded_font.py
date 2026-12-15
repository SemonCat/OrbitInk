#!/usr/bin/env python3
"""Build the embedded zh-TW font asset ("OrbitInk Kai") for opt-in local images.

    python3 lib/EpdFont/scripts/embedded_font/build_embedded_font.py \\
        --ttf <GuanKiapTsingKhai.ttf> --expect-sha256 <hex> \\
        --corpus <dir with GuanKiapTsingKhai_*.cpfont> --out-dir <private dir>

Needs freetype-py (and a host C++17 compiler for the packer). Reproducible: the same inputs and
parameters give a byte-identical asset.

* Character set: every code point of the given .cpfont files (the zh-TW package's corpus) plus
  every code point of the zh-TW UI strings (lib/I18n/translations/chinese-traditional.yaml) the
  source font has. Nothing is written into the repository: the set is read from the inputs.
* Raster: one master at --master-ppem pixels per em, unhinted FreeType coverage thresholded at
  one half, cropped to each glyph's ink box. Advances in font units; line metrics from OS/2 typo
  values. EmbeddedFontScaler.h scales it per glyph on the device.
* Packing: pack_embedded_font.cpp (compiled here) codes every glyph with the firmware's own codec
  and decodes the result again before writing.

Outputs in --out-dir (keep it outside the source tree):
  OrbitInkKai-<sha256[:12]>.oief   the asset; its name changes with its content, so a build that
                                   points at a new asset always recompiles (no stale object)
  manifest.json                    inputs, parameters, counts, sha256
  OrbitInkKai-OFL.txt              licence and attribution to ship with any image built from it

Then build with ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET=<asset path> (scripts/embedded_font_build.py).
The typeface is renamed: the source font reserves "原俠" and "GuanKiap" (SIL OFL 1.1).
"""
import argparse
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[4]
FAMILY = "OrbitInkKai"
UI_YAML = REPO_ROOT / "lib/I18n/translations/chinese-traditional.yaml"
OFL = REPO_ROOT / "licenses/OrbitInkKai-OFL.txt"
LINE = re.compile(r'^(STR_[A-Z0-9_]+):\s*"(.*)"\s*$')


def corpus_codepoints(corpus: Path) -> "set[int]":
    files = sorted(corpus.glob("*.cpfont")) if corpus.is_dir() else [corpus]
    if not files:
        sys.exit(f"no .cpfont files under {corpus}")
    cps = set()
    for f in files:
        b = f.read_bytes()
        if b[:6] != b"CPFONT":
            sys.exit(f"{f}: not a .cpfont")
        for i in range(b[12]):
            toc = b[32 + 32 * i: 64 + 32 * i]
            count, offset = struct.unpack_from("<I", toc, 4)[0], struct.unpack_from("<I", toc, 24)[0]
            for j in range(count):
                first, last, _ = struct.unpack_from("<III", b, offset + 12 * j)
                cps.update(range(first, last + 1))
    return cps


def ui_codepoints() -> "set[int]":
    cps = set()
    for line in UI_YAML.read_text(encoding="utf-8").splitlines():
        m = LINE.match(line)
        if m:
            text = m.group(2).encode().decode("unicode_escape").encode("latin-1").decode("utf-8")
            cps.update(ord(c) for c in text if ord(c) >= 0x20)
    return cps


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ttf", required=True, type=Path)
    ap.add_argument("--expect-sha256", required=True)
    ap.add_argument("--corpus", required=True, type=Path)
    ap.add_argument("--out-dir", required=True, type=Path)
    ap.add_argument("--master-ppem", type=int, default=44)
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    import freetype  # noqa: E402  (freetype-py)

    data = args.ttf.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    if sha != args.expect_sha256.lower():
        sys.exit(f"source font sha256 {sha} != expected {args.expect_sha256}")
    if REPO_ROOT in args.out_dir.resolve().parents or args.out_dir.resolve() == REPO_ROOT:
        sys.exit("--out-dir must be outside the source tree (generated font binaries are never committed)")
    args.out_dir.mkdir(parents=True, exist_ok=True)

    face = freetype.Face(str(args.ttf))
    from fontTools.ttLib import TTFont
    tt = TTFont(str(args.ttf), lazy=True)
    upem = tt["head"].unitsPerEm
    os2 = tt["OS/2"]
    asc, desc, gap = os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap
    copyright_line = tt["name"].getDebugName(0)
    version = tt["name"].getDebugName(5)

    corpus = corpus_codepoints(args.corpus)
    ui = ui_codepoints()
    wanted = sorted(corpus | ui)
    missing = [cp for cp in wanted if face.get_char_index(cp) == 0]
    missing_corpus = [cp for cp in missing if cp in corpus]
    if missing_corpus:
        sys.exit(f"{len(missing_corpus)} corpus code points are not in the source font, e.g. "
                 + " ".join(f"U+{cp:04X}" for cp in missing_corpus[:8]))
    cps = [cp for cp in wanted if face.get_char_index(cp) != 0]

    ppem = args.master_ppem
    face.set_char_size(ppem * 64, ppem * 64, 72, 72)
    raw = bytearray(b"OIER")
    raw += struct.pack("<HHhhHI", ppem, upem, asc, desc, asc - desc + gap, len(cps))
    raw += FAMILY.encode().ljust(16, b"\0")[:15] + b"\0"
    import numpy as np
    for cp in cps:
        face.load_char(cp, freetype.FT_LOAD_NO_SCALE)
        advance = face.glyph.advance.x
        face.load_char(cp, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_NO_HINTING)
        bm = face.glyph.bitmap
        w = h = left = top = 0
        bits = b""
        if bm.rows and bm.width:
            a = np.array(bm.buffer, dtype=np.uint8).reshape(bm.rows, abs(bm.pitch))[:, :bm.width]
            if bm.pitch < 0:
                a = a[::-1]
            g = a >= 128
            ys, xs = np.nonzero(g)
            if len(ys):
                y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
                g = g[y0:y1, x0:x1]
                h, w = g.shape
                left = face.glyph.bitmap_left + int(x0)
                top = face.glyph.bitmap_top - int(y0)
                bits = np.packbits(g.astype(np.uint8), axis=1, bitorder="big").tobytes()
        if not (-128 <= left <= 127 and -128 <= top <= 127 and w <= 160 and h <= 160 and 0 <= advance <= 65535):
            sys.exit(f"U+{cp:04X}: master glyph out of range (w {w} h {h} left {left} top {top} adv {advance})")
        raw += struct.pack("<IHBBbb", cp, advance, w, h, left, top) + bits

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        packer = tmp / "pack_embedded_font"
        src = Path(__file__).with_name("pack_embedded_font.cpp")
        subprocess.run([args.cxx, "-std=c++17", "-O2", "-I", str(REPO_ROOT / "lib/EpdFont"), str(src), "-o",
                        str(packer)], check=True)
        (tmp / "raw.bin").write_bytes(raw)
        out = tmp / "asset.oief"
        packed = subprocess.run([str(packer), str(tmp / "raw.bin"), str(out)], capture_output=True, text=True)
        if packed.returncode != 0:
            sys.exit(f"packer failed: {packed.stderr.strip()}")
        stats = json.loads(packed.stdout)
        asset = out.read_bytes()
    digest = hashlib.sha256(asset).hexdigest()
    for old in args.out_dir.glob(f"{FAMILY}-*.oief"):
        if old.name != f"{FAMILY}-{digest[:12]}.oief":
            old.unlink()
    asset_path = args.out_dir / f"{FAMILY}-{digest[:12]}.oief"
    asset_path.write_bytes(asset)
    shutil.copyfile(OFL, args.out_dir / OFL.name)
    manifest = {
        "family": FAMILY,
        "display_name": "OrbitInk Kai",
        "asset": asset_path.name,
        "asset_sha256": digest,
        "source": {"file": args.ttf.name, "sha256": sha, "version": version, "copyright": copyright_line,
                   "license": "SIL Open Font License 1.1", "reserved_font_names": ["原俠", "GuanKiap"]},
        "master_ppem": ppem,
        "codepoints": {"total": len(cps), "corpus": len(corpus), "ui_only": len(set(cps) - corpus),
                       "ui_missing_in_source": len([cp for cp in missing if cp not in corpus])},
        "packer": stats,
    }
    (args.out_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(manifest, ensure_ascii=False, indent=2))
    print(f"\nORBITINK_EMBEDDED_ZH_TW_FONT_ASSET={asset_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
