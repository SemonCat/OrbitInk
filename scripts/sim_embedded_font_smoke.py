#!/usr/bin/env python3
"""
Embedded zh-TW font ("OrbitInk Kai") on [env:simulator_x3_zh_tw] built WITH the opt-in asset:

    ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET=<asset> pio run -e simulator_x3_zh_tw
    CROSSFADE_SIM_ZH_TW_FONTS=<dir holding GuanKiapTsingKhai/> \\
        python3 scripts/sim_embedded_font_smoke.py --no-build [--keep DIR]

Scenarios (each a fresh throwaway SD card; nothing is downloaded or copied by the firmware):
  blank         no fonts at all: the zh-TW profile applies with OrbitInk Kai; the first-run guide
                and Home are drawn in Traditional Chinese with no missing glyph
  reader        blank card + a Chinese EPUB: the reader draws it at 28 pt from the embedded font
                and a page turn changes the page
  legacy        settings say GuanKiapTsingKhai @ 24 pt but its files are gone: read at 24 pt
                through the embedded font, the setting itself is kept
  partial       only GuanKiapTsingKhai_14/_28 on the card: the profile does not treat the package as
                complete (embedded); a stored GuanKiapTsingKhai @ 28 reads the REAL 28 pt file
  sd-package    the complete package on a fresh card: chosen as before (no embedded font involved)
  upgrade       the card of "blank" gains the complete package: it replaces the embedded font once
  user-choice   OrbitInk Kai picked by the user with the package present: kept
  broken-28     all seven file names, but _28.cpfont is 3 bytes: the profile applies with the
                embedded font on the first and the second boot; once a good _28 is back the package
                replaces it. The card's files are never changed.
  broken-14     the same with a broken _14 (the UI size)
  broken-stored an earlier SD profile (GuanKiapTsingKhai @ 24) whose _24 is broken: read at 24 pt
                through the embedded font, the setting kept, the other sizes still real files

With --plain, the same env built WITHOUT the asset (the standard zh-TW image), fed the settings an
embedded image saves:
  rollback      ZH_TW + OrbitInkKai on a blank card: an English UI with no missing glyph on this and
                the next boot, the home/journal/performance markers and theme kept; once the complete
                package is copied the zh-TW profile applies from it
  rollback-own  the same selection made by the user, with the complete package present: zh-TW from it
  rollback-lang another language with OrbitInkKai: the language and the applied profile are kept
  rollback-bad  ZH_TW + OrbitInkKai with a 3-byte _14: English, the card's files unchanged
The fonts directory (CROSSFADE_SIM_ZH_TW_FONTS) is only needed by partial/sd-package/upgrade/
user-choice; it is read locally and copied into each throwaway card, never redistributed.
"""

import argparse
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sim_bookorbit_fixture_epub as fixture_epub  # noqa: E402
import sim_smoke  # noqa: E402
from sim_smoke import EXPECTED_HEIGHT, EXPECTED_WIDTH, bmp_size, launch  # noqa: E402

PIOENV = "simulator_x3_zh_tw"
FAMILY = "GuanKiapTsingKhai"
SIZES = (14, 18, 20, 22, 24, 26, 28)


def settings_of(work: Path) -> dict:
    return json.loads((work / "fs_/.crosspoint/crossfade-settings.json").read_text())


