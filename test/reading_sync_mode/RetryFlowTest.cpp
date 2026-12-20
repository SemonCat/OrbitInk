// The real ProgressSyncRetry.cpp + CrossPointState.cpp over host stores: what a sleep arms and what
// a timer wake does for a Smart chain, across skipped wakes, power-button wakes and an open TXT.
#include <gtest/gtest.h>

#include "BookOrbitCredentialStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "HalPowerManager.h"
#include "HalStorage.h"
#include "ProgressSyncReceipt.h"
#include "ProgressSyncRetry.h"
#include "ProgressSyncSchedule.h"
#include "WifiCredentialStore.h"

namespace ProgressSyncReceipt {
void noteOutcome(ProgressSyncRetry::Provider, ProgressSyncRetry::Outcome) {}
}  // namespace ProgressSyncReceipt

namespace {
using namespace ProgressSyncSchedule;
using ProgressSyncRetry::Outcome;
using ProgressSyncRetry::Provider;
using ProgressSyncRetry::Upload;

constexpr uint64_t MIN = 60ULL * 1000000ULL;
constexpr uint64_t EVENT = 1800000000;
const std::string BOOK = "/a.epub";

class RetryFlow : public ::testing::Test {
 protected:
  void SetUp() override {
    APP_STATE.progressSyncRetry = {};
    APP_STATE.openEpubPath = BOOK;
    SETTINGS = {};
    SETTINGS.readingSyncMode = Smart;
    BOOKORBIT_STORE.credentials = true;
    WIFI_STORE.count = 1;
    Storage.files = {BOOK, "/b.epub", "/notes.txt"};
    for (auto& w : HalPowerManager::words) w = 0;
  }
  // A sleep, a close or an open whose upload of the local event failed (offline).
  void failUpload(const std::string& book = BOOK, uint64_t event = EVENT) {
    ProgressSyncRetry::record(Provider::BookOrbit, book, Outcome::Retry, Upload{true, event});
  }
  uint64_t& rtc() { return HalPowerManager::words[RTC_RETRY]; }
  // A timer wake whose card or gauge cannot be used: RTC memory only, as main.cpp does.
  uint64_t skippedWake(uint64_t armedDelay) {
    const auto f = skippedWakeFallback(armedDelay, rtc());
    rtc() = f.word;
    return f.delayMicros;
  }
};

TEST_F(RetryFlow, OpeningATxtOrNothingNeverDropsAnotherBooksPendingUpload) {
  failUpload();
  for (const char* open : {"/notes.txt", ""}) {
    APP_STATE.openEpubPath = open;
    EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 30 * MIN) << "open '" << open << "'";
    EXPECT_EQ(APP_STATE.progressSyncRetry.uploadPath, BOOK);
  }
  // A timer wake then retries the pending book itself.
  EXPECT_EQ(ProgressSyncRetry::timerWakeTarget(), BOOK);
}

TEST_F(RetryFlow, AChainEndsWhenNothingCouldEverUploadIt) {
  failUpload();
  WIFI_STORE.count = 0;
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u);
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending()) << "no saved Wi-Fi";
  WIFI_STORE.count = 1;
  failUpload();
  BOOKORBIT_STORE.credentials = false;
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u);
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending()) << "no account";
  BOOKORBIT_STORE.credentials = true;
  failUpload();
  Storage.files.erase(BOOK);
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u);
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending()) << "the book left the card";
}

TEST_F(RetryFlow, ReadableTimerWakesCountWhenTheyStartAndStopAfterThree) {
  failUpload();
  std::vector<uint64_t> armed{ProgressSyncRetry::sleepDelayMicros()};
  for (int wake = 0; wake < 5 && armed.back() != 0; ++wake) {
    ASSERT_EQ(ProgressSyncRetry::timerWakeTarget(), BOOK);
    failUpload();  // still offline
    armed.push_back(ProgressSyncRetry::sleepDelayMicros());
  }
  EXPECT_EQ(armed, (std::vector<uint64_t>{30 * MIN, 120 * MIN, 360 * MIN, 0}));
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, MAX_RETRY_ATTEMPTS);
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadEvent, EVENT) << "the local position stays named";
  // A user's sleep after the chain is spent: still nothing.
  failUpload();
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u);
  EXPECT_EQ(ProgressSyncRetry::timerWakeTarget(), "") << "a stale timer finds no work";
}

