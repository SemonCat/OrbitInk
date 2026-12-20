// Aggressive quiet hours (02:00-08:00 device-local): the pure policy in ProgressSyncSchedule.h, the
// settings parse, and the source routes that apply it on the device. The adapter itself runs in
// QuietHoursFlowTest.cpp; the real RTC drivers of both SDKs in QuietClockSdkTest.cpp.
#include <ArduinoJson.h>
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <vector>

#include "ProgressSyncReceipt.h"
#include "ProgressSyncSchedule.h"

namespace {
using namespace ProgressSyncSchedule;

constexpr uint64_t SEC = 1000000ULL;
constexpr uint64_t MIN = 60 * SEC;
constexpr uint64_t HOUR = 60 * MIN;
constexpr uint8_t UTC0 = 48, UTC8 = 80;
// 2026-12-20 00:00:00 UTC.
constexpr uint64_t DAY0 = 1797724800ULL;

// The UTC second that reads as hh:mm:ss local time on that day, for a biased quarter-hour offset.
uint64_t utcFor(int hh, int mm, int ss, uint8_t offsetQ) {
  const int64_t local = hh * 3600 + mm * 60 + ss;
  return static_cast<uint64_t>(static_cast<int64_t>(DAY0) + local - clockOffsetSeconds(offsetQ));
}
LocalClock at(int hh, int mm, int ss = 0, uint8_t offsetQ = UTC8) {
  return LocalClock{true, utcFor(hh, mm, ss, offsetQ), offsetQ};
}
LocalClock unknown() { return LocalClock{false, 0, UTC8}; }

uint64_t moved(uint64_t delay, LocalClock clock) { return quietSleepDelayMicros(Aggressive, 1, delay, clock); }
uint64_t cadence(uint8_t interval) { return intervalMicros(interval); }

std::string source(const char* path) {
  std::ifstream file(std::string(REPO_ROOT) + path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

std::string between(const std::string& text, const std::string& from, const std::string& to) {
  const auto a = text.find(from);
  if (a == std::string::npos) return {};
  const auto b = text.find(to, a + from.size());
  return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

// --- Local time ------------------------------------------------------------------------------------

TEST(QuietHours, LocalTimeIsTheStatusBarClocksUtcPlusQuarterHourOffset) {
  EXPECT_EQ(localSecondOfDay(utcFor(2, 0, 0, UTC8), UTC8), 2U * 3600U);
  EXPECT_EQ(localSecondOfDay(DAY0, UTC8), 8U * 3600U) << "UTC midnight is 08:00 at UTC+8";
  EXPECT_EQ(localSecondOfDay(DAY0 - 1, UTC0), SECONDS_PER_DAY - 1) << "23:59:59, the second before midnight";
  EXPECT_EQ(localSecondOfDay(DAY0, UTC0), 0U) << "midnight";
  // Fractional offsets: UTC+5:45 (Nepal), UTC+9:30, UTC-3:30; and the two ends of the range.
  EXPECT_EQ(localSecondOfDay(DAY0, 48 + 23), 5U * 3600U + 45U * 60U);
  EXPECT_EQ(localSecondOfDay(DAY0, 48 + 38), 9U * 3600U + 30U * 60U);
  EXPECT_EQ(localSecondOfDay(DAY0, 48 - 14), 20U * 3600U + 30U * 60U) << "the previous evening";
  EXPECT_EQ(localSecondOfDay(DAY0, 0), 12U * 3600U) << "UTC-12";
  EXPECT_EQ(localSecondOfDay(DAY0, 104), 14U * 3600U) << "UTC+14";
  EXPECT_EQ(localSecondOfDay(DAY0, 200), 14U * 3600U) << "a corrupt offset is clamped like formatTime()";
}

TEST(QuietHours, TheWindowIsTwoOClockInclusiveToEightOClockExclusive) {
  EXPECT_FALSE(inQuietWindow(2 * 3600 - 1)) << "01:59:59";
  EXPECT_TRUE(inQuietWindow(2 * 3600)) << "02:00:00";
  EXPECT_TRUE(inQuietWindow(8 * 3600 - 1)) << "07:59:59";
  EXPECT_FALSE(inQuietWindow(8 * 3600)) << "08:00:00";
  EXPECT_FALSE(inQuietWindow(0));
  EXPECT_FALSE(inQuietWindow(SECONDS_PER_DAY - 1));
}

// --- At a sleep ------------------------------------------------------------------------------------

TEST(QuietHours, ANextWakeOnEitherBoundarySecondMovesOnlyWhenInside) {
  // Sleep at 01:00:00, hourly cadence: the next wake is 02:00:00 + delta.
  EXPECT_EQ(moved(HOUR - SEC, at(1, 0)), HOUR - SEC) << "wake 01:59:59: not moved";
  EXPECT_EQ(moved(HOUR, at(1, 0)), 7 * HOUR) << "wake 02:00:00: moved to 08:00";
  // Sleep at 07:00:00: 07:59:59 is inside (moved by one second), 08:00:00 is not.
  EXPECT_EQ(moved(HOUR - SEC, at(7, 0)), HOUR) << "wake 07:59:59: moved to 08:00:00";
  EXPECT_EQ(moved(HOUR, at(7, 0)), HOUR) << "wake 08:00:00: not moved";
  EXPECT_EQ(moved(HOUR + SEC, at(7, 0)), HOUR + SEC);
}

TEST(QuietHours, EveryCadenceAcrossMidnightLandsOutsideTheWindowAndNeverEarlier) {
  // For each cadence and each sleep time in 15-minute steps around the clock: the armed delay is
  // never shorter than the cadence, the wake never falls in the window, and a move ends exactly
  // at 08:00:00 local.
  for (uint8_t interval = Minutes30; interval <= Hours24; ++interval) {
    for (int quarter = 0; quarter < 96; ++quarter) {
      const auto clock = at(quarter / 4, (quarter % 4) * 15, 7);
      const uint64_t base = cadence(interval);
      const uint64_t armed = moved(base, clock);
      EXPECT_GE(armed, base) << int(interval) << " q" << quarter << ": never brought forward";
      const uint32_t now = localSecondOfDay(clock.utcSeconds, clock.offsetQ);
      const uint64_t wakeMicros = (static_cast<uint64_t>(now) * SEC + armed) % (SECONDS_PER_DAY * SEC);
      EXPECT_FALSE(inQuietWindow(static_cast<uint32_t>(wakeMicros / SEC))) << int(interval) << " q" << quarter;
      if (armed != base) {
        EXPECT_EQ(wakeMicros, 8 * HOUR) << "a moved wake is 08:00:00 exactly";
        EXPECT_LT(armed - base, 6 * HOUR) << "moved by less than the window";
      }
    }
  }
  // Concrete cross-midnight cases (UTC+8).
  EXPECT_EQ(moved(cadence(Hours6), at(23, 30)), 8 * HOUR + 30 * MIN) << "23:30 + 6 h = 05:30 -> 08:00";
  EXPECT_EQ(moved(cadence(Hours3), at(23, 30)), 8 * HOUR + 30 * MIN) << "23:30 + 3 h = 02:30 -> 08:00";
  EXPECT_EQ(moved(cadence(Hour1), at(23, 30)), HOUR) << "00:30: unchanged";
  EXPECT_EQ(moved(cadence(Hours12), at(23, 30)), 12 * HOUR) << "11:30: unchanged";
  EXPECT_EQ(moved(cadence(Minutes30), at(1, 45)), 6 * HOUR + 15 * MIN) << "02:15 -> 08:00";
  EXPECT_EQ(moved(cadence(Hours24), at(3, 0)), 29 * HOUR) << "a sleep at 03:00: tomorrow 03:00 -> 08:00";
  EXPECT_EQ(moved(cadence(Hours24), at(8, 0)), 24 * HOUR) << "tomorrow 08:00 is already outside";
  EXPECT_EQ(moved(cadence(Hours24), at(1, 59, 59)), 24 * HOUR);
  EXPECT_EQ(moved(cadence(Hours24), at(2, 0)), 30 * HOUR);
  static_assert(30ULL * 3600ULL * 1000000ULL > 0xFFFFFFFFULL, "the longest move needs uint64_t microseconds");
}

TEST(QuietHours, CrossMidnightUsesTheCurrentTimeZone) {
  // The same UTC instant, 17:30 UTC: 01:30 at UTC+8 (02:30 wake: moved), 17:30 at UTC+0 (unchanged),
  // 23:15 at UTC+5:45 (a 3 h wake at 02:15: moved).
  const uint64_t utc = DAY0 + 17 * 3600 + 30 * 60;
  EXPECT_EQ(moved(HOUR, LocalClock{true, utc, UTC8}), 6 * HOUR + 30 * MIN);
  EXPECT_EQ(moved(HOUR, LocalClock{true, utc, UTC0}), HOUR);
  EXPECT_EQ(moved(3 * HOUR, LocalClock{true, utc, 48 + 23}), 8 * HOUR + 45 * MIN);
  EXPECT_EQ(moved(HOUR, LocalClock{true, utc, 48 - 14}), HOUR) << "UTC-3:30 is 14:00 there";
}

TEST(QuietHours, OnlyAggressiveWithTheSwitchOnIsAffected) {
  const auto night = at(1, 30);
  for (uint8_t mode = Saver; mode < ModeCount; ++mode) {
    for (uint8_t quiet = 0; quiet <= 2; ++quiet) {
      const bool applies = mode == Aggressive && quiet == 1;
      EXPECT_EQ(quietHoursApply(mode, quiet), applies);
      EXPECT_EQ(quietSleepDelayMicros(mode, quiet, HOUR, night), applies ? 6 * HOUR + 30 * MIN : HOUR)
          << int(mode) << "/" << int(quiet);
      EXPECT_EQ(quietTimerWake(mode, quiet, at(3, 0)), applies ? QuietWake::InsideHours : QuietWake::Run);
      EXPECT_EQ(quietTimerWake(mode, quiet, unknown()), applies ? QuietWake::NoClock : QuietWake::Run);
    }
  }
  // Smart's retry delays at night are untouched (30 min, 2 h, 6 h), whatever the switch says.
  for (uint8_t attempts = 0; attempts < MAX_RETRY_ATTEMPTS; ++attempts) {
    const uint64_t retry = sleepDelayMicros(Smart, Hour1, 2, Pending{true, attempts});
    EXPECT_EQ(quietSleepDelayMicros(Smart, 1, retry, night), retry);
  }
  EXPECT_EQ(quietSleepDelayMicros(Aggressive, 1, 0, night), 0u) << "nothing armed stays nothing";
}

TEST(QuietHours, AnUntrustedClockMovesNothingAtSleepAndRefusesTheNetworkAtTheWake) {
  EXPECT_EQ(moved(HOUR, unknown()), HOUR) << "the cadence is the next safe check";
  EXPECT_EQ(quietTimerWake(Aggressive, 1, unknown()), QuietWake::NoClock);
  // Re-armed at the cadence, never faster: an unknown clock cannot loop.
  for (uint8_t interval = Minutes30; interval <= Hours24; ++interval) {
    EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::NoClock, Aggressive, 1, cadence(interval), unknown(), 0),
              cadence(interval));
  }
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::NoClock, Aggressive, 1, 0, unknown(), 0), 0u);
}

