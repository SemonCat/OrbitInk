// Reading sync modes (Saver / Smart / Aggressive): settings migration, the one timer per sleep,
// Smart's bounded retry of a failed upload, timer-wake and store-failure guards, the long-sleep
// resume compare gate, and the source routes that connect them on the device.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "BookOrbitSyncState.h"
#include "CrossPointState.h"
#include "ProgressSyncRetry.h"
#include "ProgressSyncSchedule.h"
#include "ReadingResumeSync.h"

namespace {
using namespace ProgressSyncSchedule;
using ProgressSyncRetry::Outcome;
using ProgressSyncRetry::Upload;

constexpr uint64_t MIN = 60ULL * 1000000ULL;

StoredNumber none() { return {}; }
StoredNumber num(uint64_t v) { return {true, true, v}; }
StoredNumber text() { return {true, false, UINT64_MAX}; }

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

// --- Settings ------------------------------------------------------------------------------------

TEST(ReadingSyncMode, OlderFilesMigrateOffToSaverAndPositiveIntervalsToSmartKeepingTheCadence) {
  auto m = migrate(none(), none(), num(Off));
  EXPECT_EQ(m.mode, Saver);
  EXPECT_EQ(m.cadence, Hour1) << "no valid period: Aggressive gets one hour";
  EXPECT_TRUE(m.resave);
  for (uint8_t legacy = Minutes30; legacy <= Hours24; ++legacy) {
    m = migrate(none(), none(), num(legacy));
    EXPECT_EQ(m.mode, Smart) << int(legacy);
    EXPECT_EQ(m.cadence, legacy) << "the saved period stays available in Aggressive";
    EXPECT_TRUE(m.resave);
  }
}

TEST(ReadingSyncMode, MissingOrInvalidValuesReadAsSmartAndOneHourWithoutWrapping) {
  for (const auto legacy : {none(), num(7), num(256), num(UINT64_MAX), text()}) {
    const auto m = migrate(none(), none(), legacy);
    EXPECT_EQ(m.mode, Smart);
    EXPECT_EQ(m.cadence, Hour1);
    EXPECT_TRUE(m.resave);
  }
  for (const auto mode : {num(3), num(256 + Saver), num(UINT64_MAX), text()}) {
    const auto m = migrate(mode, num(Hours3), num(Off));
    EXPECT_EQ(m.mode, Smart) << "a present but invalid mode is never Saver by legacy Off";
    EXPECT_EQ(m.cadence, Hours3);
    EXPECT_TRUE(m.resave);
  }
  for (const auto cadence : {num(Off), num(7), num(256 + Hours3), text()}) {
    const auto m = migrate(num(Aggressive), cadence, num(Off));
    EXPECT_EQ(m.mode, Aggressive);
    EXPECT_EQ(m.cadence, Hour1) << "Off is never an Aggressive cadence";
    EXPECT_TRUE(m.resave);
  }
}

TEST(ReadingSyncMode, CurrentFilesRoundTripAndKeepADowngradeSafeLegacyKey) {
  for (uint8_t mode = Saver; mode < ModeCount; ++mode) {
    for (uint8_t cadence = Minutes30; cadence <= Hours24; ++cadence) {
      const auto m = migrate(num(mode), num(cadence), num(legacyInterval(mode, cadence)));
      EXPECT_EQ(m.mode, mode);
      EXPECT_EQ(m.cadence, cadence);
      EXPECT_FALSE(m.resave);
    }
  }
  EXPECT_EQ(legacyInterval(Saver, Hours6), Off) << "an older firmware keeps Saver's no-timer choice";
  EXPECT_EQ(legacyInterval(Smart, Hours6), Hours6);
  EXPECT_EQ(legacyInterval(Aggressive, Hours12), Hours12);
}

TEST(ReadingSyncMode, CadenceChoicesAreTheSixPositiveIntervalsOnly) {
  EXPECT_EQ(CADENCE_CHOICES, 6);
  for (uint8_t choice = 0; choice < CADENCE_CHOICES; ++choice) {
    const uint8_t stored = cadenceFromChoice(choice);
    EXPECT_TRUE(validCadence(stored));
    EXPECT_EQ(cadenceChoice(stored), choice);
  }
  EXPECT_EQ(cadenceFromChoice(6), Hour1) << "an out-of-range web/UI index cannot store Off";
  EXPECT_EQ(cadenceFromChoice(255), Hour1);
  EXPECT_EQ(cadenceChoice(Off), cadenceChoice(Hour1));
  EXPECT_EQ(cadenceChoice(200), cadenceChoice(Hour1));
}

TEST(ReadingSyncMode, SettingsListOffersExactlyThreeModesAndAHiddenPositiveCadence) {
  const auto list = source("/src/SettingsList.h");
  const auto mode = between(list, "StrId::STR_READING_SYNC_MODE", "StrId::STR_CAT_SYSTEM");
  EXPECT_NE(mode.find("{StrId::STR_SYNC_MODE_SAVER, StrId::STR_SYNC_MODE_SMART, StrId::STR_SYNC_MODE_AGGRESSIVE}"),
            std::string::npos);
  EXPECT_NE(mode.find("\"readingSyncMode\""), std::string::npos);
  const auto cadence = between(list, "StrId::STR_PERIODIC_SYNC_INTERVAL,", "StrId::STR_CAT_SYSTEM");
  EXPECT_NE(list.find("SettingInfo::DynamicEnum(\n      StrId::STR_PERIODIC_SYNC_INTERVAL,"), std::string::npos)
      << "a getter/setter enum: the stored value is never a list index";
  EXPECT_EQ(cadence.find("STR_STATE_OFF"), std::string::npos) << "Off is the Saver mode, not a cadence";
  EXPECT_NE(cadence.find("cadenceFromChoice"), std::string::npos);
  EXPECT_NE(cadence.find("\"aggressiveSyncInterval\""), std::string::npos);
  EXPECT_EQ(list.find("\"periodicSyncInterval\""), std::string::npos)
      << "the downgrade key is written by hand, never exposed to the device UI or web API";
  // Device UI hides the cadence outside Aggressive; the web page hides its row the same way.
  const auto ui = source("/src/activities/settings/SettingsActivity.cpp");
  EXPECT_NE(ui.find("SETTINGS.readingSyncMode != ProgressSyncSchedule::Aggressive"), std::string::npos);
  const auto web = source("/src/network/html/SettingsPage.html");
  EXPECT_NE(web.find("getControlValue('readingSyncMode') === 2"), std::string::npos);
  EXPECT_NE(web.find("key === 'readingSyncMode'"), std::string::npos);
  // Persistence: migrate() over the three keys, both written back.
  const auto settings = source("/src/CrossPointSettings.cpp");
  EXPECT_NE(settings.find("migrate(storedNumber(\"readingSyncMode\"), storedNumber(\"aggressiveSyncInterval\"),"),
            std::string::npos);
  EXPECT_NE(settings.find("doc[\"aggressiveSyncInterval\"] = "), std::string::npos);
  EXPECT_NE(settings.find("doc[\"periodicSyncInterval\"] = ProgressSyncSchedule::legacyInterval("), std::string::npos);
}

TEST(ReadingSyncMode, BothLanguagesNameTheThreeModes) {
  const auto zh = source("/lib/I18n/translations/chinese-traditional.yaml");
  EXPECT_NE(zh.find("STR_READING_SYNC_MODE: \"閱讀進度同步模式\""), std::string::npos);
  EXPECT_NE(zh.find("STR_SYNC_MODE_SAVER: \"省電\""), std::string::npos);
  EXPECT_NE(zh.find("STR_SYNC_MODE_SMART: \"智慧\""), std::string::npos);
  EXPECT_NE(zh.find("STR_SYNC_MODE_AGGRESSIVE: \"積極\""), std::string::npos);
  const auto en = source("/lib/I18n/translations/english.yaml");
  for (const char* key : {"STR_READING_SYNC_MODE:", "STR_SYNC_MODE_SAVER:", "STR_SYNC_MODE_SMART:",
                          "STR_SYNC_MODE_AGGRESSIVE:", "STR_PERIODIC_SYNC_INTERVAL:"}) {
    EXPECT_NE(en.find(key), std::string::npos) << key;
  }
  EXPECT_EQ(DEFAULT_MODE, Smart);
}

// --- One timer per sleep -------------------------------------------------------------------------

TEST(ReadingSyncMode, SaverAndAnUnchangedSmartArmNothingAggressiveKeepsOnlyItsCadence) {
  const Pending clean{};
  const Pending failed{true, 0};
  EXPECT_EQ(sleepDelayMicros(Saver, Hour1, 2, clean), 0u);
  EXPECT_EQ(sleepDelayMicros(Saver, Hour1, 2, failed), 0u) << "Saver never retries on a timer";
  EXPECT_EQ(sleepDelayMicros(Smart, Hour1, 2, clean), 0u) << "unchanged or confirmed: no wake at all";
  EXPECT_EQ(sleepDelayMicros(Aggressive, Hour1, 2, clean), 60 * MIN);
  EXPECT_EQ(sleepDelayMicros(Aggressive, Hour1, 2, failed), 60 * MIN)
      << "a failure keeps the cadence: no second timer, no shorter retry";
  EXPECT_EQ(sleepDelayMicros(Aggressive, Hours24, 2, failed), 24 * 60 * MIN);
  EXPECT_EQ(sleepDelayMicros(Aggressive, Off, 2, clean), 60 * MIN) << "a stored Off reads as the 1 h cadence";
  for (uint8_t mode = Saver; mode < ModeCount; ++mode) {
    EXPECT_EQ(sleepDelayMicros(mode, Hour1, 0, failed), 0u) << "no Wi-Fi, account or EPUB: nothing armed";
  }
}

TEST(ReadingSyncMode, SmartRetriesAFailedUploadAfter30MinutesThen2HoursThen6HoursThenStops) {
  EXPECT_EQ(sleepDelayMicros(Smart, Hours24, 2, Pending{true, 0}), 30 * MIN);
  EXPECT_EQ(sleepDelayMicros(Smart, Hours24, 2, Pending{true, 1}), 120 * MIN);
  EXPECT_EQ(sleepDelayMicros(Smart, Hours24, 2, Pending{true, 2}), 360 * MIN);
  EXPECT_EQ(sleepDelayMicros(Smart, Hours24, 2, Pending{true, 3}), 0u) << "exhausted";
  EXPECT_EQ(armedRetry(Smart, 2, Pending{true, 0}), 1);
  EXPECT_EQ(armedRetry(Smart, 2, Pending{true, 2}), 3);
  EXPECT_EQ(armedRetry(Smart, 2, Pending{true, 3}), 0);
  EXPECT_EQ(armedRetry(Aggressive, 2, Pending{true, 0}), 0) << "a cadence timer is not a retry";
  EXPECT_EQ(armedRetry(Smart, 2, Pending{}), 0);
}

TEST(ReadingSyncMode, ATimerThatOutlivedItsReasonSyncsNothing) {
  EXPECT_EQ(timerWork(Saver, 2, Pending{true, 0}), TimerWork::None) << "switched to Saver before this wake";
  EXPECT_EQ(timerWork(Smart, 2, Pending{}), TimerWork::None) << "the upload succeeded meanwhile";
  EXPECT_EQ(timerWork(Smart, 2, Pending{true, 3}), TimerWork::None) << "exhausted";
  EXPECT_EQ(timerWork(Smart, 2, Pending{true, 2}), TimerWork::PendingUpload);
  EXPECT_EQ(timerWork(Aggressive, 2, Pending{}), TimerWork::Cadence);
  EXPECT_EQ(timerWork(Aggressive, 2, Pending{true, 3}), TimerWork::PendingUpload);
  EXPECT_EQ(timerWork(Aggressive, 0, Pending{}), TimerWork::None);
}

TEST(ReadingSyncMode, AnUnreadableCardNeitherEndsACadenceNorExtendsARetryChain) {
  const auto cadence = storeFailureFallback(60 * MIN, 0);
  EXPECT_EQ(cadence.delayMicros, 60 * MIN);
  EXPECT_EQ(cadence.retry, 0);
  // A Smart chain on a card that stays unreadable: at most the three retry wakes, then nothing.
  uint8_t retry = 1;
  uint64_t delay = 30 * MIN;
  int wakes = 0;
  while (delay != 0 && wakes < 10) {
    ++wakes;
    const auto next = storeFailureFallback(delay, retry);
    delay = next.delayMicros;
    retry = next.retry;
  }
  EXPECT_EQ(wakes, 3);
  EXPECT_EQ(storeFailureFallback(30 * MIN, 1).delayMicros, 120 * MIN);
  EXPECT_EQ(storeFailureFallback(120 * MIN, 2).delayMicros, 360 * MIN);
  // The retries those wakes used count once the card reads again.
  EXPECT_EQ(reconcileAttempts(0, 3), 2);
  EXPECT_EQ(reconcileAttempts(2, 1), 2);
  EXPECT_EQ(reconcileAttempts(1, 0), 1);
}

// --- The pending upload --------------------------------------------------------------------------

TEST(ReadingSyncMode, OnlyAFailedPendingUploadStartsAChainAndTimerFailuresCountOnce) {
  ProgressSyncRetry::State state;
  state.observeUpload("/a.epub", Outcome::Retry, Upload{false, 1800000000, false}, MAX_RETRY_ATTEMPTS);
  EXPECT_FALSE(state.uploadPending()) << "a read-only or pull failure has nothing to upload";
  state.observeUpload("/a.epub", Outcome::Confirmed, Upload{true, 1800000000, false}, MAX_RETRY_ATTEMPTS);
  EXPECT_FALSE(state.uploadPending());
  state.observeUpload("/a.epub", Outcome::Retry, Upload{true, 1800000000, false}, MAX_RETRY_ATTEMPTS);
  ASSERT_TRUE(state.uploadPending());
  EXPECT_EQ(state.uploadAttempts, 0) << "the sleep's own failure is not a retry";
  state.observeUpload("/a.epub", Outcome::Retry, Upload{true, 1800000000, false}, MAX_RETRY_ATTEMPTS);
  EXPECT_EQ(state.uploadAttempts, 0) << "another user event for the same position does not restart";
  for (int i = 0; i < 5; ++i) {
    state.observeUpload("/a.epub", Outcome::Retry, Upload{true, 1800000000, true}, MAX_RETRY_ATTEMPTS);
  }
  EXPECT_EQ(state.uploadAttempts, MAX_RETRY_ATTEMPTS) << "capped: never an endless chain";
  EXPECT_EQ(state.uploadPath, "/a.epub");
  EXPECT_EQ(state.uploadEvent, 1800000000u) << "the local position stays named, never dropped";
}

TEST(ReadingSyncMode, AChainEndsOnSuccessSupersessionOrAPermanentFailure) {
  ProgressSyncRetry::State state;
  const auto fail = [&](const char* book, uint64_t event, bool timer) {
    state.observeUpload(book, Outcome::Retry, Upload{true, event, timer}, MAX_RETRY_ATTEMPTS);
  };
  fail("/a.epub", 1800000000, false);
  fail("/a.epub", 1800000000, true);
  EXPECT_EQ(state.uploadAttempts, 1);
  // Read on: a newer local event failing starts its own chain.
  fail("/a.epub", 1800000600, false);
  EXPECT_EQ(state.uploadAttempts, 0);
  EXPECT_EQ(state.uploadEvent, 1800000600u);
  // Another book's success never cancels it.
  state.observeUpload("/b.epub", Outcome::Confirmed, Upload{}, MAX_RETRY_ATTEMPTS);
  EXPECT_TRUE(state.uploadPending());
  // A compare that found the server newer (nothing to upload) ends it.
  state.observeUpload("/a.epub", Outcome::Retry, Upload{false, 1800000600, true}, MAX_RETRY_ATTEMPTS);
  EXPECT_FALSE(state.uploadPending());
  fail("/a.epub", 1800000600, false);
  state.observeUpload("/a.epub", Outcome::NoRetry, Upload{true, 1800000600, true}, MAX_RETRY_ATTEMPTS);
  EXPECT_FALSE(state.uploadPending()) << "auth/configuration errors never loop";
  fail("/a.epub", 1800000600, false);
  state.observeUpload("/a.epub", Outcome::Confirmed, Upload{}, MAX_RETRY_ATTEMPTS);
  EXPECT_FALSE(state.uploadPending());
  fail("/a.epub", 0, false);
  EXPECT_FALSE(state.uploadPending()) << "an event without origin time is never pushed";
  fail("/a.epub", 1800000600, false);
  state.prune("/a.epub", 0);
  EXPECT_FALSE(state.uploadPending()) << "no Wi-Fi or account left: no chain";
  fail("/a.epub", 1800000600, false);
  state.prune("/other.epub", 2);
  EXPECT_TRUE(state.uploadPending()) << "the failed close of another book keeps its own target";
}

TEST(ReadingSyncMode, UploadOutstandingFollowsTheStoredRecordOfThisExactEvent) {
  using namespace BookOrbitSyncState;
  LocalSnapshot local;
  local.has = true;
  local.timestamp = 1800000000;
  local.spine = 2;
  local.xpath = "/body/DocFragment[3]/body";
  const std::string owner(32, 'a'), doc(32, 'd');
  EXPECT_TRUE(uploadOutstanding(nullptr, owner, doc, local, false)) << "never synced";
  Record r;
  r.owner = owner;
  r.document = doc;
  r.local = local;
  for (const auto state : {State::Verified, State::Conflict}) {
    r.state = state;
    EXPECT_FALSE(uploadOutstanding(&r, owner, doc, local, false)) << "settled: unchanged, nothing to retry";
  }
  r.state = State::Pending;
  r.reason = Reason::RemoteNewerStaged;
  EXPECT_FALSE(uploadOutstanding(&r, owner, doc, local, false)) << "older than a staged remote";
  for (const auto reason : {Reason::Offline, Reason::ReadbackUnavailable, Reason::LocalChanged}) {
    r.reason = reason;
    EXPECT_TRUE(uploadOutstanding(&r, owner, doc, local, false));
  }
  r.state = State::Verified;
  LocalSnapshot readOn = local;
  readOn.timestamp += 60;
  EXPECT_TRUE(uploadOutstanding(&r, owner, doc, readOn, false)) << "read on since the confirmation";
  EXPECT_TRUE(uploadOutstanding(&r, std::string(32, 'b'), doc, local, false)) << "another account's record";
  EXPECT_FALSE(uploadOutstanding(nullptr, owner, doc, local, true)) << "another account's event is never pushed";
  LocalSnapshot unknown = local;
  unknown.timestamp = 0;
  EXPECT_FALSE(uploadOutstanding(nullptr, owner, doc, unknown, false));
  LocalSnapshot legacy = local;
  legacy.legacy = true;
  EXPECT_FALSE(uploadOutstanding(nullptr, owner, doc, legacy, false));
  // A failed transaction cannot downgrade a confirmation of the same event to "pending".
  Record offline = r;
  offline.state = State::Pending;
  offline.reason = Reason::Offline;
  EXPECT_FALSE(shouldReplace(&r, offline));
}

TEST(ReadingSyncMode, PendingUploadSurvivesSleepAndDamagedStateStartsWithoutAChain) {
  auto& app = APP_STATE;
  app.progressSyncRetry = {};
  app.openEpubPath = "/b.epub";
  app.progressSyncRetry.uploadPath = "/a.epub";
  app.progressSyncRetry.uploadEvent = 1800000000;
  app.progressSyncRetry.uploadAttempts = 2;
  JsonDocument persisted;
  app.toJson(persisted);
  app.progressSyncRetry = {};
  ASSERT_TRUE(app.fromJson(persisted.as<JsonVariantConst>()));
  EXPECT_EQ(app.progressSyncRetry.uploadPath, "/a.epub") << "kept even though another book is open";
  EXPECT_EQ(app.progressSyncRetry.uploadEvent, 1800000000u);
  EXPECT_EQ(app.progressSyncRetry.uploadAttempts, 2);
  for (const auto& [key, value] : {std::pair{"progressUploadAttempts", 4ULL}, std::pair{"progressUploadEvent", 7ULL}}) {
    JsonDocument damaged;
    app.toJson(damaged);
    damaged[key] = value;
    ASSERT_TRUE(app.fromJson(damaged.as<JsonVariantConst>()));
    EXPECT_FALSE(app.progressSyncRetry.uploadPending()) << key;
  }
  JsonDocument legacy;
  legacy["openEpubPath"] = "/a.epub";
  ASSERT_TRUE(app.fromJson(legacy.as<JsonVariantConst>()));
  EXPECT_FALSE(app.progressSyncRetry.uploadPending());
}

// --- Resume compare ------------------------------------------------------------------------------

TEST(ReadingSyncMode, OnlyAKnownLongSleepResumeIntoTheSameEpubComparesInSmartAndAggressive) {
  const uint64_t longSleep = 15 * MIN;
  EXPECT_TRUE(resumeCompareDue(Smart, true, true, longSleep, true, true));
  EXPECT_TRUE(resumeCompareDue(Aggressive, true, true, 8 * 60 * MIN, true, true));
  EXPECT_FALSE(resumeCompareDue(Saver, true, true, 8 * 60 * MIN, true, true));
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep - 1, true, true)) << "a short sleep never connects";
  EXPECT_FALSE(resumeCompareDue(Smart, true, false, 0, true, true)) << "unknown elapsed is never long";
  EXPECT_FALSE(resumeCompareDue(Smart, false, true, longSleep, true, true)) << "timer, USB, flash or cold boot";
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep, false, true)) << "Home, another book, Safe Home";
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep, true, false)) << "TXT/XTC: no BookOrbit position";
}