TEST_F(RetryFlow, SkippedWakesSurviveAPowerButtonWakeAndTheLastOneIsNotForgotten) {
  failUpload();
  uint64_t delay = ProgressSyncRetry::sleepDelayMicros();
  ASSERT_EQ(delay, 30 * MIN);
  // Wake 1: the card cannot be read. RTC memory counts it and arms the 2 h retry.
  delay = skippedWake(delay);
  EXPECT_EQ(delay, 120 * MIN);
  // The user presses power, reads nothing, sleeps offline again: the chain goes on at 2 h.
  ProgressSyncRetry::absorbRetainedAttempts();
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, 1);
  failUpload();
  delay = ProgressSyncRetry::sleepDelayMicros();
  EXPECT_EQ(delay, 120 * MIN) << "never restarted at 30 min";
  // Wakes 2 and 3 skipped too (low battery): the last one leaves "three used" and no timer.
  delay = skippedWake(delay);
  EXPECT_EQ(delay, 360 * MIN);
  delay = skippedWake(delay);
  EXPECT_EQ(delay, 0u);
  // The card's copy still says 1; RTC memory says 3. A power-button wake folds that in.
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, 1);
  ProgressSyncRetry::absorbRetainedAttempts();
  EXPECT_EQ(APP_STATE.progressSyncRetry.uploadAttempts, MAX_RETRY_ATTEMPTS);
  failUpload();
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u) << "four or more wakes for one event never happen";
}

TEST_F(RetryFlow, ARejectedPressBetweenSkippedWakesKeepsTheCount) {
  failUpload();
  uint64_t delay = skippedWake(ProgressSyncRetry::sleepDelayMicros());
  ASSERT_EQ(delay, 120 * MIN);
  // A press too short to boot: returnToSleep() asks sleepDelayMicros() again.
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 120 * MIN);
}

TEST_F(RetryFlow, RtcMemoryOfAnotherChainIsIgnored) {
  // A record left for /b.epub's chain (another book, or an event before the user read on).
  rtc() = encodeRetry(chainTag("/b.epub", EVENT), MAX_RETRY_ATTEMPTS, false);
  failUpload();
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 30 * MIN);
  rtc() = encodeRetry(chainTag(BOOK.c_str(), EVENT - 60), MAX_RETRY_ATTEMPTS, false);
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 30 * MIN) << "read on since: a new chain";
  // A cold reset clears RTC memory: the card's count alone decides.
  rtc() = 0;
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 30 * MIN);
}

TEST_F(RetryFlow, AggressiveKeepsItsCadenceAndSaverNeverWakes) {
  failUpload();
  SETTINGS.readingSyncMode = Aggressive;
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 60 * MIN);
  EXPECT_EQ(rtc(), 0u) << "a cadence is not a Smart chain";
  SETTINGS.readingSyncMode = Saver;
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u);
  EXPECT_EQ(ProgressSyncRetry::timerWakeTarget(), "") << "a timer armed before the switch syncs nothing";
}

TEST_F(RetryFlow, SuccessOrNothingToUploadEndsTheChain) {
  failUpload();
  ASSERT_EQ(ProgressSyncRetry::timerWakeTarget(), BOOK);
  ProgressSyncRetry::record(Provider::BookOrbit, BOOK, Outcome::Confirmed);
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending());
  EXPECT_EQ(ProgressSyncRetry::sleepDelayMicros(), 0u);
  EXPECT_EQ(rtc(), 0u);
  failUpload();
  // A retry that found BookOrbit newer (a pull, nothing to upload) but could not stage it.
  ProgressSyncRetry::record(Provider::BookOrbit, BOOK, Outcome::Retry, Upload{false, EVENT});
  EXPECT_FALSE(APP_STATE.progressSyncRetry.uploadPending());
}

}  // namespace