// --- At a timer wake -------------------------------------------------------------------------------

TEST(QuietHours, AWakeIsRecheckedOnBothBoundarySeconds) {
  EXPECT_EQ(quietTimerWake(Aggressive, 1, at(1, 59, 59)), QuietWake::Run);
  EXPECT_EQ(quietTimerWake(Aggressive, 1, at(2, 0, 0)), QuietWake::InsideHours);
  EXPECT_EQ(quietTimerWake(Aggressive, 1, at(7, 59, 59)), QuietWake::InsideHours);
  EXPECT_EQ(quietTimerWake(Aggressive, 1, at(8, 0, 0)), QuietWake::Run);
  EXPECT_EQ(quietTimerWake(Aggressive, 1, at(0, 0, 0)), QuietWake::Run) << "midnight is outside";
}

TEST(QuietHours, AnEarlyWakeReArmsForEightOClockOnceWithoutALoopOrABurst) {
  // A timer moved to 08:00 at 01:20 (6 h 40 min) on an RTC slow clock 5 % fast wakes at 07:40.
  const uint64_t armed = moved(HOUR, at(1, 20));
  ASSERT_EQ(armed, 6 * HOUR + 40 * MIN);
  const uint64_t early = armed * 95 / 100;
  const auto wakeClock = LocalClock{true, utcFor(1, 20, 0, UTC8) + early / SEC, UTC8};
  ASSERT_EQ(quietTimerWake(Aggressive, 1, wakeClock), QuietWake::InsideHours);
  const uint64_t rearm = quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, wakeClock, 0);
  // 20 min left: 20 min + 1/16 + 1 min, and on the same 5 % fast clock that lands after 08:00.
  EXPECT_EQ(rearm, 20 * MIN + 75 * SEC + MIN);
  EXPECT_GE(wakeClock.utcSeconds + rearm * 95 / 100 / SEC, utcFor(8, 0, 0, UTC8));
  // Never later than an ordinary sleep at that moment would arm (here: 1 h, 08:40).
  EXPECT_LE(rearm, moved(HOUR, wakeClock));
  // A 24 h cadence woken early keeps "08:00 today", not tomorrow.
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, 24 * HOUR, wakeClock, 0), rearm);
  // Seconds before 08:00, a 30 min cadence: the plain cadence would be 08:29; the drift re-arm wins.
  const auto lastSecond = at(7, 59, 59);
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, 30 * MIN, lastSecond, 0),
            SEC + SEC / 16 + MIN);
  // A wake right at 02:00 (armed while the clock was unknown) waits the whole window once, with
  // the drift margin: an hourly cadence from here would only be moved to exactly 08:00.
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, at(2, 0), 0),
            6 * HOUR + 6 * HOUR / 16 + MIN);
  // A cadence that already lands after 08:00, and sooner than the margin, is kept: 07:31 + 30 min
  // is 08:01, before 07:31 + 29 min * 17/16 + 1 min.
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, 30 * MIN, at(7, 31), 0), 30 * MIN);
  // One landing on 08:00:00 exactly gets the margin like a moved one.
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, 30 * MIN, at(7, 30), 0),
            30 * MIN + 30 * MIN / 16 + MIN);
}

