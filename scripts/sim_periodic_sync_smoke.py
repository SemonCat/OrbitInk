#!/usr/bin/env python3
"""
Accelerated overnight periodic-sync and reading-sync-mode acceptance on [env:simulator_x3], against
the FIXTURE bridge.

    python3 scripts/sim_periodic_sync_smoke.py               # build, run, verify
    python3 scripts/sim_periodic_sync_smoke.py --no-build    # reuse the existing binary
    python3 scripts/sim_periodic_sync_smoke.py --only S1,S7  # a subset
    python3 scripts/sim_periodic_sync_smoke.py --base-font <dir>/OrbitInkKai-a6dffac61a87.oief

S1-S10 are the periodic cadence, so they run in the Aggressive reading sync mode (S4 in Saver);
M* check the settings migration, T* the Smart mode's bounded retry, R* the long-sleep resume compare
(R7: a press during a slow GET, R8: another book named after the sleep, R9: Quick Resume,
R10: too little heap with the reader open) and Q* the Aggressive quiet hours (02:00-08:00 local) under
a fixed simulated wall clock (CROSSFADE_SIM_UTC_NOW, UTC+8).
On a zh-TW UI-subset build an empty card would stop the reader at the basic Chinese font prompt:
with --base-font (or ORBITINK_KAI_REFERENCE) each card gets the verified font, otherwise the fixture
records the prompt as declined, which reads on with the built-in font. Every scenario requires the
EpubReader to have opened and the sleep sync to have uploaded a turned page, so zero traffic can
never pass as "no network".

Each scenario boots the production firmware once, resumes into the reader (no network), turns
pages, and presses sleep. From then on nothing is scripted: the owned simulator adapter
(sim/CrossFadeSimHal/HalPowerManagerCompat.cpp) waits delay/CROSSFADE_SIM_TIMER_DIVISOR and
relaunches the program as a timer wake -- a fresh process on the same SD directory, which is what a
deep-sleep reset is to firmware state -- so the production setup() -> synchronizeProgressHeadlessly()
-> startDeepSleep() route runs repeatedly, unmodified. CROSSFADE_SIM_TIMER_MAX_WAKES ends the run.

Evidence per scenario: the firmware's own /.crosspoint/sync-receipts.log, the adapter's timer trace
(every armed uint64 delay), and the fixture bridge's request log. The bridge never opens a socket.

What this does NOT model: WiFi association time, TLS, real heap or fragmentation (heap figures are
static numbers chosen per wake via CROSSFADE_SIM_TIMER_HEAP_SCHEDULE), the RTC timer hardware, X3
power rails, or battery. Those remain device-verification items.
"""

import argparse
import json
import re
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sim_smoke  # noqa: E402
from sim_smoke import REPO_ROOT  # noqa: E402

BRIDGE = REPO_ROOT / "scripts" / "sim_bookorbit_fixture_bridge.py"
BOOK = REPO_ROOT / "test" / "epubs" / "test_br_section_break.epub"
BASE_URL = "https://bookorbit.fixture.invalid"
HOUR_US = 3_600_000_000
MINUTE_US = 60_000_000
# Interval enum (src/util/ProgressSyncSchedule.h): 0 Off, 2 one hour, 6 twenty-four hours.
OFF, HOUR1, HOURS24 = 0, 2, 6
# Reading sync modes (ProgressSyncSchedule::Mode).
SAVER, SMART, AGGRESSIVE = 0, 1, 2
# Smart's retry delays after a failed upload.
RETRY_US = [30 * MINUTE_US, 120 * MINUTE_US, 360 * MINUTE_US]
BASE_FONT = "OrbitInkKai-a6dffac61a87.oief"
# Resume straight into the reader, turn pages for ~4 s, then sleep. The reader must stay offline.
READING = "1500:DOWN;2500:DOWN;3500:DOWN;4500:DOWN;6000:SLEEP"
LAST_READING_INPUT_S = 4.5
SLEEP_S = 6.0
# Aggressive quiet hours: UTC+8 (clockUtcOffsetQ 80) and the UTC second that reads as `hh:mm` local
# on 2026-12-20 at the first clock read of a scenario (CROSSFADE_SIM_UTC_NOW).
UTC8 = 80
DAY_2026_12_20_UTC = 1797724800


def local_utc8(hh, mm):
    return DAY_2026_12_20_UTC + (hh - 8) * 3600 + mm * 60


