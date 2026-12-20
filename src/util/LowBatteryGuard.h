#pragma once

// src/ view of the X3 low-battery guard (lib/hal/X3BatteryGuard.h). Main task
// only. Permissive no-ops on X4 and in the simulator, which replaces lib/hal; the X4C adds only the
// read-only voltage check for timer wakes and background work (backgroundAllowed()).
namespace LowBatteryGuard {
// Every X3 boot path, after gpio/powerManager begin and before SD, display,
// tilt sensor, clock or WiFi. Bounded (INITCOMP wait, CONFIG UPDATE recovery).
// True: SYSDWN, FD or critical voltage -- go straight back to deep sleep.
bool checkAtBoot();
// Timer wake only, right after checkAtBoot() (still before SD and radio). X4C: one fresh read-only
// CW2017 voltage check that unattendedAllowed() and recheck() then use for this headless run.
// X3 and the simulator: nothing (checkAtBoot() already read the X3 gauge).
void checkTimerWake();
// Fresh read before deep sleep or after a sync's radio teardown; skipped mid
// capacity load. rendering: the render task exists, so take RenderLock (the
// headless timer path has none and must not).
void recheck(bool rendering);
// Awake re-evaluation from loop(); rate-limited, never waits for a render.
void poll();
// Make the next poll() read at once (an automatic sync just used the radio).
void pollSoon();

// Automatic WiFi sync (open, close, sleep, periodic timer): trusted Normal only. On an X4C timer
// wake also the fresh CW2017 check made by checkTimerWake()/recheck() for that headless run.
bool unattendedAllowed();
// New unattended work beyond the open/close/sleep events -- a timer wake's re-arm and the resume
// compare: unattendedAllowed() plus, on the X4C, a fresh read-only CW2017 voltage check
// (HalPowerManager::unattendedBatteryCheck()). Low, implausible or unreadable: refused.
bool backgroundAllowed();
// Critical: no further work at all, the radio included, and no prompt render.
bool critical();
// Low (or Critical) and not charging: save progress early, show the prompt.
bool warning();
}  // namespace LowBatteryGuard