TEST(QuietHours, EvenATenPercentFastTimerReachesEightOClockInAtMostTwoMoreWakes) {
  for (const uint64_t base : {30 * MIN, HOUR, 3 * HOUR, 24 * HOUR}) {
  for (int startMinute = 0; startMinute < 6 * 60; startMinute += 7) {
    uint64_t now = utcFor(2, 0, 0, UTC8) + startMinute * 60ULL;
    int wakes = 0;
    while (quietTimerWake(Aggressive, 1, LocalClock{true, now, UTC8}) == QuietWake::InsideHours && wakes < 10) {
      const uint64_t delay =
          quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, base, LocalClock{true, now, UTC8}, 0);
      ASSERT_GE(delay, MIN) << "never a sub-minute loop";
      now += delay * 90 / 100 / SEC;
      ++wakes;
    }
    EXPECT_LE(wakes, 2) << "start 02:00 + " << startMinute << " min, cadence " << base / MIN << " min";
    EXPECT_LT(now, utcFor(8, 0, 0, UTC8) + 25 * 60) << "and well before the next hour";
  }
  }
  // On an accurate timer one skipped wake re-arms once and lands at most 6 h/16 + 1 min after 08:00.
  for (int startMinute = 0; startMinute < 6 * 60; startMinute += 7) {
    const uint64_t now = utcFor(2, 0, 0, UTC8) + startMinute * 60ULL;
    const uint64_t delay =
        quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, LocalClock{true, now, UTC8}, 0);
    EXPECT_GE(now + delay / SEC, utcFor(8, 0, 0, UTC8));
    EXPECT_LE(now + delay / SEC, utcFor(8, 23, 30, UTC8));
  }
}