TEST(ReadingSyncMode, SleepTimeComesOnlyFromTheUsersAnchorAndKeepsCountingThroughTimerWakes) {
  uint64_t slept = 99;
  EXPECT_FALSE(sleptSince(0, 5 * MIN, slept)) << "cold boot, restart or lost RTC memory: no anchor";
  EXPECT_FALSE(sleptSince(60 * MIN + 1, 2 * MIN, slept)) << "the RTC clock restarted: never invented";
  const uint64_t anchor = 10 * MIN + 1;  // the user's sleep at RTC 10 min
  // Three headless retries (30 min, 2 h, 6 h) keep the anchor; the clock counts all of it.
  uint64_t now = 10 * MIN;
  for (const uint64_t retry : {30 * MIN, 120 * MIN, 360 * MIN}) now += retry;
  ASSERT_TRUE(sleptSince(anchor, now + 5 * MIN, slept));
  EXPECT_EQ(slept, (30 + 120 + 360 + 5) * MIN);
}

TEST(ReadingSyncMode, ResumeGateWaitsForAnIdleFirstPageAndAnyInputOrDelayCancels) {
  using ReadingResumeSync::Gate;
  Gate gate;
  EXPECT_FALSE(gate.due("/a.epub", 0, true)) << "not armed";
  gate.arm("/a.epub", 1000);
  EXPECT_FALSE(gate.due("/b.epub", 5000, true)) << "another book";
  EXPECT_FALSE(gate.due("/a.epub", 1200, false)) << "first page not drawn yet";
  EXPECT_FALSE(gate.due("/a.epub", 1300, true));
  EXPECT_FALSE(gate.due("/a.epub", 1300 + ReadingResumeSync::IDLE_MS - 1, true));
  EXPECT_FALSE(gate.due("/a.epub", 1300 + ReadingResumeSync::IDLE_MS, false)) << "a render or menu restarts the wait";
  EXPECT_FALSE(gate.due("/a.epub", 3000, true));
  EXPECT_TRUE(gate.due("/a.epub", 3000 + ReadingResumeSync::IDLE_MS, true));
  gate.cancel();  // input, or run() itself
  EXPECT_FALSE(gate.due("/a.epub", 9000, true));
  gate.arm("/a.epub", 1000);
  EXPECT_FALSE(gate.due("/a.epub", 1000 + ReadingResumeSync::DEADLINE_MS + 1, true)) << "too late: dropped";
  EXPECT_FALSE(gate.armed());
}

