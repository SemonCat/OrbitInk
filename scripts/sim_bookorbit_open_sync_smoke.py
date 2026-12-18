#!/usr/bin/env python3
"""
Opening a freshly downloaded book on device B adopts device A's BookOrbit position, and opening
without a page turn never overwrites it. [env:simulator_x3_zh_tw], FIXTURE bridge only.

    python3 scripts/sim_bookorbit_open_sync_smoke.py --no-build [--keep DIR]

The fixture server already holds account A's record for the book (another device, chapter 2, an
older origin time). Device B (this simulator) has never read it. Each scenario downloads the book
from the library and opens it:

  adopt     the connected library open runs the open sync BEFORE the reader (once; the device's
            heap-defrag reboot runs it at boot, the simulator's returning restart now runs the same
            sync); the reader shows A's chapter, saves A's position with A's time, and closing
            without a page turn pushes nothing.
  failed    the open-time GET fails at the transport: the reader opens at its own first page, but
            that page is not a reading event -- no progress.bin, no zero push. Closing syncs again
            and stages A's record; an offline reopen from Home applies it (the pull is not held by
            a missing or timestamp-less local record).
  sleep     as `failed`, but the reader is left by sleep, not Back: same outcome via the sleep sync.
  navigate  as `failed`, but the user turns a page: that IS a reading event, newer than A's, and the
            close sync pushes it (deliberate reading still wins).

Every byte comes from synthetic fixtures; no socket, account or real reading history is touched.
"""

import argparse
import json
import shutil
import struct
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sim_bookorbit_fixture_bridge as bridge  # noqa: E402
import sim_bookorbit_home_smoke as home  # noqa: E402
import sim_smoke  # noqa: E402
from sim_smoke import launch  # noqa: E402

A_XPATH = "/body/DocFragment[2]/body/p[6]/text()[1].0"
A_PERCENT = 0.069
OPEN = ("ENTER", "RIGHT", "ENTER", "ENTER", "wait2500", "ENTER", "wait5000")  # Home -> library -> book -> download -> open


SECTION_HEADER_SIZE = 38  # lib/Epub/Epub/SectionMetadata.h HEADER_SIZE (v36)
PARTIAL_VERSION = 0xF6


def write_long_epub(path: Path) -> None:
    """The fixture EPUB with a first chapter long enough that its layout is still incomplete when a
    reader leaves after a dozen quick page turns (stock 3.11 S1's 17-of-60-page partial)."""
    import zipfile
    fe = home.fixture_epub
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", fe.CONTAINER)
        items = "".join(f'<item id="c{i}" href="c{i}.xhtml" media-type="application/xhtml+xml"/>' for i in range(3))
        spine = "".join(f'<itemref idref="c{i}"/>' for i in range(3))
        z.writestr("OEBPS/content.opf", fe.OPF.format(title=fe.TITLE, author=fe.AUTHOR, items=items, spine=spine))
        toc = "".join(f'<li><a href="c{i}.xhtml">{h}</a></li>' for i, h in enumerate(fe.HEADINGS))
        z.writestr("OEBPS/nav.xhtml", fe.XHTML.format(body=f'<nav epub:type="toc"><ol>{toc}</ol></nav>'))
        z.writestr("OEBPS/cover.png", fe.png_cover())
        for i, h in enumerate(fe.HEADINGS):
            body = "".join(fe.PARAGRAPH.replace("<p>", f"<p>第{n}段：") for n in range(1500 if i == 0 else 18))
            z.writestr(f"OEBPS/c{i}.xhtml", fe.XHTML.format(body=f"<h1>{h}</h1>" + body))


def section_entry(work: Path, spine: int, page: int):
    """(version, page-start entry) from the reader's section file for `spine`, or None."""
    found = list((work / "fs_" / ".crosspoint").glob(f"epub_*/sections/{spine}.bin"))
    if not found:
        return None
    d = found[0].read_bytes()
    plut, lilut = struct.unpack_from("<II", d, SECTION_HEADER_SIZE - 8)
    count = struct.unpack_from("<H", d, plut)[0]
    if page >= count:
        return d[0], None
    return d[0], struct.unpack_from("<I", d, lilut + count * 2 + page * 4)[0]


def page_start_bin(work: Path):
    found = list((work / "fs_" / ".crosspoint").glob("epub_*/page_start.bin"))
    if not found:
        return None
    d = found[0].read_bytes()
    spine, page, pages = struct.unpack_from("<HHH", d, 4)
    ts, off = struct.unpack_from("<QI", d, 10)
    return {"spine": spine, "page": page, "pages": pages, "ts": ts, "offset": off}