TEST(QuietHours, ASkippedWakeUsesOnlyTheSampleThatClassifiedItAndNeverUnderflows) {
  // The sample said InsideHours, but the values passed with it are not inside (a second read that
  // failed, or one taken a second after 08:00): the ordinary sleep delay, never a wrapped subtraction.
  for (const uint8_t offsetQ : {uint8_t{0}, uint8_t{48}, uint8_t{80}, uint8_t{84}, uint8_t{104}, uint8_t{255}}) {
    const LocalClock failed{false, 0, offsetQ};
    EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, failed, 0), HOUR)
        << "untrusted sample, offset " << int(offsetQ);
    for (const auto& outside :
         {at(8, 0, 1, offsetQ), at(8, 0, 0, offsetQ), at(1, 59, 59, offsetQ), at(12, 0, 0, offsetQ)}) {
      const uint64_t delay = quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, outside, 0);
      EXPECT_EQ(delay, moved(HOUR, outside)) << "outside sample, offset " << int(offsetQ);
      EXPECT_LE(delay, HOUR + 6 * HOUR) << "never more than the cadence plus the window";
    }
  }
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, at(8, 0, 1), 0), HOUR)
      << "08:00:01: an hour, not 4.5 billion seconds";
  EXPECT_EQ(quietEndWithDriftMicros(8 * 3600), 0u);
  EXPECT_EQ(quietEndWithDriftMicros(8 * 3600 + 1), 0u);
  EXPECT_EQ(quietEndWithDriftMicros(SECONDS_PER_DAY - 1), 0u);
  EXPECT_EQ(quietEndWithDriftMicros(2 * 3600 - 1), 0u);
  // Every in-window second, every offset and cadence: bounded by 08:00 plus the margin or the cadence.
  for (const uint8_t offsetQ : {uint8_t{48 - 14}, uint8_t{80}, uint8_t{48 + 23}}) {
    for (uint32_t second = 2 * 3600; second < 8 * 3600; second += 59) {
      const LocalClock c = at(second / 3600, (second / 60) % 60, second % 60, offsetQ);
      for (uint8_t interval = Minutes30; interval <= Hours24; ++interval) {
        const uint64_t delay =
            quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, cadence(interval), c, 0);
        EXPECT_GE(delay, MIN);
        EXPECT_LE(delay, 6 * HOUR + 6 * HOUR / 16 + MIN);
      }
    }
  }
}

TEST(QuietHours, AfterTwoEarlyReArmsInARowASkippedWakeBacksOffToTheCadence) {
  // An RTC stuck at 07:59:30: the drift re-arm would be 92 s, wake after wake.
  const auto stuck = at(7, 59, 30);
  const uint64_t drift = 30 * SEC + 30 * SEC / 16 + MIN;
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, stuck, 0), drift);
  EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, stuck, 1), drift);
  for (const uint8_t early : {uint8_t{2}, uint8_t{3}, uint8_t{255}}) {
    EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, HOUR, stuck, early), HOUR)
        << "the cadence, still without radio";
    EXPECT_EQ(quietSkippedWakeDelayMicros(QuietWake::InsideHours, Aggressive, 1, 24 * HOUR, stuck, early),
              24 * HOUR + 30 * SEC)
        << "a 24 h cadence from a stuck 07:59:30 still lands at 08:00, a day later";
  }
  EXPECT_EQ(QUIET_MAX_EARLY_REARMS, 2) << "the fast-timer bound above needs two";
  EXPECT_EQ(nextEarlyRearms(0), 1);
  EXPECT_EQ(nextEarlyRearms(255), 255) << "saturates";
}

