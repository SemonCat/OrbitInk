// The real SyncQuietHours.cpp + ProgressSyncRetry.cpp + CrossPointState.cpp over host stores, RTC
// words and a settable clock: what a sleep arms and what a timer wake does with the Aggressive quiet
// hours, following the order synchronizeProgressHeadlessly() uses (QuietHoursTest pins that order).
#include <gtest/gtest.h>

#include <vector>

#include "BookOrbitCredentialStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "HalClock.h"
#include "HalPowerManager.h"
#include "HalStorage.h"
#include "ProgressSyncReceipt.h"
#include "ProgressSyncRetry.h"
#include "ProgressSyncSchedule.h"
#include "SyncQuietHours.h"
#include "WifiCredentialStore.h"

namespace ProgressSyncReceipt {
Quiet noted = Quiet::None;
void noteOutcome(ProgressSyncRetry::Provider, ProgressSyncRetry::Outcome) {}
void noteQuiet(Quiet quiet) { noted = quiet; }
}  // namespace ProgressSyncReceipt

namespace {
using namespace ProgressSyncSchedule;
using ProgressSyncReceipt::Quiet;
using ProgressSyncRetry::Outcome;
using ProgressSyncRetry::Provider;
using ProgressSyncRetry::Upload;

constexpr uint64_t SEC = 1000000ULL;
constexpr uint64_t MIN = 60 * SEC;
constexpr uint64_t HOUR = 60 * MIN;
constexpr uint64_t EVENT = 1800000000;
constexpr uint64_t DAY0 = 1797724800ULL;  // 2026-12-20 00:00:00 UTC = 08:00 at UTC+8
const std::string BOOK = "/a.epub";

struct TimerWake {
  QuietWake quiet = QuietWake::Run;
  std::string synced;  // the book the wake synchronized; empty when it started no network
  uint64_t next = 0;
};

class QuietFlow : public ::testing::Test {
 protected:
  void SetUp() override {
    APP_STATE.progressSyncRetry = {};
    APP_STATE.openEpubPath = BOOK;
    SETTINGS = {};
    SETTINGS.readingSyncMode = Aggressive;
    SETTINGS.aggressiveQuietHours = 1;
    SETTINGS.clockUtcOffsetQ = 80;  // UTC+8
    BOOKORBIT_STORE.credentials = true;
    WIFI_STORE.count = 1;
    Storage.files = {BOOK};
    for (auto& w : HalPowerManager::words) w = 0;
    halClock = {};
    ProgressSyncReceipt::noted = Quiet::None;
  }
  // Local wall clock (UTC+8) on 2026-12-20/21.
  void localTime(int hh, int mm, int ss = 0) {
    halClock.seconds = DAY0 + (hh - 8) * 3600LL + mm * 60 + ss + (hh < 8 ? 86400 : 0);
  }
  void advance(uint64_t micros) { halClock.seconds += micros / SEC; }
  // An interactive sleep: the clock was begun at boot.
  uint64_t sleep() {
    halClock.begun = true;
    return SyncQuietHours::sleepDelayMicros(ProgressSyncRetry::sleepDelayMicros());
  }
  // synchronizeProgressHeadlessly() after the stores loaded; `fail` makes the BookOrbit attempt
  // fail again (offline), otherwise it uploads.
  TimerWake timerWake(bool fail = false) {
    halClock.begun = false;  // a deep-sleep reset: nothing begun yet on this path
    TimerWake w;
    const auto check = SyncQuietHours::checkTimerWake();
    w.quiet = check.wake;
    if (w.quiet == QuietWake::Run) {
      w.synced = ProgressSyncRetry::timerWakeTarget();
      if (!w.synced.empty()) {
        ProgressSyncRetry::record(Provider::BookOrbit, w.synced, fail ? Outcome::Retry : Outcome::Confirmed,
                                  Upload{fail, EVENT});
      }
      w.next = SyncQuietHours::sleepDelayMicros(ProgressSyncRetry::sleepDelayMicros());
    } else {
      w.next = SyncQuietHours::skippedWakeDelayMicros(check, ProgressSyncRetry::sleepDelayMicros());
    }
    return w;
  }
  void failUpload() { ProgressSyncRetry::record(Provider::BookOrbit, BOOK, Outcome::Retry, Upload{true, EVENT}); }
  // A timer wake that cannot read its card, or trust its gauge: RTC memory only, as main.cpp does.
  uint64_t blindWake(uint64_t armed) {
    const auto f = skippedWakeFallback(blindRearmDelay(armed, HalPowerManager::words[RTC_QUIET]),
                                       HalPowerManager::words[RTC_RETRY]);
    HalPowerManager::words[RTC_RETRY] = f.word;
    return f.delayMicros;
  }
  uint8_t earlyRearms() const { return decodeQuiet(HalPowerManager::words[RTC_QUIET]).earlyRearms; }
};

TEST_F(QuietFlow, APendingUploadWaitsForEightOClockAndIsSentOnceThenTheCadenceResumes) {
  localTime(1, 20);
  failUpload();  // the sleep sync could not upload
  const uint64_t armed = sleep();
  EXPECT_EQ(armed, 6 * HOUR + 40 * MIN) << "the 02:20 wake moves to 08:00";
  EXPECT_EQ(ProgressSyncReceipt::noted, Quiet::Moved);
  advance(armed);
  ProgressSyncReceipt::noted = Quiet::None;
  const auto morning = timerWake();
  EXPECT_EQ(morning.quiet, QuietWake::Run);
  EXPECT_EQ(morning.synced, BOOK) << "the pending book is the one synchronized";
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending()) << "uploaded once";
  EXPECT_EQ(morning.next, HOUR) << "then the plain hourly cadence: no catch-up burst";
  EXPECT_EQ(ProgressSyncReceipt::noted, Quiet::None);
}

