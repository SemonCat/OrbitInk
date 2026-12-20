// Reading sync modes (Saver / Smart / Aggressive): settings migration, the one timer per sleep,
// Smart's bounded retry of a failed upload, timer-wake and store-failure guards, the long-sleep
// resume compare gate, and the source routes that connect them on the device.
#include <gtest/gtest.h>

#include <fstream>
#include <vector>
#include <sstream>

#include "BookOrbitSyncState.h"
#include "CrossPointState.h"
#include "ProgressSyncRetry.h"
#include "ProgressSyncSchedule.h"
#include "ReadingResumeSync.h"
#include "TimerWakePolicy.h"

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

TEST(ReadingSyncMode, ASkippedWakeNeitherEndsACadenceNorExtendsARetryChain) {
  // Skipped: the card cannot be read, or the gauge is low or untrusted (before the card).
  const uint32_t tag = chainTag("/a.epub", 1800000000);
  const auto cadence = skippedWakeFallback(60 * MIN, 0);
  EXPECT_EQ(cadence.delayMicros, 60 * MIN) << "a cadence keeps its retained delay";
  EXPECT_EQ(cadence.word, 0u);
  // A Smart chain on a card that stays unreadable: at most the three retry wakes, then nothing,
  // and RTC memory ends at "all three used" -- never at an ambiguous 0.
  uint64_t word = encodeRetry(tag, 0, /*retryArmed=*/true);
  uint64_t delay = 30 * MIN;
  std::vector<uint64_t> delays;
  while (delay != 0 && delays.size() < 10) {
    const auto next = skippedWakeFallback(delay, word);
    delay = next.delayMicros;
    word = next.word;
    delays.push_back(delay);
  }
  EXPECT_EQ(delays, (std::vector<uint64_t>{120 * MIN, 360 * MIN, 0})) << "three wakes: 30 min, 2 h, 6 h";
  const auto end = decodeRetry(word);
  EXPECT_TRUE(end.valid);
  EXPECT_EQ(end.used, MAX_RETRY_ATTEMPTS);
  EXPECT_FALSE(end.retryArmed);
  EXPECT_EQ(end.tag, tag);
  // An empty or consumed RTC copy (no timer was armed): never a retry out of nothing.
  for (const uint64_t w : {uint64_t{0}, encodeRetry(tag, 1, true), encodeRetry(tag, 3, false)}) {
    EXPECT_EQ(skippedWakeFallback(0, w).delayMicros, 0u);
    EXPECT_EQ(skippedWakeFallback(0, w).word, w) << "what RTC memory knows is kept, not reset";
  }
  // A stale or damaged word never starts a retry: a cadence timer stays a cadence.
  EXPECT_EQ(skippedWakeFallback(60 * MIN, 0x1234).delayMicros, 60 * MIN);
}

TEST(ReadingSyncMode, RetainedAttemptsJoinTheSameChainOnlyAndNeverDecrease) {
  const uint32_t tag = chainTag("/a.epub", 1800000000);
  EXPECT_NE(tag, 0u);
  EXPECT_NE(tag, chainTag("/a.epub", 1800000060)) << "read on: another chain";
  EXPECT_NE(tag, chainTag("/b.epub", 1800000000)) << "another book: another chain";
  EXPECT_EQ(reconcileAttempts(0, encodeRetry(tag, 3, false), tag), 3) << "the final skipped wake is not forgotten";
  EXPECT_EQ(reconcileAttempts(2, encodeRetry(tag, 1, true), tag), 2) << "max, never back";
  EXPECT_EQ(reconcileAttempts(1, 0, tag), 1);
  EXPECT_EQ(reconcileAttempts(0, encodeRetry(chainTag("/b.epub", 1800000000), 3, false), tag), 0)
      << "a record of another book or event (book or account changed) is ignored";
  EXPECT_EQ(reconcileAttempts(0, encodeRetry(tag, 3, false) & ~RETRY_RECORD_VALID, tag), 0) << "not a record";
  EXPECT_FALSE(decodeRetry(encodeRetry(tag, 2, true) | 0x07).valid) << "an impossible count is damage";
}

// --- The pending upload --------------------------------------------------------------------------