TEST(QuietHours, ABlindWakeReArmsTheUnmovedCadenceAndOtherwiseExactlyWhatWasArmed) {
  // The record of the last sleep: the unmoved cadence and the early re-arms so far.
  for (uint8_t interval = Minutes30; interval <= Hours24; ++interval) {
    for (const uint8_t early : {uint8_t{0}, uint8_t{1}, uint8_t{2}, uint8_t{255}}) {
      const auto r = decodeQuiet(encodeQuiet(cadence(interval), early));
      EXPECT_TRUE(r.valid);
      EXPECT_EQ(r.cadenceMicros, cadence(interval));
      EXPECT_EQ(r.earlyRearms, early);
    }
  }
  EXPECT_EQ(encodeQuiet(0, 0), 0u) << "nothing armed, nothing remembered";
  for (const uint64_t junk : {uint64_t{0}, uint64_t{0x1234}, QUIET_RECORD_VALID, uint64_t{1} << 40,
                              (uint64_t{1800} << 32) | QUIET_RECORD_VALID | 0x10000}) {
    EXPECT_FALSE(decodeQuiet(junk).valid) << junk;
    EXPECT_EQ(blindRearmDelay(HOUR, junk), HOUR) << "no record: what was armed, as before";
  }
  // 30 min cadence deferred from 01:40 to 08:00 (6 h 20 min); the 08:00 wake cannot read the card.
  const uint64_t deferred = moved(30 * MIN, at(1, 40));
  ASSERT_EQ(deferred, 6 * HOUR + 20 * MIN);
  EXPECT_EQ(blindRearmDelay(deferred, encodeQuiet(30 * MIN, 0)), 30 * MIN) << "not another 6 h 20 min";
  // A 24 h cadence after a 92 s drift re-arm: a persistent card failure wakes daily, not every 92 s.
  EXPECT_EQ(blindRearmDelay(92 * SEC, encodeQuiet(24 * HOUR, 1)), 24 * HOUR);
  EXPECT_EQ(blindRearmDelay(0, encodeQuiet(HOUR, 0)), 0u) << "a gated (unarmed) timer stays unarmed";
  // Smart's retry accounting is untouched: skippedWakeFallback is exactly the 4701 function.
  for (uint8_t interval = Minutes30; interval <= Hours24; ++interval) {
    EXPECT_EQ(skippedWakeFallback(cadence(interval), 0).delayMicros, cadence(interval));
  }
  EXPECT_EQ(skippedWakeFallback(2 * MIN, 0).delayMicros, 2 * MIN);
  EXPECT_EQ(skippedWakeFallback(0, 0).delayMicros, 0u);
  const uint32_t tag = chainTag("/a.epub", 1800000000);
  EXPECT_EQ(skippedWakeFallback(blindRearmDelay(30 * MIN, 0), encodeRetry(tag, 0, true)).delayMicros, 120 * MIN);
}

// --- Settings --------------------------------------------------------------------------------------

TEST(QuietHours, TheSwitchIsOffUnlessStoredAsTheNumberOne) {
  const StoredNumber missing{};
  EXPECT_EQ(storedQuietHours(missing), 0) << "a file from before the switch";
  EXPECT_FALSE(quietHoursNeedResave(missing));
  EXPECT_EQ(storedQuietHours({true, true, 1}), 1);
  EXPECT_EQ(storedQuietHours({true, true, 0}), 0);
  EXPECT_FALSE(quietHoursNeedResave({true, true, 0}));
  EXPECT_FALSE(quietHoursNeedResave({true, true, 1}));
  for (const StoredNumber bad : {StoredNumber{true, true, 2}, StoredNumber{true, true, 257},
                                 StoredNumber{true, true, UINT64_MAX}, StoredNumber{true, false, UINT64_MAX}}) {
    EXPECT_EQ(storedQuietHours(bad), 0) << bad.raw;
    EXPECT_TRUE(quietHoursNeedResave(bad));
  }
  // The mode migration never touches it, and it is kept across modes (one field, read in every mode).
  const auto settings = source("/src/CrossPointSettings.cpp");
  const auto parse = between(settings, "const auto quiet = storedNumber(\"aggressiveQuietHours\");", "\n\n");
  EXPECT_NE(parse.find("aggressiveQuietHours = ProgressSyncSchedule::storedQuietHours(quiet);"), std::string::npos);
  EXPECT_NE(parse.find("if (ProgressSyncSchedule::quietHoursNeedResave(quiet)) needsResave = true;"),
            std::string::npos);
  const auto header = source("/src/CrossPointSettings.h");
  EXPECT_NE(header.find("uint8_t aggressiveQuietHours = 0;"), std::string::npos) << "off by default";
  // storedNumber() reads only unsigned JSON integers as numeric: a boolean, a string or a negative
  // number is not numeric and so reads as off.
  EXPECT_NE(settings.find("n.numeric = value.is<uint64_t>();"), std::string::npos);
}

