#pragma once

#include <cstdint>

#include "ProgressSyncSchedule.h"

// Device side of the Aggressive mode's quiet hours ("aggressiveQuietHours", Settings > System >
// "02:00-08:00 暫停定期同步"). The policy is ProgressSyncSchedule's quiet-hours section; this
// supplies the settings and a fresh RTC reading. When the switch does not apply (Saver, Smart, or
// Aggressive with it off) every call returns its input unchanged without touching the clock.
namespace SyncQuietHours {

// Aggressive with the switch on. Settings only, no clock read.
bool active();

// A fresh RTC reading with the status bar clock's offset. Untrusted when the board has no RTC, it
// does not answer, its oscillator stopped, or it holds no 2024-2099 date (HalClock::getEpochSeconds()).
ProgressSyncSchedule::LocalClock readClock();

// Every sleep that has its settings (interactive, rejected press, a timer wake that synced): what
// the mode would arm, moved to 08:00 if it would land inside the window. Notes a moved timer in the
// sync receipt, and rewrites RTC_QUIET: the unmoved cadence with no early re-arms counted, or 0
// when the switch does not apply or nothing is armed.
uint64_t sleepDelayMicros(uint64_t delayMicros);

// What a timer wake found: the outcome and the one clock sample it was decided on, with the early
// re-arms RTC memory counted so far.
struct TimerCheck {
  ProgressSyncSchedule::QuietWake wake = ProgressSyncSchedule::QuietWake::Run;
  ProgressSyncSchedule::LocalClock clock;
  uint8_t earlyRearms = 0;
};

// A timer wake, after the stores load and before any retry bookkeeping or network. Starts the RTC
// driver itself when the switch applies (the timer path has not) and reads the clock once. Notes a
// skip in the receipt.
TimerCheck checkTimerWake();

// The timer a wake that checkTimerWake() skipped arms instead of syncing, from that same sample (no
// second clock read). Rewrites RTC_QUIET with the cadence and the early re-arm count.
uint64_t skippedWakeDelayMicros(const TimerCheck& check, uint64_t delayMicros);

}  // namespace SyncQuietHours