// --- Device routes (ESP sleep, RTC memory and the reader cannot be linked into the host suite) ---

TEST(ReadingSyncMode, SleepAnchorIsSetByTheUsersSleepConsumedByInteractiveBootsAndNeverByTimers) {
  const auto main = source("/src/main.cpp");
  const auto enterSleep = between(main, "void enterDeepSleep(bool fromTimeout", "\n}\n");
  EXPECT_NE(enterSleep.find("setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR, HalPowerManager::rtcClockMicros() + 1)"),
            std::string::npos);
  const auto headless = between(main, "static void synchronizeProgressHeadlessly()", "\n}\n");
  ASSERT_FALSE(headless.empty());
  EXPECT_EQ(headless.find("RTC_SLEEP_ANCHOR"), std::string::npos) << "timer wakes keep the user's anchor";
  EXPECT_NE(headless.find("ProgressSyncRetry::timerWakeTarget(retainedRetry)"), std::string::npos);
  EXPECT_NE(headless.find("storeFailureFallback("), std::string::npos);
  const auto returnToSleep = between(main, "static void returnToSleep(", "\n}\n");
  EXPECT_EQ(returnToSleep.find("RTC_SLEEP_ANCHOR"), std::string::npos) << "a rejected press keeps the anchor";
  const auto setup = main.substr(main.find("void setup()"));
  const auto verify = setup.find("gpio.verifyPowerButtonWakeup(");
  const auto consume = setup.find("setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR, 0)");
  const auto arm = setup.find("ReadingResumeSync::arm(path)");
  const auto reader = setup.find("activityManager.goToReader(path, allowFastInitialReaderRefresh");
  ASSERT_NE(consume, std::string::npos);
  EXPECT_LT(verify, consume);
  EXPECT_LT(consume, arm);
  EXPECT_LT(arm, reader) << "armed before the reader opens; it runs only from the reader's loop";
  EXPECT_NE(setup.find("wakeupReason == HalGPIO::WakeupReason::PowerButton &&"), std::string::npos);
  // Both HALs keep the words in RTC memory; the device clock is the RTC counter.
  const auto hal = source("/lib/hal/HalPowerManager.cpp");
  EXPECT_NE(hal.find("RTC_DATA_ATTR uint64_t rtcWords[HalPowerManager::RETAINED_WORDS]"), std::string::npos);
  EXPECT_NE(hal.find("return esp_rtc_get_time_us();"), std::string::npos);
}