TEST(QuietHours, LegacyAndMalformedSettingsFilesReadAsOff) {
  // CrossPointSettings::fromJson()'s storedNumber() over real ArduinoJson documents (the expression
  // the previous test pins in the source), then storedQuietHours().
  const auto read = [](const char* json) {
    JsonDocument doc;
    EXPECT_EQ(deserializeJson(doc, json), DeserializationError::Ok) << json;
    const JsonVariantConst value = doc["aggressiveQuietHours"];
    StoredNumber n;
    n.present = !value.isNull();
    n.numeric = value.is<uint64_t>();
    n.raw = n.numeric ? value.as<uint64_t>() : UINT64_MAX;
    return std::pair{storedQuietHours(n), quietHoursNeedResave(n)};
  };
  EXPECT_EQ(read(R"({"readingSyncMode":2})"), std::pair(uint8_t{0}, false)) << "a file from before the switch";
  EXPECT_EQ(read(R"({"aggressiveQuietHours":1})"), std::pair(uint8_t{1}, false));
  EXPECT_EQ(read(R"({"aggressiveQuietHours":0})"), std::pair(uint8_t{0}, false));
  for (const char* bad : {R"({"aggressiveQuietHours":true})", R"({"aggressiveQuietHours":"1"})",
                          R"({"aggressiveQuietHours":1.5})", R"({"aggressiveQuietHours":-1})",
                          R"({"aggressiveQuietHours":2})", R"({"aggressiveQuietHours":257})",
                          R"({"aggressiveQuietHours":[1]})"}) {
    EXPECT_EQ(read(bad), std::pair(uint8_t{0}, true)) << bad;
  }
  EXPECT_EQ(read(R"({"aggressiveQuietHours":null})"), std::pair(uint8_t{0}, false));
}

TEST(QuietHours, OneToggleShownOnlyInAggressiveOnTheDeviceAndTheWebPage) {
  const auto list = source("/src/SettingsList.h");
  EXPECT_NE(list.find("fn(SettingInfo::Toggle(StrId::STR_SYNC_QUIET_HOURS, &CrossPointSettings::aggressiveQuietHours,\n"
                      "                         \"aggressiveQuietHours\", StrId::STR_CAT_SYSTEM));"),
            std::string::npos);
  EXPECT_LT(list.find("\"aggressiveSyncInterval\""), list.find("\"aggressiveQuietHours\"")) << "right under the cadence";
  const auto ui = source("/src/activities/settings/SettingsActivity.cpp");
  EXPECT_NE(ui.find("(setting.nameId == StrId::STR_PERIODIC_SYNC_INTERVAL || setting.nameId == "
                    "StrId::STR_SYNC_QUIET_HOURS) &&\n          SETTINGS.readingSyncMode != ProgressSyncSchedule::Aggressive"),
            std::string::npos);
  const auto web = source("/src/network/html/SettingsPage.html");
  const auto visibility = between(web, "function updateSettingsVisibility()", "\n  }\n");
  EXPECT_NE(visibility.find("const aggressive = getControlValue('readingSyncMode') === 2;"), std::string::npos);
  EXPECT_NE(visibility.find("'row-setting-aggressiveQuietHours'"), std::string::npos);
  EXPECT_NE(web.find("key === 'readingSyncMode'"), std::string::npos) << "re-evaluated when the mode changes";
}

TEST(QuietHours, BothLanguagesNameThePeriodicSyncAndTheFixedHoursWithAnAsciiHyphen) {
  const auto zh = source("/lib/I18n/translations/chinese-traditional.yaml");
  const auto en = source("/lib/I18n/translations/english.yaml");
  EXPECT_NE(zh.find("STR_SYNC_QUIET_HOURS: \"02:00-08:00 暫停定期同步\""), std::string::npos);
  EXPECT_NE(en.find("STR_SYNC_QUIET_HOURS: \"Pause Periodic Sync 02:00-08:00\""), std::string::npos);
}

// --- The device routes -----------------------------------------------------------------------------

