#!/usr/bin/env python3
"""
BookOrbit library browsing screens on [env:simulator_x3_zh_tw], against the FIXTURE bridge.

    python3 scripts/sim_bookorbit_library_smoke.py                 # build, run, verify
    python3 scripts/sim_bookorbit_library_smoke.py --no-build
    python3 scripts/sim_bookorbit_library_smoke.py --no-build --program /path/to/program \\
        --flows before --keep /tmp/shots                            # baseline capture only

Drives the production library through scripted X3 button presses (no touch) and captures the
cover/title/Reading books, tools, sort/filter, search, detail, empty, error and offline screens. Every byte comes
from a synthetic fixture (invented Traditional Chinese / mixed-script titles, no real library or
account) served by scripts/sim_bookorbit_fixture_bridge.py, which never opens a socket.

`--flows after` (the default) also asserts navigation/request behaviour from the fixture request
log: which catalog routes and query parameters each step sent, that sort/filter survive detail and
Back, and that no request goes anywhere but the fixture's BookOrbit routes. It also covers the
key map (long Confirm tools, rail/tab Back, short Back up/Home) and the idle redraw regression:

    python3 scripts/sim_bookorbit_library_smoke.py --no-build \\
        --only idle-redraw,idle-redraw-320ms,burst-320ms,long-confirm,rail-tabs-back,search-cancel,home-search-cancel
"""

import argparse
import io
import json
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import parse_qs

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sim_bookorbit_fixture_epub as fixture_epub  # noqa: E402
import sim_bookorbit_home_smoke as home  # noqa: E402
import sim_smoke  # noqa: E402
from sim_smoke import EXPECTED_HEIGHT, EXPECTED_WIDTH, REPO_ROOT, bmp_size, launch  # noqa: E402

PIOENV = home.PIOENV
STEP = 1100
# Library key map: on the books, front LEFT/RIGHT select and side UP/DOWN page; a short Back goes up
# (or Home at the top level); a long Confirm (ENTER held, then released) opens tools without
# activating the focused book. LEFT from the first book focuses the tools rail (Confirm there also
# opens tools), LEFT again the last fixed tab; Back from the rail or a tab returns to the books, and
# Confirm on a tab applies it and returns straight to the books.
LONG_CONFIRM_MS = home.LONG_CONFIRM_MS

# Idle redraw regression (six real-cover books, cold, Home -> library -> idle -> short Back -> Home).
# Counted: simulator log lines carrying DISPLAY_BUFFER_MARKER between "Entering activity:
# BookOrbitCatalogBrowser" and the next "Entering activity: Home" (the short Back).
# Before this change the fast fixture measured 9; the target is <= 4. The allowance covers only
# scheduling: +1 when fast (thumbnail completions can straddle one redraw coalescing tick), +2 at
# 320 ms per response (responses then arrive slower than that tick, so covers can land in up to
# three batches). Both bounds stay well under 9, so the old behaviour still fails.
DISPLAY_BUFFER_MARKER = "displayBuffer"
IDLE_FRAME_BASELINE = 9
IDLE_FRAME_TARGET = 4
IDLE_FRAME_BOUND = {"idle-redraw": IDLE_FRAME_TARGET + 1, "idle-redraw-320ms": IDLE_FRAME_TARGET + 2}
# The real server's root, titles included (English): the device must localize known sections.
ROOT = [
    {"id": "continue-reading", "section": "continue-reading", "title": "Continue reading"},
    {"id": "recent", "section": "recent", "title": "Recently added"},
    {"id": "libraries", "section": "libraries", "title": "Libraries"},
    {"id": "collections", "section": "collections", "title": "Collections"},
    {"id": "smart-scopes", "section": "smart-scopes", "title": "SmartScopes"},
    {"id": "authors", "section": "authors", "title": "Authors"},
    {"id": "series", "section": "series", "title": "Series"},
    {"id": "all-books", "section": "all-books", "title": "All Books"},
]

# Invented catalog: long/mixed CJK titles, multi-author, series, every read-status bucket.
AUTHORS = ["林曉雲", "陳雨橋", "Haruki Tanabe", "王小波羅", "Elena Ferrante-Wu", "周夢蝶影", "李安靜", "Mara Lindqvist"]
SERIES = {7: "星光圖書館三部曲", 8: "The Northern Lights Archive", 9: "臺北霧雨偵探事件簿"}
STATUSES = [None, "reading", "read", "on_hold", "want_to_read", None, "abandoned", "reading", None, "skimmed"]
TITLES = [
    "長夜將盡的星光圖書館：關於遠方城市與一位守夜人的漫長故事",
    "霧雨中的臺北：一本關於巷弄、咖啡與遺失信件的城市散步誌（增訂新版）",
    "The Quiet Archive of Small Things 微小事物的安靜檔案",
    "山海之間",
    "給未來的你：二十封寫在旅途中的長信與一張沒寄出的明信片",
    "Kafka on the Night Train 夜車上的卡夫卡",
    "雨夜書店",
    "海風、燈塔與那年夏天我們沒有說出口的話",
    "紙上的潮汐",
    "A Field Guide to Lost Libraries 失落圖書館野外指南",
    "第七號月台的貓",
    "冬日練習曲：鋼琴、舊公寓與一個人的十二個月",
    "島嶼書信集",
    "Northern Lights, Southern Rain 北方極光與南方的雨",
    "記憶的博物館",
    "風起之前",
]


