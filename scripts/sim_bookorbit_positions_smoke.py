#!/usr/bin/env python3
"""
BookOrbit "When positions differ" on [env:simulator_x3_zh_tw], FIXTURE bridge only.

    CROSSFADE_SIM_ZH_TW_FONTS=<fonts dir> python3 scripts/sim_bookorbit_positions_smoke.py --no-build [--keep DIR]

Seed: the book is downloaded from the fixture library and opened; it adopts account A's position
(chapter 2, time t_a), so this device has a real place there. Every case then starts from a copy
of that card: the fixture server gets a NEWER record from another device (t_b = t_a + 300) further
ahead (chapter 3) or further behind (chapter 1, a reread), the settings name the two choices, and
the book is reopened from Home (the open sync runs before the reader):

  ahead-default / behind-default   settings file without the keys: Jump ahead, Stay behind
  ahead-stay / behind-jump         the other fixed choices (behind-jump: an explicit reread jump)
  {ahead,behind}-ask-jump          Ask: the reader shows the question, DOWN + ENTER jumps
  {ahead,behind}-ask-stay          Ask: ENTER keeps "Stay here" (preselected)
  {ahead,behind}-ask-back          Ask: BACK leaves it unanswered; reopening asks again
  stay-reopen                      a kept position is not staged or asked again on the next open
  menu                             BookOrbit settings rows changed with the buttons, kept after a
                                   restart

Checked in every case: progress.bin (chapter and time), no PUT to /syncs/progress (nothing is
uploaded over the newer record), the server record unchanged, no missing glyph, and after an
answer the reader stays on the chosen page: neither the reader menu opens nor the book closes until
the next scripted key.

Every byte comes from synthetic fixtures; no socket, account or real reading history is touched.
"""

import argparse
import json
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sim_bookorbit_fixture_bridge as bridge  # noqa: E402
import sim_bookorbit_home_smoke as home  # noqa: E402
import sim_bookorbit_open_sync_smoke as open_sync  # noqa: E402
import sim_smoke  # noqa: E402
from sim_smoke import launch  # noqa: E402

A_XPATH = "/body/DocFragment[2]/body/p[6]/text()[1].0"
AHEAD_XPATH = "/body/DocFragment[3]/body/p[4]/text()[1].0"
BEHIND_XPATH = "/body/DocFragment[1]/body/p[3]/text()[1].0"
OPEN_LIBRARY = ("ENTER", "RIGHT", "ENTER", "ENTER", "wait2500", "ENTER", "wait5000")
SETTINGS = "fs_/.crosspoint/crossfade-settings.json"
STATE = "fs_/.crosspoint/state.json"
ACTIVITY = re.compile(r"^\[(\d+)\].*(Entering|Exiting) activity: (\w+)")


def timed(steps):
    """[(ms, key)] -> simulator input script, ending with QUIT."""
    return ";".join(f"{t}:{k}" for t, k in steps)