TEST(ReadingSyncMode, OnlyAFailedPendingUploadStartsAChainAndEachTimerWakeCountsOnce) {
  ProgressSyncRetry::State state;
  state.observeUpload("/a.epub", Outcome::Retry, Upload{false, 1800000000});
  EXPECT_FALSE(state.uploadPending()) << "a read-only or pull failure has nothing to upload";
  state.observeUpload("/a.epub", Outcome::Confirmed, Upload{true, 1800000000});
  EXPECT_FALSE(state.uploadPending());
  state.observeUpload("/a.epub", Outcome::Retry, Upload{true, 1800000000});
  ASSERT_TRUE(state.uploadPending());
  EXPECT_EQ(state.uploadAttempts, 0) << "the sleep's own failure is not a retry";
  state.observeUpload("/a.epub", Outcome::Retry, Upload{true, 1800000000});
  EXPECT_EQ(state.uploadAttempts, 0) << "another user event for the same position does not restart";
  for (int i = 0; i < 5; ++i) {
    state.consumeAttempt(MAX_RETRY_ATTEMPTS);  // a timer wake starts its retry
    state.observeUpload("/a.epub", Outcome::Retry, Upload{true, 1800000000});
  }
  EXPECT_EQ(state.uploadAttempts, MAX_RETRY_ATTEMPTS) << "capped: never an endless chain";
  EXPECT_EQ(state.uploadPath, "/a.epub");
  EXPECT_EQ(state.uploadEvent, 1800000000u) << "the local position stays named, never dropped";
}

TEST(ReadingSyncMode, AChainEndsOnSuccessSupersessionOrAPermanentFailure) {
  ProgressSyncRetry::State state;
  const auto fail = [&](const char* book, uint64_t event) {
    state.observeUpload(book, Outcome::Retry, Upload{true, event});
  };
  fail("/a.epub", 1800000000);
  state.consumeAttempt(MAX_RETRY_ATTEMPTS);
  fail("/a.epub", 1800000000);
  EXPECT_EQ(state.uploadAttempts, 1);
  // Read on: a newer local event failing starts its own chain.
  fail("/a.epub", 1800000600);
  EXPECT_EQ(state.uploadAttempts, 0);
  EXPECT_EQ(state.uploadEvent, 1800000600u);
  // Another book's success never cancels it.
  state.observeUpload("/b.epub", Outcome::Confirmed, Upload{});
  EXPECT_TRUE(state.uploadPending());
  // A compare that found the server newer (nothing to upload) ends it.
  state.observeUpload("/a.epub", Outcome::Retry, Upload{false, 1800000600});
  EXPECT_FALSE(state.uploadPending());
  fail("/a.epub", 1800000600);
  state.observeUpload("/a.epub", Outcome::NoRetry, Upload{true, 1800000600});
  EXPECT_FALSE(state.uploadPending()) << "auth/configuration errors never loop";
  fail("/a.epub", 1800000600);
  state.observeUpload("/a.epub", Outcome::Confirmed, Upload{});
  EXPECT_FALSE(state.uploadPending());
  fail("/a.epub", 0);
  EXPECT_FALSE(state.uploadPending()) << "an event without origin time is never pushed";
  fail("/a.epub", 1800000600);
  state.pruneUpload(/*possible=*/false);
  EXPECT_FALSE(state.uploadPending()) << "no Wi-Fi or account left: no chain";
  fail("/a.epub", 1800000600);
  for (const char* open : {"/other.epub", "/notes.txt", ""}) {
    state.prune(open, 0);
    EXPECT_TRUE(state.uploadPending()) << "the open book (" << open << ") never decides another book's chain";
  }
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
  EXPECT_TRUE(resumeCompareDue(Smart, true, true, longSleep, true, true, true));
  EXPECT_TRUE(resumeCompareDue(Aggressive, true, true, 8 * 60 * MIN, true, true, true));
  EXPECT_FALSE(resumeCompareDue(Saver, true, true, 8 * 60 * MIN, true, true, true));
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep - 1, true, true, true)) << "a short sleep never connects";
  EXPECT_FALSE(resumeCompareDue(Smart, true, false, 0, true, true, true)) << "unknown elapsed is never long";
  EXPECT_FALSE(resumeCompareDue(Smart, false, true, longSleep, true, true, true)) << "timer, USB, flash or cold boot";
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep, false, true, true)) << "Home, Safe Home, crash";
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep, true, false, true)) << "TXT/XTC: no BookOrbit position";
  EXPECT_FALSE(resumeCompareDue(Smart, true, true, longSleep, true, true, false)) << "not the book that slept";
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
  EXPECT_NE(enterSleep.find("setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR,"), std::string::npos);
  EXPECT_NE(enterSleep.find("HalPowerManager::rtcClockMicros() + 1"), std::string::npos);
  const auto headless = between(main, "static void synchronizeProgressHeadlessly()", "\n}\n");
  ASSERT_FALSE(headless.empty());
  EXPECT_EQ(headless.find("RTC_SLEEP_ANCHOR"), std::string::npos) << "timer wakes keep the user's anchor";
  EXPECT_NE(headless.find("ProgressSyncRetry::timerWakeTarget()"), std::string::npos);
  EXPECT_NE(headless.find("skippedWakeFallback("), std::string::npos);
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

