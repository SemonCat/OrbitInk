#pragma once

// src/ view of the X3 low-battery guard (lib/hal/X3BatteryGuard.h). Main task
// only. Permissive no-ops on X4 and in the simulator, which replaces lib/hal.
namespace LowBatteryGuard {
// Every X3 boot path, after gpio/powerManager begin and before SD, display,
// tilt sensor, clock or WiFi. Bounded (INITCOMP wait, CONFIG UPDATE recovery).
// True: SYSDWN, FD or critical voltage -- go straight back to deep sleep.
bool checkAtBoot();
// Fresh read before deep sleep, under RenderLock; skipped mid capacity load.
void checkBeforeSleep();
// Awake re-evaluation from loop(); rate-limited, never waits for a render.
void poll();

// Automatic WiFi sync (open, close, sleep, periodic timer): trusted Normal only.
bool unattendedAllowed();
// Critical: no further work at all, the radio included, and no prompt render.
bool critical();
// Low (or Critical) and not charging: save progress early, show the prompt.
bool warning();
}  // namespace LowBatteryGuard
