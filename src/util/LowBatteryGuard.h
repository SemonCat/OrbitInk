#pragma once

// src/ view of the X3 low-battery guard (lib/hal/X3BatteryGuard.h). Main task
// only. Permissive no-ops on X4 and in the simulator, which replaces lib/hal.
namespace LowBatteryGuard {
// Every X3 boot path, after gpio/powerManager begin and before SD, display,
// tilt sensor, clock or WiFi. Bounded (INITCOMP wait, CONFIG UPDATE recovery).
// True: SYSDWN, FD or critical voltage -- go straight back to deep sleep.
bool checkAtBoot();
// Fresh read before deep sleep or after a sync's radio teardown; skipped mid
// capacity load. rendering: the render task exists, so take RenderLock (the
// headless timer path has none and must not).
void recheck(bool rendering);
// Awake re-evaluation from loop(); rate-limited, never waits for a render.
void poll();
// Make the next poll() read at once (an automatic sync just used the radio).
void pollSoon();

// Automatic WiFi sync (open, close, sleep, periodic timer): trusted Normal only.
bool unattendedAllowed();
// Critical: no further work at all, the radio included, and no prompt render.
bool critical();
// Low (or Critical) and not charging: save progress early, show the prompt.
bool warning();
}  // namespace LowBatteryGuard