def progress_bin(work: Path):
    found = list((work / "fs_" / ".crosspoint").glob("epub_*/progress.bin"))
    if not found:
        return None
    data = found[0].read_bytes()
    spine, page, pages = struct.unpack_from("<HHH", data, 0)
    ts = struct.unpack_from("<Q", data, 6)[0] if len(data) >= 14 else 0
    return {"spine": spine, "page": page, "pages": pages, "ts": ts, "bytes": len(data)}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--video-driver", default="dummy")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--keep")
    args = ap.parse_args()
    home.zh_tw_fonts()
    if not args.no_build:
        print("[open-sync] build first: pio run -e " + home.PIOENV)
        return 1
    if not Path(sim_smoke.PROGRAM).exists():
        print(f"[open-sync] FAIL: no simulator binary at {sim_smoke.PROGRAM}")
        return 1
    root = Path(args.keep or tempfile.mkdtemp(prefix="crossfade-sim-open-sync-"))
    root.mkdir(parents=True, exist_ok=True)
    print(f"[open-sync] artifacts: {root}")
    fx = home.write_fixture(root) if not (root / "fixture").exists() else root / "fixture"
    doc = bridge.partial_md5(fx / "dune.epub")
    t_a = int(time.time()) - 900
    a_record = {"document": doc, "progress": A_XPATH, "percentage": A_PERCENT, "device": "X4C",
                "device_id": "device-a-0000000000000000", "timestamp": t_a}
    failures = []

    def need(cond, msg):
        if not cond:
            failures.append(msg)

    def scenario(name, actions, faults=None, from_sd=None, open_actions=OPEN):
        work = root / name
        if work.exists():
            shutil.rmtree(work)
        work.mkdir()
        if from_sd:
            shutil.copytree(from_sd / "fs_", work / "fs_")
            (work / "shots").mkdir()
        else:
            home.make_sd(work)
        state, flog = root / f"{name}.state.json", root / f"{name}.requests.jsonl"
        for p in (state, flog):
            p.unlink(missing_ok=True)
        state.write_text(json.dumps({"progress": {doc: dict(a_record)}, "faults": faults or {}}))
        env = home.fixture_env(fx, state, flog)
        script, end = home.script(*open_actions, *actions)
        env["CROSSPOINT_SIM_INPUT_SCRIPT"] = script
        env["CROSSPOINT_SIM_SCREENSHOTS"] = f"{end - 300}:./shots/{name}-end.bmp"
        result = launch(work, args.video_driver, args.timeout, env, label=f"open-sync:{name}")
        log = (result.stdout or "") + (result.stderr or "")
        (work / "sim.log").write_text(log)
        need(result.returncode == 0, f"{name}: simulator exited {result.returncode}")
        need("No glyph for codepoint" not in log, f"{name}: tofu")
        reqs = home.requests(flog)
        final = json.loads(state.read_text())["progress"].get(doc)
        return work, log, reqs, final

    def open_sync_before_reader(log):
        after = log.split("Silent restart (target=reader+sync)", 1)
        if len(after) != 2:
            return None
        tail = after[1]
        reader = tail.find("Entering activity: Reader")
        before = tail[:reader] if reader >= 0 else tail
        return before.count("[BOAuto] Sync: doc=")

    # adopt ------------------------------------------------------------------------------------
    work, log, reqs, final = scenario("adopt", ("BACK", "wait4000"))
    need(open_sync_before_reader(log) == 1, f"adopt: open syncs before the reader: {open_sync_before_reader(log)} (want 1)")
    gets = [r for r in reqs if r["method"] == "GET" and r["path"].endswith("/syncs/progress/" + doc)]
    need(len(gets) >= 2, f"adopt: {len(gets)} progress GETs (open and close expected)")
    pb = progress_bin(work)
    need(pb is not None and pb["spine"] == 1 and pb["ts"] == t_a,
         f"adopt: progress.bin {pb} is not A's chapter 2 at A's time {t_a}")
    need(final == a_record, f"adopt: the server record changed: {final}")
    need(not [r for r in reqs if r["method"] == "PUT" and r["path"].endswith("/syncs/progress")],
         "adopt: closing without a page turn pushed a position")

    # failed -----------------------------------------------------------------------------------
    work, log, reqs, final = scenario("failed", ("wait1500", "BACK", "wait5000"),
                                      {"fail_once": "/syncs/progress/" + doc})
    need(any(r.get("injected") == "fail_once" for r in reqs), "failed: the open GET fault was not hit")
    need(final == a_record, f"failed: A's record was overwritten: {final}")
    need(progress_bin(work) is None, f"failed: opening without a page turn saved {progress_bin(work)}")
    handoff = json.loads((work / "fs_/.crosspoint/state.json").read_text())
    need(handoff.get("deferredProgressXpath") == A_XPATH and handoff.get("deferredProgressTimestamp") == t_a,
         "failed: the close sync did not stage A's record for the next open")
    # Reopened offline from Home: the staged record is applied, not held by a missing/zero event.
    work, log, reqs, final = scenario("failed-reopen", ("wait4000", "BACK", "wait3000"), {"offline": True},
                                      from_sd=work, open_actions=("ENTER",))
    pb = progress_bin(work)
    need(pb is not None and pb["spine"] == 1 and pb["ts"] == t_a,
         f"failed-reopen: A's staged record was not applied on reopen (progress.bin {pb})")

    # sleep ------------------------------------------------------------------------------------
    work, log, reqs, final = scenario("sleep", ("wait1500", "SLEEP", "wait5000"),
                                      {"fail_once": "/syncs/progress/" + doc})
    need(any(r.get("injected") == "fail_once" for r in reqs), "sleep: the open GET fault was not hit")
    need("[SLP] Sleep entry trigger=manual reader=1" in log and "Entering activity: Sleep" in log,
         "sleep: the reader was not left by a manual sleep")
    progress_gets = [r for r in reqs if r["method"] == "GET" and r["path"].endswith("/syncs/progress/" + doc)]
    need(len(progress_gets) >= 2 and progress_gets[-1]["status"] == 200, "sleep: no successful GET on the sleep sync")
    need(final == a_record, f"sleep: A's record was overwritten: {final}")
    pb = progress_bin(work)
    handoff = json.loads((work / "fs_/.crosspoint/state.json").read_text())
    staged = handoff.get("deferredProgressXpath") == A_XPATH and handoff.get("deferredProgressTimestamp") == t_a
    applied = pb is not None and pb["spine"] == 1 and pb["ts"] == t_a
    need(pb is None or applied, f"sleep: a page-0 event was saved: {pb}")
    need(staged or applied, "sleep: the sleep sync neither staged nor applied A's record")

    # navigate ---------------------------------------------------------------------------------
    work, log, reqs, final = scenario("navigate", ("wait1500", "DOWN", "wait1500", "BACK", "wait5000"),
                                      {"fail_once": "/syncs/progress/" + doc})
    need(any(r.get("injected") == "fail_once" for r in reqs), "navigate: the open GET fault was not hit")
    pb = progress_bin(work)
    need(pb is not None and pb["ts"] > t_a, f"navigate: the page turn was not a newer reading event: {pb}")
    puts = [r for r in reqs if r["method"] == "PUT" and r["path"].endswith("/syncs/progress")]
    need(bool(puts) and final is not None and final.get("timestamp") == (pb or {}).get("ts"),
         f"navigate: the deliberate page turn was not pushed ({len(puts)} PUTs, server {final})")

    # partial: a fresh device reads 12 pages of a chapter whose layout is still running and leaves.
    # The pushed anchor is that page's actual first character (the reader's recorded page start, or
    # the partial LUT), never the 12/estimate ratio. Section file and page_start.bin are checked
    # against each other byte for byte.
    long_fx = root / "fixture-long"
    if long_fx.exists():
        shutil.rmtree(long_fx)
    shutil.copytree(fx, long_fx)
    write_long_epub(long_fx / "dune.epub")
    saved_fx = fx
    fx = long_fx
    long_doc = bridge.partial_md5(long_fx / "dune.epub")
    doc_saved, doc = doc, long_doc
    a_saved = dict(a_record)
    a_record.clear()
    work, log, reqs, final = scenario("partial", tuple(x for _ in range(12) for x in ("DOWN", "wait150")) + ("BACK", "wait5000"))
    pb, ps = progress_bin(work), page_start_bin(work)
    entry = section_entry(work, pb["spine"], pb["page"]) if pb else None
    puts = [r for r in reqs if r["method"] == "PUT" and r["path"].endswith("/syncs/progress")]
    print(f"  partial   progress.bin={pb} page_start={ps} section={entry} server={final}")
    need(pb is not None and pb["page"] >= 6, f"partial: the page turns were not saved ({pb})")
    if pb and entry and entry[0] == PARTIAL_VERSION:
        need(ps is not None and (ps["spine"], ps["page"], ps["pages"], ps["ts"]) == (pb["spine"], pb["page"], pb["pages"], pb["ts"]),
             f"partial: no page start recorded for the saved event ({ps} vs {pb})")
        need(ps is None or entry[1] is None or ps["offset"] == entry[1],
             f"partial: recorded start {ps and ps['offset']} != the layout's own entry {entry[1]}")
    else:
        failures.append(f"partial: the chapter layout was not incomplete at exit ({entry}); the scenario did not run")
    resolved = [line for line in log.splitlines() if "[KOX] Resolved visible offset" in line]
    pushed = (final or {}).get("progress") or ""
    need(bool(puts) and bool(pushed) and pb is not None and (final or {}).get("timestamp") == pb["ts"],
         f"partial: the saved event was not pushed ({len(puts)} PUTs, server {final})")
    need(bool(resolved) and resolved[-1].rstrip().endswith("-> " + pushed) and
         f"Resolved visible offset {ps['offset'] if ps else -1} " in resolved[-1],
         f"partial: the pushed anchor {pushed!r} is not the resolved page start ({resolved[-1:] or 'none'})")
    need(not any("[KOX] Resolved progress" in line for line in log.splitlines()),
         "partial: a ratio fallback was resolved for a saved page")
    fx, doc = saved_fx, doc_saved
    a_record.update(a_saved)

    for name in ("adopt", "failed", "failed-reopen", "sleep", "navigate"):
        print(f"  {name:9} progress.bin={progress_bin(root / name)}")
    if failures:
        print("\n[open-sync] FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    print("\n[open-sync] PASS: adopt, failed, failed-reopen, sleep, navigate, partial")
    return 0


if __name__ == "__main__":
    sys.exit(main())