// --- Timer capability per board, and the X4C battery rule -----------------------------------------

TEST(ReadingSyncMode, OnlyTheX3AndTheX4ClassicArmTimersNeverTheC3X4) {
  using timer_wake::Target;
  EXPECT_TRUE(timer_wake::supported(Target::X3));
  EXPECT_TRUE(timer_wake::supported(Target::X4C));
  EXPECT_FALSE(timer_wake::supported(Target::Other)) << "the C3 X4's battery latch cuts the MCU in sleep";
  const uint64_t hour = 60 * MIN;
  EXPECT_EQ(timer_wake::armedDelay(Target::Other, hour, hour, true), 0u);
  // X3: X3BatteryGuard::gateTimer() decides (including its bounded blind wakes); the X4C rule is ignored.
  EXPECT_EQ(timer_wake::armedDelay(Target::X3, hour, hour, false), hour);
  EXPECT_EQ(timer_wake::armedDelay(Target::X3, hour, 0, true), 0u);
  // X4C: only a passing fresh check arms; X3's gate is never consulted there.
  EXPECT_EQ(timer_wake::armedDelay(Target::X4C, hour, 0, true), hour);
  EXPECT_EQ(timer_wake::armedDelay(Target::X4C, hour, hour, false), 0u);
  for (const auto target : {Target::X3, Target::X4C, Target::Other}) {
    EXPECT_EQ(timer_wake::armedDelay(target, 0, hour, true), 0u) << "nothing requested: nothing armed";
  }
}

TEST(ReadingSyncMode, X4cUnattendedWorkNeedsTwoAgreeingPlausibleVoltagesAtOrAbove20Percent) {
  using namespace timer_wake;
  // A running gauge: MODE normal and a running VERSION, read live (the SDK's own readiness rule).
  const auto live = [](uint16_t a, uint16_t b) {
    X4cGaugeReading r;
    r.firstMv = a;
    r.secondMv = b;
    r.modeRead = r.versionRead = true;
    r.mode = CW2017_MODE_NORMAL;
    r.version = 0x0D;
    return r;
  };
  EXPECT_TRUE(x4cBatteryAllows(live(3900, 3905)));
  auto r = live(3900, 3905);
  r.version = 0x0F;
  EXPECT_TRUE(x4cBatteryAllows(r)) << "0x0F is the other running version";
  for (const uint8_t mode : {0xC0, 0x30, 0xF0, 0x01}) {
    r = live(3900, 3905);
    r.mode = mode;
    EXPECT_FALSE(x4cBatteryAllows(r)) << "MODE " << int(mode) << ": asleep or restarting, VCELL may be stale";
  }
  for (const uint8_t version : {0xA0, 0x00, 0xFF, 0x0C}) {
    r = live(3900, 3905);
    r.version = version;
    EXPECT_FALSE(x4cBatteryAllows(r)) << "VERSION " << int(version) << ": not running";
  }
  r = live(3900, 3905);
  r.modeRead = false;
  EXPECT_FALSE(x4cBatteryAllows(r)) << "an unread MODE fails closed";
  r = live(3900, 3905);
  r.versionRead = false;
  EXPECT_FALSE(x4cBatteryAllows(r)) << "an unread VERSION fails closed";
  EXPECT_FALSE(x4cBatteryAllows(X4cGaugeReading{})) << "nothing read";
  EXPECT_TRUE(x4cBatteryAllows(3900, 3905));
  EXPECT_TRUE(x4cBatteryAllows(X4C_UNATTENDED_MIN_MV, X4C_UNATTENDED_MIN_MV + 10));
  EXPECT_TRUE(x4cBatteryAllows(4350, 4350)) << "charging";
  EXPECT_FALSE(x4cBatteryAllows(X4C_UNATTENDED_MIN_MV - 1, 3800)) << "the lower reading decides";
  EXPECT_FALSE(x4cBatteryAllows(3600, 3600)) << "low";
  EXPECT_FALSE(x4cBatteryAllows(0, 3900)) << "a failed read (0 mV) is unknown, never healthy";
  EXPECT_FALSE(x4cBatteryAllows(0, 0));
  EXPECT_FALSE(x4cBatteryAllows(3900, 3900 + X4C_MAX_SPREAD_MV + 1)) << "readings that disagree are untrusted";
  EXPECT_FALSE(x4cBatteryAllows(4500, 4500)) << "implausible";
  EXPECT_FALSE(x4cBatteryAllows(2900, 2950));
}