def activities(log):
    out = []
    for line in log.splitlines():
        m = ACTIVITY.match(line)
        if m:
            out.append((int(m.group(1)), m.group(2), m.group(3)))
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--video-driver", default="dummy")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--keep")
    ap.add_argument("--program")
    args = ap.parse_args()
    home.zh_tw_fonts()
    if not args.no_build:
        print("[positions] build first: pio run -e " + home.PIOENV)
        return 1
    if args.program:
        sim_smoke.PROGRAM = Path(args.program)
    if not Path(sim_smoke.PROGRAM).exists():
        print(f"[positions] FAIL: no simulator binary at {sim_smoke.PROGRAM}")
        return 1
    root = Path(args.keep or tempfile.mkdtemp(prefix="crossfade-sim-positions-"))
    root.mkdir(parents=True, exist_ok=True)
    print(f"[positions] artifacts: {root}")
    fx = root / "fixture"
    if fx.exists():
        shutil.rmtree(fx)
    fx = home.write_fixture(root)
    doc = bridge.partial_md5(fx / "dune.epub")
    t_a = int(time.time()) - 900
    t_b = t_a + 300
    a_record = {"document": doc, "progress": A_XPATH, "percentage": 0.35, "device": "X4C",
                "device_id": "device-a-0000000000000000", "timestamp": t_a}
    failures = []

    def need(cond, msg):
        if not cond:
            failures.append(msg)

    def run(name, work, record, steps, shots=()):
        state, flog = root / f"{name}.state.json", root / f"{name}.requests.jsonl"
        for p in (state, flog):
            p.unlink(missing_ok=True)
        state.write_text(json.dumps({"progress": {doc: dict(record)}, "faults": {}}))
        env = home.fixture_env(fx, state, flog)
        env["CROSSPOINT_SIM_INPUT_SCRIPT"] = timed(steps)
        if shots:
            env["CROSSPOINT_SIM_SCREENSHOTS"] = ";".join(f"{t}:./shots/{f}" for t, f in shots)
        result = launch(work, args.video_driver, args.timeout, env, label=f"positions:{name}")
        log = (result.stdout or "") + (result.stderr or "")
        (work / f"{name}.sim.log").write_text(log)
        need(result.returncode == 0, f"{name}: simulator exited {result.returncode}")
        need("No glyph for codepoint" not in log, f"{name}: tofu")
        reqs = home.requests(flog)
        final = json.loads(state.read_text())["progress"].get(doc)
        puts = [r for r in reqs if r["method"] == "PUT" and r["path"].endswith("/syncs/progress")]
        gets = [r for r in reqs if r["method"] == "GET" and r["path"].endswith("/syncs/progress/" + doc)]
        return log, puts, gets, final

    def card(name, settings=None, from_card=None):
        work = root / name
        if work.exists():
            shutil.rmtree(work)
        shutil.copytree((from_card or seed) / "fs_", work / "fs_")
        (work / "shots").mkdir()
        s = json.loads((work / SETTINGS).read_text())
        s.pop("bookOrbitWhenAhead", None)
        s.pop("bookOrbitWhenBehind", None)
        s.update(settings or {})
        (work / SETTINGS).write_text(json.dumps(s))
        return work

    # seed -------------------------------------------------------------------------------------
    seed = root / "seed"
    if seed.exists():
        shutil.rmtree(seed)
    seed.mkdir()
    home.make_sd(seed)
    script, end = home.script(*OPEN_LIBRARY, "BACK", "wait4000")
    log, puts, _, final = run("seed", seed, a_record, [tuple(x.split(":", 1)) for x in script.split(";")])
    pb = open_sync.progress_bin(seed)
    if not (pb and pb["spine"] == 1 and pb["ts"] == t_a):
        print(f"[positions] FAIL: the seed did not adopt chapter 2 at t_a ({pb})")
        return 1
    need(not puts, "seed: opening and closing without a page turn pushed")

    remote = {
        "ahead": dict(a_record, progress=AHEAD_XPATH, percentage=0.8, device_id="device-b-0000000000000000",
                      timestamp=t_b),
        "behind": dict(a_record, progress=BEHIND_XPATH, percentage=0.1, device_id="device-b-0000000000000000",
                       timestamp=t_b),
    }
    spine_of = {"ahead": 2, "behind": 0}
    REOPEN = (1500, "ENTER")  # Home: the current book (open sync before the reader)

    def check_place(name, work, expect_spine, expect_ts):
        pb = open_sync.progress_bin(work)
        need(pb is not None and pb["spine"] == expect_spine and pb["ts"] == expect_ts,
             f"{name}: progress.bin {pb}, expected chapter {expect_spine + 1} at {expect_ts}")

    def check_quiet(name, puts, final, record):
        need(not puts, f"{name}: {len(puts)} progress PUT(s) -- nothing may be uploaded over the newer record")
        need(final == record, f"{name}: the server record changed: {final}")

    def check_no_leak(name, log, next_key_ms):
        acts = activities(log)
        exits = [t for t, kind, a in acts if kind == "Exiting" and a == "PositionChoice"]
        need(bool(exits), f"{name}: the question was never shown")
        if not exits:
            return
        after = [(t, kind, a) for t, kind, a in acts if t >= exits[0] and t < next_key_ms]
        need(not any(a == "EpubReaderMenu" for _, _, a in after),
             f"{name}: the answering key opened the reader menu: {after}")
        need(not any(kind == "Entering" and a == "Home" for _, kind, a in after),
             f"{name}: the answering key closed the book: {after}")

    # fixed choices -----------------------------------------------------------------------------
    fixed = [
        ("ahead-default", "ahead", None, True),
        ("behind-default", "behind", None, False),
        ("ahead-stay", "ahead", {"bookOrbitWhenAhead": 2}, False),
        ("behind-jump", "behind", {"bookOrbitWhenBehind": 0}, True),
    ]
    for name, way, settings, jumps in fixed:
        work = card(name, settings)
        log, puts, gets, final = run(name, work, remote[way],
                                     [REOPEN, (6000, "BACK"), (10000, "QUIT")], [(5000, f"{name}.bmp")])
        need(bool(gets), f"{name}: no open-time GET")
        need("Entering activity: PositionChoice" not in log, f"{name}: asked although the setting is fixed")
        check_place(name, work, spine_of[way] if jumps else 1, t_b if jumps else t_a)
        check_quiet(name, puts, final, remote[way])

    # a kept position is not staged or asked again ----------------------------------------------
    work = card("stay-reopen", None, from_card=root / "behind-default")
    log, puts, gets, final = run("stay-reopen", work, remote["behind"], [REOPEN, (6000, "BACK"), (10000, "QUIT")])
    need("kept out on this device" in log, "stay-reopen: the kept position was not recognised")
    need("Applied deferred" not in log and "Entering activity: PositionChoice" not in log,
         "stay-reopen: the kept position was applied or asked")
    st = json.loads((work / STATE).read_text())
    need(st.get("deferredProgressXpath") is None, f"stay-reopen: staged again: {st.get('deferredProgressXpath')}")
    check_place("stay-reopen", work, 1, t_a)
    check_quiet("stay-reopen", puts, final, remote["behind"])

    # Ask -------------------------------------------------------------------------------------
    for way in ("ahead", "behind"):
        key = "bookOrbitWhenAhead" if way == "ahead" else "bookOrbitWhenBehind"
        # jump: DOWN moves to "Jump to BookOrbit", ENTER chooses it.
        name = f"{way}-ask-jump"
        work = card(name, {key: 1})
        log, puts, gets, final = run(name, work, remote[way],
                                     [REOPEN, (5000, "DOWN"), (6000, "ENTER"), (10000, "BACK"), (14000, "QUIT")],
                                     [(4800, f"{name}-question.bmp"), (9500, f"{name}-after.bmp")])
        need("Entering activity: PositionChoice" in log, f"{name}: not asked")
        need("Reader chose to jump" in log, f"{name}: the Jump answer was not taken")
        check_no_leak(name, log, 10000)
        check_place(name, work, spine_of[way], t_b)
        check_quiet(name, puts, final, remote[way])

        # stay: ENTER on the preselected "Stay here"; the close sync neither asks nor uploads.
        name = f"{way}-ask-stay"
        work = card(name, {key: 1})
        log, puts, gets, final = run(name, work, remote[way],
                                     [REOPEN, (5000, "ENTER"), (9000, "BACK"), (13000, "QUIT")],
                                     [(8500, f"{name}-after.bmp")])
        need("answered Stay" in log, f"{name}: the Stay answer was not kept")
        need(log.count("Entering activity: PositionChoice") == 1, f"{name}: asked more than once")
        check_no_leak(name, log, 9000)
        check_place(name, work, 1, t_a)
        check_quiet(name, puts, final, remote[way])
        # The next open asks again while BookOrbit still differs (no lock-out).
        log, puts, gets, final = run(f"{name}-reopen", work, remote[way],
                                     [REOPEN, (5000, "BACK"), (9000, "BACK"), (13000, "QUIT")])
        need("Entering activity: PositionChoice" in log, f"{name}: the next open did not ask again")
        check_place(f"{name}-reopen", work, 1, t_a)
        check_quiet(f"{name}-reopen", puts, final, remote[way])

        # back: unanswered, still staged; the next open asks again and DOWN+ENTER jumps then.
        name = f"{way}-ask-back"
        work = card(name, {key: 1})
        log, puts, gets, final = run(name, work, remote[way],
                                     [REOPEN, (5000, "BACK"), (9000, "BACK"), (13000, "QUIT")],
                                     [(8500, f"{name}-after.bmp")])
        need("Position choice dismissed" in log, f"{name}: Back was not taken as no answer")
        check_no_leak(name, log, 9000)
        check_place(name, work, 1, t_a)
        check_quiet(name, puts, final, remote[way])
        st = json.loads((work / STATE).read_text())
        need(st.get("deferredProgressXpath") == remote[way]["progress"] and not st.get("deferredProgressChosen"),
             f"{name}: BookOrbit's position is not left staged and unanswered")
        log, puts, gets, final = run(f"{name}-reopen", work, remote[way],
                                     [REOPEN, (5000, "DOWN"), (6000, "ENTER"), (10000, "BACK"), (14000, "QUIT")])
        need("Entering activity: PositionChoice" in log, f"{name}: the next open did not ask again")
        check_place(f"{name}-reopen", work, spine_of[way], t_b)
        check_quiet(f"{name}-reopen", puts, final, remote[way])

    # menu: Home's library tile on an unconfigured card opens BookOrbit settings. From the first row
    # UP wraps to the last (web setup), UP again to "further behind", UP to "further ahead".
    menu = root / "menu"
    if menu.exists():
        shutil.rmtree(menu)
    menu.mkdir()
    home.make_sd(menu, configured=False)
    steps = [(1500, "DOWN"), (2500, "ENTER"), (4000, "UP"), (4800, "UP"), (5600, "ENTER"), (6600, "UP"),
             (7400, "ENTER"), (8200, "ENTER"), (10000, "QUIT")]
    log, _, _, _ = run("menu", menu, a_record, steps, [(9200, "menu.bmp")])
    s = json.loads((menu / SETTINGS).read_text())
    need("Entering activity: BookOrbitSettings" in log, "menu: BookOrbit settings did not open")
    # behind: Stay -> Jump (one press); ahead: Jump -> Ask -> Stay (two presses).
    need(s.get("bookOrbitWhenBehind") == 0 and s.get("bookOrbitWhenAhead") == 2,
         f"menu: saved {s.get('bookOrbitWhenAhead')}/{s.get('bookOrbitWhenBehind')}, expected 2/0")
    log, _, _, _ = run("menu-restart", menu, a_record, [(3000, "QUIT")])
    s = json.loads((menu / SETTINGS).read_text())
    need(s.get("bookOrbitWhenBehind") == 0 and s.get("bookOrbitWhenAhead") == 2,
         f"menu: not kept after a restart ({s.get('bookOrbitWhenAhead')}/{s.get('bookOrbitWhenBehind')})")

    if failures:
        print("\n[positions] FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    print("\n[positions] PASS: defaults, stay/jump both directions, ask jump/stay/back both directions, "
          "no key leak, kept reopen, ask-again reopen, menu + restart, no PUT")
    return 0


if __name__ == "__main__":
    sys.exit(main())