TEST(QuietHours, EverySleepThatArmsATimerAppliesTheMove) {
  const auto main = source("/src/main.cpp");
  const auto sleep = between(main, "void enterDeepSleep(bool fromTimeout", "\n}\n");
  const auto base = sleep.find("batteryAllowsCadenceAfterSync(true) ? ProgressSyncRetry::sleepDelayMicros() : 0;");
  const auto move = sleep.find("nextSyncDelayMicros = SyncQuietHours::sleepDelayMicros(nextSyncDelayMicros);");
  const auto gate = sleep.find("if (nextSyncDelayMicros != 0 && !LowBatteryGuard::backgroundAllowed())");
  const auto commit = sleep.find("ProgressSyncReceipt::commit(nextSyncDelayMicros);");
  for (const auto at : {base, move, gate, commit}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(base, move);
  EXPECT_LT(move, gate) << "the battery gate still has the last word";
  EXPECT_LT(move, commit) << "the receipt records the moved timer";
  const auto rejected = between(main, "static void returnToSleep(", "\n}\n");
  EXPECT_LT(rejected.find("ProgressSyncRetry::sleepDelayMicros();"),
            rejected.find("nextSyncDelayMicros = SyncQuietHours::sleepDelayMicros(nextSyncDelayMicros);"));
}

TEST(QuietHours, ATimerWakeChecksBeforeAnyRetryBookkeepingOrRadioAndASkipStartsNone) {
  const auto main = source("/src/main.cpp");
  const auto headless = between(main, "static void synchronizeProgressHeadlessly()", "\n}\n");
  const auto stores = headless.find("loadedOrAbsent(BOOKORBIT_STORE)");
  const auto check = headless.find("const auto quiet = SyncQuietHours::checkTimerWake();");
  const auto run = headless.find("if (quiet.wake == ProgressSyncSchedule::QuietWake::Run) {");
  const auto target = headless.find("ProgressSyncRetry::timerWakeTarget()");
  const auto batch = headless.find("ProgressSyncNetwork::Batch syncBatch(");
  for (const auto at : {stores, check, run, target, batch}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(stores, check) << "the switch and the offset come from the card";
  EXPECT_LT(check, run);
  EXPECT_LT(run, target) << "a skipped wake counts no retry attempt";
  EXPECT_LT(target, batch);
  const auto skipped = between(headless, "    } else {\n      nextSyncDelayMicros = SyncQuietHours::skippedWakeDelayMicros(",
                               "\n    }\n");
  ASSERT_FALSE(skipped.empty());
  EXPECT_NE(skipped.find("SyncQuietHours::skippedWakeDelayMicros(quiet, ProgressSyncRetry::sleepDelayMicros())"),
            std::string::npos);
  for (const char* never : {"timerWakeTarget", "ProgressSyncNetwork", "BookOrbitAutoSync", "WiFi.begin", "syncFromNTP"}) {
    EXPECT_EQ(skipped.find(never), std::string::npos) << never;
  }
  // The skip still passes the radio teardown, the battery re-check and the receipt like any wake.
  const auto after = headless.substr(headless.find("// Also covers a wake with no eligible providers."));
  EXPECT_NE(after.find("if (nextSyncDelayMicros != 0 && !LowBatteryGuard::backgroundAllowed()) nextSyncDelayMicros = 0;"),
            std::string::npos);
  // The adapter reads the clock only when the switch applies, and never connects to set it.
  const auto adapter = source("/src/util/SyncQuietHours.cpp");
  const auto checkBody = between(adapter, "TimerCheck checkTimerWake() {", "\n}\n");
  EXPECT_LT(checkBody.find("if (!active()) return check;"), checkBody.find("halClock.begin();"));
  // One clock sample per wake: the skip delay uses the sample the classification used.
  EXPECT_EQ(between(adapter, "uint64_t skippedWakeDelayMicros(", "\n}\n").find("readClock()"), std::string::npos);
  EXPECT_NE(between(adapter, "uint64_t skippedWakeDelayMicros(", "\n}\n").find("check.clock"), std::string::npos);
  EXPECT_LT(between(adapter, "uint64_t sleepDelayMicros(const uint64_t delayMicros) {", "\n}\n")
                .find("if (!active() || delayMicros == 0) return delayMicros;"),
            between(adapter, "uint64_t sleepDelayMicros(const uint64_t delayMicros) {", "\n}\n").find("readClock()"));
  for (const char* never : {"syncFromNTP", "WiFi", "ProgressSyncNetwork"}) {
    EXPECT_EQ(adapter.find(never), std::string::npos) << never;
  }
}

TEST(QuietHours, BothBlindPathsReArmThroughTheQuietRecordAndNoOtherPathReadsIt) {
  const auto main = source("/src/main.cpp");
  const auto headless = between(main, "static void synchronizeProgressHeadlessly()", "\n}\n");
  const std::string blind =
      "ProgressSyncSchedule::skippedWakeFallback(\n        ProgressSyncSchedule::blindRearmDelay(";
  const auto early = between(headless, "if (!LowBatteryGuard::unattendedAllowed()) {", "return;");
  EXPECT_NE(early.find(blind + "HalPowerManager::retainedTimerDelayMicros(),"), std::string::npos) << "low battery";
  const auto store = between(headless, "ProgressSyncReceipt::noteStoreFailure();", "\n  }\n");
  EXPECT_NE(store.find(blind + "nextSyncDelayMicros,"), std::string::npos) << "card or stores unreadable";
  for (const auto* part : {&early, &store}) {
    EXPECT_NE(part->find("HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_QUIET)"), std::string::npos);
    EXPECT_NE(part->find("HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_RETRY));"), std::string::npos)
        << "the Smart retry word still drives skippedWakeFallback";
  }
  // The receipt keeps the delay actually armed (prev=), never the remembered cadence.
  const auto receipt = source("/src/util/ProgressSyncReceipt.cpp");
  EXPECT_NE(receipt.find("current.prevArmedMicros = HalPowerManager::retainedTimerDelayMicros();"), std::string::npos);
  EXPECT_EQ(receipt.find("RTC_QUIET"), std::string::npos);
  // Only the adapter writes the record; every sleep with settings rewrites it.
  const auto adapter = source("/src/util/SyncQuietHours.cpp");
  const auto sleepBody = between(adapter, "uint64_t sleepDelayMicros(const uint64_t delayMicros) {", "\n}\n");
  EXPECT_NE(sleepBody.find("remember(delayMicros, 0);"), std::string::npos);
  EXPECT_EQ(main.find("setRetainedWord(ProgressSyncSchedule::RTC_QUIET"), std::string::npos);
  EXPECT_NE(source("/lib/hal/HalPowerManager.h").find("static constexpr uint8_t RETAINED_WORDS = 4;"),
            std::string::npos);
  EXPECT_NE(source("/sim/CrossFadeSimHal/HalPowerManager.h").find("static constexpr uint8_t RETAINED_WORDS = 4;"),
            std::string::npos);
  static_assert(RTC_QUIET == 3 && RTC_SLEEP_BOOK == 2, "a new slot, after the existing ones");
}

TEST(QuietHours, InteractiveSyncsNeverConsultTheSwitch) {
  // Open, close, sleep, manual sync and the resume compare are not timers.
  for (const char* path : {"/src/util/BookOrbitAutoSync.cpp", "/src/util/ReadingResumeSync.cpp",
                           "/src/activities/ActivityManager.cpp",
                           "/src/activities/settings/BookOrbitManualSyncActivity.cpp",
                           "/src/util/ProgressSyncRetry.cpp"}) {
    const auto text = source(path);
    EXPECT_EQ(text.find("aggressiveQuietHours"), std::string::npos) << path;
    EXPECT_EQ(text.find("SyncQuietHours"), std::string::npos) << path;
  }
  const auto main = source("/src/main.cpp");
  const auto sleep = between(main, "void enterDeepSleep(bool fromTimeout", "\n}\n");
  EXPECT_LT(sleep.find("BookOrbitAutoSync::syncOnSleep(renderer);"), sleep.find("SyncQuietHours::"))
      << "the sleep sync itself runs first, at any hour";
}

TEST(QuietHours, TheReceiptNamesASkipOrAMoveAndOtherLinesAreUnchanged) {
  ProgressSyncReceipt::Record r;
  r.trigger = ProgressSyncReceipt::Trigger::Timer;
  r.nextDelayMicros = 20 * MIN;
  char plain[256], night[256];
  ASSERT_GT(ProgressSyncReceipt::format(r, plain, sizeof(plain)), 0u);
  EXPECT_EQ(std::string(plain).find("quiet"), std::string::npos);
  for (const auto& [quiet, name] : {std::pair{ProgressSyncReceipt::Quiet::Night, "night"},
                                    std::pair{ProgressSyncReceipt::Quiet::NoClock, "clock"},
                                    std::pair{ProgressSyncReceipt::Quiet::Moved, "moved"}}) {
    r.quiet = quiet;
    const size_t n = ProgressSyncReceipt::format(r, night, sizeof(night));
    ASSERT_GT(n, 0u);
    const std::string line(night, n);
    EXPECT_EQ(line, std::string(plain).substr(0, std::string(plain).size() - 1) + " quiet=" + name + "\n");
  }
  // A battery gate that dropped the timer (next=0s): no "moved"; a skipped wake is still named.
  r.nextDelayMicros = 0;
  char unarmed[256], unarmedPlain[256];
  r.quiet = ProgressSyncReceipt::Quiet::None;
  const size_t base = ProgressSyncReceipt::format(r, unarmedPlain, sizeof(unarmedPlain));
  r.quiet = ProgressSyncReceipt::Quiet::Moved;
  EXPECT_EQ(std::string(unarmed, ProgressSyncReceipt::format(r, unarmed, sizeof(unarmed))),
            std::string(unarmedPlain, base));
  r.quiet = ProgressSyncReceipt::Quiet::Night;
  EXPECT_NE(std::string(unarmed, ProgressSyncReceipt::format(r, unarmed, sizeof(unarmed))).find(" quiet=night\n"),
            std::string::npos);
}

}  // namespace