def ink_ratio(bmp: Path) -> float:
    from PIL import Image
    im = Image.open(bmp).convert("L")
    px = im.load()
    w, h = im.size
    dark = sum(1 for y in range(0, h, 2) for x in range(0, w, 2) if px[x, y] < 128)
    return dark / ((w // 2) * (h // 2))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--program")
    ap.add_argument("--keep")
    ap.add_argument("--video-driver", default="dummy")
    ap.add_argument("--timeout", type=int, default=90)
    ap.add_argument("--plain", action="store_true", help="rollback scenarios on the image without the font")
    args = ap.parse_args()
    if not args.no_build:
        print("[embedded] build first (with ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET): pio run -e " + PIOENV)
        return 1
    sim_smoke.PROGRAM = Path(args.program) if args.program else sim_smoke.REPO_ROOT / ".pio/build" / PIOENV / "program"
    if not sim_smoke.PROGRAM.exists():
        print(f"[embedded] FAIL: no simulator binary at {sim_smoke.PROGRAM}")
        return 1
    fonts_root = os.environ.get("CROSSFADE_SIM_ZH_TW_FONTS")
    fonts = Path(fonts_root) / FAMILY if fonts_root else None
    if not fonts or not all((fonts / f"{FAMILY}_{s}.cpfont").is_file() for s in SIZES):
        print("[embedded] FAIL: CROSSFADE_SIM_ZH_TW_FONTS must name a dir with GuanKiapTsingKhai/*.cpfont")
        return 1
    root = Path(args.keep or tempfile.mkdtemp(prefix="crossfade-sim-embedded-"))
    root.mkdir(parents=True, exist_ok=True)
    print(f"[embedded] artifacts: {root}")
    failures = []

    def need(cond, msg):
        if not cond:
            failures.append(msg)

    def card(name, *, settings=None, sizes=(), book=False, from_card=None):
        work = root / name
        if work.exists():
            shutil.rmtree(work)
        work.mkdir()
        if from_card:
            shutil.copytree(from_card / "fs_", work / "fs_")
        else:
            (work / "fs_/.crosspoint").mkdir(parents=True)
        (work / "shots").mkdir()
        if settings is not None:
            (work / "fs_/.crosspoint/crossfade-settings.json").write_text(json.dumps(settings))
        if sizes:
            d = work / "fs_/fonts" / FAMILY
            d.mkdir(parents=True, exist_ok=True)
            for s in sizes:
                shutil.copy2(fonts / f"{FAMILY}_{s}.cpfont", d)
        if book:
            (work / "fs_/books").mkdir(parents=True, exist_ok=True)
            fixture_epub.write(work / "fs_/books/zh.epub")
            (work / "fs_/.crosspoint/state.json").write_text(json.dumps(
                {"openEpubPath": "/books/zh.epub", "lastSleepFromReader": True, "readerActivityLoadCount": 0}))
        return work

    def run(name, work, script, shots):
        env = {"CROSSPOINT_SIM_INPUT_SCRIPT": script,
               "CROSSPOINT_SIM_SCREENSHOTS": ";".join(f"{t}:./shots/{f}" for t, f in shots)}
        result = launch(work, args.video_driver, args.timeout, env, label=f"embedded:{name}")
        log = (result.stdout or "") + (result.stderr or "")
        (work / "sim.log").write_text(log)
        need(result.returncode == 0, f"{name}: simulator exited {result.returncode}")
        need("No glyph for codepoint" not in log, f"{name}: a glyph was missing (tofu)")
        need("Outside range" not in log, f"{name}: drew outside the panel")
        need("Embedded font asset rejected" not in log, f"{name}: the linked asset was rejected")
        for _, f in shots:
            size = bmp_size(work / "shots" / f) if (work / "shots" / f).exists() else None
            need(size == (EXPECTED_WIDTH, EXPECTED_HEIGHT), f"{name}: screenshot {f} missing or wrong size ({size})")
        return log

    if args.plain:
        return plain_scenarios(card, run, need, failures, fonts)

    # blank -------------------------------------------------------------------------------------
    w = card("blank")
    log = run("blank", w, "1800:DOWN;2400:DOWN;3000:ENTER;5500:QUIT",
              [(1500, "01-guide.bmp"), (5000, "02-home.bmp")])
    s = settings_of(w)
    need(s.get("language") == "ZH_TW" and s.get("sdFontFamilyName") == "OrbitInkKai" and
         s.get("zhTwCustomProfileApplied") == 1 and s.get("zhTwEmbeddedFontAuto") == 1,
         f"blank: profile not applied with the embedded font: {s}")
    need("Applied X3 zh-TW font profile (embedded OrbitInk Kai)" in log, "blank: profile log line missing")
    need("Entering activity: Home" in log or "Entering activity: BookOrbitHome" in log, "blank: never reached Home")
    blank = w

    # reader ------------------------------------------------------------------------------------
    w = card("reader", book=True)
    log = run("reader", w, "3500:DOWN;6000:QUIT", [(3000, "03-reader.bmp"), (5500, "04-page-turn.bmp")])
    need("Loading ePub: /books/zh.epub" in log, "reader: the book was not opened")
    need("Loaded embedded OrbitInkKai size=28" in log, "reader: the 28 pt embedded reader font was not loaded")
    a, b = w / "shots/03-reader.bmp", w / "shots/04-page-turn.bmp"
    if a.exists() and b.exists():
        need(a.read_bytes() != b.read_bytes(), "reader: page turn did not change the screen")
        need(ink_ratio(a) > 0.04, f"reader: page looks empty (ink {ink_ratio(a):.3f})")

    # legacy ------------------------------------------------------------------------------------
    legacy = {"language": "ZH_TW", "sdFontFamilyName": FAMILY, "fontSize": 24, "zhTwCustomProfileApplied": 1,
              "zhTwPerformanceProfileApplied": 1, "zhTwHomeProfileApplied": 1, "zhTwJournalProfileApplied": 1,
              "bookOrbitSetupGuideDismissed": 1}
    w = card("legacy", settings=legacy, book=True)
    log = run("legacy", w, "3500:DOWN;5000:QUIT", [(3000, "05-legacy-reader.bmp")])
    need("Loaded embedded OrbitInkKai size=24" in log, "legacy: not read at 24 pt through the embedded font")
    need("(clearing)" not in log, "legacy: the stored font setting was cleared")
    s = settings_of(w)
    need(s.get("sdFontFamilyName") == FAMILY and s.get("fontSize") == 24, f"legacy: setting changed: {s}")

    # partial -----------------------------------------------------------------------------------
    w = card("partial", sizes=(14, 28))
    log = run("partial-fresh", w, "2500:QUIT", [(2000, "06-partial-fresh.bmp")])
    need(settings_of(w).get("sdFontFamilyName") == "OrbitInkKai", "partial: an incomplete package was taken as complete")
    w = card("partial-stored", settings={**legacy, "fontSize": 28}, sizes=(14, 28), book=True)
    log = run("partial-stored", w, "3500:QUIT", [(3000, "07-partial-reader.bmp")])
    need(f"/fonts/{FAMILY}/{FAMILY}_28.cpfont size=28" in log, "partial: the real 28 pt file did not win")
    need("Loaded embedded OrbitInkKai size=28" not in log, "partial: the embedded 28 pt was loaded over the file")

    # sd-package ----------------------------------------------------------------------------------
    w = card("sd-package", sizes=SIZES)
    log = run("sd-package", w, "2500:QUIT", [(2000, "08-sd-package.bmp")])
    s = settings_of(w)
    need(s.get("sdFontFamilyName") == FAMILY and s.get("zhTwEmbeddedFontAuto") == 0, f"sd-package: {s}")
    need("Loaded embedded OrbitInkKai size=28" not in log, "sd-package: embedded reader font loaded")

    # upgrade -------------------------------------------------------------------------------------
    w = card("upgrade", sizes=SIZES, from_card=blank)
    log = run("upgrade", w, "2500:QUIT", [(2000, "09-upgrade.bmp")])
    s = settings_of(w)
    need(s.get("sdFontFamilyName") == FAMILY and s.get("zhTwEmbeddedFontAuto") == 0, f"upgrade: {s}")
    need("it replaces the embedded font" in log, "upgrade: the switch was not logged")

    # user-choice ---------------------------------------------------------------------------------
    w = card("user-choice", settings={**legacy, "sdFontFamilyName": "OrbitInkKai", "fontSize": 22,
                                      "zhTwEmbeddedFontAuto": 0}, sizes=SIZES, book=True)
    log = run("user-choice", w, "3500:QUIT", [(3000, "10-user-choice.bmp")])
    need(settings_of(w).get("sdFontFamilyName") == "OrbitInkKai", "user-choice: the user's font was replaced")
    need("Loaded embedded OrbitInkKai size=22" in log, "user-choice: not read at 22 pt from the embedded font")

    # broken files ---------------------------------------------------------------------------------
    import hashlib

    def font_hashes(work):
        d = work / "fs_/fonts" / FAMILY
        return {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(d.glob("*.cpfont"))}

    def break_file(work, size):
        (work / "fs_/fonts" / FAMILY / f"{FAMILY}_{size}.cpfont").write_bytes(b"bad")

    for size in (28, 14):
        name = f"broken-{size}"
        w = card(name, sizes=SIZES)
        break_file(w, size)
        before = font_hashes(w)
        for boot in (0, 1):
            log = run(f"{name}-{boot}", w, "2500:QUIT", [(2000, f"11-{name}-{boot}.bmp")])
            s = settings_of(w)
            need(s.get("language") == "ZH_TW" and s.get("sdFontFamilyName") == "OrbitInkKai" and
                 s.get("zhTwCustomProfileApplied") == 1 and s.get("zhTwEmbeddedFontAuto") == 1,
                 f"{name} boot {boot}: not on the embedded zh-TW profile: {s}")
            need("keeping safe language" not in log, f"{name} boot {boot}: fell back to the Latin UI")
            need(font_hashes(w) == before, f"{name} boot {boot}: a font file on the card changed")
        shutil.copy2(fonts / f"{FAMILY}_{size}.cpfont", w / "fs_/fonts" / FAMILY)  # the user restores it
        log = run(f"{name}-restored", w, "2500:QUIT", [(2000, f"12-{name}-restored.bmp")])
        s = settings_of(w)
        need(s.get("sdFontFamilyName") == FAMILY and s.get("zhTwEmbeddedFontAuto") == 0,
             f"{name}: the restored package did not replace the embedded font: {s}")

    w = card("broken-stored", settings={**legacy, "fontSize": 24}, sizes=SIZES, book=True)
    break_file(w, 24)
    before = font_hashes(w)
    log = run("broken-stored", w, "3500:DOWN;5000:QUIT", [(3000, "13-broken-stored.bmp")])
    need("Loaded embedded OrbitInkKai size=24" in log, "broken-stored: 24 pt not read through the embedded font")
    need("(clearing)" not in log, "broken-stored: the stored font setting was cleared")
    s = settings_of(w)
    need(s.get("sdFontFamilyName") == FAMILY and s.get("fontSize") == 24, f"broken-stored: setting changed: {s}")
    need(f"/fonts/{FAMILY}/{FAMILY}_14.cpfont size=14" in log, "broken-stored: the good 14 pt file no longer serves the UI")
    need(font_hashes(w) == before, "broken-stored: a font file on the card changed")

    if failures:
        print("\n[embedded] FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    print("\n[embedded] PASS: blank, reader, legacy, partial, sd-package, upgrade, user-choice, broken-28, "
          "broken-14, broken-stored")
    return 0


def plain_scenarios(card, run, need, failures, fonts) -> int:
    import hashlib

    saved = {"language": "ZH_TW", "sdFontFamilyName": "OrbitInkKai", "fontSize": 28, "uiTheme": 7,
             "zhTwCustomProfileApplied": 1, "zhTwEmbeddedFontAuto": 1, "zhTwPerformanceProfileApplied": 1,
             "zhTwHomeProfileApplied": 1, "zhTwJournalProfileApplied": 1, "bookOrbitSetupGuideDismissed": 1}

    def check_clean(name, log):
        need("Loaded embedded" not in log, f"{name}: this simulator has the embedded font; build it without")

    w = card("rollback", settings=saved)
    for boot in (0, 1):
        log = run(f"rollback-{boot}", w, "2500:QUIT", [(2000, f"20-rollback-{boot}.bmp")])
        check_clean("rollback", log)
        s = settings_of(w)
        need(s.get("language") == "EN" and s.get("sdFontFamilyName", "") == "" and
             s.get("zhTwCustomProfileApplied") == 0 and s.get("zhTwEmbeddedFontAuto") == 0,
             f"rollback boot {boot}: not on the readable English UI: {s}")
        need(s.get("uiTheme") == 7 and s.get("zhTwPerformanceProfileApplied") == 1 and
             s.get("zhTwHomeProfileApplied") == 1 and s.get("zhTwJournalProfileApplied") == 1,
             f"rollback boot {boot}: other settings changed: {s}")
    d = w / "fs_/fonts" / FAMILY
    d.mkdir(parents=True, exist_ok=True)
    for size in SIZES:
        shutil.copy2(fonts / f"{FAMILY}_{size}.cpfont", d)
    log = run("rollback-restored", w, "2500:QUIT", [(2000, "21-rollback-restored.bmp")])
    s = settings_of(w)
    need(s.get("language") == "ZH_TW" and s.get("sdFontFamilyName") == FAMILY and
         s.get("zhTwCustomProfileApplied") == 1, f"rollback: the restored package did not re-apply zh-TW: {s}")
    need("Applied X3 zh-TW font profile (SD package)" in log, "rollback: profile log line missing")

    w = card("rollback-own", settings={**saved, "zhTwEmbeddedFontAuto": 0, "fontSize": 22}, sizes=SIZES)
    log = run("rollback-own", w, "2500:QUIT", [(2000, "22-rollback-own.bmp")])
    s = settings_of(w)
    need(s.get("language") == "ZH_TW" and s.get("sdFontFamilyName") == FAMILY and
         s.get("zhTwCustomProfileApplied") == 1, f"rollback-own: not on the SD package: {s}")

    w = card("rollback-lang", settings={**saved, "language": "FR"}, sizes=SIZES)
    log = run("rollback-lang", w, "2500:QUIT", [(2000, "23-rollback-lang.bmp")])
    s = settings_of(w)
    need(s.get("language") == "FR" and s.get("zhTwCustomProfileApplied") == 1 and s.get("sdFontFamilyName", "") == "",
         f"rollback-lang: the chosen language or profile changed: {s}")

    w = card("rollback-bad", settings=saved, sizes=SIZES)
    (w / "fs_/fonts" / FAMILY / f"{FAMILY}_14.cpfont").write_bytes(b"bad")
    d = w / "fs_/fonts" / FAMILY
    before = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(d.glob("*.cpfont"))}
    log = run("rollback-bad", w, "2500:QUIT", [(2000, "24-rollback-bad.bmp")])
    s = settings_of(w)
    need(s.get("language") == "EN" and s.get("zhTwCustomProfileApplied") == 0,
         f"rollback-bad: a package whose UI size does not load was applied: {s}")
    need({f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(d.glob("*.cpfont"))} == before,
         "rollback-bad: a font file on the card changed")

    if failures:
        print("\n[embedded] FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    print("\n[embedded] PASS (plain image): rollback, rollback-own, rollback-lang, rollback-bad")
    return 0


if __name__ == "__main__":
    sys.exit(main())
