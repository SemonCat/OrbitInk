#include "SyncQuietHours.h"

#include <HalClock.h>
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

uint64_t sleepDelayMicros(const uint64_t delayMicros) {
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

ProgressSyncSchedule::QuietWake checkTimerWake() {
  using ProgressSyncSchedule::QuietWake;
  if (!active()) return QuietWake::Run;
  halClock.begin();
  const auto wake =
      ProgressSyncSchedule::quietTimerWake(SETTINGS.readingSyncMode, SETTINGS.aggressiveQuietHours, readClock());
  if (wake == QuietWake::InsideHours) {
    LOG_INF("Quiet", "Timer wake inside 02:00-08:00: no sync");
    ProgressSyncReceipt::noteQuiet(ProgressSyncReceipt::Quiet::Night);
  } else if (wake == QuietWake::NoClock) {
    LOG_INF("Quiet", "Timer wake without a trusted clock: no sync");
    ProgressSyncReceipt::noteQuiet(ProgressSyncReceipt::Quiet::NoClock);
  }
  return wake;
}

uint64_t skippedWakeDelayMicros(const ProgressSyncSchedule::QuietWake wake, const uint64_t delayMicros) {
  if (delayMicros == 0) return 0;
  return ProgressSyncSchedule::quietSkippedWakeDelayMicros(wake, SETTINGS.readingSyncMode,
                                                           SETTINGS.aggressiveQuietHours, delayMicros, readClock());
}

}  // namespace SyncQuietHours
