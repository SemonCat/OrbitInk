#include "SyncQuietHours.h"

#include <HalClock.h>
#include <HalPowerManager.h>
#include <Logging.h>

#include "CrossPointSettings.h"
#include "ProgressSyncReceipt.h"

namespace SyncQuietHours {

bool active() {
  return ProgressSyncSchedule::quietHoursApply(SETTINGS.readingSyncMode, SETTINGS.aggressiveQuietHours);
}

ProgressSyncSchedule::LocalClock readClock() {
  ProgressSyncSchedule::LocalClock clock;
  clock.offsetQ = SETTINGS.clockUtcOffsetQ;
  uint64_t seconds = 0;
  clock.trusted = halClock.isAvailable() && halClock.getEpochSeconds(seconds);
  clock.utcSeconds = clock.trusted ? seconds : 0;
  return clock;
}

namespace {
void remember(const uint64_t cadenceMicros, const uint8_t earlyRearms) {
  HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_QUIET,
                                   active() && cadenceMicros != 0
                                       ? ProgressSyncSchedule::encodeQuiet(cadenceMicros, earlyRearms)
                                       : 0);
}
}  // namespace

uint64_t sleepDelayMicros(const uint64_t delayMicros) {
  remember(delayMicros, 0);
  if (!active() || delayMicros == 0) return delayMicros;
  const uint64_t delay = ProgressSyncSchedule::quietSleepDelayMicros(
      SETTINGS.readingSyncMode, SETTINGS.aggressiveQuietHours, delayMicros, readClock());
  if (delay != delayMicros) {
    LOG_INF("Quiet", "Next sync would fall in 02:00-08:00: timer moved to 08:00 (%llu s)",
            static_cast<unsigned long long>(delay / ProgressSyncSchedule::MICROS_PER_SECOND));
    ProgressSyncReceipt::noteQuiet(ProgressSyncReceipt::Quiet::Moved);
  }
  return delay;
}

TimerCheck checkTimerWake() {
  using ProgressSyncSchedule::QuietWake;
  TimerCheck check;
  if (!active()) return check;
  halClock.begin();
  check.clock = readClock();
  check.earlyRearms =
      ProgressSyncSchedule::decodeQuiet(HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_QUIET)).earlyRearms;
  check.wake = ProgressSyncSchedule::quietTimerWake(SETTINGS.readingSyncMode, SETTINGS.aggressiveQuietHours,
                                                    check.clock);
  if (check.wake == QuietWake::InsideHours) {
    LOG_INF("Quiet", "Timer wake inside 02:00-08:00: no sync");
    ProgressSyncReceipt::noteQuiet(ProgressSyncReceipt::Quiet::Night);
  } else if (check.wake == QuietWake::NoClock) {
    LOG_INF("Quiet", "Timer wake without a trusted clock: no sync");
    ProgressSyncReceipt::noteQuiet(ProgressSyncReceipt::Quiet::NoClock);
  }
  return check;
}

uint64_t skippedWakeDelayMicros(const TimerCheck& check, const uint64_t delayMicros) {
  using ProgressSyncSchedule::QuietWake;
  // Consecutive in-window wakes are counted (an untrusted or outside sample resets the count).
  remember(delayMicros,
           check.wake == QuietWake::InsideHours ? ProgressSyncSchedule::nextEarlyRearms(check.earlyRearms) : 0);
  if (delayMicros == 0) return 0;
  return ProgressSyncSchedule::quietSkippedWakeDelayMicros(check.wake, SETTINGS.readingSyncMode,
                                                           SETTINGS.aggressiveQuietHours, delayMicros, check.clock,
                                                           check.earlyRearms);
}

}  // namespace SyncQuietHours