TEST(ReadingSyncMode, HalArmsOneTimerPerSleepWithEachBoardsGateAndNoX3CodeOnTheX4c) {
  const auto hal = source("/lib/hal/HalPowerManager.cpp");
  const auto sleep = between(hal, "void HalPowerManager::startDeepSleep(", "\n}\n");
  ASSERT_FALSE(sleep.empty());
  const auto cleared = sleep.find("esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);");
  const auto x3 = sleep.find("if (gpio.deviceIsX3()) retryDelayMicros = X3BatteryGuard::gateTimer(retryDelayMicros);");
  const auto policy = sleep.find("timer_wake::armedDelay(");
  const auto x4c = sleep.find("target == timer_wake::Target::X4C && retryDelayMicros != 0 && unattendedBatteryCheck()");
  const auto arm = sleep.find("timer_wake::supported(target) && retryDelayMicros != 0 &&");
  const auto button = sleep.find("freeink::PowerManager::deepSleepUntilPowerButton();");
  for (const auto at : {cleared, x3, policy, x4c, arm, button}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(cleared, x3);
  EXPECT_LT(x3, policy);
  EXPECT_LT(policy, arm);
  EXPECT_LT(arm, button) << "armed before the SDK's ext1 power-key wake, which leaves the timer source alone";
  size_t arms = 0;
  for (size_t at = hal.find("esp_sleep_enable_timer_wakeup("); at != std::string::npos;
       at = hal.find("esp_sleep_enable_timer_wakeup(", at + 1)) {
    ++arms;
  }
  EXPECT_EQ(arms, 1u);
  // The X4C target is compiled in; X3 and the C3 X4 are told apart at run time as before.
  const auto target = between(hal, "timer_wake::Target HalPowerManager::timerTarget(", "\n}\n");
  EXPECT_NE(target.find("return timer_wake::Target::X4C;"), std::string::npos);
  EXPECT_NE(target.find("gpio.deviceIsX3() ? timer_wake::Target::X3 : timer_wake::Target::Other"), std::string::npos);
  // The X4C check is the read-only gauge look in X4cTimerWake.cpp (behaviour: X4cTimerWakeTest).
  const auto check = between(hal, "bool HalPowerManager::unattendedBatteryCheck()", "\n}\n");
  EXPECT_NE(check.find("return x4c_timer_wake::batteryAllows();"), std::string::npos);
  const auto x4cSrc = source("/lib/hal/X4cTimerWake.cpp");
  for (const char* never : {"readPercentageChecked", "readPercentage(", "readStatus", "loadDesignCapacity",
                            "X3Battery::", "X3BatteryGuard::", "BQ27220", "writeReg", "static uint16_t", "static bool"}) {
    EXPECT_EQ(x4cSrc.find(never), std::string::npos) << never << ": nothing written, nothing cached";
  }
  // The SDK's S3 sleep path keeps an armed timer: ext1 arm and esp_deep_sleep_start only.
  const auto sdk = source("/freeink-sdk-x4c/libs/hardware/PowerManager/src/PowerManager.cpp");
  if (!sdk.empty()) {
    EXPECT_EQ(sdk.find("esp_sleep_disable_wakeup_source"), std::string::npos);
    EXPECT_NE(sdk.find("esp_sleep_enable_ext1_wakeup(gpioMask"), std::string::npos);
    EXPECT_NE(sdk.find("esp_deep_sleep_start();"), std::string::npos);
  }
  // Recovery sleeps with 0: no timer and, by short circuit, no gauge read.
  EXPECT_NE(source("/src/main.cpp").find("powerManager.startDeepSleep(gpio, 0);\n  for (;;) delay(1000);"),
            std::string::npos);
}

TEST(ReadingSyncMode, X4cTimerWakesCheckTheGaugeBeforeCardAndRadioAndNewWorkIsGated) {
  const auto guard = source("/src/util/LowBatteryGuard.cpp");
  const auto timer = between(guard, "void checkTimerWake() {", "\n}\n");
  EXPECT_NE(timer.find("timerWakeBatteryOk = HalPowerManager::unattendedBatteryCheck();"), std::string::npos);
  // Interactive boots, X4C recovery included, read no gauge here.
  EXPECT_EQ(between(guard, "bool checkAtBoot() {", "\n}\n").find("unattendedBatteryCheck"), std::string::npos);
  EXPECT_NE(between(guard, "bool unattendedAllowed() {", "\n}\n").find("if (timerWake && !timerWakeBatteryOk) return false;"),
            std::string::npos);
  EXPECT_NE(between(guard, "void recheck(bool rendering) {", "\n}\n")
                .find("if (timerWake) timerWakeBatteryOk = HalPowerManager::unattendedBatteryCheck();"),
            std::string::npos)
      << "read again after the sync, before the re-arm";
  EXPECT_NE(guard.find("bool backgroundAllowed() { return unattendedAllowed() && HalPowerManager::unattendedBatteryCheck(); }"),
            std::string::npos);
  // Every new timer request and the resume compare ask for it.
  const auto main = source("/src/main.cpp");
  for (const char* fn : {"void enterDeepSleep(bool fromTimeout", "static void returnToSleep(",
                         "static void synchronizeProgressHeadlessly()"}) {
    EXPECT_NE(between(main, fn, "\n}\n").find("if (nextSyncDelayMicros != 0 && !LowBatteryGuard::backgroundAllowed()) "
                                               "nextSyncDelayMicros = 0;"),
              std::string::npos)
        << fn;
  }
  const auto resume = source("/src/util/ReadingResumeSync.cpp");
  EXPECT_NE(between(resume, "bool due(", "\n}\n").find("if (!LowBatteryGuard::backgroundAllowed()) {"), std::string::npos);
  // A skipped wake (low, untrusted, X4C unreadable) touches no card and counts a Smart retry.
  const auto headless = between(main, "static void synchronizeProgressHeadlessly()", "\n}\n");
  const auto checked = headless.find("LowBatteryGuard::checkTimerWake();");
  ASSERT_NE(checked, std::string::npos);
  EXPECT_LT(headless.find("LowBatteryGuard::checkAtBoot();"), checked);
  EXPECT_LT(checked, headless.find("if (!LowBatteryGuard::unattendedAllowed()) {"));
  EXPECT_LT(checked, headless.find("Storage.begin()"));
  const auto early = between(headless, "if (!LowBatteryGuard::unattendedAllowed()) {", "return;");
  ASSERT_FALSE(early.empty());
  EXPECT_NE(early.find("ProgressSyncSchedule::skippedWakeFallback("), std::string::npos);
  EXPECT_NE(early.find("setRetainedWord(ProgressSyncSchedule::RTC_RETRY, skipped.word)"), std::string::npos);
  EXPECT_NE(early.find("powerManager.startDeepSleep(gpio, skipped.delayMicros);"), std::string::npos);
  for (const char* never : {"Storage.", "APP_STATE", "SETTINGS", "WiFi.", "ProgressSyncNetwork", "BookOrbitAutoSync",
                            "ProgressSyncRetry::", "halClock"}) {
    EXPECT_EQ(early.find(never), std::string::npos) << never;
  }
}

// --- The book the user slept in --------------------------------------------------------------------

TEST(ReadingSyncMode, SleepBookIdentityMatchesOnlyTheSameFileAndIsNeverZero) {
  const uint64_t a = bookIdentity("/book.epub", 123456);
  EXPECT_NE(a, 0u);
  EXPECT_EQ(a, bookIdentity("/book.epub", 123456));
  EXPECT_NE(a, bookIdentity("/different.epub", 123456)) << "state.json names another book";
  EXPECT_NE(a, bookIdentity("/book.epub", 123457)) << "another file at the same path";
  EXPECT_TRUE(sameSleepBook(a, bookIdentity("/book.epub", 123456)));
  EXPECT_FALSE(sameSleepBook(a, bookIdentity("/different.epub", 123456)));
  EXPECT_FALSE(sameSleepBook(0, 0)) << "cold reset or a sleep outside the reader: no identity";
  EXPECT_FALSE(sameSleepBook(a, 0)) << "the book cannot be opened";
  EXPECT_FALSE(sameSleepBook(0, a));
}

TEST(ReadingSyncMode, SleepBookIsRecordedWithTheAnchorKeptByTimersAndCheckedBeforeArming) {
  const auto main = source("/src/main.cpp");
  const auto enterSleep = between(main, "void enterDeepSleep(bool fromTimeout", "\n}\n");
  const auto book = enterSleep.find("setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_BOOK, sleepBook);");
  const auto anchor = enterSleep.find("setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR,");
  ASSERT_NE(book, std::string::npos);
  EXPECT_LT(book, anchor);
  EXPECT_NE(enterSleep.find("APP_STATE.lastSleepFromReader && FsHelpers::hasEpubExtension(APP_STATE.openEpubPath)"),
            std::string::npos);
  EXPECT_NE(enterSleep.find("sleepBook != 0 ? HalPowerManager::rtcClockMicros() + 1 : 0"), std::string::npos)
      << "no book, no anchor";
  for (const char* fn : {"static void synchronizeProgressHeadlessly()", "static void returnToSleep("}) {
    EXPECT_EQ(between(main, fn, "\n}\n").find("RTC_SLEEP_BOOK"), std::string::npos) << fn;
  }
  const auto setup = main.substr(main.find("void setup()"));
  const auto read = setup.find("HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_SLEEP_BOOK)");
  const auto clear = setup.find("setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_BOOK, 0)");
  const auto retry = setup.find("ProgressSyncRetry::absorbRetainedAttempts();");
  const auto same = setup.find("ProgressSyncSchedule::sameSleepBook(sleepBook, ReadingResumeSync::bookIdentity(path))");
  const auto arm = setup.find("ReadingResumeSync::arm(path)");
  for (const auto at : {read, clear, retry, same, arm}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(read, clear);
  EXPECT_LT(clear, same);
  EXPECT_LT(same, arm);
  EXPECT_LT(setup.find("gpio.verifyPowerButtonWakeup("), retry) << "a rejected press keeps the retry record";
  EXPECT_EQ(setup.find("setRetainedWord(ProgressSyncSchedule::RTC_RETRY, 0)"), std::string::npos)
      << "an interactive boot folds skipped attempts in; it never forgets them";
  // No path reaches a log line or the network before the first page.
  const auto resume = source("/src/util/ReadingResumeSync.cpp");
  std::istringstream lines(resume);
  for (std::string line; std::getline(lines, line);) {
    if (line.find("LOG_") != std::string::npos) EXPECT_EQ(line.find("path"), std::string::npos) << line;
  }
  const auto armLog = between(main, "Long sleep, but not the book that slept", "\n");
  EXPECT_EQ(armLog.find("%s"), std::string::npos);
}

TEST(ReadingSyncMode, APressDuringABlockedRequestCountsAsInterruptingTheCompare) {
  const auto resume = source("/src/util/ReadingResumeSync.cpp");
  const auto run = between(resume, "BookOrbitAutoSync::ResumeResult run(", "\n}\n");
  const auto sync = run.find("syncOnResume(path, renderer)");
  const auto poll = run.find("if (!result.interrupted && ProgressSyncNetwork::inputInterrupted()) result.interrupted = true;");
  const auto observerOff = run.find("ProgressSyncNetwork::setInterruptObserver(nullptr);");
  for (const auto at : {sync, poll, observerOff}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(sync, poll);
  EXPECT_LT(poll, observerOff) << "the final poll still hands a page turn back";
}

}  // namespace