TEST(ReadingSyncMode, ResumeCompareRunsInTheReaderUnderTheRenderLockWithoutApplyingBehindIt) {
  const auto reader = source("/src/activities/reader/EpubReaderActivity.cpp");
  const auto run = between(reader, "void EpubReaderActivity::runResumeCompare()", "\n}\n");
  ASSERT_FALSE(run.empty());
  EXPECT_LT(run.find("RenderLock lock;"), run.find("ReadingResumeSync::run("));
  EXPECT_NE(run.find("if (result.interrupted || !result.remoteStaged) return;"), std::string::npos);
  const auto adopt = between(reader, "void EpubReaderActivity::adoptStagedRemote()", "\n}\n");
  EXPECT_NE(adopt.find("ProgressSyncDeferred::readerSpine(epub)"), std::string::npos)
      << "\"When positions differ\" decides, as on an open";
  EXPECT_NE(adopt.find("armPositionChoice()"), std::string::npos);
  const auto ready = between(reader, "bool EpubReaderActivity::readyForResumeCompare() const", "\n}\n");
  for (const char* guard : {"!readingNavigationPending", "pendingManualTurn == 0", "footnoteDepth == 0",
                            "!remotePositionPending", "!positionChoicePending", "isQuickResumeEligibleBaseView()",
                            "activityManager.isRenderSettled()"}) {
    EXPECT_NE(ready.find(guard), std::string::npos) << guard;
  }
  const auto resume = source("/src/util/ReadingResumeSync.cpp");
  const auto body = between(resume, "BookOrbitAutoSync::ResumeResult run(", "\n}\n");
  EXPECT_LT(body.find("ProgressSyncNetwork::Batch batch(path, nullptr);"), body.find("syncOnResume(path, renderer)"))
      << "a Batch with a renderer would apply a remote under the open reader";
  EXPECT_NE(body.find("HalPowerManager::Lock powerLock;"), std::string::npos);
  EXPECT_NE(resume.find("pageturner::holdsCpu() || !ProgressSyncNetwork::available()"), std::string::npos);
  EXPECT_EQ(resume.find("KOReaderAutoSync"), std::string::npos) << "the retired KOSync provider stays retired";
  const auto sync = source("/src/util/BookOrbitAutoSync.cpp");
  const auto onResume = between(sync, "ResumeResult syncOnResume(", "\n}\n");
  EXPECT_NE(onResume.find("AfterProgress::None"), std::string::npos);
  EXPECT_EQ(onResume.find("applyForBook"), std::string::npos);
  const auto main = source("/src/main.cpp");
  EXPECT_NE(main.find("ReadingResumeSync::noteInput();"), std::string::npos);
  // Every abort poll (Wi-Fi association and HTTP) goes through the one input check.
  EXPECT_NE(source("/src/util/ProgressSyncNetwork.cpp").find("|| inputInterrupted()"), std::string::npos);
  EXPECT_NE(sync.find("bool userRequestedAbort() { return ProgressSyncNetwork::inputInterrupted(); }"),
            std::string::npos);
}

TEST(ReadingSyncMode, ManualSyncStaysReachableAndUngatedInEveryMode) {
  const auto settings = source("/src/activities/settings/BookOrbitSettingsActivity.cpp");
  EXPECT_NE(settings.find("std::make_unique<BookOrbitManualSyncActivity>(renderer, mappedInput)"), std::string::npos);
  EXPECT_NE(settings.find("StrId::STR_BOOKORBIT_SYNC_NOW"), std::string::npos);
  const auto sync = source("/src/util/BookOrbitAutoSync.cpp");
  const auto now = between(sync, "SyncNowResult syncNow(", "\nBookOrbitSyncState::State bookState(");
  ASSERT_FALSE(now.empty());
  EXPECT_EQ(now.find("readingSyncMode"), std::string::npos);
  EXPECT_EQ(source("/src/activities/settings/BookOrbitManualSyncActivity.cpp").find("readingSyncMode"),
            std::string::npos);
  // The open, close and sleep events run in every mode: none of them reads the mode.
  for (const char* event : {"void syncOnSleep(", "void syncOnClose(", "void syncOnOpen("}) {
    EXPECT_EQ(between(sync, event, "\n}\n").find("readingSyncMode"), std::string::npos) << event;
  }
}

}  // namespace