class Scenario:
    def __init__(self, root: Path, name: str, args):
        self.name, self.args = name, args
        self.work = root / name
        self.sd = self.work / "fs_" / ".crosspoint"
        self.fx = self.work / "fixture"
        self.state = self.work / "fixture-state.json"
        self.requests_log = self.work / "requests.jsonl"
        self.trace = self.work / "timer-trace.txt"
        self.receipts_path = self.sd / "sync-receipts.log"
        self.failures: "list[str]" = []
        self.sd.mkdir(parents=True)
        self.fx.mkdir()
        (self.fx / "catalog.json").write_text(json.dumps({"root": [], "books": []}))
        shutil.copy2(BOOK, self.work / "fs_" / "book.epub")
        self.write("state.json", {"openEpubPath": "/book.epub", "lastSleepFromReader": True})
        settings = {"readingSyncMode": AGGRESSIVE, "aggressiveSyncInterval": HOUR1, "bookOrbitSetupGuideDismissed": 1}
        font = getattr(args, "base_font", None)
        if font:
            (self.work / "fs_" / "fonts" / "OrbitInkKai").mkdir(parents=True)
            shutil.copy2(font, self.work / "fs_" / "fonts" / "OrbitInkKai" / BASE_FONT)
        else:
            settings["zhTwBaseFontPromptDeclined"] = 1
        self.write("crossfade-settings.json", settings)
        # Non-secret placeholders; legacy plaintext form is accepted and re-obfuscated on load.
        self.write("bookorbit.json", {"username": "fixture", "password": "fixture-placeholder", "serverUrl": BASE_URL})
        self.write("wifi.json", {"lastConnectedSsid": "Simulator WiFi (fake)",
                                 "credentials": [{"ssid": "Simulator WiFi (fake)", "password": ""}]})

    def write(self, name, data):
        (self.sd / name).write_text(json.dumps(data))

    def settings(self, **values):
        data = json.loads((self.sd / "crossfade-settings.json").read_text())
        data.update(values)
        self.write("crossfade-settings.json", data)

    def faults(self, faults):
        self.state.write_text(json.dumps({"faults": faults}))

    def replace_settings(self, data):
        """Write exactly these keys (plus the fixture's font choice): an older firmware's file."""
        keep = {k: v for k, v in json.loads((self.sd / "crossfade-settings.json").read_text()).items()
                if k in ("bookOrbitSetupGuideDismissed", "zhTwBaseFontPromptDeclined")}
        keep.update(data)
        self.write("crossfade-settings.json", keep)

    def saved_settings(self):
        return json.loads((self.sd / "crossfade-settings.json").read_text())

    def env(self, divisor, max_wakes, heap_schedule=None):
        env = {k: v for k, v in os.environ.items() if not k.startswith(("CROSSPOINT_SIM", "CROSSFADE_SIM"))}
        env.update({
            "SDL_VIDEODRIVER": self.args.video_driver,
            "CROSSFADE_SIM_HTTP_BRIDGE": str(BRIDGE),
            "CROSSFADE_SIM_FIXTURE_DIR": str(self.fx),
            "CROSSFADE_SIM_FIXTURE_STATE": str(self.state),
            "CROSSFADE_SIM_FIXTURE_LOG": str(self.requests_log),
            "CROSSPOINT_SIM_INPUT_SCRIPT": READING,
            "CROSSFADE_SIM_TIMER_DIVISOR": str(divisor),
            "CROSSFADE_SIM_TIMER_MAX_WAKES": str(max_wakes),
            "CROSSFADE_SIM_TIMER_TRACE": str(self.trace),
        })
        if heap_schedule is not None:
            env["CROSSFADE_SIM_TIMER_HEAP_SCHEDULE"] = heap_schedule
        if divisor is None:  # button-only sleeps: no accelerated timer, no wake budget
            for key in ("CROSSFADE_SIM_TIMER_DIVISOR", "CROSSFADE_SIM_TIMER_MAX_WAKES"):
                env.pop(key)
        env.update(self.extra_env)
        return env

    extra_env: "dict[str, str]" = {}

    def start(self, divisor=2400, max_wakes=3, heap_schedule=None):
        print(f"[periodic:{self.name}] running {self.args.program}")
        self.t0 = time.time()
        self.log_file = (self.work / "simulator.log").open("w")
        self.proc = subprocess.Popen([str(self.args.program)], cwd=self.work, stdout=self.log_file,
                                     stderr=subprocess.STDOUT, env=self.env(divisor, max_wakes, heap_schedule))

    def wait(self):
        try:
            code = self.proc.wait(timeout=self.args.timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
            code = "timeout"
        self.log_file.close()
        self.need(code == 0, f"simulator chain exited {code}")
        return self

    def run(self, **kwargs):
        self.start(**kwargs)
        return self.wait()

    # ---- evidence -------------------------------------------------------------------------------
    def receipts(self):
        out = []
        if self.receipts_path.exists():
            for line in self.receipts_path.read_text().splitlines():
                out.append(dict(field.split("=", 1) for field in line.split()))
        return out

    def traces(self):
        out = []
        if self.trace.exists():
            for line in self.trace.read_text().splitlines():
                out.append(dict(field.split("=", 1) for field in line.split()))
        return out

    def requests(self):
        if not self.requests_log.exists():
            return []
        return [json.loads(line) for line in self.requests_log.read_text().splitlines()]

    def wait_for(self, predicate, what, timeout=30):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if predicate():
                return True
            if self.proc.poll() is not None:
                break
            time.sleep(0.05)
        self.need(False, f"timed out waiting for {what}")
        return False

    def need(self, cond, msg):
        if not cond:
            self.failures.append(f"{self.name}: {msg}")

    def triggers(self):
        return [r.get("t") for r in self.receipts()]

    def log(self):
        path = self.work / "simulator.log"
        return path.read_text(errors="replace") if path.exists() else ""

    def server_record(self):
        if not self.state.exists():
            return None
        return next(iter(json.loads(self.state.read_text()).get("progress", {}).values()), None)

    def progress_bin(self):
        found = list(self.sd.glob("epub_*/progress.bin"))
        if not found:
            return None
        data = found[0].read_bytes()
        spine, page, pages = struct.unpack_from("<HHH", data, 0)
        ts = struct.unpack_from("<Q", data, 6)[0] if len(data) >= 14 else 0
        return {"spine": spine, "page": page, "pages": pages, "ts": ts}

    def read_in_reader(self):
        """The EpubReader opened and the scripted page turns moved the saved position."""
        self.need("Entering activity: EpubReader" in self.log(), "the EpubReader never opened")
        pb = self.progress_bin()
        self.need(pb is not None and (pb["spine"] > 0 or pb["page"] > 0) and pb["ts"] > 0,
                  f"the page turns left no reading event: progress.bin {pb}")

    def uploaded(self):
        """The sleep (or a later) sync put the turned page on the fixture server."""
        rec = self.server_record()
        self.need(rec is not None and rec.get("percentage", 0) > 0 and rec.get("progress", "").startswith("/body/"),
                  f"no uploaded reading position on the server: {rec}")

    def requests_after(self, t):
        return [q for q in self.requests() if q["t"] > t]

    def common(self):
        """Reading is offline and leaves no receipt: one boot line, then nothing until sleep."""
        self.read_in_reader()
        receipts = self.receipts()
        self.need(len(receipts) >= 2 and receipts[0].get("t") == "boot" and receipts[1].get("t") == "sleep",
                  f"expected boot then sleep receipts first, got {self.triggers()}")
        early = [r for r in self.requests() if r["t"] < self.t0 + LAST_READING_INPUT_S + 0.5]
        self.need(not early, f"network request(s) while reading: {[(r['method'], r['path']) for r in early]}")
        for line in (self.receipts_path.read_text() if self.receipts_path.exists() else "").splitlines():
            for secret in ("book.epub", "Simulator WiFi", "fixture-placeholder", "bookorbit.fixture", "d4f99a48"):
                self.need(secret not in line, f"receipt leaks {secret!r}: {line}")


def scenario_cadence(s: Scenario):
    """S1: hourly cadence over repeated timer wakes; unchanged progress costs one GET, no PUT."""
    s.run(max_wakes=3).common()
    s.uploaded()
    r, tr = s.receipts(), s.traces()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer", "timer"], f"triggers {s.triggers()}")
    s.need([t["action"] for t in tr] == ["timer"] * 3 + ["budget-spent"], f"trace {tr}")
    s.need(all(int(t["armed_us"]) == HOUR_US for t in tr), "every sleep must arm exactly one hour")
    for i, rec in enumerate(r[2:], start=1):
        s.need(rec["bo"] == "ok" and rec["next"] == "3600s" and rec["prev"] == "3600s" and rec["cycle"] == str(i),
               f"timer receipt {i}: {rec}")
    reqs = s.requests()
    puts = [q for q in reqs if q["method"] == "PUT"]
    s.need(len(puts) == 1 and puts[0]["t"] >= s.t0 + SLEEP_S - 0.5, "exactly one PUT, from the sleep sync")
    gets = [q for q in reqs if q["method"] == "GET" and "/syncs/progress/" in q["path"]]
    # Sleep: GET, PUT, read-back GET. Each unchanged timer wake: exactly one GET.
    s.need(len(gets) == 2 + 3, f"progress GETs: two for the sleep sync plus one per timer wake; got {len(gets)}")


def scenario_retry(s: Scenario):
    """S2: an outage across the sleep and first timer wake keeps the cadence; wake 2 pushes."""
    s.faults({"offline_requests": 2})
    s.run(max_wakes=3).common()
    bo = [rec["bo"] for rec in s.receipts()[1:]]
    s.need(bo == ["retry", "retry", "ok", "ok"], f"bookorbit outcomes {bo}")
    s.need(all(rec["next"] == "3600s" for rec in s.receipts()[1:]), "a failure must keep the hourly cadence")
    puts = [q for q in s.requests() if q["method"] == "PUT"]
    s.need(len(puts) == 1, f"the pending local position is pushed once after recovery, got {len(puts)} PUTs")
    s.uploaded()


def scenario_low_memory(s: Scenario):
    """S3: the TLS heap gate postpones a wake without any request; the next wake recovers."""
    s.faults({"offline_requests": 1})  # leave an upload pending from the sleep sync
    s.run(max_wakes=2, heap_schedule="30000:19000,-").common()
    r = s.receipts()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer"], f"triggers {s.triggers()}")
    low, recovered = (r[2], r[3]) if len(r) >= 4 else ({}, {})
    s.need(low.get("bo") == "retry" and low.get("gate", "").endswith("/1") and low.get("gmin") == "30000/19000"
           and low.get("heap", "").startswith("30000/19000/") and low.get("next") == "3600s",
           f"low-memory wake: {low}")
    s.need(recovered.get("bo") == "ok" and recovered.get("gate", "").endswith("/0"), f"recovery wake: {recovered}")
    # The failed sleep request, nothing at all from the gated wake, then version/GET/PUT/read-back.
    reqs = [q["method"] for q in s.requests()]
    s.need(reqs == ["GET", "GET", "GET", "PUT", "GET"], f"requests {reqs}")


def scenario_off(s: Scenario):
    """S4: Saver (the former Off) arms nothing; the chain ends after the sleep sync's one PUT."""
    s.settings(readingSyncMode=SAVER)
    s.run(max_wakes=3).common()
    s.uploaded()
    s.need([q["method"] for q in s.requests()].count("PUT") == 1, f"requests {s.requests()}")
    s.need(s.triggers() == ["boot", "sleep"], f"triggers {s.triggers()}")
    s.need([t["action"] for t in s.traces()] == ["unarmed"], f"trace {s.traces()}")
    s.need(s.receipts()[1].get("next") == "0s" if len(s.receipts()) > 1 else False, "sleep receipt next=0s")


def scenario_no_wifi(s: Scenario):
    """S5: no saved WiFi (file absent) is configuration, not a failure: nothing is armed."""
    (s.sd / "wifi.json").unlink()
    s.run(max_wakes=3)
    s.need(s.triggers() == ["boot", "sleep"], f"triggers {s.triggers()}")
    s.need([t["action"] for t in s.traces()] == ["unarmed"], f"trace {s.traces()}")
    s.need(not s.requests(), "no WiFi must mean no request at all")


def scenario_24h(s: Scenario):
    """S6: the 24 h interval reaches the sleep timer as a uint64 microsecond count, intact."""
    s.settings(aggressiveSyncInterval=HOURS24)
    s.run(divisor=57_600_000, max_wakes=1).common()
    tr = s.traces()
    s.need([t["armed_us"] for t in tr] == ["86400000000", "86400000000"], f"trace {tr}")
    s.need([rec.get("next") for rec in s.receipts()[1:]] == ["86400s", "86400s"], f"receipts {s.receipts()}")
    s.need(s.receipts()[-1].get("prev") == "86400s", "timer wake must see the 24 h delay retained")


def corrupt_between_wakes(s: Scenario, name: str):
    """Corrupt one store while the device sleeps, keep it corrupt for one timer wake, restore it."""
    path = s.sd / name
    original = path.read_bytes()
    s.start(max_wakes=3)
    if s.wait_for(lambda: len(s.traces()) >= 1, "the first armed sleep"):
        path.write_bytes(b"{ this is not json")
        if s.wait_for(lambda: len(s.traces()) >= 2, "the corrupted timer wake to sleep again"):
            path.write_bytes(original)
    s.wait()
    tr = s.traces()
    s.need(len(tr) >= 2 and tr[1]["action"] == "timer" and int(tr[1]["armed_us"]) == HOUR_US,
           f"a wake that cannot read {name} must re-arm the retained hour; trace {tr}")
    s.need([t["action"] for t in tr] == ["timer"] * 3 + ["budget-spent"], f"chain must continue; trace {tr}")


def scenario_corrupt_state(s: Scenario):
    """S7 (former defect): unreadable state.json on one wake used to arm 0 and end the night."""
    corrupt_between_wakes(s, "state.json")
    r = s.receipts()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer", "timer"], f"triggers {s.triggers()}")
    if len(r) == 5:
        s.need(r[2]["store"] == "fail" and r[2]["next"] == "3600s" and r[2]["bo"] == "-", f"failed wake {r[2]}")
        s.need(r[3]["store"] == "ok" and r[3]["bo"] == "ok", f"recovered wake {r[3]}")


def scenario_corrupt_wifi(s: Scenario):
    """S8 (former defect): an unreadable wifi.json used to read as "no WiFi" and end the night."""
    corrupt_between_wakes(s, "wifi.json")
    r = s.receipts()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer", "timer"], f"triggers {s.triggers()}")
    if len(r) == 5:
        s.need(r[2]["store"] == "fail" and r[2]["next"] == "3600s", f"failed wake {r[2]}")
        s.need(r[3]["store"] == "ok" and r[3]["bo"] == "ok", f"recovered wake {r[3]}")


def scenario_legacy_only(s: Scenario):
    """S9: legacy KOSync credentials never enable product traffic or a periodic timer."""
    (s.sd / "bookorbit.json").unlink()
    s.write("koreader.json", {"username": "fixture", "password": "fixture-placeholder",
                              "serverUrl": "https://legacy.fixture.invalid", "autoSync": True})
    s.run(max_wakes=2)
    s.need(not s.requests(), "legacy-only credentials must not issue any request")
    s.need(not any(t["action"] == "timer" for t in s.traces()), "legacy-only account armed a periodic timer")


def scenario_corrupt_legacy(s: Scenario):
    """S10: unreadable retired koreader.json cannot break BookOrbit's overnight cadence."""
    (s.sd / "koreader.json").write_text("{ invalid retired store")
    s.run(max_wakes=3)
    s.need([t["action"] for t in s.traces()] == ["timer"] * 3 + ["budget-spent"],
           f"corrupt retired store interrupted timer chain: {s.traces()}")
    s.need(any(r.get("bo") == "ok" for r in s.receipts() if r.get("t") == "timer"),
           "BookOrbit did not synchronize during timer wakes")


# ---- reading sync modes ---------------------------------------------------------------------------
def scenario_migrate_off(s: Scenario):
    """M1: an older file with Off only migrates to Saver: one sleep PUT, no timer, cadence kept at 1 h."""
    s.replace_settings({"periodicSyncInterval": OFF})
    s.run(max_wakes=3).common()
    s.uploaded()
    s.need(s.triggers() == ["boot", "sleep"] and [t["action"] for t in s.traces()] == ["unarmed"],
           f"triggers {s.triggers()} trace {s.traces()}")
    saved = s.saved_settings()
    s.need(saved.get("readingSyncMode") == SAVER and saved.get("aggressiveSyncInterval") == HOUR1
           and saved.get("periodicSyncInterval") == OFF, f"migrated settings {saved}")


def scenario_migrate_positive(s: Scenario):
    """M2: an older file with 3 h migrates to Smart (no cadence) and keeps 3 h for Aggressive."""
    s.replace_settings({"periodicSyncInterval": 3})
    s.run(max_wakes=3).common()
    s.uploaded()
    s.need([t["action"] for t in s.traces()] == ["unarmed"], f"Smart armed a timer: {s.traces()}")
    saved = s.saved_settings()
    s.need(saved.get("readingSyncMode") == SMART and saved.get("aggressiveSyncInterval") == 3,
           f"migrated settings {saved}")


def scenario_smart_unchanged(s: Scenario):
    """T1: Smart after a confirmed sleep sync arms no timer: no wake, no request after the sleep."""
    s.settings(readingSyncMode=SMART)
    s.run(max_wakes=3).common()
    s.uploaded()
    s.need(s.triggers() == ["boot", "sleep"], f"triggers {s.triggers()}")
    s.need([t["action"] for t in s.traces()] == ["unarmed"], f"trace {s.traces()}")
    s.need(s.receipts()[1].get("next") == "0s" if len(s.receipts()) > 1 else False, "sleep receipt next=0s")
    s.need([q["method"] for q in s.requests()] == ["GET", "GET", "PUT", "GET"], f"requests {s.requests()}")


def scenario_smart_recovers(s: Scenario):
    """T2: Smart, failed sleep upload and first retry; the 2 h retry pushes once and the chain ends."""
    s.settings(readingSyncMode=SMART)
    s.faults({"offline_requests": 2})
    s.run(max_wakes=5).common()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer"], f"triggers {s.triggers()}")
    tr = s.traces()
    s.need([t["action"] for t in tr] == ["timer", "timer", "unarmed"], f"trace {tr}")
    s.need([int(t["armed_us"]) for t in tr[:2]] == RETRY_US[:2], f"retry delays {tr}")
    bo = [rec.get("bo") for rec in s.receipts()[1:]]
    s.need(bo == ["retry", "retry", "ok"], f"bookorbit outcomes {bo}")
    s.need([q["method"] for q in s.requests()].count("PUT") == 1, f"requests {s.requests()}")
    s.uploaded()
    s.need("progressUploadPath" not in json.loads((s.sd / "state.json").read_text()), "pending upload left behind")


def scenario_smart_exhausted(s: Scenario):
    """T3: Smart, an outage through three retries (30 min, 2 h, 6 h) stops; the position stays local."""
    s.settings(readingSyncMode=SMART)
    s.faults({"offline_requests": 50})
    s.run(max_wakes=6).common()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer", "timer"], f"triggers {s.triggers()}")
    tr = s.traces()
    s.need([t["action"] for t in tr] == ["timer", "timer", "timer", "unarmed"], f"trace {tr}")
    s.need([int(t["armed_us"]) for t in tr[:3]] == RETRY_US, f"retry delays {tr}")
    s.need(len(s.requests()) == 4, f"one failed request per attempt, got {len(s.requests())}")
    state = json.loads((s.sd / "state.json").read_text())
    s.need(state.get("progressUploadAttempts") == 3, f"attempts not recorded: {state}")
    s.read_in_reader()  # still the turned page, never reset


def scenario_saver_failure(s: Scenario):
    """T4: Saver arms no retry even when the sleep upload fails; the position waits for the next event."""
    s.settings(readingSyncMode=SAVER)
    s.faults({"offline_requests": 1})
    s.run(max_wakes=3).common()
    s.need([t["action"] for t in s.traces()] == ["unarmed"], f"trace {s.traces()}")
    s.need(len(s.requests()) == 1, f"requests {s.requests()}")


# Resume: sleep at 6 s, a button wakes the card at 9 s (the RTC clock then counts `slept`), and the
# woken process runs AFTER_WAKE. Requests after the sleep's trace line belong to the woken reader.
def resume(s: Scenario, mode, slept_min, after_wake, between=None, faults=None):
    s.settings(readingSyncMode=mode)
    if faults:
        s.faults(faults)
    s.extra_env = {
        **s.extra_env,  # a scenario's own fixture (Q6: the wall clock)
        "CROSSPOINT_SIM_INPUT_SCRIPT": READING + ";9000:ENTER;30000:QUIT",
        "CROSSPOINT_SIM_INPUT_SCRIPT_AFTER_WAKE": after_wake,
        "CROSSFADE_SIM_BUTTON_SLEEP_US": str(slept_min * MINUTE_US),
    }
    s.start(divisor=None)
    if s.wait_for(lambda: len(s.traces()) >= 1, "the button sleep") and between:
        between()
    s.wait()
    s.common()
    tr = s.traces()
    return s.requests_after(float(tr[0]["t"])) if tr else []


def woken_log(s: Scenario):
    parts = s.log().split("Starting OrbitInk version")
    return parts[-1] if len(parts) >= 3 else ""


def scenario_resume_long(s: Scenario):
    """R1: Smart, 20 min asleep: after the first page, one idle compare (one GET, nothing to upload)."""
    after = resume(s, SMART, 20, "6000:QUIT")
    s.uploaded()
    s.need([q["method"] for q in after] == ["GET"], f"woken requests {after}")
    log = woken_log(s)
    first_page, compare = log.find("[ERS]"), log.find("Comparing with BookOrbit after the resume")
    s.need(0 <= first_page < compare, "the compare must start after the reader's first page")


def scenario_resume_short(s: Scenario):
    """R2: Smart, 5 min asleep: a short sleep never starts the network."""
    after = resume(s, SMART, 5, "6000:QUIT")
    s.need(after == [], f"woken requests {after}")


def scenario_resume_saver(s: Scenario):
    """R3: Saver, 20 min asleep: no network on a button resume."""
    after = resume(s, SAVER, 20, "6000:QUIT")
    s.need(after == [], f"woken requests {after}")


def scenario_resume_input(s: Scenario):
    """R4: Smart, 20 min asleep, a page turn before the compare: no compare, the turn is kept."""
    before = {}

    def note():
        before.update(s.progress_bin() or {})
    after = resume(s, SMART, 20, "1000:DOWN;1400:DOWN;1800:DOWN;6000:QUIT", between=note)
    s.need(after == [], f"woken requests {after}")
    pb = s.progress_bin() or {}
    s.need((pb.get("spine"), pb.get("page")) != (before.get("spine"), before.get("page")),
           f"the page turn after the wake was not saved: {before} -> {pb}")


def scenario_resume_remote(s: Scenario):
    """R5: Smart, 20 min asleep, another device read further meanwhile: the reader moves there."""
    remote = {}

    def other_device():
        state = json.loads(s.state.read_text())
        doc, rec = next(iter(state["progress"].items()))
        remote.update(rec, progress="/body/DocFragment[7]/body", percentage=0.66, device="Other",
                      device_id="0" * 32, timestamp=int(time.time()) + 60)
        state["progress"][doc] = dict(remote)
        s.state.write_text(json.dumps(state))
    after = resume(s, SMART, 20, "8000:QUIT", between=other_device)
    s.need([q["method"] for q in after] == ["GET"], f"woken requests {after} (no upload over the newer remote)")
    pb = s.progress_bin() or {}
    s.need(pb.get("spine") == 6 and pb.get("ts") == remote.get("timestamp"),
           f"the reader did not adopt BookOrbit's newer position: progress.bin {pb}, remote {remote}")
    s.need(s.server_record() == remote, f"the newer remote was overwritten: {s.server_record()}")


def scenario_resume_pending(s: Scenario):
    """R6: Smart, the sleep upload failed; a 20 min resume compare uploads it and ends the chain."""
    after = resume(s, SMART, 20, "6000:QUIT", faults={"offline_requests": 1})
    # The failed sleep sync never confirmed the server, so the compare probes it first.
    s.need([q["method"] for q in after] == ["GET", "GET", "PUT", "GET"], f"woken requests {after}")
    s.uploaded()
    s.need("progressUploadPath" not in json.loads((s.sd / "state.json").read_text()), "pending upload left behind")


def scenario_resume_press_during_get(s: Scenario):
    """R7: Smart, 20 min asleep, a newer remote and a slow server: DOWN during the GET keeps the page turn
    and the reader never jumps to the remote under it."""
    before, remote = {}, {}

    def slow_newer_remote():
        before.update(s.progress_bin() or {})
        state = json.loads(s.state.read_text())
        doc, rec = next(iter(state["progress"].items()))
        remote.update(rec, progress="/body/DocFragment[9]/body", percentage=0.95, device="Other",
                      device_id="0" * 32, timestamp=int(before.get("ts", 0)) + 1)
        state["progress"][doc] = dict(remote)
        state["faults"] = {"delay_ms": 2300}
        s.state.write_text(json.dumps(state))
    after = resume(s, SMART, 20, "2900:DOWN;6200:DOWN;6600:DOWN;9000:QUIT", between=slow_newer_remote)
    # The owned SecureHttpClient polls the abort while the bridge runs (as the device client polls
    # during TLS reads), so the press stops the GET in flight: the killed bridge may log nothing.
    s.need([q["method"] for q in after] in ([], ["GET"]), f"woken requests {after}")
    s.need("Comparing with BookOrbit after the resume" in woken_log(s), "the compare never started")
    log = woken_log(s)
    s.need("Compare done: stopped by input" in log, "the press during the GET did not stop the compare")
    s.need("Resume compare: moving to BookOrbit" not in log, "the reader moved to the remote under the press")
    # Three page turns after the compare (the interrupting press, handed back at once, plus the two
    # scripted later), whatever the chapter layout of this build.
    tail = log.split("Compare done: stopped by input", 1)[-1]
    renders = [int(m) for m in re.findall(r"^\[(\d+)\] \[DBG\] \[ERS\] Rendered page in", tail, re.M)]
    done = re.search(r"^\[(\d+)\] \[INF\] \[BOResume\] Compare done: stopped by input", log, re.M)
    s.need(len(renders) == 3, f"page turns after the compare: {len(renders)} (want 3; the press lost?)")
    s.need(done is not None and renders and renders[0] - int(done.group(1)) < 500,
           "the interrupting press was not turned right after the compare")
    pb = s.progress_bin() or {}
    s.need((pb.get("spine"), pb.get("page")) != (before.get("spine"), before.get("page")) and pb.get("spine") != 8,
           f"the page turns did not move from {before}, got {pb}")
    s.need(pb.get("ts", 0) > remote.get("timestamp", 0), f"the user's move is not the newest event: {pb} vs {remote}")
    s.need(s.server_record() == remote, f"server record changed while awake: {s.server_record()}")


def scenario_resume_other_book(s: Scenario):
    """R8: Smart, 20 min asleep, state.json names another book at the wake: no compare for it."""
    shutil.copy2(BOOK, s.work / "fs_" / "different.epub")

    def other_book():
        state = json.loads((s.sd / "state.json").read_text())
        state["openEpubPath"] = "/different.epub"
        state["lastSleepFromReader"] = True
        (s.sd / "state.json").write_text(json.dumps(state))
    after = resume(s, SMART, 20, "6000:QUIT", between=other_book)
    s.need(after == [], f"woken requests {after}")
    log = woken_log(s)
    s.need("not the book that slept" in log and "compare armed" not in log, "compare armed for another book")
    s.need("Entering activity: EpubReader" in log, "the other book did not open")


def scenario_resume_quick(s: Scenario):
    """R9: Smart with the Quick Resume sleep screen, 20 min asleep: the kept frame, then one compare."""
    s.settings(sleepScreen=6)
    after = resume(s, SMART, 20, "6000:QUIT")
    s.need([q["method"] for q in after] == ["GET"], f"woken requests {after}")
    log = woken_log(s)
    s.need("Comparing with BookOrbit after the resume" in log, "no compare after a Quick Resume")
    head = log.split("Comparing with BookOrbit after the resume", 1)[0]
    s.need("[ERS] Page render" not in head, "the Quick Resume frame was re-rendered before the compare")


def scenario_resume_low_heap(s: Scenario):
    """R10: Smart, 20 min asleep, a fixture heap of 50,000 bytes: the compare refuses before the radio
    (no request) and leaves a resume receipt with the heap it saw; the sleep sync before it uploaded."""
    # Static figures for the whole run: enough for the sleep sync's per-request TLS gate
    # (35,000 / 20,000), too little to start Wi-Fi under the open reader.
    s.settings(readingSyncMode=SMART)
    s.extra_env = {
        "CROSSPOINT_SIM_FREE_HEAP": "50000", "CROSSPOINT_SIM_MAX_ALLOC_HEAP": "30000",
        "CROSSPOINT_SIM_INPUT_SCRIPT": READING + ";9000:ENTER;30000:QUIT",
        "CROSSPOINT_SIM_INPUT_SCRIPT_AFTER_WAKE": "6000:QUIT",
        "CROSSFADE_SIM_BUTTON_SLEEP_US": str(20 * MINUTE_US),
    }
    s.start(divisor=None)
    s.wait()
    s.common()
    s.uploaded()
    tr = s.traces()
    after = s.requests_after(float(tr[0]["t"])) if tr else []
    s.need(after == [], f"woken requests {after}")
    log = woken_log(s)
    s.need("Compare not started: 50000 bytes free" in log, "no heap refusal logged")
    resume = [r for r in s.receipts() if r.get("t") == "resume"]
    s.need(len(resume) == 1 and resume[0].get("wifi") == "-/0ms" and resume[0].get("bo") == "-"
           and resume[0].get("heap", "").startswith("50000/30000/"), f"resume receipt {resume}")


# ---- Aggressive quiet hours (02:00-08:00 local) ---------------------------------------------------
def quiet(s: Scenario, hh, mm, enabled=1, mode=AGGRESSIVE, extra=None):
    s.settings(readingSyncMode=mode, aggressiveQuietHours=enabled, clockUtcOffsetQ=UTC8)
    s.extra_env = {"CROSSFADE_SIM_UTC_NOW": str(local_utc8(hh, mm)), **(extra or {})}


def scenario_quiet_moved(s: Scenario):
    """Q1: sleep at 01:20 with a failed upload: the 02:20 wake moves to 08:00, uploads once, then hourly."""
    quiet(s, 1, 20)
    s.faults({"offline_requests": 1})  # the sleep sync fails: the position stays pending overnight
    s.run(divisor=24_000, max_wakes=2).common()
    r, tr = s.receipts(), s.traces()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer"], f"triggers {s.triggers()}")
    first = int(tr[0]["armed_us"]) if tr else 0
    # 08:00 minus the sleep's local time (01:20 plus the seconds the boot and reading took).
    s.need(23_940 * 1_000_000 <= first <= 24_000 * 1_000_000, f"the 02:20 wake must move to 08:00: armed {first}")
    s.need([int(t["armed_us"]) for t in tr[1:2]] == [HOUR_US], f"then the hourly cadence: {tr}")
    if len(r) == 4:
        s.need(r[1].get("bo") == "retry" and r[1].get("quiet") == "moved", f"sleep receipt {r[1]}")
        s.need(r[2].get("bo") == "ok" and "quiet" not in r[2] and r[2].get("next") == "3600s", f"08:00 wake {r[2]}")
        s.need(r[3].get("bo") == "ok" and r[3].get("next") == "3600s", f"09:00 wake {r[3]}")
    puts = [q for q in s.requests() if q["method"] == "PUT"]
    s.need(len(puts) == 1, f"the pending position is uploaded exactly once, at 08:00: {len(puts)} PUTs")
    s.uploaded()


def scenario_quiet_inside(s: Scenario):
    """Q2: a timer armed with the switch off lands at 02:21 after it was turned on: no traffic until 08:22."""
    quiet(s, 1, 21, enabled=0)
    s.start(divisor=2400, max_wakes=2)
    path = s.sd / "crossfade-settings.json"
    if s.wait_for(lambda: len(s.traces()) >= 1, "the first armed sleep"):
        data = json.loads(path.read_text())
        data["aggressiveQuietHours"] = 1
        path.write_text(json.dumps(data))
    s.wait()
    s.common()
    s.uploaded()
    r, tr = s.receipts(), s.traces()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer"], f"triggers {s.triggers()}")
    s.need(tr[:1] and int(tr[0]["armed_us"]) == HOUR_US, f"switch off at the sleep: one hour, unmoved: {tr}")
    skip = r[2] if len(r) > 2 else {}
    s.need(skip.get("quiet") == "night" and skip.get("bo") == "-" and skip.get("wifi") == "-/0ms",
           f"the 02:21 wake syncs nothing: {skip}")
    second = int(tr[1]["armed_us"]) if len(tr) > 1 else 0
    # The rest of the window (08:00 - 02:21 = 20,340 s, minus the boot and reading seconds) plus 1/16
    # of it and one minute for a fast RTC timer: never the plain hour.
    s.need(21_640 * 1_000_000 <= second <= 21_672 * 1_000_000, f"the skipped wake re-arms for 08:00: {second}")
    if len(r) == 4:
        s.need(r[3].get("bo") == "ok" and "quiet" not in r[3], f"08:00 wake {r[3]}")
    after_sleep = [q for q in s.requests() if tr and q["t"] > float(tr[0]["t"])]
    s.need(len([q for q in after_sleep if q["method"] == "GET"]) == 1,
           f"one GET, from the 08:00 wake only: {[(q['method'], q['path']) for q in after_sleep]}")


def scenario_quiet_no_clock(s: Scenario):
    """Q3: the switch on and the RTC unset on every timer wake: no traffic, the hourly cadence goes on."""
    quiet(s, 12, 0, extra={"CROSSFADE_SIM_RTC_LOST_AT_TIMER": "1"})
    s.run(max_wakes=2).common()
    s.uploaded()
    r, tr = s.receipts(), s.traces()
    s.need(s.triggers() == ["boot", "sleep", "timer", "timer"], f"triggers {s.triggers()}")
    s.need([int(t["armed_us"]) for t in tr[:3]] == [HOUR_US] * 3, f"one safe check per hour, no faster: {tr}")
    for rec in r[2:]:
        s.need(rec.get("quiet") == "clock" and rec.get("bo") == "-" and rec.get("wifi") == "-/0ms",
               f"no network without a trusted clock: {rec}")
    s.need(not s.requests_after(float(tr[0]["t"])) if tr else False,
           "no request, and no time-sync Wi-Fi, after the sleep")


def scenario_quiet_off_at_night(s: Scenario):
    """Q4: Aggressive with the switch off is unchanged at night: the 02:30 wake syncs on the hour."""
    quiet(s, 1, 30, enabled=0)
    s.run(max_wakes=2).common()
    r, tr = s.receipts(), s.traces()
    s.need([int(t["armed_us"]) for t in tr[:2]] == [HOUR_US] * 2, f"trace {tr}")
    s.need(all(rec.get("bo") == "ok" and "quiet" not in rec for rec in r[2:]) and len(r) == 4, f"receipts {r}")


def scenario_quiet_smart(s: Scenario):
    """Q5: Smart ignores the switch: a failed 01:50 upload still retries at 02:20 and uploads then."""
    quiet(s, 1, 50, mode=SMART)
    s.faults({"offline_requests": 1})
    s.run(max_wakes=3).common()
    r, tr = s.receipts(), s.traces()
    s.need([t["action"] for t in tr] == ["timer", "unarmed"] and int(tr[0]["armed_us"]) == RETRY_US[0],
           f"the 30 min retry, unmoved: {tr}")
    s.need(len(r) == 3 and r[2].get("bo") == "ok" and all("quiet" not in rec for rec in r), f"receipts {r}")
    s.uploaded()


def scenario_quiet_resume(s: Scenario):
    """Q6: the switch on, 03:00: a 20 min power-button resume still compares (one GET)."""
    quiet(s, 3, 0)
    after = resume(s, AGGRESSIVE, 20, "6000:QUIT")
    s.uploaded()
    s.need([q["method"] for q in after] == ["GET"], f"woken requests {after}")
    sleep = s.receipts()[1] if len(s.receipts()) > 1 else {}
    s.need(sleep.get("quiet") == "moved", f"the 04:00 timer of that sleep moves to 08:00: {sleep}")


SCENARIOS = {
    "S1": scenario_cadence, "S2": scenario_retry, "S3": scenario_low_memory, "S4": scenario_off,
    "S5": scenario_no_wifi, "S6": scenario_24h, "S7": scenario_corrupt_state, "S8": scenario_corrupt_wifi, "S9": scenario_legacy_only, "S10": scenario_corrupt_legacy,
    "M1": scenario_migrate_off, "M2": scenario_migrate_positive,
    "T1": scenario_smart_unchanged, "T2": scenario_smart_recovers, "T3": scenario_smart_exhausted,
    "T4": scenario_saver_failure,
    "R1": scenario_resume_long, "R2": scenario_resume_short, "R3": scenario_resume_saver,
    "R4": scenario_resume_input, "R5": scenario_resume_remote, "R6": scenario_resume_pending,
    "R7": scenario_resume_press_during_get, "R8": scenario_resume_other_book, "R9": scenario_resume_quick,
    "R10": scenario_resume_low_heap,
    "Q1": scenario_quiet_moved, "Q2": scenario_quiet_inside, "Q3": scenario_quiet_no_clock,
    "Q4": scenario_quiet_off_at_night, "Q5": scenario_quiet_smart, "Q6": scenario_quiet_resume,
}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--program", type=Path, default=sim_smoke.PROGRAM)
    ap.add_argument("--video-driver", default="dummy")
    ap.add_argument("--timeout", type=int, default=90)
    ap.add_argument("--keep", help="artifact directory (default: a new temp dir, kept)")
    ap.add_argument("--only", help="comma-separated scenario names, e.g. S1,S7")
    ap.add_argument("--base-font", type=Path, default=os.environ.get("ORBITINK_KAI_REFERENCE") or None,
                    help=f"the verified {BASE_FONT}, seeded on every card (default: $ORBITINK_KAI_REFERENCE)")
    args = ap.parse_args()
    if args.base_font and not Path(args.base_font).is_file():
        print(f"[periodic] FAIL: no font at {args.base_font}")
        return 1
    if not args.no_build:
        pio = sim_smoke.find_pio()
        cmd = [pio, "run", "-e", sim_smoke.PIOENV] if pio else [sys.executable, "-m", "platformio", "run", "-e",
                                                                 sim_smoke.PIOENV]
        if subprocess.run(cmd, cwd=REPO_ROOT).returncode != 0:
            print("[periodic] FAIL: simulator build failed")
            return 1
    if not args.program.exists():
        print(f"[periodic] FAIL: no simulator binary at {args.program}")
        return 1

    root = Path(args.keep) if args.keep else Path(tempfile.mkdtemp(prefix="crossfade-sim-periodic-"))
    root.mkdir(parents=True, exist_ok=True)
    print(f"[periodic] artifacts: {root}")
    names = args.only.split(",") if args.only else list(SCENARIOS)
    failures = []
    for name in names:
        s = Scenario(root, name, args)
        SCENARIOS[name](s)
        print(f"[periodic:{name}] {'OK' if not s.failures else 'FAIL'}: {SCENARIOS[name].__doc__.strip()}")
        for line in s.receipts_path.read_text().splitlines() if s.receipts_path.exists() else []:
            print(f"    receipt  {line}")
        failures += s.failures
    for f in failures:
        print(f"[periodic] FAIL: {f}")
    print(f"[periodic] {'PASS' if not failures else 'FAIL'}: {len(names)} scenario(s), {len(failures)} failure(s)")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