TEST_F(QuietFlow, AnEarlyWakeInsideTheWindowSyncsNothingAndCountsNothing) {
  localTime(1, 20);
  failUpload();
  const uint64_t armed = sleep();
  const auto before = APP_STATE.progressSyncRetry;
  advance(armed * 95 / 100);  // the RTC slow clock ran 5 % fast: 07:40
  const auto early = timerWake();
  EXPECT_EQ(early.quiet, QuietWake::InsideHours);
  EXPECT_TRUE(early.synced.empty()) << "no network";
  EXPECT_EQ(halClock.begins, 1) << "the timer path starts the RTC driver for the check";
  EXPECT_EQ(ProgressSyncReceipt::noted, Quiet::Night);
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadPath, before.uploadPath) << "the pending upload is kept";
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadEvent, before.uploadEvent);
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, before.uploadAttempts) << "no attempt consumed";
  EXPECT_EQ(early.next, 20 * MIN + 75 * SEC + MIN) << "the rest of the window plus the drift margin";
  advance(early.next);
  const auto morning = timerWake();
  EXPECT_EQ(morning.synced, BOOK);
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending());
  EXPECT_EQ(morning.next, HOUR);
}

TEST_F(QuietFlow, ATimerArmedBeforeTheSwitchWasTurnedOnIsRecheckedAtTheWake) {
  SETTINGS.aggressiveQuietHours = 0;
  localTime(1, 30);
  EXPECT_EQ(sleep(), HOUR) << "switch off: 02:30, unmoved";
  SETTINGS.aggressiveQuietHours = 1;  // changed on the card before the wake
  advance(HOUR);
  const auto wake = timerWake();
  EXPECT_EQ(wake.quiet, QuietWake::InsideHours);
  EXPECT_TRUE(wake.synced.empty());
  EXPECT_EQ(wake.next, 5 * HOUR + 30 * MIN + (5 * HOUR + 30 * MIN) / 16 + MIN);
}

TEST_F(QuietFlow, AnUnknownClockStartsNoNetworkAndChecksAgainAtTheCadence) {
  localTime(12, 0);
  failUpload();
  EXPECT_EQ(sleep(), HOUR);
  halClock.valid = false;  // the RTC lost its time during the sleep
  for (int i = 0; i < 3; ++i) {
    advance(HOUR);
    const auto wake = timerWake();
    EXPECT_EQ(wake.quiet, QuietWake::NoClock) << i;
    EXPECT_TRUE(wake.synced.empty()) << "no sync and no time-sync Wi-Fi";
    EXPECT_EQ(wake.next, HOUR) << "the next safe check is the cadence, never faster";
    EXPECT_EQ(ProgressSyncReceipt::noted, Quiet::NoClock);
    EXPECT_TRUE(APP_STATE.progressSyncRetry.uploadPending()) << "the position is kept";
  }
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, 0) << "no attempt consumed";
  halClock.valid = true;  // a later interactive sync recovered the time
  advance(HOUR);
  const auto recovered = timerWake();
  EXPECT_EQ(recovered.quiet, QuietWake::Run);
  EXPECT_EQ(recovered.synced, BOOK);
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending());
}

TEST_F(QuietFlow, NoRtcAtAllIsAnUnknownClock) {
  halClock.available = false;
  const auto wake = timerWake();
  EXPECT_EQ(wake.quiet, QuietWake::NoClock);
  EXPECT_EQ(wake.next, HOUR);
}