def write_fixture(root: Path) -> Path:
    fx = root / "fixture"
    fx.mkdir()
    fixture_epub.write(fx / "book.epub")
    books = []
    for i in range(46):
        book_id = 201 + i
        title = TITLES[i] if i < len(TITLES) else f"{TITLES[i % len(TITLES)]}（第{i // len(TITLES) + 1}部）"
        series_id = 7 + (i % 3) if i % 2 == 0 else None
        status = STATUSES[i % len(STATUSES)]
        progress = None
        if status in ("reading", "on_hold"):
            progress = float((i * 17) % 97 + 2)
        elif status in ("read", "skimmed"):
            progress = 100.0
        authors = [AUTHORS[i % len(AUTHORS)]] + ([AUTHORS[(i + 3) % len(AUTHORS)]] if i % 5 == 0 else [])
        books.append({
            "id": book_id, "title": title, "authors": authors,
            "seriesId": series_id, "seriesName": SERIES.get(series_id), "seriesIndex": (i // 2) + 1 if series_id else None,
            "progressPercentage": progress, "readStatus": status,
            "lastReadAt": f"2026-10-{(i % 28) + 1:02d}T08:00:00.000Z" if progress else None,
            "addedAt": f"2026-{(i % 9) + 1:02d}-{(i % 27) + 1:02d}T00:00:00.000Z",
            "libraryId": 1 if i % 4 else 2, "collectionIds": [3] if i % 6 == 0 else [],
            # Realistic server descriptions run to kilobytes and precede `files` in the detail body.
            "description": ("夜色漸深，圖書館的燈一盞一盞亮起。守夜人推著書車經過長長的走廊。" * 40),
            "files": [{"id": 3000 + book_id, "format": "epub", "file": "book.epub"}],
        })
    catalog = {"root": ROOT, "books": books,
               "libraries": [{"id": 1, "name": "家中書房"}, {"id": 2, "name": "Work Shelf"}],
               "collections": [{"id": 3, "name": "今年想讀"}, {"id": 4, "name": "空的收藏"}]}
    (fx / "catalog.json").write_text(json.dumps(catalog, ensure_ascii=False))
    return fx


class Flow:
    """Button presses with a screenshot taken just before each next press."""

    def __init__(self, start: int = 1500):
        self.t = start
        self.items: "list[str]" = []
        self.shots: "list[tuple[int, str, str]]" = []

    def press(self, key: str, wait: int = STEP) -> "Flow":
        self.items.append(f"{self.t}:{key}")
        self.t += wait
        return self

    def hold(self, key: str, ms: int, wait: int = STEP) -> "Flow":
        self.items.append(f"{self.t}:{key}:{ms}")
        self.t += ms + wait
        return self

    def wait(self, ms: int) -> "Flow":
        self.t += ms
        return self

    def shot(self, name: str, desc: str) -> "Flow":
        self.shots.append((self.t - 150, name, desc))
        return self

    def script(self) -> str:
        return ";".join(self.items + [f"{self.t + 1500}:QUIT"])


def make_sd(work: Path, journal: bool = True) -> None:
    """home.make_sd, but by default lets the zh-TW profile's own one-time migration select the
    Journal theme -- the X3 zh-TW product default -- instead of pinning the older BookOrbit theme."""
    home.make_sd(work)
    settings = work / "fs_" / ".crosspoint" / "crossfade-settings.json"
    data = json.loads(settings.read_text())
    if journal:
        data.pop("zhTwJournalProfileApplied", None)
    settings.write_text(json.dumps(data))


def run_flow(args, name, fx, state, flog, flow, failures, faults=None, make=None):
    work = Path(args.keep) / name
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    (make or make_sd)(work)
    if state.exists():
        state.unlink()
    if faults:
        home.set_faults(state, faults)
    env = home.fixture_env(fx, state, flog)
    env["CROSSPOINT_SIM_INPUT_SCRIPT"] = flow.script()
    env["CROSSPOINT_SIM_SCREENSHOTS"] = ";".join(f"{ms}:./shots/{f}" for ms, f, _ in flow.shots)
    before = len(home.requests(flog))
    result = launch(work, args.video_driver, args.timeout, env, label=f"library:{name}")
    log = (result.stdout or "") + (result.stderr or "")
    (work / "sim.log").write_text(log)
    if result.returncode != 0:
        failures.append(f"{name}: simulator exited {result.returncode}")
    if "No glyph for codepoint" in log:
        failures.append(f"{name}: a UI string rendered without glyphs (tofu)")
    shots = []
    for _, f, desc in flow.shots:
        path = work / "shots" / f
        size = bmp_size(path) if path.exists() else None
        if size != (EXPECTED_WIDTH, EXPECTED_HEIGHT):
            failures.append(f"{name}: screenshot {f} missing or wrong size ({size})")
        shots.append((path, desc))
    return log, home.requests(flog)[before:], shots


def catalog_requests(reqs):
    out = []
    for r in reqs:
        route = r["path"].rsplit("/koreader", 1)[-1]
        if route.startswith("/plugin/catalog"):
            out.append((r["method"], route, {k: v[0] for k, v in parse_qs(r.get("query", "")).items()}, r["status"]))
    return out


def before_flows():
    """Baseline UI (main @ 9f78899): root rows are 已下載, the 8 server rows in server order, 搜尋."""
    flows = {}
    f = Flow().press("ENTER").wait(1500).shot("before-01-root.bmp", "root: server English titles, 已下載 first")
    for _ in range(8):
        f.press("DOWN", 450)
    f.press("ENTER").wait(1000).shot("before-02-all-books.bmp", "All Books page 1 (title sort)")
    for _ in range(8):
        f.press("DOWN", 450)
    f.wait(600).shot("before-03-all-books-screen2.bmp", "second screen of the same 20-item server page")
    for _ in range(12):
        f.press("DOWN", 450)
    f.wait(600).shot("before-04-next-page-row.bmp", "end of server page: 下一頁 is a row inside the list")
    f.press("ENTER").wait(1200).shot("before-05-page2.bmp", "page 2 via the list row")
    flows["browse"] = f

    f = Flow().press("ENTER").wait(1500)
    for _ in range(7):
        f.press("DOWN", 450)
    f.press("ENTER").wait(1500).shot("before-06-series-facets.bmp", "Series facets")
    f.press("ENTER").wait(1500).shot("before-07-series-books.bmp", "Series drill-in against the server contract")
    flows["series"] = f

    f = Flow().press("ENTER").wait(1500)
    for _ in range(8):
        f.press("DOWN", 450)
    f.press("ENTER").wait(1200).press("ENTER").wait(1500).shot("before-08-detail.bmp", "book detail (realistic body)")
    f.press("BACK").wait(1000).press("BACK").wait(1200).press("UP", 450).press("ENTER").wait(1500).shot(
        "before-09-search.bmp", "search keyboard (root 搜尋 row)")
    flows["detail"] = f

    f = Flow().press("ENTER").wait(1500)
    for _ in range(6):
        f.press("DOWN", 450)
    f.press("ENTER").wait(1500).shot("before-10-authors.bmp", "Authors facets (server pages 60)")
    f.press("BACK").wait(1200)
    for _ in range(2):
        f.press("UP", 450)
    f.press("ENTER").wait(1200).press("DOWN", 450).press("ENTER").wait(1500).shot(
        "before-11-empty.bmp", "an empty collection")
    flows["empty"] = f

    flows["offline"] = Flow().press("ENTER").wait(2500).shot("before-12-offline.bmp", "offline root (transport failure)")
    flows["loading"] = (Flow().press("ENTER").wait(900).shot("before-13-loading.bmp", "loading (1.5 s server latency)")
                        .wait(2500))
    return flows


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--program", help="simulator binary (default: this checkout's build)")
    ap.add_argument("--flows", choices=["before", "after"], default="after")
    ap.add_argument("--video-driver", default="dummy")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--only", help="comma-separated after-flow names, e.g. search,download")
    ap.add_argument("--keep", help="artifact directory (default: a new temp dir, kept)")
    args = ap.parse_args()
    home.zh_tw_fonts()
    if args.program:
        sim_smoke.PROGRAM = Path(args.program)
    elif not args.no_build:
        pio = sim_smoke.find_pio()
        cmd = [pio, "run", "-e", PIOENV] if pio else [sys.executable, "-m", "platformio", "run", "-e", PIOENV]
        if subprocess.run(cmd, cwd=REPO_ROOT).returncode != 0:
            print(f"[library] FAIL: build of {PIOENV} failed")
            return 1
    if not Path(sim_smoke.PROGRAM).exists():
        print(f"[library] FAIL: no simulator binary at {sim_smoke.PROGRAM}")
        return 1
    args.keep = args.keep or tempfile.mkdtemp(prefix="crossfade-sim-library-")
    root = Path(args.keep)
    root.mkdir(parents=True, exist_ok=True)
    print(f"[library] artifacts: {root}")
    fx_root = root / "_fixture"
    if fx_root.exists():
        shutil.rmtree(fx_root)
    fx_root.mkdir()
    fx = write_fixture(fx_root)
    state, flog = fx_root / "state.json", fx_root / "requests.jsonl"
    failures: "list[str]" = []
    all_shots = []

    if args.flows == "before":
        faults = {"offline": {"offline": True}, "loading": {"delay_ms": 1500}}
        for name, flow in before_flows().items():
            _, reqs, shots = run_flow(args, name, fx, state, flog, flow, failures, faults.get(name))
            all_shots += shots
            for method, route, q, status in catalog_requests(reqs):
                print(f"  [{name}] {method} {route} {q} -> {status}")
    else:
        all_shots += after_suite(args, fx, state, flog, failures)

    for path, desc in all_shots:
        print(f"  {'ok' if path.exists() else 'MISSING':8} {path}  {desc}")
    if failures:
        print("\n[library] FAIL:")
        for f in failures:
            print(f"  - {f}")
        return 1
    print("\n[library] PASS")
    return 0


def after_suite(args, fx, state, flog, failures):
    from PIL import Image, ImageDraw
    import hashlib
    import zipfile
    from sim_bookorbit_library_geometry import assert_composition
    shots = []
    geometry = []
    active = True

    def need(cond, msg):
        if active:
            home.need(failures, cond, msg)

    def steps(f, key, n):
        for _ in range(n):
            f.press(key, 350)
        return f

    def enter():
        return Flow().press('ENTER').wait(1400)

    def tool(f, index):
        # Long Confirm on the books opens tools (same order as before) without activating a book.
        return steps(f.hold('ENTER', LONG_CONFIRM_MS), 'DOWN', index).press('ENTER').wait(500)

    def tab(f, index):
        # First book -> tools rail -> last tab -> chosen tab; Confirm applies it and returns
        # directly to the books (no RIGHT presses back).
        return steps(f, 'LEFT', 5-index).press('ENTER').wait(650)

    def left_library(log):
        """Log after the (single) library entry; Home appearing here means the library was left."""
        return log.split('Entering activity: BookOrbitCatalogBrowser', 1)[-1]

    def errors(log):
        return [ln.strip() for ln in log.splitlines() if '[ERR]' in ln]

    def sort_author(f):
        return tool(f, 2).press('DOWN').press('ENTER').wait(650)

    def finish_book(f):
        f.press('ENTER').wait(600).press('DOWN').press('ENTER')
        steps(f, 'UP', 5)
        return steps(f, 'DOWN', 4).press('ENTER').wait(600).press('BACK').wait(650)

    def gets(routes):
        return [(q, status) for method, path, q, status in routes if method == 'GET' and path == '/plugin/catalog/books']

    def details(routes):
        return [r for r in routes if r[0] == 'GET' and r[1].startswith('/plugin/catalog/books/') and r[1].count('/') == 4]

    def run(name, f, faults=None, fixture=None, make=None):
        nonlocal active
        active = not args.only or name in args.only.split(',')
        if not active:
            return '', []
        log, reqs, images = run_flow(args, name, fixture or fx, state, flog, f, failures, faults, make)
        shots.extend(images)
        routes = catalog_requests(reqs)
        for method, path, q, status in routes:
            print(f'  [{name}] {method} {path} {q} -> {status}')
        need(all(r['path'].startswith('/api/v1/koreader/') for r in reqs), name + ': escaped fixture origin')
        need('Outside range' not in log, name + ': renderer wrote beyond panel')
        for path, _ in images:
            if path.exists():
                Image.open(path).save(path.with_suffix('.png'))
        return log, routes

    def check(name, filename, mode, count=6, selected=0, downloaded=False):
        if active:
            path = Path(args.keep)/name/'shots'/filename
            try:
                geometry.append(assert_composition(path, mode, count, selected, downloaded=downloaded))
            except (AssertionError, OSError) as e:
                failures.append(f'{name}: {e}')

    # Fixtures are synthetic, but travel through the real authenticated endpoint, decoder,
    # atomic cache and renderer. Cover imagery is deliberately independent of product code.
    visual = fx.parent/'visual'
    visual.mkdir(exist_ok=True)
    shutil.copy2(fx/'book.epub', visual/'book.epub')
    names = ['小王子', '深度工作力', '原子習慣', '人類大歷史：從野獸到扮演上帝', '解憂雜貨店', '被討厭的勇氣']
    authors = ['聖修伯里', '卡爾紐波特', '詹姆斯克利爾', '哈拉瑞', '東野圭吾', '岸見一郎、古賀史健']
    visual_books = []
    for i in range(7):
        im = Image.new('L', (240, 360), 255)
        d = ImageDraw.Draw(im)
        d.rectangle((1, 1, 238, 358), outline=0, width=4)
        d.line((16, 1, 16, 358), fill=0, width=2)
        for j in range(i % 3 + 1):
            d.ellipse((35+j*20, 180-j*35, 200-j*15, 320-j*35), outline=0, width=5)
        for j in range(3):
            d.line((35, 40+j*24, 205-j*20, 40+j*24), fill=0, width=7)
        cover = f'cover{i}.jpg' if i % 2 else f'cover{i}.png'
        im.save(visual/cover)
        visual_books.append({'id': i+1, 'title': names[i] if i < 6 else '龜的第七本書', 'authors': [authors[i] if i < 6 else '作者'],
                             'readStatus': 'reading' if i in (0, 4) else 'read' if i == 2 else 'unread',
                             'progressPercentage': 32 if i == 0 else 18 if i == 4 else None,
                             'cover': cover, 'files': [{'id': 8000+i, 'format':'epub', 'file':'book.epub'}]})
    catalog = {'root': ROOT, 'books': visual_books[:6]}
    (visual/'catalog.json').write_text(json.dumps(catalog, ensure_ascii=False))

    f = enter().shot('01-cover-library.bmp', 'A: actual firmware, six real endpoint thumbnails')
    tool(f, 0).shot('02-title-library.bmp', 'B: actual firmware, title first and compact thumbnails')
    tool(f, 0)
    tab(f, 1)
    f.press('ENTER').wait(500).press('ENTER').wait(800).press('BACK').wait(500)
    f.press('RIGHT').press('ENTER').wait(500).press('ENTER').wait(800).press('BACK').wait(500).press('LEFT')
    f.shot('03-reading.bmp', 'C: actual firmware, two downloaded Reading cards with progress and offline availability')
    f.press('LEFT').shot('04-tools-focus.bmp', 'explicit tools rail focus')
    f.press('LEFT').shot('05-tab-focus.bmp', 'explicit fixed tab focus')
    f.press('BACK').wait(300).shot('05b-tab-back.bmp', 'Back from the tab returns to the Reading books')
    f.hold('ENTER', LONG_CONFIRM_MS).wait(300).shot('06-tools.bmp', 'long Confirm: reachable tools and Exit')
    _, routes = run('visual', f, fixture=visual)
    check('visual', '01-cover-library.bmp', 'covers')
    check('visual', '02-title-library.bmp', 'titles')
    check('visual', '03-reading.bmp', 'reading', 2)
    check('visual', '05b-tab-back.bmp', 'reading', 2)
    need(len([r for r in routes if r[1].endswith('/thumbnail')]) == 6, 'visual: cover/title/filter change re-fetched cached images')
    if active:
        cache = list((Path(args.keep)/'visual/fs_/.crosspoint/bookorbit').glob('lib_*/covers/*.bmp'))
        need(len(cache) == 6 and all(p.stat().st_size <= 3000 for p in cache), 'visual: bounded decoded cover cache missing')

    # Idle redraw regression on the same six real-cover books, cold, with a dashboard-capable
    # server (same books/covers as `visual`, plus the phase 2 capabilities and dashboard payload),
    # so "no dashboard request while browsing idle" is meaningful: the dashboard is refreshed only
    # when its tool opens. Home -> library -> idle -> short Back -> Home; nothing else is pressed.
    # The 320 ms variant delays every fixture response (parent benchmark: fast vs 320 ms).
    visual_dash = fx.parent/'visual-dashboard'
    shutil.copytree(visual, visual_dash, dirs_exist_ok=True)
    (visual_dash/'catalog.json').write_text(json.dumps({
        'root': ROOT, 'books': visual_books[:6], 'capabilities': P2_CAPS,
        'dashboard': {'readingGoal': {'goalBooks': 24, 'completedBooks': 7, 'year': 2026},
                      'readingStreak': {'currentStreak': 5, 'longestStreak': 12,
                                        'lastSevenDays': [True, False, True, True, True, True, True]}}},
        ensure_ascii=False))
    for name, faults, idle in (('idle-redraw', None, 5000), ('idle-redraw-320ms', {'delay_ms': 320}, 7000)):
        f = enter().wait(idle).shot('idle.bmp', name + ': six covers settled, first book selected')
        f.press('BACK').wait(1500).shot('home.bmp', name + ': short Back from the top-level books returns Home')
        log, routes = run(name, f, faults, visual_dash)
        check(name, 'idle.bmp', 'covers', 6, 0)
        if not active:
            continue
        window = left_library(log).split('Entering activity: Home', 1)[0]
        frames = sum(1 for ln in window.splitlines() if DISPLAY_BUFFER_MARKER in ln)
        bound = IDLE_FRAME_BOUND[name]
        print(f'  [{name}] library frames entry->Back: {frames} (bound {bound}, target {IDLE_FRAME_TARGET}, '
              f'old baseline {IDLE_FRAME_BASELINE})')
        need(frames > 0, f'{name}: no "{DISPLAY_BUFFER_MARKER}" log lines in the library window; cannot measure frames')
        need(frames <= bound, f'{name}: {frames} library frames from entry to Back (bound {bound}, '
             f'target {IDLE_FRAME_TARGET}, old baseline {IDLE_FRAME_BASELINE})')
        need(not any(r[1].startswith('/plugin/catalog/dashboard') for r in routes),
             f'{name}: dashboard requested while browsing idle ({[r[1] for r in routes if "dashboard" in r[1]]})')
        thumbs = [r for r in routes if r[1].endswith('/thumbnail')]
        need(len(thumbs) == 6 and len({r[1] for r in thumbs}) == 6 and all(r[3] == 200 for r in thumbs),
             f'{name}: expected each of the six visible thumbnails fetched once ({[(r[1], r[3]) for r in thumbs]})')
        need(not details(routes), f'{name}: idle browsing requested a book detail')
        need(not any(r[1].endswith('/download') for r in routes), f'{name}: idle browsing downloaded a file')
        covers = list((Path(args.keep)/name/'fs_/.crosspoint/bookorbit').glob('lib_*/covers/*.bmp'))
        need(len(covers) == 6, f'{name}: {len(covers)} cached thumbnails, expected all 6 visible')
        need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1, f'{name}: library entered more than once')
        need('Entering activity: Home' in left_library(log), f'{name}: short Back on the books did not return Home')
        need(not errors(log), f'{name}: firmware errors {errors(log)[:3]}')

    # Burst regression: three front RIGHT presses 320 ms apart while 320 ms responses (books and
    # cover fetches) are in flight. Every press must land: the fourth book stays focused and the
    # one short Confirm opens exactly it. The old build dropped the presses and opened books/4 (the
    # first title) in all five parent trials. Interrupted cover fetches may be retried, so the
    # thumbnail requests are deliberately not counted here (idle-redraw-320ms counts them).
    # Fixture sort: `title` is plain code-point order, so the six visual titles come out as
    # 人類大歷史(4) 原子習慣(3) 小王子(1) 深度工作力(2) 被討厭的勇氣(6) 解憂雜貨店(5): index 3 is book 2.
    # Without sort=title the fixture would fall back to recently_added (ids 1..6, index 3 = book 4),
    # so the requested sort is asserted too.
    burst_order = [b['id'] for b in sorted(visual_books[:6], key=lambda b: b['title'])]
    f = (Flow().press('ENTER', 1300).press('RIGHT', 320).press('RIGHT', 320).press('RIGHT', 320)
         .shot('moved.bmp', 'selection after three presses').wait(3000).shot('final.bmp', 'last selection')
         .press('ENTER', 1500).shot('detail.bmp', 'verify detail'))
    log, routes = run('burst-320ms', f, {'delay_ms': 320}, visual_dash)
    check('burst-320ms', 'final.bmp', 'covers', 6, 3)
    need(burst_order[3] == 2, f'burst-320ms: fixture title order changed ({burst_order}); expected book 2 fourth')
    sorts = [q.get('sort') for q, s in gets(routes)]
    need(bool(sorts) and all(s == 'title' for s in sorts),
         f'burst-320ms: library did not request the title sort ({sorts}); fourth-book expectation invalid')
    opened = [r[1] for r in details(routes)]
    need(opened == ['/plugin/catalog/books/2'],
         f'burst-320ms: expected exactly one detail /plugin/catalog/books/2 (fourth book), got {opened}')
    need(not any(r[1].endswith('/download') for r in routes), 'burst-320ms: a press reached the download action')
    need(not any(r[1].startswith('/plugin/catalog/dashboard') for r in routes),
         f'burst-320ms: dashboard requested while browsing ({[r[1] for r in routes if "dashboard" in r[1]]})')
    need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1, 'burst-320ms: library entered more than once')

    # Long Confirm opens tools from the books and never activates the focused book; the first
    # tool (view) keeps the second book selected; only the later short Confirm opens one detail.
    f = enter().press('RIGHT').wait(300).shot('focused.bmp', 'second book focused')
    f.hold('ENTER', LONG_CONFIRM_MS).wait(300).shot('tools.bmp', 'long Confirm: tools, no book opened')
    f.press('ENTER').wait(650).shot('titles.bmp', 'view tool from long Confirm: titles, same book selected')
    f.press('ENTER').wait(800).shot('detail.bmp', 'short Confirm opens the focused book')
    f.press('BACK').wait(600).press('BACK').wait(1500).shot('home.bmp', 'short Back from the books returns Home')
    log, routes = run('long-confirm', f, fixture=visual)
    check('long-confirm', 'focused.bmp', 'covers', 6, 1)
    check('long-confirm', 'titles.bmp', 'titles', 6, 1)
    need(len(details(routes)) == 1 and details(routes)[0][3] == 200,
         f'long-confirm: expected exactly one detail (the short Confirm), got {[r[1] for r in details(routes)]}')
    need(not any(r[1].endswith('/download') for r in routes), 'long-confirm: a Confirm reached the download action')
    need('Entering activity: EpubReader' not in log, 'long-confirm: a book was opened in the reader')
    need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1, 'long-confirm: library entered more than once')
    need('Entering activity: Home' in left_library(log), 'long-confirm: short Back on the books did not return Home')

    # LEFT from the first book -> rail (Confirm there opens tools); Back from the rail and from a
    # tab returns to the books without leaving the library or applying the tab.
    f = enter().press('LEFT').wait(300).shot('rail.bmp', 'LEFT from the first book: tools rail')
    f.press('ENTER').wait(500).shot('rail-tools.bmp', 'Confirm on the rail opens tools')
    f.press('ENTER').wait(650).shot('titles.bmp', 'view tool from the rail: titles, back on the books')
    tool(f, 0)
    f.press('LEFT').press('BACK').wait(300).shot('rail-back.bmp', 'Back from the rail returns to the books')
    f.press('LEFT').press('LEFT').press('BACK').wait(300).shot('tab-back.bmp', 'Back from the last tab returns to the books')
    f.press('ENTER').wait(800).shot('detail.bmp', 'still in the books: Confirm opens the first book')
    f.press('BACK').wait(600).press('BACK').wait(1500).shot('home.bmp', 'short Back from the books returns Home')
    log, routes = run('rail-tabs-back', f, fixture=visual)
    check('rail-tabs-back', 'titles.bmp', 'titles', 6, 0)
    check('rail-tabs-back', 'rail-back.bmp', 'covers', 6, 0)
    check('rail-tabs-back', 'tab-back.bmp', 'covers', 6, 0)
    need(all(q.get('readStatus', '') == '' for q, s in gets(routes)),
         f'rail-tabs-back: Back on a tab applied it ({[q.get("readStatus") for q, s in gets(routes)]})')
    need(len(details(routes)) == 1, f'rail-tabs-back: expected one detail after the Backs, got {len(details(routes))}')
    need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1, 'rail-tabs-back: a Back left the library early')
    need('Entering activity: Home' in left_library(log), 'rail-tabs-back: short Back on the books did not return Home')

    # Search cancel: the keyboard cancels on Back's press, the library acts on releases. That one Back
    # must only close the keyboard: back on the same books (first cover focused), no Home, and the
    # next Confirm opens the first book (title order: 人類大歷史 = book 4) instead of re-entering the
    # library from Home (which restarted Wi-Fi before the fix).
    f = (Flow().press('ENTER', 2600).hold('ENTER', 900, 620).press('DOWN', 400).press('ENTER', 1250)
         .shot('keyboard.bmp', 'Search').press('BACK', 1350).shot('cancel.bmp', 'Back from Search')
         .press('ENTER', 1350).shot('detail.bmp', 'first detail'))
    log, routes = run('search-cancel', f, fixture=visual)
    check('search-cancel', 'cancel.bmp', 'covers', 6, 0)
    if active:
        after = left_library(log)
        need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1,
             'search-cancel: the library was entered more than once (Back from Search left it)')
        need(after.count('Entering activity: KeyboardEntry') == 1 and after.count('Exiting activity: KeyboardEntry') == 1,
             'search-cancel: the search keyboard was not entered and exited exactly once inside the library')
        need(after.find('Entering activity: KeyboardEntry') < after.find('Exiting activity: KeyboardEntry'),
             'search-cancel: keyboard exit logged before its entry')
        need('Entering activity: Home' not in after, 'search-cancel: Back from Search went Home')
        opened = [r[1] for r in details(routes)]
        need(opened == ['/plugin/catalog/books/4'],
             f'search-cancel: expected exactly one detail /plugin/catalog/books/4 (first book), got {opened}')
        need(not any(r[1].endswith('/download') for r in routes), 'search-cancel: a press reached the download action')
        sorts = [q.get('sort') for q, s in gets(routes)]
        need(bool(sorts) and all(s == 'title' for s in sorts) and all('q' not in q for q, s in gets(routes)),
             f'search-cancel: unexpected book requests ({[q for q, s in gets(routes)]}); the cancel must not search')

    # Home search cancel (fresh visual SD): Home focus hero -> 書庫 -> search, so two DOWNs reach the
    # search tile and Confirm opens the library straight into its keyboard, before the library's
    # loop has run once. The first Back cancels the keyboard (its release still belongs to the
    # library's entry guard); the second Back, on the top-level books, must return Home. Before the
    # fix both guards claimed the first Back, the second was swallowed and the library stayed open.
    f = (Flow().press('DOWN', 400).press('DOWN', 400).press('ENTER', 3100).shot('keyboard.bmp', 'Search')
         .press('BACK', 1500).shot('cancel.bmp', 'Back from Search')
         .press('BACK', 1800).shot('home.bmp', 'Home'))
    log, routes = run('home-search-cancel', f, fixture=visual)
    # 1.35 s after the cancel: past the idle gate, so the six covers have arrived on the fast fixture.
    check('home-search-cancel', 'cancel.bmp', 'covers', 6, 0)
    if active:
        need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1,
             'home-search-cancel: the library was entered more than once')
        after = left_library(log)
        enter_kb = after.find('Entering activity: KeyboardEntry')
        exit_kb = after.find('Exiting activity: KeyboardEntry')
        need(after.count('Entering activity: KeyboardEntry') == 1 and after.count('Exiting activity: KeyboardEntry') == 1,
             'home-search-cancel: the search keyboard was not entered and exited exactly once inside the library')
        need(0 <= enter_kb < exit_kb, 'home-search-cancel: keyboard exit not logged after its entry')
        home_at = after.find('Entering activity: Home', exit_kb if exit_kb >= 0 else 0)
        need(exit_kb >= 0 and home_at > exit_kb,
             'home-search-cancel: the second Back did not return Home after the keyboard closed')
        need(not details(routes), f'home-search-cancel: a book detail was opened ({[r[1] for r in details(routes)]})')
        need(not any(r[1].endswith('/download') for r in routes), 'home-search-cancel: a press reached the download action')
        need(all('q' not in q for q, s in gets(routes)),
             f'home-search-cancel: the cancel searched ({[q for q, s in gets(routes)]})')

    # 0 / 1 / 6 / 7 cardinalities; side key must reach the seventh, never manufacture empty slots.
    for cardinality in (0, 1, 6, 7):
        variant = fx.parent/f'cardinality-{cardinality}'
        shutil.copytree(visual, variant, dirs_exist_ok=True)
        (variant/'catalog.json').write_text(json.dumps({'root':ROOT, 'books':visual_books[:cardinality]}, ensure_ascii=False))
        f = enter().shot('first.bmp', f'{cardinality} books, first screen')
        if cardinality == 7:
            f.press('DOWN').wait(650).shot('second.bmp','seventh book, side-key next page')
            f.press('ENTER').wait(600).shot('detail.bmp','seventh book opens')
            f.press('BACK').press('UP').wait(600).shot('previous.bmp','side-key previous page')
        _, routes = run(f'cardinality-{cardinality}', f, fixture=variant)
        check(f'cardinality-{cardinality}', 'first.bmp', 'covers', min(cardinality,6))
        if cardinality == 7:
            check('cardinality-7', 'second.bmp', 'covers', 1)
            need(any(r[1] == '/plugin/catalog/books/7' for r in details(routes)), 'seventh book inaccessible')

    # Long CJK/Latin titles, query preservation and selected-book preservation across view/detail.
    f = sort_author(enter()).press('RIGHT').press('RIGHT').press('ENTER').wait(600)
    f.press('BACK').wait(400)
    tool(f, 0).shot('long-titles.bmp','long unspaced CJK and Latin titles, two lines')
    f.press('ENTER').wait(600).press('BACK')
    _, routes = run('long-titles', f)
    need(len(details(routes)) == 2 and details(routes)[0][1] == details(routes)[1][1], 'view switch lost selected book')
    check('long-titles','long-titles.bmp','titles',selected=2)

    # Keep the exact prior PUT-success / GET-offline regression: remaining Reading book224.
    f = tab(sort_author(enter()), 1)
    finish_book(f).shot('edited-offline.bmp','confirmed Finished removed from stale cached Reading page')
    f.press('ENTER').wait(650).shot('remaining-detail.bmp','remaining selected detail must be book224')
    _, routes = run('status-refresh-offline', f, {'books_offline_after_status':True})
    need([r[1] for r in details(routes)] == ['/plugin/catalog/books/208','/plugin/catalog/books/224'], 'offline refresh did not retain remaining book224')
    need(len([r for r in routes if r[0]=='PUT' and r[1].endswith('/read-status') and r[3]==200]) == 1, 'status requires one PUT')
    need(bool(gets(routes)) and gets(routes)[-1][1] == 0 and gets(routes)[-1][0].get('sort') == 'author' and gets(routes)[-1][0].get('readStatus') == 'reading', 'refresh lost query or did not hit transport failure')

    # Side paging within and across 20-book server pages; failed next request never commits.
    f = steps(enter(),'DOWN',4).shot('page-failed.bmp','failed server page keeps last loaded screen')
    f.press('DOWN').wait(650).shot('page-retry.bmp','same edge retries page 2').press('UP').wait(650)
    _, routes = run('page-failure', f, {'fail_page_once':2})
    need([(q.get('page'),s) for q,s in gets(routes)] == [('1',200),('2',0),('2',200),('1',200)], 'page failure committed or lost retry')

    # Numeric series, all 60 facets and drill Retry must use page1, not parent page2.
    f = steps(tool(enter(),4),'DOWN',6).press('ENTER').wait(600).shot('series.bmp','series facets')
    f.press('ENTER').wait(600).shot('series-books.bmp','numeric series drill-in')
    # Short Back on drilled books goes up, not Home: a Confirm afterwards stays in this library visit.
    f.press('BACK').wait(600).shot('series-up.bmp','short Back from series books goes up')
    f.press('ENTER').wait(600)
    log, routes = run('series', f)
    need(any(q.get('seriesId','').isdigit() and s==200 for q,s in gets(routes)), 'series id is not numeric')
    need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1 and 'Entering activity: Home' not in left_library(log),
         'series: short Back on drilled books left the library instead of going up')
    many = fx.parent/'many-authors'
    many.mkdir(exist_ok=True)
    shutil.copy2(fx/'book.epub', many/'book.epub')
    many_books = [{'id':701+i,'title':f'Fixture book {i:03d}','authors':[f'Author {i:03d} '+('關於星光圖書館的作者與漫長旅程'*2)],
                   'files':[{'id':9000+i,'format':'epub','file':'book.epub'}]} for i in range(61)]
    (many/'catalog.json').write_text(json.dumps({'root':ROOT,'books':many_books},ensure_ascii=False))
    f = steps(tool(enter(),4),'DOWN',5).press('ENTER').wait(600)
    steps(f,'DOWN',60).press('ENTER').wait(600).shot('drill-error.bmp','drill from facet page2 rejected')
    f.press('ENTER').wait(600).shot('drill-retry.bmp','Retry uses requested book page1')
    _, routes = run('drill-failure',f,{'drill_offline_once':True},many)
    need(any(r[1]=='/plugin/catalog/sections/authors' and r[2].get('page')=='2' for r in routes),'facet60 page2 unreachable')
    need([(q.get('page'),s) for q,s in gets(routes)] == [('1',200),('1',0),('1',200)], 'drill inherited parent page or did not Retry')

    f = enter().press('ENTER').wait(600).shot('detail-error.bmp','detail error with Retry')
    f.press('ENTER').wait(600).shot('detail-retry.bmp','same detail after Retry')
    _, routes = run('detail-failure',f,{'fail_detail_once':400})
    need([r[3] for r in details(routes)] == [400,200] and len({r[1] for r in details(routes)})==1,'detail Retry changed request')

    # Scoped search via physical keyboard, then explicit parent action restores filters.
    f = tool(tab(sort_author(enter()),1),1).shot('search-keyboard.bmp','physical keyboard')
    f.press('ENTER')
    steps(f,'DOWN',4)
    steps(f,'RIGHT',2).press('ENTER').wait(650).shot('search-results.bmp','scoped search')
    tool(f,5).shot('search-parent.bmp','explicit parent restores query')
    _, routes = run('scoped-search',f)
    need(any(q.get('q')=='1' and q.get('sort')=='author' and q.get('readStatus')=='reading' for q,s in gets(routes)),'scoped search lost filters')
    need(bool(gets(routes)) and 'q' not in gets(routes)[-1][0] and gets(routes)[-1][0].get('readStatus')=='reading','search parent lost scope')

    # Same scoped search, but leaving the results with a short Back: it goes up to the filtered
    # parent books (still this library visit), and only the next short Back on them goes Home.
    f = tool(tab(sort_author(enter()),1),1)
    f.press('ENTER')
    steps(f,'DOWN',4)
    steps(f,'RIGHT',2).press('ENTER').wait(650).shot('search-results.bmp','scoped search')
    f.press('BACK').wait(650).shot('search-up.bmp','short Back from results goes up to the filtered parent')
    f.press('ENTER').wait(600).press('BACK').wait(600)
    f.press('BACK').wait(1500).shot('home.bmp','short Back from the top-level books returns Home')
    log, routes = run('search-back-up',f)
    g = gets(routes)
    searched = [i for i, (q, s) in enumerate(g) if q.get('q') == '1']
    need(bool(searched) and g[searched[0]][0].get('readStatus') == 'reading', 'search-back-up: scoped search lost filters')
    after_search = g[searched[-1]+1:] if searched else []
    need(all('q' not in q and q.get('readStatus') == 'reading' and q.get('sort') == 'author'
             for q, s in after_search), 'search-back-up: going up lost the parent scope')
    need(len(details(routes)) == 1, 'search-back-up: short Back from results did not land on the parent books')
    need(log.count('Entering activity: BookOrbitCatalogBrowser') == 1, 'search-back-up: short Back from results left the library')
    need('Entering activity: Home' in left_library(log), 'search-back-up: short Back on the top-level books did not return Home')

    # Download detail is the confirmation; a second Confirm downloads. Rating is one write:
    # ten half-step rows down from No rating is 5/5.
    f = enter().press('ENTER').wait(600).shot('download-confirm.bmp','detail confirms download and size')
    f.press('ENTER').wait(1000).shot('downloaded.bmp','Open local focused after download')
    steps(f,'DOWN',3).press('ENTER')
    steps(f,'DOWN',10).press('ENTER').wait(600).press('BACK').wait(600).shot('local-book.bmp','per-book local availability')
    _, routes = run('download',f)
    need(any(r[1].endswith('/download') and r[3]==200 for r in routes),'download did not complete')
    need(len([r for r in routes if r[0]=='PUT' and r[1].endswith('/rating')])==1,'rating did not issue exactly one write')

    # Missing/error/unsupported/oversized images must retain the six-book composition and access.
    for name, faults in [('missing',None),('cover-error',{'thumbnail_status':500})]:
        variant = visual
        if name == 'missing':
            variant = fx.parent/'missing';shutil.copytree(visual,variant,dirs_exist_ok=True)
            b = json.loads((variant/'catalog.json').read_text())
            for row in b['books']:row.pop('cover',None)
            (variant/'catalog.json').write_text(json.dumps(b,ensure_ascii=False))
        f = enter().shot('covers.bmp', name+' placeholders').press('ENTER').wait(600).shot('detail.bmp','book access independent of covers')
        _, routes = run(name,f,faults,variant)
        check(name,'covers.bmp','covers')
        need(len(details(routes))==1 and details(routes)[0][3]==200,name+': failed cover blocked detail')

    # This simulator is X3: a stock-shaped BookOrbit thumbnail (400 x 600 progressive, over the
    # 96 KiB non-X3 cap) is cached; bad media stays optional, including unsupported formats,
    # dimension bombs, the 256 KiB X3 input cap and a progressive body cut short after its scan.
    def stock_shaped_cover():
        rng, im = random.Random(5), Image.new('RGB', (400, 600))
        for y in range(0, 600, 6):
            for x in range(0, 400, 6):
                im.paste((rng.randrange(256), rng.randrange(256), rng.randrange(256)), (x, y, x+6, y+6))
        out = io.BytesIO()
        im.save(out, format='JPEG', quality=82, progressive=True)
        return out.getvalue()

    stock = stock_shaped_cover()
    need(96*1024 < len(stock) <= 256*1024 and stock.endswith(b'\xff\xd9'), 'stock-shaped cover fixture out of range')
    for name in ('progressive-cover', 'invalid-cover', 'oversize-cover', 'body-limit', 'webp-cover', 'progressive-truncated'):
        variant = fx.parent/name
        shutil.copytree(visual,variant,dirs_exist_ok=True)
        payload = variant/'media.bin'
        if name == 'invalid-cover': payload.write_bytes(b'<html>server error</html>'*4)
        elif name == 'oversize-cover': payload.write_bytes(fixture_epub.png_cover(513,769))
        elif name == 'body-limit': payload.write_bytes(b'x'*(256*1024+1))
        elif name == 'webp-cover': Image.new('RGB',(120,180),'gray').save(payload,format='WEBP')
        elif name == 'progressive-truncated': payload.write_bytes(stock[:len(stock)*2//3])
        else: payload.write_bytes(stock)
        b = json.loads((variant/'catalog.json').read_text())
        for row in b['books']: row['cover']='media.bin'
        (variant/'catalog.json').write_text(json.dumps(b,ensure_ascii=False))
        _,routes=run(name,enter().wait(1200).shot('covers.bmp',name+' fallback').press('ENTER').wait(600),fixture=variant)
        check(name,'covers.bmp','covers')
        need(len(details(routes))==1 and details(routes)[0][3]==200,name+': blocked book access')
        if active:
            cache=Path(args.keep)/name/'fs_/.crosspoint/bookorbit'
            promoted = list(cache.glob('lib_*/covers/*.bmp'))
            if name == 'progressive-cover': need(len(promoted) == 6, name+': stock-shaped cover was not cached')
            else: need(not promoted, name+': invalid media promoted')
            need(not list(cache.glob('lib_*/covers/*.tmp')),name+': partial media left behind')

    f=tab(enter(),1)
    tab(f,2).shot('unread.bmp','fixed Unread tab')
    tab(f,3).shot('finished.bmp','fixed Finished tab')
    tab(f,0).shot('all.bmp','fixed All tab')
    # Confirm on a tab returns straight to the books: the next Confirm opens the first book.
    f.press('ENTER').wait(600).shot('all-detail.bmp','Confirm after a tab opens the first book')
    _,routes=run('status-tabs',f)
    need([q.get('readStatus','') for q,s in gets(routes)]==['','reading','unread','finished',''],'fixed tabs did not send the exact status filters')
    check('status-tabs','all.bmp','covers')
    need(len(details(routes))==1,'status-tabs: tab Confirm did not return focus directly to the books')

    # Downloaded has no authoritative status filter: entering it from Reading must
    # still render six grid cells, rather than inheriting the two-card page size.
    f = enter()
    for i in range(6):
        f.press('ENTER').wait(600).press('ENTER').wait(1000).press('BACK').wait(500)
        if i < 5:
            f.press('RIGHT')
    steps(f, 'LEFT', 5)
    tool(tab(f, 1), 3).shot('covers.bmp', 'six downloaded books after the Reading tab')
    tool(f, 0).shot('titles.bmp', 'six downloaded title rows after the Reading tab')
    _, routes = run('downloaded-after-reading', f, fixture=visual)
    need(len([r for r in routes if r[1].endswith('/download') and r[3] == 200]) == 6,
         'downloaded-after-reading: fixture did not download all six books')
    # 已下載: no active tab, no availability/status/progress for present files, notice may be empty.
    check('downloaded-after-reading', 'covers.bmp', 'covers', downloaded=True)
    check('downloaded-after-reading', 'titles.bmp', 'titles', downloaded=True)

    # Existing repository image assets are extracted byte-for-byte, never normalized.
    original=fx.parent/'original-media';shutil.copytree(visual,original,dirs_exist_ok=True)
    manifest=[]
    original_books=json.loads((original/'catalog.json').read_text())
    for i,(epub,member) in enumerate([('test_jpeg_images.epub','OEBPS/images/grayscale_test.jpg'),
                                     ('test_png_images.epub','OEBPS/images/grayscale_test.png')]):
        source=REPO_ROOT/'test/epubs'/epub
        with zipfile.ZipFile(source) as z: data=z.read(member)
        dest=original/Path(member).name;dest.write_bytes(data)
        original_books['books'][i]['cover']=dest.name
        manifest.append({'source':str(source),'archive_member':member,'bytes':len(data),
                         'sha256':hashlib.sha256(data).hexdigest(),'dimensions':list(Image.open(dest).size)})
    (original/'catalog.json').write_text(json.dumps(original_books,ensure_ascii=False))
    run('original-media',enter().wait(1000).shot('covers.bmp','unmodified repository JPEG and PNG image consumers'),fixture=original)
    check('original-media','covers.bmp','covers')
    if active:
        (Path(args.keep)/'original-media/manifest.json').write_text(json.dumps(manifest,indent=2))
        need(len(list((Path(args.keep)/'original-media/fs_/.crosspoint/bookorbit').glob('lib_*/covers/*.bmp')))==6,
             'original media: one of the six supported images failed to decode')

    # Offline cache reuse: preserve the actual first run's owner-scoped BMPs and catalog.
    def cached_sd(work):
        shutil.copytree(Path(args.keep)/'visual/fs_',work/'fs_');(work/'shots').mkdir()
    _, routes = run('cached-offline',enter().shot('offline.bmp','offline catalog with reused decoded covers'),{'offline':True},visual,cached_sd)
    check('cached-offline','offline.bmp','covers')
    need(not any(r[1].endswith('/thumbnail') for r in routes),'offline cover path attempted network')
    def interrupted_cache(work):
        cached_sd(work)
        directory = next((work/'fs_/.crosspoint/bookorbit').glob('lib_*/covers'))
        for book_id in ('1', '2'):
            live = directory/f'{book_id}.bmp'
            shutil.copy2(live, live.with_suffix('.bmp.bak'))
            live.with_suffix('.bmp.tmp').write_bytes(b'partial image')
        (directory/'1.bmp').unlink()  # power loss after staging old live aside
        (directory/'download.tmp').write_bytes(b'partial network response')
    run('cache-recovery',enter().shot('offline.bmp','offline cache recovered after interrupted promotion'),
        {'offline':True},visual,interrupted_cache)
    check('cache-recovery','offline.bmp','covers')
    if active:
        directory=next((Path(args.keep)/'cache-recovery/fs_/.crosspoint/bookorbit').glob('lib_*/covers'))
        need(len(list(directory.glob('*.bmp')))==6 and not list(directory.glob('*.tmp')) and
             not list(directory.glob('*.bak')),'interrupted cover cache did not recover atomically')
        original=next((Path(args.keep)/'visual/fs_/.crosspoint/bookorbit').glob('lib_*/covers'))
        need(all((directory/f'{i}.bmp').read_bytes()==(original/f'{i}.bmp').read_bytes() for i in (1,2)),
             'interrupted promotion changed a complete cover')
    def full_cache(work):
        cached_sd(work)
        directory=next((work/'fs_/.crosspoint/bookorbit').glob('lib_*/covers'))
        template=(directory/'1.bmp').read_bytes()
        for p in directory.glob('*.bmp'):p.unlink()
        for i in range(100,148):(directory/f'{i}.bmp').write_bytes(template)
    run('cache-limit',enter().wait(1200).shot('covers.bmp','bounded cache replaces only owned numeric thumbnails'),
        fixture=visual,make=full_cache)
    check('cache-limit','covers.bmp','covers')
    if active:
        directory=next((Path(args.keep)/'cache-limit/fs_/.crosspoint/bookorbit').glob('lib_*/covers'))
        need(len(list(directory.glob('*.bmp')))==48,'cover cache exceeded 48 live thumbnails')
        need(all((directory/f'{i}.bmp').exists() for i in range(1,7)),'visible covers not retained under cache pressure')
    run('offline-empty',enter().shot('offline.bmp','offline without catalog: downloaded view remains usable'),{'offline':True})
    run('error',enter().shot('error.bmp','server rejection and Retry'),{'catalog_status':400})

    phase2_flows(args, fx, run, need, steps, enter, tool, shots)

    # Exit is reachable using front/side buttons; final active activity is Home.
    log,_ = run('exit',tool(enter(),7).wait(600).shot('home.bmp','Exit returns to Home'))
    need(log.count('Entering activity: Home') >= 2,'Exit did not return Home')
    (Path(args.keep)/'geometry.json').write_text(json.dumps(geometry,indent=2))
    return shots


# ---- Library 87fa0ad phase 2 (bulk download, manifest, dashboard, v1 index migration) -------------
# All against the fixture bridge's nonproduction manifest/dashboard/section models; no socket.
P2_CAPS = ["catalogBulkManifest", "catalogDashboardSections"]


def _std_hash_path(work: Path, path: str) -> str:
    """BookOrbitLocalState::cachePathFor() for the host simulator: std::hash<std::string> of the
    path, from a two-line helper built with the same host toolchain as the simulator."""
    exe = work.parent / "_std_hash"
    if not exe.exists():
        src = work.parent / "_std_hash.cpp"
        src.write_text('#include <functional>\n#include <iostream>\n#include <string>\n'
                       'int main(int, char** v) { std::cout << std::hash<std::string>{}(v[1]); }\n')
        subprocess.run(["g++", "-O1", "-o", str(exe), str(src)], check=True)
    out = subprocess.run([str(exe), path], capture_output=True, text=True, check=True).stdout.strip()
    return "/.crosspoint/epub_" + out


def _v2_records(index2: Path):
    data = index2.read_bytes()
    owner = data[5:21]
    recs = []
    for off in range(512, len(data) - 511, 512):
        r = data[off:off + 512]
        field = lambda a, n: r[a:a + n].split(b"\0", 1)[0]
        recs.append({"bookId": field(0, 24), "fileId": field(24, 24), "hash": field(48, 33), "path": field(121, 128),
                     "title": field(249, 112), "authors": field(361, 64),
                     "size": r[493:497], "at": r[497:501]})
    return owner, recs


def _legacy_checksum(b: bytes) -> int:
    s = 0x3C
    for x in b:
        s = ((s << 1 | s >> 7) & 0xFF) ^ x
    return s


def _utf8_cut(b: bytes, cap: int) -> bytes:
    if len(b) < cap:
        return b
    b = b[:cap - 1]
    while b and (b[-1] & 0xC0) == 0x80:
        b = b[:-1]
    if b and b[-1] >= 0xC0:
        b = b[:-1]
    return b


def write_legacy_index(lib_dir: Path) -> bytes:
    """Rewrite a version 2 library directory as the version 1 layout 5c88962 shipped (index.bin:
    "BOLI", version 1, the 16-byte owner, then 368-byte records; src/util/BookOrbitLibraryStore.cpp
    legacy codec), dropping index2.bin, ids/, keys.bin and view_*.bin. Returns the index bytes."""
    owner, recs = _v2_records(lib_dir / "index2.bin")
    out = bytearray(b"BOLI" + bytes([1]) + owner)
    for r in recs:
        rec = bytearray(368)
        for off, cap, value in ((0, 24, r["bookId"]), (24, 24, r["fileId"]), (48, 33, r["hash"]), (81, 128, r["path"])):
            rec[off:off + len(value)] = value
        title, authors = _utf8_cut(r["title"], 96), _utf8_cut(r["authors"], 48)
        rec[209:209 + len(title)] = title
        rec[305:305 + len(authors)] = authors
        rec[353:357], rec[357:361] = r["size"], r["at"]
        rec[361] = 0x01
        rec[367] = _legacy_checksum(bytes(rec[:367]))
        out += rec
    for name in ("index2.bin", "keys.bin"):
        (lib_dir / name).unlink(missing_ok=True)
    for view in lib_dir.glob("view_*.bin"):
        view.unlink()
    shutil.rmtree(lib_dir / "ids", ignore_errors=True)
    (lib_dir / "index.bin").write_bytes(bytes(out))
    return bytes(out)


def phase2_flows(args, fx, run, need, steps, enter, tool, shots):
    p2 = fx.parent / "phase2"
    if p2.exists():
        shutil.rmtree(p2)
    shutil.copytree(fx, p2)
    catalog = json.loads((p2 / "catalog.json").read_text())
    catalog["capabilities"] = P2_CAPS
    catalog["dashboard"] = {"readingGoal": {"goalBooks": 24, "completedBooks": 7, "year": 2026},
                            "readingStreak": {"currentStreak": 5, "longestStreak": 12,
                                              "lastSevenDays": [True, False, True, True, True, True, True]}}
    (p2 / "catalog.json").write_text(json.dumps(catalog, ensure_ascii=False))
    series_ids = sorted({b["seriesId"] for b in catalog["books"] if b.get("seriesId")},
                        key=lambda sid: catalog_series_name(catalog, sid))
    first_series = [b for b in catalog["books"] if b.get("seriesId") == series_ids[0]]
    keep = Path(args.keep)

    def series(f, index=0):
        steps(tool(f, 4), 'DOWN', 6).press('ENTER').wait(700)  # 作者、系列與分類 -> 系列
        return steps(f, 'DOWN', index).press('ENTER').wait(900)

    def manifests(routes):
        return [(q, st) for m, path, q, st in routes if m == 'GET' and path == '/plugin/catalog/manifest']

    def downloads(routes):
        return [path for m, path, q, st in routes if path.endswith('/download') and st == 200]

    def lib_dir(name):
        dirs = list((keep / name / 'fs_/.crosspoint/bookorbit').glob('lib_*'))
        return dirs[0] if dirs else None

    def records(name):
        d = lib_dir(name)
        index2 = d / 'index2.bin' if d else None
        return (index2.stat().st_size - 512) // 512 if index2 and index2.exists() else -1

    # Cards copied from p2-bulk hold downloaded books but no dashboard cache (the dashboard is only
    # fetched by its tool), so Home has no shelf picks: focus is hero -> 書庫 -> search -> settings.
    # One DOWN reaches 書庫 whatever the hero shows; Confirm on the hero could resume a book.
    def home_library():
        return Flow().press('DOWN', 400).press('ENTER').wait(1400)

    def entered_library_only(name, log):
        activities = [ln.split('Entering activity:', 1)[1].strip()
                      for ln in log.splitlines() if 'Entering activity:' in ln]
        need(activities.count('BookOrbitCatalogBrowser') == 1,
             f'{name}: expected exactly one BookOrbitCatalogBrowser entry, got {activities}')
        need(not any('Settings' in a for a in activities),
             f'{name}: Home navigation reached a settings screen ({activities})')

    # Dashboard: never refreshed by browsing idle. Idle browsing then a short Back to Home sends no
    # dashboard request and writes no dashboard cache.
    f = enter().wait(4000).press('BACK').wait(1500).shot('home.bmp', 'phase 2: Home after idle browsing')
    log, routes = run('p2-dashboard-idle', f, fixture=p2)
    need(not any(path.startswith('/plugin/catalog/dashboard') for m, path, q, st in routes),
         'p2-dashboard-idle: dashboard requested while browsing idle')
    need(not (lib_dir('p2-dashboard-idle') and (lib_dir('p2-dashboard-idle') / 'dashboard.bin').exists()),
         'p2-dashboard-idle: dashboard cache written without opening the dashboard')
    need('Entering activity: Home' in log.split('BookOrbitCatalogBrowser', 1)[-1],
         'p2-dashboard-idle: short Back on the books did not return Home')

    # Opening the dashboard tool refreshes it (widgets + three single-section rows) and shows it,
    # then Home draws the cached shelf and summary without any request of its own.
    f = enter().wait(2600)
    tool(f, 9).wait(2600).shot('dashboard.bmp', 'phase 2: dashboard (goal, streak, continue, up next, recent, want)')
    f.press('BACK').wait(500)
    tool(f, 7).wait(1500).shot('home-shelf.bmp', 'phase 2: Home shelf from the cached dashboard')
    log, routes = run('p2-dashboard', f, fixture=p2)
    got = {path for m, path, q, st in routes if path.startswith('/plugin/catalog/dashboard') and st == 200}
    need(got == {'/plugin/catalog/dashboard', '/plugin/catalog/dashboard/sections/up-next-in-series',
                 '/plugin/catalog/dashboard/sections/recently-added', '/plugin/catalog/dashboard/sections/want-to-read'},
         f'p2-dashboard: dashboard routes {sorted(got)}')
    need(any(q.get('section') == 'up-next-in-series' for m, path, q, st in routes if path == '/plugin/catalog/dashboard'),
         'p2-dashboard: widgets request did not name its single section')
    need(lib_dir('p2-dashboard') is not None and (lib_dir('p2-dashboard') / 'dashboard.bin').exists(),
         'p2-dashboard: dashboard cache not written')
    need('Entering activity: Home' in log.split('BookOrbitCatalogBrowser', 1)[-1], 'p2-dashboard: Exit did not reach Home')

    # Bulk: a named series -> 下載此清單 -> confirmation with count/size/space -> run -> summary.
    f = series(enter())
    tool(f, 9).wait(1500).shot('bulk-confirm.bmp', 'phase 2: bulk confirmation (books, size, free space)')
    f.press('ENTER').wait(6000).shot('bulk-summary.bmp', 'phase 2: bulk summary after the run')
    # Back from the summary returns to the series books; a long Confirm there opens tools.
    f.press('BACK').wait(500).hold('ENTER', LONG_CONFIRM_MS).wait(400).shot('bulk-tools.bmp', 'phase 2: tools with the finished job')
    _, routes = run('p2-bulk', f, fixture=p2)
    m = manifests(routes)
    need(bool(m) and all(q.get('format') == 'epub' and q.get('seriesId') == str(series_ids[0]) for q, st in m),
         f'p2-bulk: manifest not scoped to the series as EPUB ({m})')
    need(len(downloads(routes)) == len(first_series), f'p2-bulk: {len(downloads(routes))} downloads, expected {len(first_series)}')
    need(records('p2-bulk') == len(first_series), f'p2-bulk: {records("p2-bulk")} index records')
    need(not any(r[1].startswith('/plugin/catalog/books/') and r[1].count('/') == 4 for r in routes),
         'p2-bulk: a per-book detail request was made (the manifest carries every file)')

    # Replacement confirmation: a planned, unfinished job is never replaced silently. A new
    # 下載此清單 (here for the same series list) asks first; Back keeps the old job with nothing
    # planned again; only Confirm on 取代 creates and plans the new job.
    f = series(enter())
    tool(f, 9).wait(1500).press('BACK').wait(500)          # planned, nothing downloaded: resumable
    tool(f, 9).wait(600).shot('bulk-replace.bmp', 'phase 2: replace the unfinished job? (confirmation)')
    f.press('BACK').wait(500).shot('bulk-replace-kept.bmp', 'phase 2: Back kept the old job')
    tool(f, 9).wait(600).press('ENTER').wait(1500).shot('bulk-replaced-confirm.bmp', 'phase 2: new job planned')
    log, routes = run('p2-replace', f, fixture=p2)
    m = manifests(routes)
    need(len(m) == 2 and all(q.get('seriesId') == str(series_ids[0]) for q, st in m) and not downloads(routes),
         f'p2-replace: plans {[q.get("seriesId") for q, st in m]} / downloads {downloads(routes)}'
         ' (want: one plan before the question, one after Confirm, none after Back)')

    # Edition change with reading state: two books of the finished series get a new server file;
    # one of them carries reading state (owner-tagged progress, another account's held event), so
    # only the other is replaced. The kept one and its files stay byte for byte.
    edition = fx.parent / "phase2-edition"
    shutil.copytree(p2, edition, dirs_exist_ok=True)
    cat = json.loads((edition / "catalog.json").read_text())
    changed = first_series[:2]
    for b in cat["books"]:
        if b["id"] in (c["id"] for c in changed):
            newer = f"book-{b['id']}-v2.epub"
            fixture_epub.write(edition / newer, title=f"{b['title']}（第二版）")
            b["files"][0]["file"] = newer
            cat.setdefault("contentVersions", {})[str(b["files"][0]["id"])] = "2026-12-01T00:00:00.000Z"
    (edition / "catalog.json").write_text(json.dumps(cat, ensure_ascii=False))
    kept_state = {}

    def edition_sd(work):
        shutil.copytree(keep / 'p2-bulk/fs_', work / 'fs_')
        (work / 'shots').mkdir()
        # The finished job of p2-bulk is discarded, so the new plan is not a replacement question.
        for job in (work / 'fs_/.crosspoint/bookorbit').glob('lib_*/bulk*'):
            shutil.rmtree(job) if job.is_dir() else job.unlink()
        _, recs = _v2_records(next((work / 'fs_/.crosspoint/bookorbit').glob('lib_*')) / 'index2.bin')
        by_id = {r["bookId"].decode(): r["path"].decode() for r in recs}
        path = by_id[str(changed[0]["id"])]
        cache = work / 'fs_' / _std_hash_path(work, path).lstrip('/')
        cache.mkdir(parents=True, exist_ok=True)
        (cache / 'progress.bin').write_bytes(bytes(14) + b'\x4f' + bytes(range(16)))  # 31-byte owned record
        (cache / ('bosync_held_' + 'b' * 32 + '_' + 'd' * 32 + '.json')).write_text('{"held":1}')
        kept_state.update(path=path, other=by_id[str(changed[1]["id"])],
                          files={p.name: p.read_bytes() for p in cache.iterdir()},
                          epub=(work / 'fs_' / path.lstrip('/')).read_bytes())

    f = series(home_library())
    tool(f, 9).wait(1500).shot('edition-confirm.bmp', 'phase 2: confirmation: 1 replacement, 1 kept for reading state')
    f.press('ENTER').wait(3000).shot('edition-summary.bmp', 'phase 2: summary with the kept book needing attention')
    log, routes = run('p2-edition', f, fixture=edition, make=edition_sd)
    entered_library_only('p2-edition', log)
    if kept_state:
        root = keep / 'p2-edition/fs_'
        need((root / kept_state['path'].lstrip('/')).read_bytes() == kept_state['epub'],
             'p2-edition: the book with reading state was replaced')
        cache = root / _std_hash_path(keep / 'p2-edition', kept_state['path']).lstrip('/')
        need({p.name: p.read_bytes() for p in cache.iterdir() if p.name in kept_state['files']} == kept_state['files'],
             'p2-edition: reading state of the kept book changed')
        need((root / kept_state['other'].lstrip('/')).read_bytes() == (edition / f"book-{changed[1]['id']}-v2.epub").read_bytes(),
             'p2-edition: the book without reading state was not replaced by the verified new edition')
        need(len(downloads(routes)) == 1, f'p2-edition: {len(downloads(routes))} downloads, expected 1')

    # Migration: the finished bulk card rewritten as 5c88962's version 1 index; opening the library
    # migrates it (index.bin is read, never changed) and the downloaded view lists every book.
    legacy = {}

    def legacy_sd(work):
        shutil.copytree(keep / 'p2-bulk/fs_', work / 'fs_')
        (work / 'shots').mkdir()
        d = next((work / 'fs_/.crosspoint/bookorbit').glob('lib_*'))
        legacy['bytes'] = write_legacy_index(d)

    # Same p2-bulk card (books, no dashboard cache): reach 書庫 the same way, not via the hero.
    f = home_library().wait(2500)
    tool(f, 3).wait(900).shot('migrated-local.bmp', 'phase 2: downloaded view after the v1 -> v2 index migration')
    log, _ = run('p2-migration', f, {'offline': True}, p2, legacy_sd)
    entered_library_only('p2-migration', log)
    if legacy:
        d = lib_dir('p2-migration')
        need(d is not None and (d / 'index.bin').read_bytes() == legacy['bytes'], 'p2-migration: legacy index.bin changed')
        need(records('p2-migration') == len(first_series), f'p2-migration: {records("p2-migration")} migrated records')
        need(d is not None and len(list((d / 'ids').glob('*.id'))) == len(first_series), 'p2-migration: sidecars missing')

    # A server without the phase 2 capabilities: the bulk plan reports it, and nothing else breaks.
    old = fx.parent / "phase2-old-server"
    shutil.copytree(p2, old, dirs_exist_ok=True)
    cat = json.loads((old / "catalog.json").read_text())
    cat.pop("capabilities", None)
    (old / "catalog.json").write_text(json.dumps(cat, ensure_ascii=False))
    f = series(enter().wait(2600))
    tool(f, 9).wait(1500).shot('unsupported.bmp', 'phase 2: bulk on a server without the manifest')
    _, routes = run('p2-unsupported', f, fixture=old)
    need(any(path == '/plugin/catalog/manifest' and st == 404 for m, path, q, st in routes) and not downloads(routes),
         'p2-unsupported: manifest 404 not observed or something downloaded')


def catalog_series_name(catalog, sid):
    return next(b["seriesName"] for b in catalog["books"] if b.get("seriesId") == sid)


if __name__ == "__main__":
    sys.exit(main())