TEST_F(QuietFlow, SaverSmartAndTheSwitchOffNeverReadTheClock) {
  localTime(1, 50);
  for (const auto& [mode, quiet] : {std::pair<uint8_t, uint8_t>{Saver, 1}, {Smart, 1}, {Aggressive, 0}}) {
    SetUp();
    localTime(1, 50);
    SETTINGS.readingSyncMode = mode;
    SETTINGS.aggressiveQuietHours = quiet;
    failUpload();
    const uint64_t expected = ProgressSyncSchedule::sleepDelayMicros(mode, SETTINGS.periodicSyncInterval, 2,
                                                                     Pending{true, 0});
    EXPECT_EQ(sleep(), expected) << int(mode) << ": the unchanged delay, at 01:50 too";
    advance(expected == 0 ? HOUR : expected);  // 02:20 (Smart's 30 min retry) or 02:50
    const auto wake = timerWake(/*fail=*/true);
    EXPECT_EQ(wake.quiet, QuietWake::Run) << int(mode);
    EXPECT_EQ(wake.synced.empty(), mode == Saver) << int(mode) << ": synchronized at night as before";
    EXPECT_EQ(halClock.begins, 0) << int(mode) << ": the timer path does not touch the RTC for this";
    EXPECT_EQ(halClock.reads, 0) << int(mode);
    EXPECT_EQ(ProgressSyncReceipt::noted, Quiet::None) << int(mode);
  }
  // Smart still counts its night retry: 30 min done, the 2 h retry next.
  SetUp();
  SETTINGS.readingSyncMode = Smart;
  localTime(1, 50);
  failUpload();
  EXPECT_EQ(sleep(), 30 * MIN);
  advance(30 * MIN);
  EXPECT_EQ(timerWake(/*fail=*/true).next, 120 * MIN);
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, 1);
}

TEST_F(QuietFlow, TheSwitchIsKeptAcrossModesAndAppliesAgainInAggressive) {
  localTime(1, 30);
  SETTINGS.readingSyncMode = Smart;
  EXPECT_EQ(sleep(), 0u) << "Smart with nothing pending arms nothing";
  EXPECT_EQ(SETTINGS.aggressiveQuietHours, 1);
  SETTINGS.readingSyncMode = Aggressive;
  EXPECT_EQ(sleep(), 6 * HOUR + 30 * MIN);
}

TEST_F(QuietFlow, NothingToSyncStaysNothingInsideTheWindow) {
  WIFI_STORE.count = 0;  // no saved Wi-Fi: no timer at all
  localTime(3, 0);
  EXPECT_EQ(sleep(), 0u);
  const auto wake = timerWake();
  EXPECT_EQ(wake.quiet, QuietWake::InsideHours);
  EXPECT_EQ(wake.next, 0u) << "a skipped wake never invents a timer";
}

// --- One clock sample per wake ---------------------------------------------------------------------

TEST_F(QuietFlow, TheSkipDelayIsComputedFromTheSampleThatClassifiedTheWake) {
  // UTC+9 (offset 84): a second read that fails used to put "now" at 09:00 and wrap.
  SETTINGS.clockUtcOffsetQ = 84;
  halClock.seconds = DAY0 + 22 * 3600 + 59 * 60 + 59;  // 07:59:59 at UTC+9
  halClock.failFromRead = 2;
  auto wake = timerWake();
  EXPECT_EQ(wake.quiet, QuietWake::InsideHours);
  EXPECT_EQ(halClock.reads, 1) << "one read per wake";
  EXPECT_EQ(wake.next, SEC + SEC / 16 + MIN) << "one second to 08:00 plus the margin";
  // A read that would have crossed into 08:00:01.
  SetUp();
  localTime(7, 59, 59);
  halClock.stepPerRead = 2;
  wake = timerWake();
  EXPECT_EQ(wake.quiet, QuietWake::InsideHours);
  EXPECT_EQ(halClock.reads, 1);
  EXPECT_EQ(wake.next, SEC + SEC / 16 + MIN);
  EXPECT_LT(wake.next, 2 * HOUR) << "never billions of seconds";
}

// --- Blind wakes and the retained cadence ----------------------------------------------------------

TEST_F(QuietFlow, ACardFailureAfterADeferralRepeatsTheCadenceNotTheDeferral) {
  SETTINGS.periodicSyncInterval = Minutes30;
  localTime(1, 40);
  const uint64_t armed = sleep();
  ASSERT_EQ(armed, 6 * HOUR + 20 * MIN) << "02:10 -> 08:00";
  advance(armed);
  // 08:00: the card cannot be read on this wake and the next two.
  uint64_t next = blindWake(armed);
  EXPECT_EQ(next, 30 * MIN);
  next = blindWake(next);
  EXPECT_EQ(next, 30 * MIN);
  EXPECT_EQ(HalPowerManager::words[RTC_QUIET], encodeQuiet(30 * MIN, 0)) << "the record is kept";
}

TEST_F(QuietFlow, ACardFailureAfterAShortDriftReArmRepeatsTheDailyCadence) {
  SETTINGS.periodicSyncInterval = Hours24;
  localTime(3, 0);
  const uint64_t armed = sleep();
  ASSERT_EQ(armed, 29 * HOUR) << "tomorrow 03:00 -> 08:00";
  advance(armed * 95 / 100);  // a 5 % fast timer: 06:33 tomorrow
  const auto early = timerWake();
  ASSERT_EQ(early.quiet, QuietWake::InsideHours);
  ASSERT_LT(early.next, 2 * HOUR);
  advance(early.next);
  // From here the card stays unreadable: once a day, never every 30 minutes.
  uint64_t next = blindWake(early.next);
  EXPECT_EQ(next, 24 * HOUR);
  for (int i = 0; i < 3; ++i) EXPECT_EQ(next = blindWake(next), 24 * HOUR);
}

TEST_F(QuietFlow, AClockStuckInsideTheWindowBacksOffToTheCadenceWithoutRadio) {
  localTime(7, 59, 30);
  halClock.begun = true;
  ProgressSyncRetry::sleepDelayMicros();
  SyncQuietHours::sleepDelayMicros(HOUR);  // the last sleep: switch on, hourly
  failUpload();
  std::vector<uint64_t> delays;
  for (int i = 0; i < 5; ++i) {
    const auto wake = timerWake();  // the RTC does not advance
    EXPECT_EQ(wake.quiet, QuietWake::InsideHours) << i;
    EXPECT_TRUE(wake.synced.empty()) << "no radio on any of them";
    delays.push_back(wake.next);
  }
  const uint64_t drift = 30 * SEC + 30 * SEC / 16 + MIN;
  EXPECT_EQ(delays, (std::vector<uint64_t>{drift, drift, HOUR, HOUR, HOUR}));
  EXPECT_TRUE(APP_STATE.progressSyncRetry.uploadPending());
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, 0);
  // The clock recovers: the next wake outside the window syncs and the count starts over.
  localTime(9, 0);
  const auto recovered = timerWake();
  EXPECT_EQ(recovered.quiet, QuietWake::Run);
  EXPECT_EQ(recovered.synced, BOOK);
  EXPECT_EQ(earlyRearms(), 0);
}

TEST_F(QuietFlow, AnInteractiveSleepOrAnUnknownClockResetsTheEarlyReArmCount) {
  localTime(7, 59, 30);
  EXPECT_EQ(sleep(), HOUR);
  timerWake();
  timerWake();
  EXPECT_EQ(earlyRearms(), 2);
  EXPECT_EQ(sleep(), HOUR) << "the user's sleep";
  EXPECT_EQ(earlyRearms(), 0);
  EXPECT_EQ(timerWake().next, 30 * SEC + 30 * SEC / 16 + MIN) << "a fresh drift re-arm";
  halClock.valid = false;
  EXPECT_EQ(timerWake().quiet, QuietWake::NoClock);
  EXPECT_EQ(earlyRearms(), 0);
}

TEST_F(QuietFlow, ModeOrSwitchChangesClearTheRecordAndBlindWakesBehaveAsBefore) {
  localTime(1, 20);
  const uint64_t moved = sleep();
  ASSERT_EQ(moved, 6 * HOUR + 40 * MIN);
  ASSERT_TRUE(decodeQuiet(HalPowerManager::words[RTC_QUIET]).valid);
  // Switched off, then the user's sleep: no record; a blind wake re-arms exactly what was armed.
  SETTINGS.aggressiveQuietHours = 0;
  EXPECT_EQ(sleep(), HOUR);
  EXPECT_EQ(HalPowerManager::words[RTC_QUIET], 0u);
  EXPECT_EQ(blindWake(HOUR), HOUR);
  // Smart (switch kept on): the record is cleared and the retry chain counts blind wakes as before.
  SETTINGS.aggressiveQuietHours = 1;
  SETTINGS.readingSyncMode = Smart;
  failUpload();
  const uint64_t retry = sleep();
  EXPECT_EQ(retry, 30 * MIN);
  EXPECT_EQ(HalPowerManager::words[RTC_QUIET], 0u);
  EXPECT_EQ(blindWake(retry), 120 * MIN);
  EXPECT_EQ(blindWake(120 * MIN), 360 * MIN);
  EXPECT_EQ(blindWake(360 * MIN), 0u) << "three used, then nothing";
  // Saver arms nothing; a blind wake with nothing armed arms nothing.
  SETTINGS.readingSyncMode = Saver;
  EXPECT_EQ(sleep(), 0u);
  EXPECT_EQ(HalPowerManager::words[RTC_QUIET], 0u);
  EXPECT_EQ(blindWake(0), 0u);
}

}  // namespace
