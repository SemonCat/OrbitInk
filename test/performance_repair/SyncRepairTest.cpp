#include <gtest/gtest.h>

#include "BlePageTurnerHost.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <CrossPointSettings.h>
#include <CrossPointState.h>
#include <Epub/SectionMetadata.h>
#include <Epub/VisibleText.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <KOReaderDocumentId.h>
#include <BookOrbitSyncClient.h>
#include <ProgressPullPolicy.h>
#include <WiFi.h>
#include <activities/reader/EpubReaderUtils.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

#include "LowBatteryGuardStub.h"
#include "ProgressSyncDeferred.h"
#include "ProgressSyncNetwork.h"
#include "PageStartRecord.h"
#include "ProgressSyncPosition.h"
#include "BookOrbitSyncStateStore.h"

extern std::string g_testBookOrbitOwner;

namespace {
class SyncRepair : public testing::Test {
 protected:
  void SetUp() override {
    HalStorage::resetTestFiles();
    APP_STATE = {};
    Epub::defaultCachedPages.reset();
    Epub::defaultPageStarts.clear();
    Epub::compatibleLayout = true;
    Epub::partialLayout = false;
    WiFi = {};
    gpio = {};
    LowBatteryGuardStub::unattended = true;
    LowBatteryGuardStub::critical = false;
    LowBatteryGuardStub::pollRequests = 0;
    KOReaderDocumentId::reads = 0;
    KOReaderDocumentId::identity = std::string(32, 'a');
    g_testBookOrbitOwner = std::string(32, 'c');  // the configured BookOrbit account
    EpubReaderUtils::owner = {};
    EpubReaderUtils::haveProgress = false;
    EpubReaderUtils::saveWorks = true;
    EpubReaderUtils::saves = 0;
    EpubReaderUtils::timestamp = 0;
    EpubReaderUtils::legacy = false;
  }
  static DeferredProgress remote(bool start = false) {
    DeferredProgress progress;
    progress.provider = 2;
    progress.path = "/book.epub";
    progress.document = KOReaderDocumentId::identity;
    progress.xpath = start ? "/body/DocFragment[2]/body" : "/body/DocFragment[2]/body/p[2]/text().1";
    progress.percentage = 0.7f;
    progress.timestamp = 1800000000;
    progress.owner = std::string(32, 'c');  // staged under the configured account
    return progress;
  }
  // v35 layout: paragraph LUT, li LUT, then the visible-text LUT (page starts 0 and 3 = "two").
  static void finalizedSection(int spine = 0, uint32_t secondPageEntry = 3) {
    constexpr uint16_t count = 2;
    constexpr uint32_t lutOffset = 128;
    constexpr uint32_t liLutOffset = lutOffset + sizeof(count) * (count + 1);
    constexpr uint32_t visibleLutOffset = liLutOffset + sizeof(uint16_t) * count;
    std::vector<uint8_t> bytes(visibleLutOffset + sizeof(uint32_t) * count, 0);
    std::memcpy(bytes.data() + sectionmetadata::HEADER_SIZE - sizeof(uint32_t), &liLutOffset, sizeof(liLutOffset));
    std::memcpy(bytes.data() + visibleLutOffset + sizeof(uint32_t), &secondPageEntry, sizeof(secondPageEntry));
    bytes[0] = sectionmetadata::FILE_VERSION;
    std::memcpy(bytes.data() + sectionmetadata::HEADER_SIZE - sizeof(uint32_t) * 4 - sizeof(count), &count, sizeof(count));
    std::memcpy(bytes.data() + sectionmetadata::HEADER_SIZE - sizeof(uint32_t) * 2, &lutOffset, sizeof(lutOffset));
    std::memcpy(bytes.data() + lutOffset, &count, sizeof(count));
    for (uint16_t i = 0; i < count; ++i) {
      const uint16_t paragraph = i + 1;
      std::memcpy(bytes.data() + lutOffset + sizeof(count) * (i + 1), &paragraph, sizeof(paragraph));
    }
    HalStorage::registerTestFile("/cache/sections/" + std::to_string(spine) + ".bin", std::move(bytes));
  }
  // The same chapter as a SUSPENDED build (stock 3.11 S1: the reader left page 12 of an incomplete
  // chapter): PARTIAL_VERSION, watermark count 2, so pageCount() reads nothing and the saved count
  // is the reader's estimate.
  static void partialSection(int spine = 0, uint32_t secondPageEntry = 3) {
    finalizedSection(spine, secondPageEntry);
    auto bytes = HalStorage::readTestFile("/cache/sections/" + std::to_string(spine) + ".bin");
    bytes[0] = sectionmetadata::PARTIAL_VERSION;
    const uint32_t consumed = 4096, total = 14692;  // watermark trailer after the LUTs
    bytes.insert(bytes.end(), reinterpret_cast<const uint8_t*>(&consumed), reinterpret_cast<const uint8_t*>(&consumed) + 4);
    bytes.insert(bytes.end(), reinterpret_cast<const uint8_t*>(&total), reinterpret_cast<const uint8_t*>(&total) + 4);
    HalStorage::registerTestFile("/cache/sections/" + std::to_string(spine) + ".bin", std::move(bytes));
  }
};

TEST_F(SyncRepair, SharedPositionCacheInvalidatesIdentityPageDenominatorAndLayout) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  // An exact page start (finalized section, same page count): cached. Fallbacks are not (below).
  const CrossPointPosition position{1, 1, 2};
  finalizedSection(1);
  const std::string identity(32, 'a');
  const auto first = ProgressSyncPosition::resolve(book, position, identity);
  ASSERT_FALSE(first.xpath.empty());
  ASSERT_GT(book->streamCalls(), 0);
  const int streams = book->streamCalls();
  const auto warm = ProgressSyncPosition::resolve(book, position, identity);
  EXPECT_EQ(warm.xpath, first.xpath);
  EXPECT_NEAR(warm.percentage, first.percentage, 0.000001f);  // JSON's serialized decimal precision.
  EXPECT_EQ(book->streamCalls(), streams);
  ProgressSyncPosition::resolve(book, position, std::string(32, 'b'));
  EXPECT_GT(book->streamCalls(), streams);
  int previous = book->streamCalls();
  ProgressSyncPosition::resolve(book, position, std::string(32, 'b'));
  EXPECT_EQ(book->streamCalls(), previous) << "the exact anchor is cached per identity";
  auto changedLayout = HalStorage::readTestFile("/cache/sections/1.bin");
  changedLayout[1] = 42;  // Different font ID, same finalized page-count metadata.
  HalStorage::registerTestFile("/cache/sections/1.bin", std::move(changedLayout));
  ProgressSyncPosition::resolve(book, position, std::string(32, 'b'));
  EXPECT_GT(book->streamCalls(), previous);
  // A page whose start is unknown (count differs from the finished layout): an estimate, never
  // cached, so a later exact page start is never hidden by it.
  previous = book->streamCalls();
  ProgressSyncPosition::resolve(book, {1, 4, 10}, std::string(32, 'b'));
  ProgressSyncPosition::resolve(book, {1, 4, 10}, std::string(32, 'b'));
  EXPECT_GE(book->streamCalls(), previous + 2);
}

TEST_F(SyncRepair, TornPositionFileFallsBackAndUnverifiedTempNeverBecomesLive) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  finalizedSection(1);
  HalStorage::registerTestFile("/cache/sync_position.json", {'{'});
  HalStorage::registerTestFile("/cache/sync_position.json.tmp", {'{', '}'});
  const auto position = ProgressSyncPosition::resolve(book, {1, 1, 2}, std::string(32, 'a'));
  EXPECT_FALSE(position.xpath.empty());
  EXPECT_GT(book->streamCalls(), 0);
  EXPECT_FALSE(Storage.exists("/cache/sync_position.json.tmp"));
  const auto streams = book->streamCalls();
  ProgressSyncPosition::resolve(book, {1, 1, 2}, std::string(32, 'a'));
  EXPECT_EQ(book->streamCalls(), streams);
}

TEST_F(SyncRepair, TwoProvidersShareOneAssociationIdentityAndTeardown) {
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    ASSERT_TRUE(ProgressSyncNetwork::connect());
    const auto first = ProgressSyncNetwork::binaryDocument("/book.epub");
    ProgressSyncNetwork::disconnect();
    EXPECT_EQ(WiFi.stops, 0);
    ASSERT_TRUE(ProgressSyncNetwork::connect());
    EXPECT_EQ(ProgressSyncNetwork::binaryDocument("/book.epub"), first);
    EXPECT_EQ(KOReaderDocumentId::reads, 1);
    EXPECT_EQ(WiFi.associations, 1);
  }
  EXPECT_EQ(WiFi.stops, 1);
  EXPECT_FALSE(ProgressSyncNetwork::active());
}

TEST_F(SyncRepair, BluetoothRadioStopsBeforeWifiAndARadioThatWillNotStopDefersTheSync) {
  pageturner::prepareForWifiCalls = 0;
  pageturner::prepareForWifiResult = false;
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_FALSE(ProgressSyncNetwork::connect());
    EXPECT_EQ(WiFi.associations, 0);  // Wi-Fi never started beside the radio
  }
  EXPECT_EQ(pageturner::prepareForWifiCalls, 1);
  pageturner::prepareForWifiResult = true;
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_TRUE(ProgressSyncNetwork::connect());
    EXPECT_EQ(WiFi.associations, 1);
  }
  EXPECT_EQ(pageturner::prepareForWifiCalls, 2);
}

TEST_F(SyncRepair, FailedAssociationIsSharedButNextEventRetries) {
  WiFi.succeeds = false;
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_FALSE(ProgressSyncNetwork::connect());
    EXPECT_FALSE(ProgressSyncNetwork::connect());
    EXPECT_EQ(WiFi.associations, 1);
  }
  WiFi.succeeds = true;
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_TRUE(ProgressSyncNetwork::connect());
    EXPECT_EQ(WiFi.associations, 2);
  }
  EXPECT_EQ(WiFi.stops, 2);
}

TEST_F(SyncRepair, UnusedBatchLeavesExistingRadioAloneAndButtonAbortIsShared) {
  WiFi.connected = true;
  { ProgressSyncNetwork::Batch batch("/book.epub"); }
  EXPECT_TRUE(WiFi.connected);
  EXPECT_EQ(WiFi.stops, 0);
  WiFi.succeeds = false;
  gpio.pressed = true;
  const auto before = millis();
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_FALSE(ProgressSyncNetwork::connect());
    EXPECT_FALSE(ProgressSyncNetwork::connect());
    EXPECT_EQ(millis(), before);
    EXPECT_EQ(WiFi.associations, 1);
  }
}

// TDA/SYSDWN/FD or an untrusted gauge: automatic batches (open, close, sleep,
// timer) never start the radio and repeated provider calls do not retry it.
// Manual sync outside a batch still connects unless the battery is critical.
TEST_F(SyncRepair, LowBatteryRefusesAutomaticRadioAndCriticalRefusesManual) {
  LowBatteryGuardStub::unattended = false;
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_FALSE(ProgressSyncNetwork::connect());
    EXPECT_FALSE(ProgressSyncNetwork::connect());
  }
  EXPECT_EQ(WiFi.associations, 0);
  EXPECT_EQ(WiFi.stops, 0);
  EXPECT_FALSE(ProgressSyncNetwork::available());
  EXPECT_TRUE(ProgressSyncNetwork::connect());  // manual, user-attended
  EXPECT_EQ(WiFi.associations, 1);
  ProgressSyncNetwork::disconnect();

  LowBatteryGuardStub::critical = true;
  EXPECT_FALSE(ProgressSyncNetwork::connect());
  EXPECT_EQ(WiFi.associations, 1);

  LowBatteryGuardStub::unattended = true;  // charged: the next event syncs again
  LowBatteryGuardStub::critical = false;
  EXPECT_EQ(LowBatteryGuardStub::pollRequests, 0);  // a refused batch never used the radio
  {
    ProgressSyncNetwork::Batch batch("/book.epub");
    EXPECT_TRUE(ProgressSyncNetwork::connect());
    EXPECT_EQ(LowBatteryGuardStub::pollRequests, 0);
  }
  EXPECT_EQ(WiFi.associations, 2);
  // After the radio is torn down, the awake guard re-reads the battery at once.
  EXPECT_EQ(LowBatteryGuardStub::pollRequests, 1);
  { ProgressSyncNetwork::Batch unused("/book.epub"); }
  EXPECT_EQ(LowBatteryGuardStub::pollRequests, 1);
}

TEST_F(SyncRepair, InteriorAnchorWaitsForCompleteCompatibleLayoutAndSurvivesSaveFailure) {
  GfxRenderer renderer;
  auto candidate = remote();
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  EXPECT_EQ(ProgressSyncDeferred::readerSpine(book), 1);
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  Epub::defaultCachedPages = 20;
  Epub::partialLayout = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  Epub::partialLayout = false;
  Epub::compatibleLayout = false;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
  Epub::compatibleLayout = true;
  EpubReaderUtils::saveWorks = false;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
  EpubReaderUtils::saveWorks = true;
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::pages, 20);
  EXPECT_GT(EpubReaderUtils::page, 0);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
}

TEST_F(SyncRepair, ChapterStartUsesUnknownDenominatorWithoutLayoutAndKeepsChronology) {
  GfxRenderer renderer;
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote(true)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::page, 0);
  EXPECT_EQ(EpubReaderUtils::pages, 0);
  EpubReaderUtils::timestamp += 1;
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
}

TEST_F(SyncRepair, UnknownChapterStartParticipatesInProviderTimestampOrderingWithoutXhtml) {
  GfxRenderer renderer;
  const auto candidate = remote(true);
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  ASSERT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  CrossPointPosition position{EpubReaderUtils::spine, EpubReaderUtils::page, EpubReaderUtils::pages};
  const auto fraction = ProgressSyncPosition::chapterProgress(position, book->getSpineItemsCount());
  ASSERT_TRUE(fraction.has_value());
  EXPECT_EQ(*fraction, 0.0f);
  const auto mapped = ProgressSyncPosition::resolve(book, position, candidate.document);
  EXPECT_EQ(mapped.xpath, candidate.xpath);
  EXPECT_EQ(book->streamCalls(), 0);
  EXPECT_EQ(book->calculateProgress(position.spineIndex, *fraction), mapped.percentage);
  using namespace ProgressPullPolicy;
  DecisionInput input{true, EpubReaderUtils::timestamp, RemoteState::Found, candidate.timestamp - 1};
  EXPECT_EQ(decide(input), SyncAction::PushLocal);
  input.remoteTimestamp = candidate.timestamp + 1;
  EXPECT_EQ(decide(input), SyncAction::PullRemote);
  input.remoteTimestamp = candidate.timestamp;
  input.localSameAsRemote = true;
  EXPECT_EQ(decide(input), SyncAction::AlreadySynced);
  input.remoteState = RemoteState::Missing;
  EXPECT_EQ(decide(input), SyncAction::PushLocal);
  input.remoteState = RemoteState::Unavailable;
  EXPECT_EQ(decide(input), SyncAction::Abort);
}

TEST_F(SyncRepair, LocalChapterFractionRejectsInvalidRecordsAndPreservesKnownDenominators) {
  EXPECT_EQ(ProgressSyncPosition::chapterProgress({1, 4, 10}, 2), 0.4f);
  EXPECT_EQ(ProgressSyncPosition::chapterProgress({1, 0, 0}, 2), 0.0f);
  for (const CrossPointPosition invalid : {CrossPointPosition{-1, 0, 1}, {2, 0, 1}, {0, -1, 1},
                                           {0, 0, -1}, {0, 1, 0}, {0, 10, 10}}) {
    EXPECT_FALSE(ProgressSyncPosition::chapterProgress(invalid, 2).has_value());
  }
}

TEST_F(SyncRepair, AutomaticMappingUsesTheSamePageStartBoundaryAsTheReader) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  Epub::defaultCachedPages = 2;
  finalizedSection();
  CrossPointPosition readerPosition{0, 1, 2};
  // The reader passes the page's LUT start offset (3 = "two"), as headless sync reads it.
  readerPosition.paragraphIndex = 1;
  readerPosition.hasParagraphIndex = true;
  readerPosition.visibleTextOffset = 3;
  readerPosition.hasVisibleTextOffset = true;
  const auto expected = ProgressMapper::toSavedProgress(book, readerPosition);
  const auto actual = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
  ASSERT_EQ(expected.xpath, "/body/DocFragment[1]/body/p[2]/text()[1].0");
  EXPECT_EQ(actual.xpath, expected.xpath);
  EXPECT_EQ(actual.percentage, expected.percentage);
  const auto streams = book->streamCalls();
  EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a')).xpath, expected.xpath);
  EXPECT_EQ(book->streamCalls(), streams);
  HalFile cache;
  ASSERT_TRUE(Storage.openFileForRead("Test", "/cache/sync_position.json", cache));
  JsonDocument old;
  ASSERT_FALSE(deserializeJson(old, cache));
  cache.close();
  for (int version : {1, 2, 3}) {  // v3 held paragraph anchors: recomputed, never reused
    old["version"] = version;
    old["xpath"] = "/body/DocFragment[1]/body/p[2]";
    std::string stale;
    serializeJson(old, stale);
    HalStorage::registerTestFile("/cache/sync_position.json", {stale.begin(), stale.end()});
    EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a')).xpath, expected.xpath);
    EXPECT_GT(book->streamCalls(), streams);
  }
}

TEST_F(SyncRepair, HeadlessCacheMissCannotReplaceTheReadersParagraphBoundary) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  Epub::defaultCachedPages = 2;
  finalizedSection();
  CrossPointPosition readerPosition{0, 1, 2};
  readerPosition.paragraphIndex = 1;
  readerPosition.hasParagraphIndex = true;
  readerPosition.visibleTextOffset = 3;
  readerPosition.hasVisibleTextOffset = true;
  const auto expected = ProgressMapper::toSavedProgress(book, readerPosition);
  const auto headless = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
  EXPECT_EQ(headless.xpath, expected.xpath);
  const auto streams = book->streamCalls();
  EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a')).xpath, expected.xpath);
  EXPECT_EQ(book->streamCalls(), streams);
}

TEST_F(SyncRepair, FailedParagraphMetadataReadRetriesBeforeCachingTheAnchor) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  for (const size_t failAt : {size_t{19}, size_t{128}}) {
    SCOPED_TRACE(failAt);
    finalizedSection();
    Storage.remove("/cache/sync_position.json");
    HalStorage::setReadFailure("/cache/sections/0.bin", failAt);
    const auto writes = HalStorage::writeOpenAttempts("/cache/sync_position.json.tmp");
    const auto coarse = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
    EXPECT_NE(coarse.xpath.find("/p[2]"), std::string::npos);
    EXPECT_EQ(HalStorage::writeOpenAttempts("/cache/sync_position.json.tmp"), writes);
    const auto streams = book->streamCalls();
    HalStorage::setReadFailure("/cache/sections/0.bin", std::numeric_limits<size_t>::max());
    const auto repaired = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
    EXPECT_EQ(repaired.xpath, "/body/DocFragment[1]/body/p[2]/text()[1].0");  // page-start anchor
    EXPECT_GT(book->streamCalls(), streams);
    const auto warmStreams = book->streamCalls();
    EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a')).xpath, repaired.xpath);
    EXPECT_EQ(book->streamCalls(), warmStreams);
  }
}

TEST_F(SyncRepair, SectionMetadataValidatesFinalizationBoundsAndIoFailures) {
  finalizedSection();
  auto file = Storage.open("/cache/sections/0.bin");
  EXPECT_EQ(sectionmetadata::pageCount(file), 2);
  EXPECT_EQ(sectionmetadata::paragraphIndexForPage(file, 0), 1);
  EXPECT_EQ(sectionmetadata::paragraphIndexForPage(file, 1), 2);
  EXPECT_FALSE(sectionmetadata::paragraphIndexForPage(file, 2));
  HalStorage::setReadFailure("/cache/sections/0.bin", 128);
  EXPECT_FALSE(sectionmetadata::paragraphIndexForPage(file, 0));
  HalStorage::setReadFailure("/cache/sections/0.bin", std::numeric_limits<size_t>::max());
  HalStorage::setSeekFailure("/cache/sections/0.bin", true);
  EXPECT_FALSE(sectionmetadata::pageCount(file));
  EXPECT_FALSE(sectionmetadata::paragraphIndexForPage(file, 0));
  for (const uint8_t version : {uint8_t{0}, uint8_t{0xFE - (sectionmetadata::FILE_VERSION - 28)}}) {
    auto bytes = HalStorage::readTestFile("/cache/sections/0.bin");
    bytes[0] = version;
    HalStorage::registerTestFile("/cache/sections/0.bin", std::move(bytes));
    auto incomplete = Storage.open("/cache/sections/0.bin");
    EXPECT_FALSE(sectionmetadata::pageCount(incomplete));
  }
  auto bytes = HalStorage::readTestFile("/cache/sections/0.bin");
  bytes.resize(sectionmetadata::HEADER_SIZE + 1);
  HalStorage::registerTestFile("/cache/sections/0.bin", std::move(bytes));
  auto truncated = Storage.open("/cache/sections/0.bin");
  EXPECT_FALSE(sectionmetadata::paragraphIndexForPage(truncated, 0));
}

// Review 810e8e7 #2: a staged record that resolves to this very event's own page (equal event
// time, other anchor format) is not a pull. Nothing in progress.bin moves, quick resume stays,
// the record is remembered as this event's equivalent, and the next decision is AlreadySynced,
// so it is never staged again.
TEST_F(SyncRepair, EqualTimeRecordOnTheSamePageIsRememberedNotReapplied) {
  GfxRenderer renderer;
  const auto candidate = remote(true);  // maps to spine 1, page 0
  EpubReaderUtils::haveProgress = true;
  EpubReaderUtils::spine = 1;
  EpubReaderUtils::page = 0;
  EpubReaderUtils::pages = 0;
  EpubReaderUtils::timestamp = candidate.timestamp;
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  APP_STATE.quickResumeSkipRenderEligible = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::SamePosition);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  EXPECT_TRUE(APP_STATE.quickResumeSkipRenderEligible);

  BookOrbitSyncState::Record stored;
  ASSERT_TRUE(BookOrbitSyncStateStore::load("/cache", candidate.owner, candidate.document, stored));
  EXPECT_EQ(stored.state, BookOrbitSyncState::State::Verified);
  BookOrbitSyncState::LocalSnapshot local;
  local.has = true;
  local.timestamp = candidate.timestamp;
  local.spine = 1;
  const bool equivalent = BookOrbitSyncState::remoteKnownEquivalent(&stored, candidate.owner, candidate.document,
                                                                     local, candidate.xpath, candidate.timestamp);
  EXPECT_TRUE(equivalent);
  using namespace ProgressPullPolicy;
  DecisionInput input{true, candidate.timestamp, RemoteState::Found, candidate.timestamp};
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(false, false, false, equivalent);
  EXPECT_EQ(decide(input), SyncAction::AlreadySynced);
  // A genuinely newer record (another device read on) is still pulled, equivalent or not.
  input.remoteTimestamp = candidate.timestamp + 60;
  input.localSameAsRemote = BookOrbitSyncState::remoteKnownEquivalent(
      &stored, candidate.owner, candidate.document, local, candidate.xpath, input.remoteTimestamp);
  EXPECT_EQ(decide(input), SyncAction::PullRemote);
  // A deliberate reread is a new local event: the old equivalence no longer applies to it.
  local.timestamp = candidate.timestamp + 120;
  EXPECT_FALSE(BookOrbitSyncState::remoteKnownEquivalent(&stored, candidate.owner, candidate.document, local,
                                                         candidate.xpath, candidate.timestamp));
}

TEST_F(SyncRepair, AnAppliedOrUnmappableRecordIsNotReportedAsSamePosition) {
  GfxRenderer renderer;
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote(true)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));  // no local event: applied
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Applied);
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));  // nothing staged
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
}

// Review 810e8e7 #3: a web reset at the very anchor the device already shows still goes through
// staging (so it is marked and acknowledged), instead of the same-position shortcut.
TEST_F(SyncRepair, AWebResetAtTheSameAnchorIsStillStagedAndMarked) {
  using namespace ProgressPullPolicy;
  const uint64_t local = 1800000000;
  DecisionInput input{true, local, RemoteState::Found, local + 30};
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(true, /*webReset=*/true, false, false);
  EXPECT_FALSE(input.localSameAsRemote);
  EXPECT_EQ(decide(input), SyncAction::PullRemote);
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(true, /*webReset=*/false, false, false);
  EXPECT_EQ(decide(input), SyncAction::AlreadySynced);  // the 3.11 echo of our own push

  // Through the real handoff: the reset lands on the page the device already shows and is
  // still marked for acknowledgement, without rewriting progress.bin.
  GfxRenderer renderer;
  auto reset = remote(true);
  reset.xpath = "/body/DocFragment[1]/body";
  reset.percentage = 0.0f;
  reset.bookOrbitReset = true;
  EpubReaderUtils::haveProgress = true;
  EpubReaderUtils::spine = 0;
  EpubReaderUtils::page = 0;
  EpubReaderUtils::pages = 0;
  EpubReaderUtils::timestamp = reset.timestamp;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::SamePosition);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_EQ(APP_STATE.bookOrbitResetPath, "/book.epub");
  EXPECT_EQ(APP_STATE.bookOrbitResetTimestamp, reset.timestamp);
  EXPECT_FALSE(APP_STATE.bookOrbitResetAcknowledged);
  EXPECT_EQ(APP_STATE.bookOrbitResetOwner, reset.owner);
}

// Review 810e8e7 #5 through the real handoff (the one path every pull and web reset takes:
// reader, open/close/sleep, headless timer handoff, manual sync). Account B ('c', configured)
// applies its newer remote over account A's ('b') unsynced offline event.
namespace {
const std::string kAccountA(32, 'b');
const std::string kHeldA = "/cache/bosync_held_" + std::string(32, 'b') + "_" + std::string(32, 'a') + ".json";
void localEventOfA(uint64_t ts) {
  EpubReaderUtils::haveProgress = true;
  EpubReaderUtils::spine = 0;
  EpubReaderUtils::page = 0;
  EpubReaderUtils::pages = 0;
  EpubReaderUtils::timestamp = ts;
  EpubReaderUtils::owner = BookOrbitSyncState::ownerFromHex(kAccountA);
}
}  // namespace

TEST_F(SyncRepair, AnotherAccountsPullHoldsTheReplacedEventAndFailsClosed) {
  GfxRenderer renderer;
  const auto candidate = remote(true);
  localEventOfA(candidate.timestamp - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));

  HalStorage::failWriteOpen(kHeldA + ".tmp");
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::saves, 0);                    // A's event stays
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());          // and so does B's handoff
  HalStorage::allowWriteOpen(kHeldA + ".tmp");

  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(EpubReaderUtils::owner), candidate.owner);
  BookOrbitSyncState::LocalSnapshot held;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld("/cache", kAccountA, candidate.document, held));
  EXPECT_EQ(held.timestamp, candidate.timestamp - 600);
  EXPECT_EQ(held.spine, 0);

  // B (configured) never restores it; A, configured again, does before its sync decides.
  EXPECT_EQ(ProgressSyncDeferred::restoreHeldForCurrentAccount("/cache", candidate.document),
            BookOrbitSyncStateStore::RestoreResult::None);
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  g_testBookOrbitOwner = kAccountA;
  APP_STATE.quickResumeSkipRenderEligible = true;
  EXPECT_EQ(ProgressSyncDeferred::restoreHeldForCurrentAccount("/cache", candidate.document),
            BookOrbitSyncStateStore::RestoreResult::Restored);
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  EXPECT_EQ(EpubReaderUtils::timestamp, candidate.timestamp - 600);  // never restamped
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(EpubReaderUtils::owner), kAccountA);
  EXPECT_FALSE(APP_STATE.quickResumeSkipRenderEligible);
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld("/cache", candidate.owner, candidate.document, held));
  EXPECT_EQ(held.spine, 1);  // B's applied position is now held for B
}

TEST_F(SyncRepair, AWebResetOfAnotherAccountAlsoHoldsTheReplacedEvent) {
  GfxRenderer renderer;
  auto reset = remote(true);
  reset.xpath = "/body/DocFragment[1]/body";
  reset.percentage = 0.0f;
  reset.bookOrbitReset = true;
  localEventOfA(reset.timestamp - 60);
  EpubReaderUtils::spine = 1;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  BookOrbitSyncState::LocalSnapshot held;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld("/cache", kAccountA, reset.document, held));
  EXPECT_EQ(held.spine, 1);
}

// Stock 3.11 S1: page 1 of an incomplete chapter saved with an ESTIMATED count (59). The outbound
// anchor is the page's own start (3 = "two"), never the 1/59 ratio estimate, and the estimate is
// never compared with the partial's watermark.
TEST_F(SyncRepair, AnIncompleteChapterUploadsTheActualPageStartNotARatio) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  partialSection();
  const auto actual = ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000000);
  EXPECT_EQ(actual.xpath, "/body/DocFragment[1]/body/p[2]/text()[1].0");
  const auto ratio = ProgressMapper::toSavedProgress(book, CrossPointPosition{0, 1, 59});
  EXPECT_NE(ratio.xpath, actual.xpath) << "the fixture must tell the ratio fallback apart";
}

// Review b759168: page 1 of a PARTIAL section is a full-page image (no text of its own). Its
// anchor is the paragraph it follows (paragraphIndexForPage(page - 1)), cached as exact; with no
// paragraph there either, the estimate is not cached.
TEST_F(SyncRepair, AnImagePageOfAPartialSectionAnchorsAtItsParagraphNotARatio) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  partialSection(0, 3 | visibletext::NO_TEXT_FLAG);
  const auto first = ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000000);
  EXPECT_EQ(first.xpath, "/body/DocFragment[1]/body/p[1]");
  const int streams = book->streamCalls();
  EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000000).xpath, first.xpath);
  EXPECT_EQ(book->streamCalls(), streams) << "the paragraph anchor is exact and cached";

  HalStorage::resetTestFiles();
  partialSection(0, 3 | visibletext::NO_TEXT_FLAG);
  auto bytes = HalStorage::readTestFile("/cache/sections/0.bin");
  const uint16_t zero = 0;
  std::memcpy(bytes.data() + 128 + 2, &zero, sizeof(zero));  // page 0's paragraph entry
  HalStorage::registerTestFile("/cache/sections/0.bin", bytes);
  const auto ratio = ProgressMapper::toSavedProgress(book, CrossPointPosition{0, 1, 59});
  EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000000).xpath, ratio.xpath);
  const int before = book->streamCalls();
  ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000000);
  EXPECT_GT(book->streamCalls(), before) << "no usable page text or paragraph: the estimate is never cached";
}

// The reader's recorded page start for the saved event wins even when no section file is left
// (cache cleared, or the build never reached SD); it binds to that event only.
TEST_F(SyncRepair, TheRecordedPageStartBindsToItsEventAndFallbacksAreNotCached) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  ProgressSyncPosition::PageStart start;
  start.spine = 0;
  start.page = 1;
  start.pages = 59;
  start.timestamp = 1800000000;
  start.visibleOffset = 3;
  ASSERT_TRUE(ProgressSyncPosition::savePageStart("/cache", start));
  EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000000).xpath,
            "/body/DocFragment[1]/body/p[2]/text()[1].0");
  // Another event (time), page or count: not this record -> the fallback, which is not cached.
  const auto ratio = ProgressMapper::toSavedProgress(book, CrossPointPosition{0, 1, 59});
  EXPECT_EQ(ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000060).xpath, ratio.xpath);
  const int streams = book->streamCalls();
  ProgressSyncPosition::resolve(book, {0, 1, 59}, std::string(32, 'a'), 1800000060);
  EXPECT_GT(book->streamCalls(), streams) << "a ratio fallback was cached and would hide a later exact start";
  EXPECT_FALSE(ProgressSyncPosition::loadPageStart("/cache", 0, 2, 59, 1800000000));
  EXPECT_FALSE(ProgressSyncPosition::loadPageStart("/cache", 0, 1, 60, 1800000000));
  start.visibleOffset = 3 | visibletext::NO_TEXT_FLAG;
  EXPECT_FALSE(ProgressSyncPosition::savePageStart("/cache", start)) << "an image page has no text start";
  // A torn record is ignored.
  auto bytes = HalStorage::readTestFile("/cache/page_start.bin");
  bytes[19] ^= 0x40;
  HalStorage::registerTestFile("/cache/page_start.bin", bytes);
  EXPECT_FALSE(ProgressSyncPosition::loadPageStart("/cache", 0, 1, 59, 1800000000));
}

// Review 4ed173d #3: what 5c88962 pushed for a saved page is proved only from that firmware's own
// files: its v3 sync_position.json for exactly this position and layout, else its v34 section file.
namespace {
// 5c88962's section file byte for byte (SectionMetadata.h v34: 37-byte header, no indent byte):
// 2 pages, paragraph LUT [1, 2], li LUT; no visible-text LUT.
std::vector<uint8_t> v34Section(uint16_t count = 2) {
  constexpr uint32_t header = 37;
  const uint32_t lut = 64;
  const uint32_t liLut = lut + 2 + 2u * count;
  std::vector<uint8_t> bytes(liLut + 2u * count, 0);
  bytes[0] = 34;
  std::memcpy(bytes.data() + header - 16 - 2, &count, 2);
  std::memcpy(bytes.data() + header - 8, &lut, 4);
  std::memcpy(bytes.data() + header - 4, &liLut, 4);
  std::memcpy(bytes.data() + lut, &count, 2);
  for (uint16_t i = 0; i < count; ++i) {
    const uint16_t paragraph = i + 1;
    std::memcpy(bytes.data() + lut + 2 + 2 * i, &paragraph, 2);
  }
  return bytes;
}
uint32_t fnv64(const std::vector<uint8_t>& bytes) {
  uint32_t h = 2166136261U;
  for (size_t i = 0; i < std::min<size_t>(64, bytes.size()); ++i) h = (h ^ bytes[i]) * 16777619U;
  return h;
}
void v3Cache(const std::string& key, const char* xpath, float percentage) {
  JsonDocument doc;
  doc["version"] = 3;
  doc["key"] = key;
  doc["xpath"] = xpath;
  doc["percentage"] = percentage;
  std::string out;
  serializeJson(doc, out);
  HalStorage::registerTestFile("/cache/sync_position.json", std::vector<uint8_t>(out.begin(), out.end()));
}
}  // namespace

TEST_F(SyncRepair, TheOldPushIsProvedFromThePreUpgradeSectionFile) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  const std::string doc(32, 'a');
  HalStorage::registerTestFile("/cache/sections/0.bin", v34Section());
  const auto push = ProgressSyncPosition::legacyPushedAnchor(book, {0, 1, 2}, doc);
  ASSERT_TRUE(push.has_value());
  EXPECT_EQ(push->xpath, "/body/DocFragment[1]/body/p[1]");  // paragraphIndexForPage(page - 1) = 1
  EXPECT_FALSE(push->fromCache);
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 1, 3}, doc)) << "another page count";
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 0, 2}, doc)) << "page 0 pushed the chapter start";
  // The old file is never a current layout: no current metadata reader accepts it.
  HalFile f;
  ASSERT_TRUE(Storage.openFileForRead("T", "/cache/sections/0.bin", f));
  EXPECT_FALSE(sectionmetadata::pageCount(f));
  EXPECT_FALSE(sectionmetadata::visibleTextEntryForPage(f, 1));
  // Hostile and other-format files prove nothing.
  for (int variant = 0; variant < 6; ++variant) {
    auto bytes = v34Section();
    if (variant == 0) bytes.resize(30);                                        // truncated header
    if (variant == 1) bytes.resize(67);                                        // LUT cut before page 0's entry
    if (variant == 2) bytes[0] = 35;                                           // either lane's v35
    if (variant == 3) bytes[0] = sectionmetadata::FILE_VERSION;                // current v36
    if (variant == 4) bytes[0] = 0xFE - (34 - 28);                             // the v34 partial sentinel
    if (variant == 5) { const uint32_t bad = 0xFFFFFF00u; std::memcpy(bytes.data() + 29, &bad, 4); }  // LUT offset
    HalStorage::registerTestFile("/cache/sections/0.bin", bytes);
    EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 1, 2}, doc)) << "variant " << variant;
  }
  finalizedSection();  // a current v36 layout of the same count: re-laid out since the upgrade
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 1, 2}, doc));
  partialSection();
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 1, 2}, doc));
}

TEST_F(SyncRepair, TheOldPushIsProvedFromItsOwnV3PositionCacheForTheExactPositionAndLayout) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  const std::string doc(32, 'a');
  const auto section = v34Section(9);
  HalStorage::registerTestFile("/cache/sections/0.bin", section);
  const std::string key = doc + ":0:4:9:" + std::to_string(fnv64(section));
  v3Cache(key, "/body/DocFragment[1]/body/p[2]", 0.0412f);
  const auto push = ProgressSyncPosition::legacyPushedAnchor(book, {0, 4, 9}, doc);
  ASSERT_TRUE(push.has_value());
  EXPECT_TRUE(push->fromCache);
  EXPECT_EQ(push->xpath, "/body/DocFragment[1]/body/p[2]");
  EXPECT_FLOAT_EQ(push->percentage, 0.0412f);
  // Another document, page, count or layout: not that entry.
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 4, 9}, std::string(32, 'b')).value_or(
                   ProgressSyncPosition::LegacyPush{}).fromCache);
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 5, 9}, doc).value_or(
                   ProgressSyncPosition::LegacyPush{}).fromCache);
  auto relaid = section;
  relaid[2] ^= 1;  // other font/layout bytes in the first 64
  HalStorage::registerTestFile("/cache/sections/0.bin", relaid);
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 4, 9}, doc).value_or(
                   ProgressSyncPosition::LegacyPush{}).fromCache);
  HalStorage::registerTestFile("/cache/sections/0.bin", section);
  for (const char* bad : {"{", "{\"version\":3}", "{\"version\":4,\"key\":\"x\",\"xpath\":\"/p\",\"percentage\":0.1}"}) {
    HalStorage::registerTestFile("/cache/sync_position.json", std::vector<uint8_t>(bad, bad + strlen(bad)));
    EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 4, 9}, doc).value_or(
                     ProgressSyncPosition::LegacyPush{}).fromCache) << bad;
  }
  v3Cache(key, "/body/DocFragment[1]/body/p[2]", 1.5f);  // out-of-range percentage
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 4, 9}, doc).value_or(
                   ProgressSyncPosition::LegacyPush{}).fromCache);
}

// Review cc4751f P2-2: the first open after the upgrade is OFFLINE. The reader keeps the proof for
// this event before its first layout replaces the v34 section; the later sync (after the reader
// re-saved the event with a new estimate, 73 -> 60) still recognises the echo of that push and
// converges, while a deliberate reread or another document never borrows it.
TEST_F(SyncRepair, AnOfflineFirstOpenKeepsTheOldPushProofForThatEventOnly) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  const std::string doc(32, 'a');
  const uint64_t event = 1797323298;
  HalStorage::registerTestFile("/cache/sections/0.bin", v34Section(73));
  // Reader open, offline (EpubReaderActivity::onEnter), before any layout.
  EXPECT_FALSE(ProgressSyncPosition::legacyPushRecorded("/cache", event));
  const auto atOpen = ProgressSyncPosition::provenLegacyPush(book, {0, 1, 73}, doc, event);
  ASSERT_TRUE(atOpen.has_value());
  EXPECT_EQ(atOpen->xpath, "/body/DocFragment[1]/body/p[1]");
  EXPECT_NEAR(atOpen->percentage, book->calculateProgress(0, 1.0f / 72.0f), 1e-6);
  EXPECT_TRUE(ProgressSyncPosition::legacyPushRecorded("/cache", event));
  ASSERT_TRUE(HalStorage::hasTestFile("/cache/bosync_legacy.json")) << "bosync_ prefix: under the replacement guard";

  // The reader's first layout replaces v34 with v36, and the event is re-saved as 1/60.
  finalizedSection();
  EXPECT_FALSE(ProgressSyncPosition::legacyPushedAnchor(book, {0, 1, 60}, doc)) << "the files prove nothing now";
  const auto atSync = ProgressSyncPosition::provenLegacyPush(book, {0, 1, 60}, doc, event);
  ASSERT_TRUE(atSync.has_value());
  EXPECT_EQ(atSync->xpath, atOpen->xpath);
  EXPECT_NEAR(atSync->percentage, atOpen->percentage, 1e-6) << "the record keeps it to JSON's float precision";

  // Reconnect: 3.11 serves the shared web echo of that push, at reading_progress time.
  BookOrbitProgress echo;
  echo.document = doc;
  echo.progress = atSync->xpath;
  echo.percentage = std::round(atSync->percentage * 10000.0f) / 10000.0f;
  echo.device = "web";
  echo.deviceId = "bookorbit-web";
  echo.timestamp = 1797329602;
  using namespace ProgressPullPolicy;
  DecisionInput input{true, event, RemoteState::Found, 1797329602};
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(
      false, false, false, sharedEchoOfOldPush(doc, atSync->xpath, atSync->percentage, event, echo));
  EXPECT_EQ(decide(input), SyncAction::AlreadySynced);

  // A deliberate reread after reconnecting is a new event (now, after the echo's server time):
  // it has no proof and its newer local time pushes.
  const uint64_t reread = 1797329602 + 600;
  EXPECT_FALSE(ProgressSyncPosition::provenLegacyPush(book, {0, 1, 60}, doc, reread));
  input = DecisionInput{true, reread, RemoteState::Found, 1797329602};
  EXPECT_EQ(decide(input), SyncAction::PushLocal);
  // A newer remote elsewhere is still pulled.
  auto elsewhere = echo;
  elsewhere.progress = "/body/DocFragment[2]/body/p[2]";
  elsewhere.percentage = 0.61f;
  input = DecisionInput{true, event, RemoteState::Found, 1797329602};
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(
      false, false, false, sharedEchoOfOldPush(doc, atSync->xpath, atSync->percentage, event, elsewhere));
  EXPECT_EQ(decide(input), SyncAction::PullRemote);
  // Another document (a replaced edition) or spine never matches the record.
  EXPECT_FALSE(ProgressSyncPosition::provenLegacyPush(book, {0, 1, 60}, std::string(32, 'b'), event));
  EXPECT_FALSE(ProgressSyncPosition::provenLegacyPush(book, {1, 1, 60}, doc, event));
}

TEST_F(SyncRepair, AMalformedLegacyRecordProvesNothing) {
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  const std::string doc(32, 'a');
  finalizedSection();
  for (const char* bad : {"{", "{\"v\":2,\"doc\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"ts\":1797323298,\"spine\":0,"
                               "\"xpath\":\"/p\",\"pct\":0.1}",
                          "{\"v\":1,\"doc\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"ts\":1797323298,\"spine\":0,"
                          "\"xpath\":\"\",\"pct\":0.1}",
                          "{\"v\":1,\"doc\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"ts\":1797323298,\"spine\":0,"
                          "\"xpath\":\"/p\",\"pct\":7}"}) {
    HalStorage::registerTestFile("/cache/bosync_legacy.json", std::vector<uint8_t>(bad, bad + strlen(bad)));
    EXPECT_FALSE(ProgressSyncPosition::provenLegacyPush(book, {0, 1, 60}, doc, 1797323298)) << bad;
  }
}

// The decision for an upgraded device: the echo of its own pre-upgrade push is AlreadySynced; a
// genuinely newer remote at another anchor or a new local reading event is not masked.
TEST_F(SyncRepair, TheOldPushEchoConvergesWithoutMaskingNewerReadingOrRereads) {
  using namespace ProgressPullPolicy;
  const uint64_t event = 1800000000;
  BookOrbitProgress echo;
  echo.document = std::string(32, 'a');
  echo.progress = "/body/DocFragment[1]/body/p[1]";
  echo.percentage = 0.25f;
  echo.device = "web";
  echo.deviceId = "bookorbit-web";
  echo.timestamp = static_cast<int64_t>(event + 3600);
  const bool same = sharedEchoOfOldPush(echo.document, echo.progress, 0.25f, event, echo);
  DecisionInput input{true, event, RemoteState::Found, event + 3600};
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(false, echo.isWebReset(), false, same);
  EXPECT_EQ(decide(input), SyncAction::AlreadySynced);
  auto newer = echo;
  newer.progress = "/body/DocFragment[2]/body/p[4]";
  newer.percentage = 0.61f;
  input.localSameAsRemote = BookOrbitSyncState::sameAsRemote(
      false, false, false, sharedEchoOfOldPush(newer.document, echo.progress, 0.25f, event, newer));
  EXPECT_EQ(decide(input), SyncAction::PullRemote) << "reading elsewhere still arrives";
  input = DecisionInput{true, event + 7200, RemoteState::Found, event + 3600};  // read on locally since
  input.localSameAsRemote = false;
  EXPECT_EQ(decide(input), SyncAction::PushLocal) << "a new local event is pushed, not held";
}

TEST_F(SyncRepair, StaleV34AndBothLanesV35SectionsAreNeverReadForAnchors) {
  // v36 combines the reader lane's v35 (indent byte in the header) and the sync lane's v35
  // (visible-text LUT). Neither 35 nor 34, final or partial sentinel (0xFE - (v - 28)), may be
  // indexed with the v36 offsets: every reader fails closed and the cache is rebuilt.
  ASSERT_EQ(sectionmetadata::FILE_VERSION, 36);
  ASSERT_EQ(sectionmetadata::PARTIAL_VERSION, 0xF6);
  for (const uint8_t version : {uint8_t{34}, uint8_t{35}, uint8_t{0xF8}, uint8_t{0xF7}}) {
    finalizedSection();
    auto bytes = HalStorage::readTestFile("/cache/sections/0.bin");
    bytes[0] = version;
    HalStorage::registerTestFile("/cache/sections/0.bin", std::move(bytes));
    auto file = Storage.open("/cache/sections/0.bin");
    EXPECT_FALSE(sectionmetadata::pageCount(file)) << int(version);
    EXPECT_FALSE(sectionmetadata::paragraphIndexForPage(file, 0)) << int(version);
    EXPECT_FALSE(sectionmetadata::visibleTextEntryForPage(file, 1)) << int(version);
    // Headless sync then anchors from the paragraph fallback, never a stale LUT start.
    Storage.remove("/cache/sync_position.json");
    auto book = std::make_shared<Epub>("/book.epub", "/cache");
    const auto resolved = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
    EXPECT_EQ(resolved.xpath.find("text()[1].0"), std::string::npos) << int(version) << " " << resolved.xpath;
  }
  // The current partial sentinel stays readable for the LUTs (a suspended build's pages).
  finalizedSection();
  auto bytes = HalStorage::readTestFile("/cache/sections/0.bin");
  bytes[0] = sectionmetadata::PARTIAL_VERSION;
  HalStorage::registerTestFile("/cache/sections/0.bin", std::move(bytes));
  auto partial = Storage.open("/cache/sections/0.bin");
  EXPECT_FALSE(sectionmetadata::pageCount(partial));  // page count comes only from a final file
  EXPECT_EQ(sectionmetadata::visibleTextEntryForPage(partial, 1), 3u);
}

TEST_F(SyncRepair, VisibleTextLutGivesPageStartAndImageOnlyPagesFallBack) {
  finalizedSection();
  auto file = Storage.open("/cache/sections/0.bin");
  EXPECT_EQ(sectionmetadata::visibleTextEntryForPage(file, 0), 0u);
  EXPECT_EQ(sectionmetadata::visibleTextEntryForPage(file, 1), 3u);
  EXPECT_FALSE(sectionmetadata::visibleTextEntryForPage(file, 2));
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  // An image-only page carries the previous start, flagged: headless sync must not anchor at it.
  finalizedSection(0, 0x80000000u);
  Storage.remove("/cache/sync_position.json");
  const auto imageOnly = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
  EXPECT_FALSE(imageOnly.xpath.empty());
  EXPECT_EQ(imageOnly.xpath.find("text()[1].0"), std::string::npos) << imageOnly.xpath;
  // Truncated LUT (pre-v35 shape): no visible anchor, nothing cached, older anchors still work.
  finalizedSection();
  auto bytes = HalStorage::readTestFile("/cache/sections/0.bin");
  bytes.resize(bytes.size() - 4);
  HalStorage::registerTestFile("/cache/sections/0.bin", std::move(bytes));
  Storage.remove("/cache/sync_position.json");
  const auto truncated = ProgressSyncPosition::resolve(book, {0, 1, 2}, std::string(32, 'a'));
  EXPECT_FALSE(truncated.xpath.empty());
  EXPECT_FALSE(Storage.exists("/cache/sync_position.json"));
}

TEST(SyncReaderContract, EveryProviderEntryUsesSharedLocalPositionValidation) {
  for (const std::string path : {"/src/util/BookOrbitAutoSync.cpp"}) {
    std::ifstream file(std::string(REPO_ROOT) + path);
    const std::string source((std::istreambuf_iterator<char>(file)), {});
    size_t count = 0;
    size_t offset = 0;
    while ((offset = source.find("ProgressSyncPosition::chapterProgress(", offset)) != std::string::npos) {
      ++count;
      ++offset;
    }
    EXPECT_EQ(count, 2u);
    EXPECT_EQ(source.find("static_cast<float>(pageNumber) / pageCount"), std::string::npos);

  }
}

TEST_F(SyncRepair, RetiredProviderHandoffIsIgnoredWithoutChangingSavedProgress) {
  auto candidate = remote();
  candidate.provider = 1;
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  DeferredProgress out;
  EXPECT_FALSE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  GfxRenderer renderer;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
}

TEST_F(SyncRepair, BookOrbitReplacesNewerRetiredHandoffWithTransactionalRollback) {
  auto legacy = remote();
  legacy.provider = 1;
  legacy.timestamp += 100;
  ASSERT_TRUE(ProgressSyncDeferred::stage(legacy));
  const auto candidate = remote();
  APP_STATE.saveWorks = false;
  EXPECT_FALSE(ProgressSyncDeferred::stage(candidate));
  EXPECT_EQ(APP_STATE.deferredProgress.provider, 1);
  EXPECT_EQ(APP_STATE.deferredProgress.timestamp, legacy.timestamp);
  APP_STATE.saveWorks = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  DeferredProgress out;
  ASSERT_TRUE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  EXPECT_EQ(out.provider, 2);
  EXPECT_EQ(out.timestamp, candidate.timestamp);
}

TEST_F(SyncRepair, BookOrbitChapterStartIgnoresIncompatibleCachedDenominator) {
  GfxRenderer renderer;
  auto candidate = remote(true);
  Epub::defaultCachedPages = 90;
  Epub::compatibleLayout = false;
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::pages, 0);
}

TEST_F(SyncRepair, IdentityMismatchDiscardsHandoffWithoutSavingAndStageRollbackIsAtomic) {
  APP_STATE.saveWorks = false;
  EXPECT_FALSE(ProgressSyncDeferred::stage(remote()));
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  APP_STATE.saveWorks = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));
  KOReaderDocumentId::identity = std::string(32, 'b');
  GfxRenderer renderer;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  EXPECT_EQ(EpubReaderUtils::saves, 0);
}

TEST(SyncReaderContract, PendingAnchorUsesBudgetedBuildAndSuppressesPlaceholderSaves) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/activities/reader/EpubReaderActivity.cpp");
  const std::string source((std::istreambuf_iterator<char>(file)), {});
  ASSERT_NE(source.find("buildSomeMore(BACKGROUND_BUILD_PAGES_PER_TICK, BACKGROUND_BUILD_BUDGET_MS)"), std::string::npos);
  ASSERT_NE(source.find("while (!remotePositionPending && !section->isBuildComplete()"), std::string::npos);
  const auto flush = source.find("bool EpubReaderActivity::flushPendingProgress()");
  ASSERT_NE(flush, std::string::npos);
  EXPECT_LT(source.find("if (remotePositionPending)", flush), source.find("saveProgress(", flush));
  EXPECT_LT(source.find("quickResumeSkipRenderEligible = false", flush), source.find("saveProgress(", flush));
  const auto pressure = source.find("readerbuild::requiredHeapWaitExpired(");
  ASSERT_NE(pressure, std::string::npos);
  const auto pending = source.find("if (remotePositionPending) {", pressure);
  const auto failure = source.substr(pressure, pending - pressure);
  EXPECT_NE(failure.find("!buildTickHeapGate()"), std::string::npos);
  EXPECT_NE(failure.find("remoteBuildFailed = true"), std::string::npos);
  EXPECT_NE(failure.find("section.reset()"), std::string::npos);
  EXPECT_EQ(failure.find("ProgressSyncDeferred::clear"), std::string::npos);
}
}  // namespace

TEST_F(SyncRepair, AccountChangeDiscardsAnotherAccountsHandoffAndKeepsProgress) {
  g_testBookOrbitOwner = std::string(32, 'a');
  auto candidate = remote();
  candidate.owner = g_testBookOrbitOwner;
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  DeferredProgress out;
  EXPECT_TRUE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  g_testBookOrbitOwner = std::string(32, 'b');  // user switched BookOrbit account
  EXPECT_FALSE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  GfxRenderer renderer;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_FALSE(ProgressSyncDeferred::readerSpine(std::make_shared<Epub>("/book.epub", "/cache")).has_value());
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  ASSERT_TRUE(APP_STATE.deferredProgress.valid());  // kept for A, never applied under B
  EXPECT_EQ(APP_STATE.deferredProgress.owner, std::string(32, 'a'));
  g_testBookOrbitOwner = std::string(32, 'a');  // back to A: A's handoff is A's again
  EXPECT_TRUE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  g_testBookOrbitOwner = std::string(32, 'b');
  // The new account's own (even older) candidate is not blocked by the old one.
  auto mine = remote();
  mine.owner = g_testBookOrbitOwner;
  mine.timestamp = candidate.timestamp - 100;
  ASSERT_TRUE(ProgressSyncDeferred::stage(mine));
  EXPECT_EQ(APP_STATE.deferredProgress.owner, g_testBookOrbitOwner);
}

TEST_F(SyncRepair, UnattributedLegacyHandoffIsKeptButNeverAppliedToAnyAccount) {
  auto legacy = remote();
  legacy.owner.clear();  // staged by 5c88962, before handoffs carried an account
  APP_STATE.deferredProgress = legacy;
  DeferredProgress out;
  EXPECT_FALSE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  EXPECT_FALSE(ProgressSyncDeferred::readerSpine(std::make_shared<Epub>("/book.epub", "/cache")).has_value());
  GfxRenderer renderer;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());  // preserved, not discarded
  // The current account's fresh GET re-stages its own remote, even with an older timestamp.
  auto fresh = remote();
  fresh.timestamp = legacy.timestamp - 60;
  ASSERT_TRUE(ProgressSyncDeferred::stage(fresh));
  EXPECT_EQ(APP_STATE.deferredProgress.owner, fresh.owner);
  EXPECT_TRUE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
  // No account configured: even an owned entry stays unapplied.
  g_testBookOrbitOwner.clear();
  EXPECT_FALSE(ProgressSyncDeferred::pendingForBook("/book.epub", out));
}

namespace {
using BookOrbitSyncState::PushResult;
using BookOrbitSyncState::State;
const std::string kOwnerA(32, 'a');
const std::string kOwnerB(32, 'b');
const std::string kDoc1 = "0123456789abcdef0123456789abcdef";
const std::string kDoc2 = "fedcba9876543210fedcba9876543210";
BookOrbitSyncState::LocalSnapshot eventAt(uint64_t ts) {
  BookOrbitSyncState::LocalSnapshot l;
  l.has = true;
  l.timestamp = ts;
  l.spine = 1;
  l.page = 2;
  l.pages = 9;
  return l;
}
}  // namespace

TEST_F(SyncRepair, SyncStatePartitionsSurviveAccountAndEditionRoundTrips) {
  const auto local = eventAt(1800000000);
  // A: the server kept another position -> conflict with a recoverable remote.
  const auto conflictA = BookOrbitSyncState::afterPush(kOwnerA, kDoc1, local, PushResult::NotConfirmed,
                                                       "/body/DocFragment[2]/body/p[9]/text()[1].0", 0.6f, 1799999700);
  ASSERT_EQ(conflictA.state, State::Conflict);
  ASSERT_TRUE(BookOrbitSyncStateStore::save("/cache", conflictA));
  // B syncs the same book and confirms; then another edition of the file under A.
  ASSERT_TRUE(BookOrbitSyncStateStore::save(
      "/cache", BookOrbitSyncState::afterPush(kOwnerB, kDoc1, local, PushResult::Confirmed, "", 0, 0)));
  ASSERT_TRUE(BookOrbitSyncStateStore::save(
      "/cache", BookOrbitSyncState::afterPush(kOwnerA, kDoc2, local, PushResult::Confirmed, "", 0, 0)));
  // Back to A, original edition: the hold and the remote position are intact.
  BookOrbitSyncState::Record back;
  ASSERT_TRUE(BookOrbitSyncStateStore::load("/cache", kOwnerA, kDoc1, back));
  EXPECT_EQ(back.state, State::Conflict);
  EXPECT_EQ(back.remoteXpath, "/body/DocFragment[2]/body/p[9]/text()[1].0");
  EXPECT_EQ(back.remoteTimestamp, 1799999700u);
  EXPECT_TRUE(BookOrbitSyncState::suppressRepeatPush(&back, kOwnerA, kDoc1, local, back.remoteXpath,
                                                     back.remoteTimestamp));
  BookOrbitSyncState::Record b;
  ASSERT_TRUE(BookOrbitSyncStateStore::load("/cache", kOwnerB, kDoc1, b));
  EXPECT_EQ(b.state, State::Verified);
  EXPECT_TRUE(Storage.exists(("/cache/bosync_" + kOwnerA + "_" + kDoc1 + ".json").c_str()));
  EXPECT_TRUE(Storage.exists(("/cache/bosync_" + kOwnerB + "_" + kDoc1 + ".json").c_str()));
}

TEST_F(SyncRepair, SyncStateRefusesUnsafeIdsAndForeignOrDamagedFiles) {
  const auto local = eventAt(1800000000);
  auto record = BookOrbitSyncState::afterPush(kOwnerA, kDoc1, local, PushResult::Confirmed, "", 0, 0);
  for (const std::string bad : {std::string(""), std::string("../../x"), std::string(32, 'A'), std::string(31, 'a')}) {
    auto r = record;
    r.owner = bad;
    EXPECT_FALSE(BookOrbitSyncStateStore::save("/cache", r)) << bad;
    BookOrbitSyncState::Record out;
    EXPECT_FALSE(BookOrbitSyncStateStore::load("/cache", bad, kDoc1, out)) << bad;
  }
  // A file copied into another account's partition is not that account's record.
  ASSERT_TRUE(BookOrbitSyncStateStore::save("/cache", record));
  const auto bytes = HalStorage::readTestFile("/cache/bosync_" + kOwnerA + "_" + kDoc1 + ".json");
  HalStorage::registerTestFile("/cache/bosync_" + kOwnerB + "_" + kDoc1 + ".json", bytes);
  BookOrbitSyncState::Record out;
  EXPECT_FALSE(BookOrbitSyncStateStore::load("/cache", kOwnerB, kDoc1, out));
  // A failed write keeps the previous record (temp+rename), and an offline result does not
  // overwrite a confirmation of the same event.
  HalStorage::setWriteFailure("/cache/bosync_" + kOwnerA + "_" + kDoc1 + ".json.tmp", 3);
  EXPECT_FALSE(BookOrbitSyncStateStore::save(
      "/cache", BookOrbitSyncState::afterPush(kOwnerA, kDoc1, eventAt(1800000100), PushResult::Failed, "", 0, 0)));
  HalStorage::setWriteFailure("/cache/bosync_" + kOwnerA + "_" + kDoc1 + ".json.tmp", std::numeric_limits<size_t>::max());
  ASSERT_TRUE(BookOrbitSyncStateStore::load("/cache", kOwnerA, kDoc1, out));
  EXPECT_EQ(out.state, State::Verified);
  ASSERT_TRUE(BookOrbitSyncStateStore::save(
      "/cache", BookOrbitSyncState::afterPush(kOwnerA, kDoc1, local, PushResult::Failed, "", 0, 0)));
  ASSERT_TRUE(BookOrbitSyncStateStore::load("/cache", kOwnerA, kDoc1, out));
  EXPECT_EQ(out.state, State::Verified);
}

TEST_F(SyncRepair, PreviousAccountsLocalEventIsForeignToTheNewAccountAcrossABA) {
  using BookOrbitSyncState::ClaimDecision;
  const auto pending = eventAt(1800000000);  // read under A, push failed offline
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerA, pending), ClaimDecision::Take);
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerA, pending), ClaimDecision::Own);
  // Switch to B: the automatic retry sees A's event and must not upload it.
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerB, pending), ClaimDecision::Foreign);
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerB, pending), ClaimDecision::Foreign);  // not stolen
  // Back to A: still A's.
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerA, pending), ClaimDecision::Own);
  // B reads on: a new event, B's own; A now sees it as foreign.
  const auto readOn = eventAt(1800000300);
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerB, readOn), ClaimDecision::Take);
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerA, readOn), ClaimDecision::Foreign);
  // No account configured or unsafe owner: never claims, never blocks.
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", "", readOn), ClaimDecision::Own);
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", "../x", readOn), ClaimDecision::Own);
  // A damaged claim file counts as absent (the current account takes the event).
  HalStorage::registerTestFile("/cache/bosync_claim.json", {'{', 'x'});
  EXPECT_EQ(BookOrbitSyncStateStore::claimLocal("/cache", kOwnerA, readOn), ClaimDecision::Take);
}

TEST(SyncReaderContract, ForeignLocalEventsAreHeldBeforeEveryBookOrbitUpload) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/util/BookOrbitAutoSync.cpp");
  const std::string src((std::istreambuf_iterator<char>(file)), {});
  for (const char* fn : {"ProgressSyncRetry::Outcome synchronizeProgress(", "SyncNowResult syncNow("}) {
    const size_t start = src.find(fn);
    ASSERT_NE(start, std::string::npos) << fn;
    const std::string body = src.substr(start, src.find("\n}\n", start) - start);
    const size_t gate = body.find("note.foreign");
    const size_t push = body.find("updateProgressAndVerify(toPush");
    ASSERT_NE(gate, std::string::npos) << fn;
    ASSERT_NE(push, std::string::npos) << fn;
    EXPECT_LT(gate, push) << fn;
    EXPECT_NE(body.find("!note.foreign"), std::string::npos) << fn;  // reset-advance push gated too
    EXPECT_NE(body.find("remoteCandidate.owner = note.owner"), std::string::npos) << fn;
  }
}

TEST_F(SyncRepair, PulledProgressIsSavedAsTheFetchingAccountsEventWithItsOriginTime) {
  GfxRenderer renderer;
  const auto candidate = remote(true);  // fetched by the configured account 'c'
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  ASSERT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::timestamp, candidate.timestamp);  // server origin time, never restamped
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(EpubReaderUtils::owner), std::string(32, 'c'));
}

TEST_F(SyncRepair, AppliedResetMarksItsAccountAndOtherAccountsNeverClearIt) {
  GfxRenderer renderer;
  auto reset = remote(true);
  reset.xpath = "/body/DocFragment[1]/body";
  reset.percentage = 0.0f;
  reset.bookOrbitReset = true;  // account 'c' reset this book on the web
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  ASSERT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(APP_STATE.bookOrbitResetPath, "/book.epub");
  EXPECT_EQ(APP_STATE.bookOrbitResetOwner, std::string(32, 'c'));
  // Account 'd' pulls its own (non-reset) position for the same book: 'c''s marker stays.
  g_testBookOrbitOwner = std::string(32, 'd');
  auto other = remote(true);
  other.owner = g_testBookOrbitOwner;
  other.timestamp = reset.timestamp + 10;
  EpubReaderUtils::timestamp = 0;
  EpubReaderUtils::haveProgress = false;
  ASSERT_TRUE(ProgressSyncDeferred::stage(other));
  ASSERT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(APP_STATE.bookOrbitResetOwner, std::string(32, 'c'));
  EXPECT_FALSE(APP_STATE.bookOrbitResetPath.empty());
  // A failed state save rolls the marker (and its owner) back with the rest of the handoff.
  g_testBookOrbitOwner = std::string(32, 'c');
  auto moveOn = remote(true);
  moveOn.timestamp = other.timestamp + 10;
  EpubReaderUtils::haveProgress = false;
  ASSERT_TRUE(ProgressSyncDeferred::stage(moveOn));
  APP_STATE.saveWorks = false;
  ProgressSyncDeferred::applyForBook("/book.epub", renderer);
  EXPECT_EQ(APP_STATE.bookOrbitResetOwner, std::string(32, 'c'));
  APP_STATE.saveWorks = true;
  // 'c' itself moving on clears its own marker (the retry finds progress already saved and only
  // finishes the handoff).
  ProgressSyncDeferred::applyForBook("/book.epub", renderer);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  EXPECT_TRUE(APP_STATE.bookOrbitResetPath.empty());
  EXPECT_TRUE(APP_STATE.bookOrbitResetOwner.empty());
}

TEST(SyncReaderContract, StandingResetIsMatchedByAccountBeforeAnyAck) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/util/BookOrbitAutoSync.cpp");
  const std::string src((std::istreambuf_iterator<char>(file)), {});
  const size_t start = src.find("StandingResetResult handleStandingReset(");
  ASSERT_NE(start, std::string::npos);
  const std::string body = src.substr(start, src.find("\n}\n", start) - start);
  const size_t match = body.find("resetMarkerMatches(path, document, owner, mayPushLocal)");
  const size_t ack = body.find("session.updateProgress(ack");
  ASSERT_NE(match, std::string::npos);
  ASSERT_NE(ack, std::string::npos);
  EXPECT_LT(match, ack);
  EXPECT_NE(body.find("persistResetMarkerAcknowledged(owner)"), std::string::npos);
  EXPECT_NE(src.find("BookOrbitResetPolicy::markerBelongsTo(APP_STATE.bookOrbitResetOwner"), std::string::npos);
}

// Review 810e8e7 #4. The real Section is not host-built (SD, fonts, ZIP), so this pins the source:
// a page turn reads only the page itself; the visible-offset LUT is read on demand by the
// position queries, never per loadPage().
TEST(SyncRepairSource, PageTurnsDoNotReadTheVisibleOffsetLut) {
  std::ifstream file(std::string(REPO_ROOT) + "/lib/Epub/Epub/Section.cpp");
  std::stringstream buffer;
  buffer << file.rdbuf();
  const std::string src = buffer.str();
  const size_t begin = src.find("std::unique_ptr<Page> Section::loadPage(const int page) {");
  ASSERT_NE(begin, std::string::npos);
  const size_t end = src.find("\n}\n", begin);
  ASSERT_NE(end, std::string::npos);
  const std::string body = src.substr(begin, end - begin);
  EXPECT_EQ(body.find("visibleEntryForPage"), std::string::npos);
  EXPECT_EQ(body.find("visibleTextEntryForPage"), std::string::npos);
  EXPECT_EQ(body.find("openFileForRead"), std::string::npos);
  EXPECT_NE(body.find("return loadPageAt(page);"), std::string::npos);
}

// Review 810e8e7 #5: both BookOrbit sync entries (automatic and manual) put this account's held
// event back before reading the local side, and before any WiFi or network session exists.
TEST(SyncRepairSource, BothSyncEntriesRestoreHeldEventsBeforeTheLocalReadAndNetwork) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/util/BookOrbitAutoSync.cpp");
  std::stringstream buffer;
  buffer << file.rdbuf();
  const std::string src = buffer.str();
  size_t from = 0;
  for (const char* entry : {"synchronizeProgress(", "SyncNowResult syncNow("}) {
    const size_t start = src.find(entry, from);
    ASSERT_NE(start, std::string::npos) << entry;
    const size_t restore = src.find("restoreHeldForCurrentAccount(epub->getCachePath(), hash)", start);
    const size_t load = src.find("EpubReaderUtils::loadProgress(epub->getCachePath()", start);
    const size_t wifi = src.find("connectToSavedWifi()", start);
    ASSERT_NE(restore, std::string::npos) << entry;
    EXPECT_LT(restore, load) << entry;
    EXPECT_LT(restore, wifi) << entry;
    from = load + 1;
  }
}

// Reader+sync+library integration: a standing reset marker (its ACK still owed) names a path just
// like a staged remote, so the library's replacement guard counts both as local reading state.
TEST(SyncRepairSource, LibraryReplacementGuardsCountTheResetMarkerAndTheStagedRemote) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + path);
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
  };
  const std::string state = read("/src/CrossPointState.h");
  const size_t helper = state.find("bool syncStateNamesPath(const std::string& path) const {");
  ASSERT_NE(helper, std::string::npos);
  const std::string body = state.substr(helper, state.find('}', helper) - helper);
  EXPECT_NE(body.find("deferredProgress.forBook(path)"), std::string::npos);
  EXPECT_NE(body.find("bookOrbitResetPath == path"), std::string::npos);
  for (const char* caller : {"/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp",
                             "/src/activities/browser/BookOrbitLibraryPhase2.cpp"}) {
    const std::string src = read(caller);
    size_t at = 0, probes = 0;
    while ((at = src.find("BookOrbitLocalState::probe(", at)) != std::string::npos) {
      ++probes;
      const std::string call = src.substr(at, src.find(';', at) - at);
      EXPECT_NE(call.find("APP_STATE.syncStateNamesPath("), std::string::npos) << caller << ": " << call;
      ++at;
    }
    EXPECT_GT(probes, 0u) << caller;
  }
}

// Stock 3.11 S2: the reader never sets a navigation for a book without saved progress, every
// reader save goes through the persist gate, and a returning reader+sync restart (simulator) runs
// the boot's open sync before the reader enters -- only when no reboot happened.
TEST(SyncRepairSource, FirstOpenIsNotAnEventAndTheReturningRestartRunsTheOpenSync) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + path);
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
  };
  // Every needle must be present; a missing one fails instead of comparing npos.
  const auto at = [](const std::string& text, const std::string& needle, const size_t from = 0) {
    const size_t found = text.find(needle, from);
    EXPECT_NE(found, std::string::npos) << "missing: " << needle;
    return found;
  };
  const auto body = [&](const std::string& text, const std::string& signature) {
    const size_t begin = at(text, signature);
    if (begin == std::string::npos) return std::string();
    return text.substr(begin, at(text, "\n}\n", begin) - begin);
  };
  const std::string reader = read("/src/activities/reader/EpubReaderActivity.cpp");
  EXPECT_EQ(reader.find("if (!hadSavedProgress) readingNavigationPending = true;"), std::string::npos);
  const std::string save =
      body(reader, "bool EpubReaderActivity::saveProgress(int spineIndex, int currentPage, int pageCount) {");
  const size_t gate = at(save, "if (!ReadingPositionPolicy::mayPersist(positionEstablished)) return true;");
  const size_t write = at(save, "EpubReaderUtils::saveProgress(");
  EXPECT_LT(gate, write);
  size_t writers = 0;
  for (size_t w = reader.find("EpubReaderUtils::saveProgress("); w != std::string::npos;
       w = reader.find("EpubReaderUtils::saveProgress(", w + 1)) {
    ++writers;
  }
  EXPECT_EQ(writers, 1u) << "a second direct progress.bin writer in the reader would bypass the gate";

  const std::string main = read("/src/main.cpp");
  const std::string restart = body(main, "void silentRestartToReaderWithSync() {");
  const size_t reboot = at(restart, "silentRestartTo(SILENT_REBOOT_TARGET_READER_OPEN_SYNC");
  const size_t notSleeping = at(restart, "if (!deepSleepInProgress) {");
  const size_t queue = at(restart, "activityManager.syncBeforeEnteringReader(APP_STATE.openEpubPath);");
  EXPECT_LT(reboot, notSleeping);
  EXPECT_LT(notSleeping, queue);

  const std::string am = read("/src/activities/ActivityManager.cpp");
  const std::string queueFn = body(am, "void ActivityManager::syncBeforeEnteringReader(const std::string& path) {");
  const size_t onlyReader = at(queueFn, "!pendingActivity || !pendingActivity->isReaderActivity()) return;");
  const size_t queued = at(queueFn, "pendingReaderSyncPath = path;");
  EXPECT_LT(onlyReader, queued);
  // loop(): the old activity exits (where the restart queues the path), then the queued path is
  // synced, then the reader enters.
  const size_t exits = at(am, "exitActivity(lock);");
  const size_t moved = at(am, "currentActivity = std::move(pendingActivity);", exits);
  const size_t synced = at(am, "BookOrbitAutoSync::syncOnOpen(path, renderer);", moved);
  const size_t enters = at(am, "currentActivity->onEnter();", synced);
  EXPECT_LT(exits, moved);
  EXPECT_LT(moved, synced);
  EXPECT_LT(synced, enters);
}

// Review 0fe1934: chapter skip and the end-of-book returns are deliberate navigation (they set
// the intent before moving); returning from a footnote drops the footnote's page-turn intent.
TEST(SyncRepairSource, EveryDeliberateMoveSetsTheIntentAndFootnotesDoNotLeakIt) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/activities/reader/EpubReaderActivity.cpp");
  std::stringstream buffer;
  buffer << file.rdbuf();
  const std::string src = buffer.str();
  // The intent is set immediately before the move, in the same block.
  for (const char* needle :
       {"case EndOfBookOptions::Action::LastPage:\n        readingNavigationPending = true;  // the user chose to go "
        "back to the last page\n        currentSpineIndex = std::max(epub->getSpineItemsCount() - 1, 0);",
        "readingNavigationPending = true;  // a page-back press from the end screen\n      currentSpineIndex = "
        "epub->getSpineItemsCount() - 1;"}) {
    EXPECT_NE(src.find(needle), std::string::npos) << needle;
  }
  const size_t skip = src.find("if (longPress && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP) {");
  ASSERT_NE(skip, std::string::npos);
  const size_t intent = src.find("readingNavigationPending = true;", skip);
  const size_t firstMove = src.find("section->currentPage = 0;", skip);
  const size_t secondMove = src.find("currentSpineIndex++;", skip);
  ASSERT_NE(intent, std::string::npos);
  ASSERT_NE(firstMove, std::string::npos);
  ASSERT_NE(secondMove, std::string::npos);
  EXPECT_LT(intent, firstMove);
  EXPECT_LT(intent, secondMove);
  const size_t restore = src.find("void EpubReaderActivity::restoreSavedPosition() {");
  ASSERT_NE(restore, std::string::npos);
  const std::string restoreBody = src.substr(restore, src.find("\n}\n", restore) - restore);
  EXPECT_NE(restoreBody.find("if (footnoteDepth == 0) readingNavigationPending = false;"), std::string::npos);
}

// Review 4ed173d: every Wi-Fi start in the firmware sits behind a successful
// pageturner::prepareForWifi(); a radio that did not stop never shares the antenna and heap.
// Each WiFi.mode(STA/AP) / softAP / begin is preceded, in its own function, by
// `if (!pageturner::prepareForWifi()) {` whose block returns, or it is in that if's `else`.
TEST(SyncRepairSource, NoWifiStartFollowsABluetoothStopTimeout) {
  namespace fs = std::filesystem;
  size_t sites = 0;
  for (const auto& entry : fs::recursive_directory_iterator(std::string(REPO_ROOT) + "/src")) {
    if (!entry.is_regular_file() || entry.path().extension() != ".cpp") continue;
    std::ifstream file(entry.path());
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string src = buffer.str();
    EXPECT_EQ(src.find("Radio still stopping as Wi-Fi starts"), std::string::npos) << entry.path();
    for (const char* start : {"WiFi.mode(WIFI_STA)", "WiFi.mode(WIFI_AP)"}) {
      for (size_t at = src.find(start); at != std::string::npos; at = src.find(start, at + 1)) {
        ++sites;
        const size_t fn = src.rfind("\n}\n", at);
        const size_t guard = src.rfind("if (!pageturner::prepareForWifi()) {", at);
        ASSERT_NE(guard, std::string::npos) << entry.path() << " @" << at;
        EXPECT_TRUE(fn == std::string::npos || guard > fn) << entry.path() << ": guard is in another function";
        const std::string between = src.substr(guard, at - guard);
        const bool returns = between.find("return") != std::string::npos;
        const bool inElse = between.find("} else {") != std::string::npos;
        EXPECT_TRUE(returns || inElse) << entry.path() << ": Wi-Fi starts after a failed BLE stop\n" << between;
      }
    }
  }
  EXPECT_GE(sites, 7u);
}

// Review 4ed173d #3 wiring (BookOrbitAutoSync.cpp is not host-built): both sync entries compute
// the old anchor only for an event older firmware saved, before the network, and the same-position
// input recognises (and remembers) only the shared echo of that push.
TEST(SyncRepairSource, TheOldPushEchoIsGatedToOlderFirmwareEventsAndRemembered) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/util/BookOrbitAutoSync.cpp");
  std::stringstream buffer;
  buffer << file.rdbuf();
  const std::string src = buffer.str();
  size_t gates = 0;
  const std::string gate = "if (hasLocal && BookOrbitSyncState::savedByOlderFirmware(snapshotOf(localTimestamp";
  for (size_t at = src.find(gate); at != std::string::npos; at = src.find(gate, at + 1)) {
    ++gates;
    const size_t proof = src.find("ProgressSyncPosition::provenLegacyPush(", at);
    const size_t resolve = src.find("ProgressSyncPosition::resolve(", at);  // may rewrite the v3 cache
    const size_t wifi = src.find("connectToSavedWifi()", at);
    ASSERT_NE(proof, std::string::npos);
    ASSERT_NE(resolve, std::string::npos);
    ASSERT_NE(wifi, std::string::npos);
    EXPECT_LT(proof, resolve);
    EXPECT_LT(proof, wifi);
  }
  EXPECT_EQ(gates, 2u);
  const size_t same = src.find("bool sameAsRemote(const bool hasLocal, const bool validRemote");
  ASSERT_NE(same, std::string::npos);
  const std::string body = src.substr(same, src.find("\n  }\n", same) - same);
  const size_t echo = body.find("sharedEchoOfOldPush(document, legacyAnchor, legacyPercentage, local.timestamp, remote)");
  const size_t remember = body.find("BookOrbitSyncStateStore::recordEquivalent(");
  ASSERT_NE(echo, std::string::npos);
  ASSERT_NE(remember, std::string::npos);
  EXPECT_LT(echo, remember);
  EXPECT_NE(body.find("!foreign"), std::string::npos) << "never for another account's event";
}

// Review cc4751f P2-2 wiring: the reader keeps the pre-upgrade push proof at open, gated to events
// older firmware saved and skipped once recorded, before any section is built for rendering.
TEST(SyncRepairSource, TheReaderKeepsTheOldPushProofBeforeItsFirstLayout) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/activities/reader/EpubReaderActivity.cpp");
  std::stringstream buffer;
  buffer << file.rdbuf();
  const std::string src = buffer.str();
  const size_t gate = src.find("if (hadSavedProgress && BookOrbitSyncState::savedByOlderFirmware(persistedEvent) &&\n"
                               "      !ProgressSyncPosition::legacyPushRecorded(epub->getCachePath(), progressEventTimestamp)) {");
  ASSERT_NE(gate, std::string::npos);
  const size_t keep = src.find("ProgressSyncPosition::provenLegacyPush(", gate);
  const size_t firstLayout = src.find("new Section(epub, currentSpineIndex, renderer)");
  ASSERT_NE(keep, std::string::npos);
  ASSERT_NE(firstLayout, std::string::npos);
  EXPECT_LT(keep, firstLayout);
  const size_t onEnter = src.rfind("void EpubReaderActivity::onEnter()", gate);
  ASSERT_NE(onEnter, std::string::npos);
  EXPECT_EQ(src.find("\n}\n", onEnter) > gate, true) << "the proof is kept inside onEnter()";
}

// --- "When positions differ" through the real handoff (every trigger applies through here) ------
namespace {
const std::string kKeptFile = "/cache/bosync_kept_" + std::string(32, 'c') + "_" + std::string(32, 'a') + ".json";

void localAt(int spine, int page, int pages, uint64_t ts) {
  EpubReaderUtils::haveProgress = true;
  EpubReaderUtils::spine = spine;
  EpubReaderUtils::page = page;
  EpubReaderUtils::pages = pages;
  EpubReaderUtils::timestamp = ts;
  EpubReaderUtils::owner = BookOrbitSyncState::ownerFromHex(std::string(32, 'c'));
}

DeferredProgress chapterStart(int spine) {
  DeferredProgress progress;
  progress.provider = 2;
  progress.path = "/book.epub";
  progress.document = KOReaderDocumentId::identity;
  progress.xpath = "/body/DocFragment[" + std::to_string(spine + 1) + "]/body";
  progress.percentage = spine == 0 ? 0.0f : 0.5f;
  progress.timestamp = 1800000000;
  progress.owner = std::string(32, 'c');
  return progress;
}

class PositionsDiffer : public SyncRepair {
 protected:
  void SetUp() override {
    SyncRepair::SetUp();
    SETTINGS.bookOrbitWhenAhead = 0;   // defaults
    SETTINGS.bookOrbitWhenBehind = 2;
  }
  void TearDown() override {
    SETTINGS.bookOrbitWhenAhead = 0;
    SETTINGS.bookOrbitWhenBehind = 2;
  }
  GfxRenderer renderer;
};
}  // namespace

TEST_F(PositionsDiffer, DefaultsJumpAheadAndStayBehind) {
  localAt(0, 0, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "ahead: Jump";
  EXPECT_EQ(EpubReaderUtils::spine, 1);

  SetUp();
  localAt(1, 0, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  APP_STATE.quickResumeSkipRenderEligible = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "behind: Stay";
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(ProgressSyncDeferred::lastKeptDirection(), PositionDifferencePolicy::Direction::Behind);
  EXPECT_EQ(EpubReaderUtils::saves, 0) << "no phantom progress write";
  EXPECT_EQ(EpubReaderUtils::timestamp, 1800000000 - 600u);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid()) << "not staged any more";
  PositionDifferencePolicy::Kept kept;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadKept("/cache", std::string(32, 'c'), std::string(32, 'a'), kept));
  EXPECT_EQ(kept.direction, PositionDifferencePolicy::Direction::Behind);
  EXPECT_FALSE(kept.answered);
  EXPECT_EQ(kept.remoteTimestamp, 1800000000u);
  EXPECT_EQ(kept.localTimestamp, 1800000000 - 600u);
  BookOrbitSyncState::Record record;
  ASSERT_TRUE(BookOrbitSyncStateStore::load("/cache", std::string(32, 'c'), std::string(32, 'a'), record));
  EXPECT_EQ(record.state, BookOrbitSyncState::State::Conflict);
  EXPECT_EQ(record.reason, BookOrbitSyncState::Reason::KeptLocal);
}

TEST_F(PositionsDiffer, AnExplicitJumpBehindAppliesANewerReread) {
  SETTINGS.bookOrbitWhenBehind = 0;
  localAt(1, 0, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  EXPECT_EQ(EpubReaderUtils::timestamp, 1800000000u) << "the remote's own origin time";
}

TEST_F(PositionsDiffer, StayAheadKeepsThePlaceAndTheReaderNeverMoves) {
  SETTINGS.bookOrbitWhenAhead = 2;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  EXPECT_FALSE(ProgressSyncDeferred::readerSpine(book).has_value()) << "decided before the reader moves";
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  PositionDifferencePolicy::Kept kept;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadKept("/cache", std::string(32, 'c'), std::string(32, 'a'), kept));
  EXPECT_EQ(kept.direction, PositionDifferencePolicy::Direction::Ahead);
}

TEST_F(PositionsDiffer, AskHoldsUnappliedOnEveryTriggerUntilTheReaderAnswers) {
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  // Close/sleep/boot/batch: nothing changes, nothing is shown, the handoff stays.
  for (int i = 0; i < 2; ++i) {
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::AwaitingChoice);
  }
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
  // The reader opens at its own place and gets the question.
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  EXPECT_FALSE(ProgressSyncDeferred::readerSpine(book).has_value());
  ProgressSyncDeferred::PositionChoice choice;
  ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(choice.direction, PositionDifferencePolicy::Direction::Ahead);
  EXPECT_FLOAT_EQ(choice.remotePercentage, 0.5f);
  EXPECT_FLOAT_EQ(choice.localPercentage, 0.25f);  // page 1 of 2 in chapter 0 of 2 equal chapters
  // Jump: remembered with the event (also across a reboot) and applied.
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_TRUE(APP_STATE.deferredProgress.userChoseJump);
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(ProgressSyncDeferred::readerSpine(book), 1);
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
}

TEST_F(PositionsDiffer, AskAnsweredStayKeepsAndBackLeavesItForTheNextOpen) {
  SETTINGS.bookOrbitWhenBehind = 1;
  localAt(1, 0, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  ProgressSyncDeferred::PositionChoice choice;
  ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(choice.direction, PositionDifferencePolicy::Direction::Behind);
  // Back: no answer -- nothing changes and it is still staged for the next open.
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
  EXPECT_FALSE(APP_STATE.deferredProgress.userChoseJump);
  // Stay: kept, answered; no write.
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", false), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  PositionDifferencePolicy::Kept kept;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadKept("/cache", std::string(32, 'c'), std::string(32, 'a'), kept));
  EXPECT_TRUE(kept.answered);
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::NotAwaiting)
      << "answered once; nothing left to answer";
}

TEST_F(PositionsDiffer, TheSameChapterIsDecidedByPageOnceMapped) {
  localAt(1, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));  // page 0 of the same chapter: behind
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  EXPECT_EQ(ProgressSyncDeferred::readerSpine(book), 1) << "the reader lays out its own chapter first";
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(EpubReaderUtils::page, 1);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
}

TEST_F(PositionsDiffer, ANewerLocalTurnBeatsAWaitingQuestion) {
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 0, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  ProgressSyncDeferred::PositionChoice choice;
  ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EpubReaderUtils::timestamp = 1800000000 + 30;  // the reader turned a page
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_FALSE(APP_STATE.deferredProgress.valid()) << "the newer local event wins and is pushed normally";
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::NotAwaiting);
}

TEST_F(PositionsDiffer, NoLocalPlaceAWebResetAndTheSameEventIgnoreTheSettings) {
  SETTINGS.bookOrbitWhenAhead = 2;
  SETTINGS.bookOrbitWhenBehind = 2;
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "no local position: resumed";

  SetUp();
  SETTINGS.bookOrbitWhenBehind = 2;
  localAt(1, 0, 0, 1800000000 - 60);
  auto reset = chapterStart(0);
  reset.bookOrbitReset = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "a web reset still applies";
  EXPECT_EQ(EpubReaderUtils::spine, 0);
}

TEST_F(PositionsDiffer, AnotherAccountsStagedRemoteIsNeitherAskedNorKept) {
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 0, 0, 1800000000 - 600);
  auto other = chapterStart(1);
  other.owner = std::string(32, 'b');
  ASSERT_TRUE(ProgressSyncDeferred::stage(other));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile));
}

// Manual "Sync now" over a Stay setting (ProgressSyncDeferred::ManualSyncChoice): the reported
// settings, BookOrbit further ahead = Stay and further behind = Jump, with a newer BookOrbit event.
TEST_F(PositionsDiffer, ManualSyncAsksOverAStayAheadAndOnlyAJumpAnswerMoves) {
  SETTINGS.bookOrbitWhenAhead = 2;   // Stay
  SETTINGS.bookOrbitWhenBehind = 0;  // Jump
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  ProgressSyncDeferred::PositionChoice choice;
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::AwaitingChoice);
  }
  EXPECT_EQ(EpubReaderUtils::saves, 0) << "nothing moved before the answer";
  EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "still staged, validated as before";
  EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile)) << "not kept: the reader is being asked";
  ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(choice.direction, PositionDifferencePolicy::Direction::Ahead);
  EXPECT_TRUE(choice.stayIsTheSetting);
  EXPECT_FLOAT_EQ(choice.remotePercentage, 0.5f);
  // Jump: the same staged handoff applies, with BookOrbit's own origin time; the setting is untouched.
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::timestamp, 1800000000u);
  EXPECT_EQ(SETTINGS.bookOrbitWhenAhead, 2) << "never rewritten";
  EXPECT_EQ(SETTINGS.bookOrbitWhenBehind, 0);
}

TEST_F(PositionsDiffer, ManualSyncLeftWithBackOrStayNeverJumpsLater) {
  SETTINGS.bookOrbitWhenAhead = 2;
  SETTINGS.bookOrbitWhenBehind = 0;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  // Back on the sync screen: no answer. The next automatic trigger keeps, as the setting says.
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  PositionDifferencePolicy::Kept kept;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadKept("/cache", std::string(32, 'c'), std::string(32, 'a'), kept));
  EXPECT_FALSE(kept.answered);

  // Stay answered on the sync screen: kept, answered, no write.
  SetUp();
  SETTINGS.bookOrbitWhenAhead = 2;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", false), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_EQ(ProgressSyncDeferred::lastKeptDirection(), PositionDifferencePolicy::Direction::Ahead);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  ASSERT_TRUE(BookOrbitSyncStateStore::loadKept("/cache", std::string(32, 'c'), std::string(32, 'a'), kept));
  EXPECT_TRUE(kept.answered);
}

TEST_F(PositionsDiffer, ManualSyncKeepsJumpAskAndTheAccountGuardsAsBefore) {
  // Behind set to Jump (the reported setting): a manual sync jumps at once, no question.
  SETTINGS.bookOrbitWhenAhead = 2;
  SETTINGS.bookOrbitWhenBehind = 0;
  localAt(1, 0, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  EXPECT_EQ(EpubReaderUtils::spine, 0);

  // Ask: asked as before, not marked as a Stay setting.
  SetUp();
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  ProgressSyncDeferred::PositionChoice choice;
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_FALSE(choice.stayIsTheSetting);

  // Another account's staged remote: neither asked nor kept nor applied, manual or not.
  SetUp();
  SETTINGS.bookOrbitWhenAhead = 2;
  localAt(0, 0, 0, 1800000000 - 600);
  auto other = chapterStart(1);
  other.owner = std::string(32, 'b');
  ASSERT_TRUE(ProgressSyncDeferred::stage(other));
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(EpubReaderUtils::saves, 0);

  // The book-open path (readerSpine) never asks over Stay, even inside a manual scope.
  SetUp();
  SETTINGS.bookOrbitWhenAhead = 2;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::readerSpine(book).has_value());
  }
  EXPECT_FALSE(APP_STATE.deferredProgress.valid()) << "kept at open, as the setting says";
  EXPECT_EQ(EpubReaderUtils::saves, 0);
}

// Review: the question is bound to the record it was asked about. Another account's or document's
// record taking the slot at the same path, timestamp and xpath, with the live account and document
// switched to match it, never inherits the answer, whether it arrived through stage() or not.
TEST_F(PositionsDiffer, AQuestionNeverPassesToAnotherAccountsOrDocumentsRecord) {
  const std::string accountA(32, 'c'), accountB(32, 'b'), documentA(32, 'a'), documentB(32, 'd');
  struct Variant {
    const char* name;
    std::string owner, document;
    bool throughStage;
  };
  const Variant variants[] = {{"owner, staged", accountB, documentA, true},
                              {"owner, slot replaced", accountB, documentA, false},
                              {"document, staged", accountA, documentB, true},
                              {"document, slot replaced", accountA, documentB, false}};
  for (const Variant& v : variants) {
    SetUp();
    g_testBookOrbitOwner = accountA;
    KOReaderDocumentId::identity = documentA;
    SETTINGS.bookOrbitWhenAhead = 1;  // Ask
    localAt(0, 1, 2, 1800000000 - 600);
    ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1))) << v.name;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    ProgressSyncDeferred::PositionChoice choice;
    ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice)) << v.name;

    // The replacement: same path, timestamp and xpath; the live account and document now match it.
    DeferredProgress other = chapterStart(1);
    other.owner = v.owner;
    other.document = v.document;
    g_testBookOrbitOwner = v.owner;
    KOReaderDocumentId::identity = v.document;
    if (v.throughStage) {
      ASSERT_TRUE(ProgressSyncDeferred::stage(other)) << v.name;
    } else {
      APP_STATE.deferredProgress = other;
    }
    EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice)) << v.name;
    EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::NotAwaiting)
        << v.name;
    EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", false), ProgressSyncDeferred::AnswerResult::NotAwaiting)
        << v.name;
    EXPECT_FALSE(APP_STATE.deferredProgress.userChoseJump) << v.name << ": no consent carried over";
    EXPECT_EQ(EpubReaderUtils::saves, 0) << v.name;
    EXPECT_FALSE(HalStorage::hasTestFile("/cache/bosync_kept_" + v.owner + "_" + v.document + ".json")) << v.name;

    // Whatever the slot holds now is decided by the existing rules, never through the old answer.
    // Same account: the record for the replaced book file is discarded, or a record that matches it
    // is asked afresh under Ask; nothing moves. Another account: the account rules as before (the
    // other account's local place is held, then this account's record applies).
    const bool applied = ProgressSyncDeferred::applyForBook("/book.epub", renderer);
    if (v.owner == accountA) {
      EXPECT_FALSE(applied) << v.name;
      EXPECT_EQ(EpubReaderUtils::saves, 0) << v.name;
      const auto r = ProgressSyncDeferred::lastApplyResult();
      EXPECT_TRUE(r == ProgressSyncDeferred::ApplyResult::AwaitingChoice ||
                  r == ProgressSyncDeferred::ApplyResult::NotApplied)
          << v.name;
    } else {
      EXPECT_TRUE(applied) << v.name;
    }
  }
  g_testBookOrbitOwner = accountA;
  KOReaderDocumentId::identity = documentA;
}

TEST_F(PositionsDiffer, TheSameRecordStagedAgainKeepsNothingStaleEither) {
  // Re-staging the very same record replaces nothing: the open question stays answerable.
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
}

// The uncovered case: BookOrbit's newer place is in this device's chapter, which is not laid out
// here. A manual sync (Stay on both sides) cannot tell the side, so it neither asks nor keeps: the
// record stays staged and unapplied (PULL_PENDING on the screen, with the "open, then sync again"
// hint since Stay may keep it at open).
TEST_F(PositionsDiffer, AnUnlaidSameChapterPlaceIsNeitherAskedNorKeptByAManualSync) {
  SETTINGS.bookOrbitWhenAhead = 2;
  SETTINGS.bookOrbitWhenBehind = 2;
  localAt(1, 0, 2, 1800000000 - 600);
  auto interior = chapterStart(1);
  interior.xpath = "/body/DocFragment[2]/body/p[2]/text().1";  // an interior anchor of the same chapter
  ASSERT_TRUE(ProgressSyncDeferred::stage(interior));
  Epub::partialLayout = true;  // the chapter is not laid out here
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  Epub::partialLayout = false;
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice)) << "no question without a side";
  EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "still staged";
  EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile)) << "not kept either";
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::Undecided)
      << "the side is only known once laid out";
}

// Review P2 (manual-default.py): defaults (ahead Jump, behind Stay), BookOrbit's newer place in a
// later chapter that is not laid out here. Already decided as Jump: the manual screen must say it is
// applied at open, not "open, then sync again". The result is per call.
TEST_F(PositionsDiffer, AnUnlaidPlaceInAnotherChapterIsAlreadyDecidedAsJump) {
  localAt(0, 1, 2, 1800000000 - 600);  // defaults from SetUp(): ahead Jump, behind Stay
  auto ahead = chapterStart(1);
  ahead.xpath = "/body/DocFragment[2]/body/p[4]/text().0";  // interior anchor: needs the layout
  ASSERT_TRUE(ProgressSyncDeferred::stage(ahead));
  Epub::partialLayout = true;
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "still staged for the open";
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  // The open lays the chapter out and applies it, as before.
  auto book = std::make_shared<Epub>("/book.epub", "/cache");
  EXPECT_EQ(ProgressSyncDeferred::readerSpine(book), 1);
  Epub::partialLayout = false;
  Epub::defaultCachedPages = 20;  // the reader has laid the chapter out
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::None) << "reset per call";
  EXPECT_EQ(EpubReaderUtils::spine, 1);
}

TEST_F(PositionsDiffer, OnlyAKnownJumpOrAnUngovernedRecordIsReportedAsWillApply) {
  auto interior = [](const int spine) {
    auto r = chapterStart(spine);
    r.xpath = "/body/DocFragment[" + std::to_string(spine + 1) + "]/body/p[4]/text().0";
    return r;
  };
  // Behind is Stay (default): a manual sync asks instead, so nothing is pending on the layout.
  localAt(1, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(interior(0)));
  Epub::partialLayout = true;
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::AwaitingChoice);
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::None);
  // Answered Jump, chapter still not laid out: decided.
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  // No local place: no setting governs it, resumed at open.
  SetUp();
  ASSERT_TRUE(ProgressSyncDeferred::stage(interior(1)));
  Epub::partialLayout = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  // A call that stops for another reason (another account's record) resets it.
  auto other = interior(1);
  other.owner = std::string(32, 'b');
  ASSERT_TRUE(ProgressSyncDeferred::stage(other));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::None);
  Epub::partialLayout = false;
}

// A Jump answer belongs to the record it answered: a newer BookOrbit record replacing it (still
// unapplied, its chapter not laid out) starts without it and is decided afresh.
TEST_F(PositionsDiffer, APendingJumpAnswerIsDroppedWhenANewerRecordReplacesIt) {
  SETTINGS.bookOrbitWhenAhead = 1;  // Ask
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
  ASSERT_TRUE(APP_STATE.deferredProgress.userChoseJump);
  // The newer record arrives before the jump was applied.
  auto newer = chapterStart(1);
  newer.timestamp += 60;
  newer.xpath = "/body/DocFragment[2]/body/p[3]/text().0";
  ASSERT_TRUE(ProgressSyncDeferred::stage(newer));
  EXPECT_FALSE(APP_STATE.deferredProgress.userChoseJump) << "the old answer does not carry over";
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::AwaitingChoice)
      << "asked afresh under Ask";
  EXPECT_EQ(EpubReaderUtils::saves, 0) << "no jump without a new answer";
  // An older or equal record never replaces the answered one.
  SetUp();
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
  auto older = chapterStart(1);
  older.timestamp -= 60;
  EXPECT_TRUE(ProgressSyncDeferred::stage(older)) << "covered by the newer staged record";
  EXPECT_TRUE(APP_STATE.deferredProgress.userChoseJump);
}

// Review (fourth): a local record whose page count does not fit (a footnote flush can save page 3 of
// 0; also page 3 of 3) is unusable to applyForBook() but still a local place to readerSpine(), which
// keeps a newer BookOrbit place in an earlier chapter under the default Behind = Stay. The manual
// screen must not say "applied at open" then: Undecided, the settings-based line. Nothing else moves.
TEST_F(PositionsDiffer, AnUnusablePageCountIsNotReportedAsAppliedAtOpen) {
  struct Local {
    int page, pages;
  };
  for (const Local local : {Local{3, 0}, Local{3, 3}}) {
    SetUp();  // defaults: ahead Jump, behind Stay
    localAt(1, local.page, local.pages, 1800000000 - 600);
    auto behind = chapterStart(0);
    behind.xpath = "/body/DocFragment[1]/body/p[4]/text().0";  // an earlier chapter, interior anchor
    ASSERT_TRUE(ProgressSyncDeferred::stage(behind));
    Epub::partialLayout = true;
    {
      const ProgressSyncDeferred::ManualSyncChoice manual;
      EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << local.page << "/" << local.pages;
    }
    Epub::partialLayout = false;
    EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::Undecided)
        << local.page << "/" << local.pages;
    EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "still staged, as before";
    EXPECT_EQ(EpubReaderUtils::saves, 0);
    // What the open then does is unchanged: readerSpine() sees the local place and keeps (Stay).
    auto book = std::make_shared<Epub>("/book.epub", "/cache");
    EXPECT_FALSE(ProgressSyncDeferred::readerSpine(book).has_value()) << local.page << "/" << local.pages;
    EXPECT_FALSE(APP_STATE.deferredProgress.valid()) << "kept at open";
    EXPECT_EQ(EpubReaderUtils::saves, 0);
  }

  // Unchanged: a genuinely absent local place and a web reset are still applied at open.
  SetUp();
  auto none = chapterStart(1);
  none.xpath = "/body/DocFragment[2]/body/p[4]/text().0";
  ASSERT_TRUE(ProgressSyncDeferred::stage(none));
  Epub::partialLayout = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  SetUp();
  localAt(1, 3, 0, 1800000000 - 600);
  auto reset = none;
  reset.xpath = "/body/DocFragment[1]/body/p[4]/text().0";
  reset.bookOrbitReset = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  Epub::partialLayout = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  // And a usable local place in another chapter set to Jump stays WillApply (the reported default).
  SetUp();
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(none));
  Epub::partialLayout = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  Epub::partialLayout = false;
}

// Reproduced loss (4901 and 3189d24): a same-account local event saved mid-footnote as page 3 of 0
// (also page 3 of 3), newer than BookOrbit's chapter-start record at 0%. The apply rejected the count,
// skipped the "local is newer" guard and saved spine 0 page 0 with the OLDER time. The guard now runs
// on the raw record, as readerSpine()'s does, for every trigger (manual scope or not).
TEST_F(PositionsDiffer, AnOlderRemoteNeverReplacesANewerLocalEventWithAnUnusableCount) {
  struct Local {
    int page, pages;
  };
  for (const bool manualScope : {true, false}) {
    for (const Local local : {Local{3, 0}, Local{3, 3}, Local{1, 2}}) {  // the last one is usable
      SetUp();
      localAt(1, local.page, local.pages, 1800000000 + 300);
      auto older = chapterStart(0);  // /body/DocFragment[1]/body, 0%, 1800000000
      ASSERT_TRUE(ProgressSyncDeferred::stage(older));
      bool applied;
      if (manualScope) {
        const ProgressSyncDeferred::ManualSyncChoice manual;
        applied = ProgressSyncDeferred::applyForBook("/book.epub", renderer);
      } else {
        applied = ProgressSyncDeferred::applyForBook("/book.epub", renderer);
      }
      const std::string label = std::to_string(local.page) + "/" + std::to_string(local.pages) +
                                (manualScope ? " manual" : " automatic");
      EXPECT_FALSE(applied) << label;
      EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::LocalNewer) << label;
      EXPECT_EQ(EpubReaderUtils::saves, 0) << label << ": progress.bin untouched";
      EXPECT_EQ(EpubReaderUtils::spine, 1) << label;
      EXPECT_EQ(EpubReaderUtils::page, local.page) << label;
      EXPECT_EQ(EpubReaderUtils::timestamp, 1800000000 + 300u) << label << ": never the older time";
      EXPECT_FALSE(APP_STATE.deferredProgress.valid()) << label << ": the older handoff is dropped";
      EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile)) << label << ": not a Stay decision";
    }
  }
}

TEST_F(PositionsDiffer, TheRawRecordGuardLeavesNewerRemotesResetsAccountsAndAmbiguityAsBefore) {
  // A newer BookOrbit web reset over an unusable count is still applied (no policy for resets).
  localAt(1, 3, 0, 1800000000 - 600);
  auto reset = chapterStart(0);
  reset.bookOrbitReset = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  EXPECT_EQ(EpubReaderUtils::timestamp, 1800000000u);

  // A newer remote with a usable local place: the settings decide, as before (ahead Jump).
  SetUp();
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);

  // Another account's older staged record: never this account's to drop; kept unapplied as before.
  SetUp();
  localAt(1, 3, 0, 1800000000 + 300);
  auto other = chapterStart(0);
  other.owner = std::string(32, 'b');
  ASSERT_TRUE(ProgressSyncDeferred::stage(other));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
  EXPECT_EQ(EpubReaderUtils::saves, 0);

  // A local event without a time (not legacy) over an unusable count: held, as readerSpine() holds.
  SetUp();
  localAt(1, 3, 0, 0);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "held, not applied or dropped";
  EXPECT_EQ(EpubReaderUtils::saves, 0);
}

// Reviewer precision: over an unusable count the open's outcome depends on the side (Behind Stay
// keeps, a later chapter under Ahead Jump applies) and on the account (another's place applies), so
// the manual screen gets the neutral line. Valid same-chapter Undecided and WillApply are not flagged.
TEST_F(PositionsDiffer, OnlyAnUnusableCountFlagsTheNeutralPendingLine) {
  auto interior = [](const int spine) {
    auto r = chapterStart(spine);
    r.xpath = "/body/DocFragment[" + std::to_string(spine + 1) + "]/body/p[4]/text().0";
    return r;
  };
  for (const int remoteSpine : {0, 1}) {  // an earlier chapter, the same chapter
    SetUp();
    localAt(1, 3, 0, 1800000000 - 600);
    ASSERT_TRUE(ProgressSyncDeferred::stage(interior(remoteSpine)));
    Epub::partialLayout = true;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    Epub::partialLayout = false;
    EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::Undecided);
    EXPECT_TRUE(ProgressSyncDeferred::lastPendingCountUnusable()) << remoteSpine;
  }
  // A usable local place in the same chapter: Undecided, settings-based line (not flagged).
  SetUp();
  localAt(1, 0, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(interior(1)));
  Epub::partialLayout = true;
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::Undecided);
  EXPECT_FALSE(ProgressSyncDeferred::lastPendingCountUnusable());
  // A decided Jump into another chapter: WillApply, not flagged; and the flag is reset per call.
  SetUp();
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(interior(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::WillApply);
  EXPECT_FALSE(ProgressSyncDeferred::lastPendingCountUnusable());
  Epub::partialLayout = false;
}

TEST(SyncReaderContract, ALocalNewerApplyIsReportedAsLocalKeptAndTheUnusableCountLineIsNeutral) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + "/" + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string sync = read("src/util/BookOrbitAutoSync.cpp");
  const auto applyAt = sync.find("if (applyDeferred && !ProgressSyncDeferred::applyForBook(epubPath, renderer)) {");
  ASSERT_NE(applyAt, std::string::npos);
  const std::string unapplied = sync.substr(applyAt, sync.find("\n  }\n", applyAt) - applyAt);
  const auto local = unapplied.find("if (applied == ApplyResult::LocalNewer) {\n"
                                    "      note.state(State::Pending, Reason::LocalChanged);\n"
                                    "      return SyncNowResult::CONFLICT;");
  ASSERT_NE(local, std::string::npos) << "the existing 'local progress was kept' screen, never 'failed'";
  EXPECT_LT(local, unapplied.find("pendingForBook(epubPath, pending)"));
  const std::string manual = read("src/activities/settings/BookOrbitManualSyncActivity.cpp");
  EXPECT_NE(manual.find(": pendingCountUnusable ? tr(STR_POSITION_PENDING_DECIDE)"), std::string::npos);
  EXPECT_NE(manual.find("pendingCountUnusable = result == BookOrbitAutoSync::SyncNowResult::PULL_PENDING &&\n"
                        "                         ProgressSyncDeferred::lastPendingCountUnusable();"),
            std::string::npos);
}

// Reproduced Stay bypass (1defc27): local chapter 1 page 3 of 0 (count unusable, chapter known), a
// newer same-account BookOrbit record at chapter 0's start, defaults (Behind = Stay). It was applied
// silently. A remote in another chapter that can be applied right now now follows that side's
// setting, as the open does: automatic keeps, manual asks with Stay preselected, Jump applies.
TEST_F(PositionsDiffer, ACrossChapterRemoteOverAnUnusableCountFollowsTheSetting) {
  // Automatic: kept, nothing written.
  localAt(1, 3, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(ProgressSyncDeferred::lastKeptDirection(), PositionDifferencePolicy::Direction::Behind);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::page, 3);
  EXPECT_TRUE(HalStorage::hasTestFile(kKeptFile));

  // Manual: asked, Stay preselected; the local place shows its chapter, never a made-up percentage.
  SetUp();
  localAt(1, 3, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::AwaitingChoice);
  ProgressSyncDeferred::PositionChoice choice;
  ASSERT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
  EXPECT_EQ(choice.direction, PositionDifferencePolicy::Direction::Behind);
  EXPECT_TRUE(choice.stayIsTheSetting);
  EXPECT_LT(choice.localPercentage, 0.0f) << "unknown, not 0%";
  EXPECT_EQ(choice.localSpine, 1);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  // The explicit Jump answer applies, with BookOrbit's own time.
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  EXPECT_EQ(EpubReaderUtils::timestamp, 1800000000u);

  // Manual, answered Stay: kept, answered.
  SetUp();
  localAt(1, 3, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  {
    const ProgressSyncDeferred::ManualSyncChoice manual;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  }
  ASSERT_EQ(ProgressSyncDeferred::answer("/book.epub", false), ProgressSyncDeferred::AnswerResult::Saved);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
  EXPECT_FALSE(APP_STATE.deferredProgress.valid());

  // Ahead = Jump (default): a later chapter's start is applied, as the open would.
  SetUp();
  localAt(0, 3, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);

  // An interior anchor in another chapter that IS laid out here: the same rule (page 3 of 3 too).
  SetUp();
  localAt(1, 3, 3, 1800000000 - 600);
  auto interior = chapterStart(0);
  interior.xpath = "/body/DocFragment[1]/body/p[2]/text().0";
  ASSERT_TRUE(ProgressSyncDeferred::stage(interior));
  Epub::defaultCachedPages = 20;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
}

TEST_F(PositionsDiffer, TheUnusableCountDirectionLeavesSameChapterAccountsAndResetsAsBefore) {
  // The same chapter is not estimated: its start is applied, as before.
  localAt(1, 3, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::page, 0);

  // Another account's local place: never this account's to keep or ask about; applied (held first).
  SetUp();
  localAt(1, 3, 0, 1800000000 - 600);
  EpubReaderUtils::owner = BookOrbitSyncState::ownerFromHex(std::string(32, 'b'));
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 0);
  EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile));

  // A newer web reset: applied whatever the setting.
  SetUp();
  localAt(1, 3, 0, 1800000000 - 600);
  auto reset = chapterStart(0);
  reset.bookOrbitReset = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 0);

  // An unlaid earlier interior anchor stays pending and Undecided (as tested before).
  SetUp();
  localAt(1, 3, 0, 1800000000 - 600);
  auto unlaid = chapterStart(0);
  unlaid.xpath = "/body/DocFragment[1]/body/p[4]/text().0";
  ASSERT_TRUE(ProgressSyncDeferred::stage(unlaid));
  Epub::partialLayout = true;
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  Epub::partialLayout = false;
  EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::Undecided);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid());
}

// Unknown local time (not legacy) over an unusable count: the apply holds and says so, so manual
// sync reports CHRONOLOGY_UNAVAILABLE, never a settings-based hint. The handoff stays (held data).
TEST_F(PositionsDiffer, AnUnknownLocalTimeIsReportedAsHeldChronology) {
  for (const int pages : {0, 3}) {
    SetUp();
    localAt(1, 3, pages, 0);
    ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::ChronologyHeld) << pages;
    EXPECT_EQ(ProgressSyncDeferred::lastPendingLayout(), ProgressSyncDeferred::PendingLayout::None);
    EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "held, not dropped";
    EXPECT_EQ(EpubReaderUtils::saves, 0);
  }
}

TEST(SyncReaderContract, NoStaleOrUnknownRemoteIsStagedOverAnUnusableLocalEvent) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + "/" + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string sync = read("src/util/BookOrbitAutoSync.cpp");
  for (const char* fn : {"ProgressSyncRetry::Outcome synchronizeProgress(", "SyncNowResult syncNow("}) {
    const auto start = sync.find(fn);
    ASSERT_NE(start, std::string::npos) << fn;
    const auto end = sync.find("\n}\n", start);
    const std::string body = sync.substr(start, end - start);
    const auto raw = body.find("const bool rawLocal = hasLocal;  // the record as saved");
    const auto check = body.find("ProgressPullPolicy::unusableLocal(rawLocal, hasLocal, localLegacy, localTimestamp,");
    const auto unknown = body.find("== ProgressPullPolicy::UnusableLocal::Unknown) {");
    const auto newer = body.find("== ProgressPullPolicy::UnusableLocal::LocalNewer) {");
    const auto stage = body.find("ProgressSyncDeferred::stage(remoteCandidate)");
    for (const auto at : {raw, check, unknown, newer, stage}) ASSERT_NE(at, std::string::npos) << fn;
    EXPECT_LT(raw, body.find("hasLocal = chapterProgress.has_value();")) << fn << ": before the count check";
    EXPECT_LT(check, stage) << fn;
    EXPECT_LT(unknown, stage) << fn;
    EXPECT_LT(newer, stage) << fn;
    EXPECT_NE(body.find("remoteCandidate.bookOrbitReset)", check), std::string::npos) << fn << ": resets pass";
  }
  const auto now = sync.find("SyncNowResult syncNow(");
  const std::string manual = sync.substr(now);
  const auto unknown = manual.find("== ProgressPullPolicy::UnusableLocal::Unknown) {");
  EXPECT_LT(manual.find("return SyncNowResult::CHRONOLOGY_UNAVAILABLE;", unknown),
            manual.find("== ProgressPullPolicy::UnusableLocal::LocalNewer) {"));
  EXPECT_NE(manual.find("if (applied == ApplyResult::ChronologyHeld) {"), std::string::npos);
  const auto held = manual.find("if (applied == ApplyResult::ChronologyHeld) {");
  EXPECT_LT(manual.find("return SyncNowResult::CHRONOLOGY_UNAVAILABLE;", held),
            manual.find("return SyncNowResult::PULL_PENDING;", held));
}

// Review (d86250e): after a Stay kept a newer same-account remote over local chapter 2 page 3 of 0
// (or of 3), the next automatic sync must recognise that keep instead of staging the same remote
// again (Quick Resume invalidated each time). The kept record names the raw local event, so the raw
// record the reader uses, this account's, with its time, matches it; nothing else does.
TEST_F(PositionsDiffer, AStayKeptOverAnUnusableCountIsRecognisedOnTheNextAutomaticSync) {
  using namespace PositionDifferencePolicy;
  for (const int pages : {0, 3}) {
    SetUp();  // defaults: ahead Jump, behind Stay
    localAt(1, 3, pages, 1800000000 - 600);
    const auto remote = chapterStart(0);
    ASSERT_TRUE(ProgressSyncDeferred::stage(remote));
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    ASSERT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept) << pages;
    Kept kept;
    ASSERT_TRUE(BookOrbitSyncStateStore::loadKept("/cache", std::string(32, 'c'), std::string(32, 'a'), kept));

    // The raw event, as synchronizeProgress() reads it before the network.
    BookOrbitSyncState::LocalSnapshot raw;
    raw.has = true;
    raw.timestamp = EpubReaderUtils::timestamp;
    raw.spine = 1;
    raw.page = 3;
    raw.pages = static_cast<uint16_t>(pages);
    raw.owner = EpubReaderUtils::owner;
    const std::string rawOwner = BookOrbitSyncStateStore::eventOwner("/cache", raw);
    const bool otherAccount = !rawOwner.empty() && rawOwner != BookOrbitSyncStateStore::currentOwner();
    EXPECT_FALSE(otherAccount) << "this account's event";
    ASSERT_TRUE(keptLocalEvent(/*usableLocal=*/false, /*readerLocal=*/true, otherAccount, /*known=*/true));
    EXPECT_TRUE(keptStillHolds(kept, remote.timestamp, remote.xpath, EpubReaderUtils::timestamp, false, DEFAULT_AHEAD,
                               DEFAULT_BEHIND, /*bookOpen=*/false))
        << pages << ": the same event is not staged again";
    EXPECT_TRUE(keptStillHolds(kept, remote.timestamp, remote.xpath, EpubReaderUtils::timestamp, false, DEFAULT_AHEAD,
                               DEFAULT_BEHIND, /*bookOpen=*/true))
        << "a setting Stay also holds at a foreground open (only an answered Stay is asked again)";
    // Anything else is decided afresh: another remote event, a newer local event, the setting changed.
    EXPECT_FALSE(keptStillHolds(kept, remote.timestamp + 1, remote.xpath, EpubReaderUtils::timestamp, false,
                                DEFAULT_AHEAD, DEFAULT_BEHIND, false));
    EXPECT_FALSE(keptStillHolds(kept, remote.timestamp, "/body/DocFragment[1]/body/p[2]", EpubReaderUtils::timestamp,
                                false, DEFAULT_AHEAD, DEFAULT_BEHIND, false));
    EXPECT_FALSE(keptStillHolds(kept, remote.timestamp, remote.xpath, EpubReaderUtils::timestamp + 30, false,
                                DEFAULT_AHEAD, DEFAULT_BEHIND, false));
    EXPECT_FALSE(keptStillHolds(kept, remote.timestamp, remote.xpath, EpubReaderUtils::timestamp, false, DEFAULT_AHEAD,
                                Action::Jump, false));
    // Another account's raw event never matches, nor an unknown time.
    raw.owner = BookOrbitSyncState::ownerFromHex(std::string(32, 'b'));
    const std::string foreignOwner = BookOrbitSyncStateStore::eventOwner("/cache", raw);
    EXPECT_FALSE(keptLocalEvent(false, true, !foreignOwner.empty() && foreignOwner != std::string(32, 'c'), true));
    EXPECT_FALSE(keptLocalEvent(false, true, false, /*known=*/false));
  }
}

TEST(SyncReaderContract, TheAutomaticKeptCheckReadsTheRawOwnLocalAndLeavesUploadsAlone) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + "/" + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string sync = read("src/util/BookOrbitAutoSync.cpp");
  const auto wrapper = sync.find("bool keptStillHolds(const SyncStateNote& note,");
  ASSERT_NE(wrapper, std::string::npos);
  const std::string w = sync.substr(wrapper, sync.find("\n}\n", wrapper) - wrapper);
  for (const char* need : {"if (remote.isWebReset() || note.cachePath.empty() || note.owner.empty()) return false;",
                           "PositionDifferencePolicy::keptLocalEvent(hasLocal && note.local.has, readerLocal, "
                           "rawOtherAccount,",
                           "localLegacy || ProgressTimestamp::valid(localTimestamp))"}) {
    EXPECT_NE(w.find(need), std::string::npos) << need;
  }
  const auto fn = sync.find("ProgressSyncRetry::Outcome synchronizeProgress(");
  const std::string body = sync.substr(fn, sync.find("\n}\n", fn) - fn);
  const auto pending = body.find("upload.pending = note.uploadOutstanding();");
  const auto reader = body.find("const bool readerLocal =\n      !hasLocal && rawLocal && spineIndex >= 0 && "
                                "spineIndex < epub->getSpineItemsCount() && pageNumber >= 0;");
  const auto owner = body.find("BookOrbitSyncStateStore::eventOwner(epub->getCachePath(), raw);");
  const auto reset = body.find("epub.reset();", reader);
  const auto wifi = body.find("if (!connectToSavedWifi()) {");
  const auto use = body.find("keptStillHolds(note, hasLocal, readerLocal, rawOtherAccount, localTimestamp, localLegacy,");
  for (const auto at : {pending, reader, owner, reset, wifi, use}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(pending, reader) << "upload eligibility is decided before, from the usable record only";
  EXPECT_LT(owner, reset);
  EXPECT_LT(reset, wifi) << "read before the network";
  EXPECT_LT(wifi, use);
  EXPECT_EQ(body.find("readerLocal", use + 1), body.find("readerLocal, rawOtherAccount", use))
      << "used only by the kept check";
  // Manual sync still never consults kept records.
  EXPECT_EQ(sync.find("keptStillHolds(", sync.find("SyncNowResult syncNow(")), std::string::npos);
}

TEST(SyncReaderContract, UnknownChronologyShowsAShortLocalizedLine) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + "/" + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string manual = read("src/activities/settings/BookOrbitManualSyncActivity.cpp");
  const auto at = manual.find("case Result::CHRONOLOGY_UNAVAILABLE:");
  ASSERT_NE(at, std::string::npos);
  const std::string body = manual.substr(at, manual.find("break;", at) - at);
  EXPECT_NE(body.find("tr(STR_BOOKORBIT_CHRONOLOGY_KEPT)"), std::string::npos);
  EXPECT_EQ(body.find("errorDetail"), std::string::npos) << "the long English detail is not drawn";
  const std::string zh = read("lib/I18n/translations/chinese-traditional.yaml");
  const std::string en = read("lib/I18n/translations/english.yaml");
  EXPECT_NE(zh.find("STR_BOOKORBIT_CHRONOLOGY_KEPT: \"時間不明，已保留本機進度\"\n"), std::string::npos);
  const std::string enLine = "STR_BOOKORBIT_CHRONOLOGY_KEPT: \"Time unknown, local progress kept\"\n";
  EXPECT_NE(en.find(enLine), std::string::npos);
  // No longer than lines this screen already shows (STR_BOOKORBIT_SYNC_CONFLICT_DETAIL: 46 / 18 chars).
  EXPECT_LE(std::string("Time unknown, local progress kept").size(), 46u);
  EXPECT_LE(std::string("時間不明，已保留本機進度").size() / 3, 18u);
}

TEST(SyncReaderContract, TheManualSyncPendingLineFollowsWhatTheOpenWillDo) {
  std::ifstream file(std::string(REPO_ROOT) + "/src/activities/settings/BookOrbitManualSyncActivity.cpp");
  const std::string manual(std::istreambuf_iterator<char>(file), {});
  const auto pending = manual.find("case Result::PULL_PENDING: {");
  ASSERT_NE(pending, std::string::npos);
  const std::string body = manual.substr(pending, manual.find("case Result::CHOICE_SAVE_FAILED:", pending) - pending);
  for (const char* need : {"PositionDifferencePolicy::pendingAtOpen(", "tr(STR_POSITION_PENDING_SYNC_AGAIN)",
                           "atOpen == PendingAtOpen::MayKeep",
                           "chosen || pendingWillApply || atOpen == PendingAtOpen::Applied\n"
                           "                                 ? tr(STR_POSITION_PENDING_JUMP)",
                           "tr(STR_POSITION_PENDING_DECIDE)"}) {
    EXPECT_NE(body.find(need), std::string::npos) << need;
  }
  // Captured right after syncNow(), from its own last apply.
  const auto sync = manual.find("result = BookOrbitAutoSync::syncNow(APP_STATE.openEpubPath, renderer, errorDetail);");
  const auto capture = manual.find("ProgressSyncDeferred::lastPendingLayout() == ProgressSyncDeferred::PendingLayout::WillApply;");
  ASSERT_NE(sync, std::string::npos);
  ASSERT_NE(capture, std::string::npos);
  EXPECT_LT(sync, capture);
  EXPECT_LT(capture, manual.find("refreshBookState();", sync));
}

TEST(SyncReaderContract, OnlyTheManualSyncAsksOverAStaySetting) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + "/" + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string sync = read("src/util/BookOrbitAutoSync.cpp");
  const size_t syncNowAt = sync.find("SyncNowResult syncNow(");
  const size_t scopeAt = sync.find("const ProgressSyncDeferred::ManualSyncChoice manualSyncChoice;");
  const size_t applyAt = sync.find("if (applyDeferred && !ProgressSyncDeferred::applyForBook(epubPath, renderer)) {");
  ASSERT_NE(syncNowAt, std::string::npos);
  ASSERT_NE(scopeAt, std::string::npos);
  ASSERT_NE(applyAt, std::string::npos);
  EXPECT_LT(syncNowAt, scopeAt);
  EXPECT_LT(scopeAt, applyAt);
  const std::string scope = "const ProgressSyncDeferred::ManualSyncChoice manualSyncChoice;";
  EXPECT_EQ(sync.find("ManualSyncChoice", scopeAt + scope.size()), std::string::npos)
      << "one scope, the last apply only";
  EXPECT_EQ(sync.find("ManualSyncChoice"), scopeAt + scope.find("ManualSyncChoice"));
  // No other caller anywhere creates one (the reader, close, sleep, timer and boot paths).
  for (const char* path : {"src/main.cpp", "src/activities/ActivityManager.cpp",
                           "src/activities/reader/EpubReaderActivity.cpp", "src/util/ReadingResumeSync.cpp",
                           "src/activities/settings/BookOrbitManualSyncActivity.cpp"}) {
    EXPECT_EQ(read(path).find("ManualSyncChoice"), std::string::npos) << path;
  }
  const std::string deferred = read("src/util/ProgressSyncDeferred.cpp");
  const size_t readerSpineAt = deferred.find("std::optional<int> readerSpine(");
  ASSERT_NE(readerSpineAt, std::string::npos);
  const std::string open = deferred.substr(readerSpineAt, deferred.find("\n}\n", readerSpineAt) - readerSpineAt);
  EXPECT_EQ(open.find("manualSync"), std::string::npos) << "the book open decides with the settings alone";
}

TEST(SyncReaderContract, PositionsDifferIsAskedOnlyInTheForegroundOncePerOpen) {
  const auto read = [](const char* path) {
    std::ifstream file(std::string(REPO_ROOT) + "/" + path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const std::string sync = read("src/util/BookOrbitAutoSync.cpp");
  // Only the foreground open asks an answered Stay again; close, sleep and timer do not.
  const size_t sleepAt = sync.find("void syncOnSleep(");
  const size_t openAt = sync.find("void syncOnOpen(");
  ASSERT_NE(sleepAt, std::string::npos);
  ASSERT_LT(sleepAt, openAt);
  EXPECT_EQ(sync.substr(sleepAt, openAt - sleepAt).find("bookOpen"), std::string::npos)
      << "sleep, timer and close syncs are not book opens";
  EXPECT_NE(sync.find("AfterProgress::Full, /*bookOpen=*/true)", openAt), std::string::npos);
  // Manual sync never consults the kept record (it decides from the settings again).
  const size_t syncNowAt = sync.find("SyncNowResult syncNow(");
  ASSERT_NE(syncNowAt, std::string::npos);
  EXPECT_EQ(sync.find("keptStillHolds(", syncNowAt), std::string::npos);
  const std::string reader = read("src/activities/reader/EpubReaderActivity.cpp");
  EXPECT_NE(reader.find("if (positionChoiceShown) return;  // once per open"), std::string::npos);
  const size_t flushAt = reader.find("flushPendingProgress();", reader.find("void EpubReaderActivity::openPositionChoice()"));
  ASSERT_NE(flushAt, std::string::npos);
  EXPECT_LT(flushAt, reader.find("ProgressSyncDeferred::answer(", reader.find("void EpubReaderActivity::openPositionChoice()")))
      << "a page turned before the answer is on disk before any jump";
  // Manual sync reports PULLED only when progress.bin changed; a staged, unapplied position is
  // PULL_PENDING (never "applied"), Stay/Ask are KEPT_LOCAL/CHOICE_NEEDED.
  const size_t applyAt = sync.find("if (applyDeferred && !ProgressSyncDeferred::applyForBook(epubPath, renderer)) {");
  ASSERT_NE(applyAt, std::string::npos);
  const std::string unapplied = sync.substr(applyAt, sync.find("\n  }\n", applyAt) - applyAt);
  EXPECT_EQ(unapplied.find("PULLED"), std::string::npos);
  EXPECT_NE(unapplied.find("return SyncNowResult::PULL_PENDING;"), std::string::npos);
  EXPECT_NE(unapplied.find("SyncNowResult::KEPT_LOCAL"), std::string::npos);
  EXPECT_NE(unapplied.find("SyncNowResult::CHOICE_NEEDED"), std::string::npos);
  const std::string manual = read("src/activities/settings/BookOrbitManualSyncActivity.cpp");
  const size_t pulledAt = manual.find("result = Result::PULLED;");
  ASSERT_NE(pulledAt, std::string::npos);
  EXPECT_NE(manual.rfind("if (ProgressSyncDeferred::applyForBook(path, renderer)) {", pulledAt), std::string::npos)
      << "after a Jump answer, PULLED only when the apply changed progress.bin";
  EXPECT_NE(manual.find("Result::PULL_PENDING"), std::string::npos);
  EXPECT_NE(manual.find("Result::CHOICE_SAVE_FAILED"), std::string::npos);
  const std::string prompt = read("src/activities/util/PositionChoiceActivity.cpp");
  EXPECT_NE(prompt.find("STR_POSITION_STAY, StrId::STR_POSITION_JUMP}"), std::string::npos);
  EXPECT_NE(prompt.find("options, 2, 0,"), std::string::npos) << "Stay preselected";
  // The popup acts on the press: the screen finishes only on an idle frame (every button up and
  // none released), so the answering release never reaches the reader (Back exits, Confirm opens
  // the menu) or the manual sync screen.
  const size_t loopAt = prompt.find("void PositionChoiceActivity::loop()");
  ASSERT_NE(loopAt, std::string::npos);
  EXPECT_NE(prompt.find("if (!finishing && inputIdle()) {", loopAt), std::string::npos);
  EXPECT_EQ(prompt.find("finish();", prompt.find("popup.show(")), prompt.find("finish();", loopAt))
      << "finish() is called from the idle check only";
  EXPECT_NE(prompt.find("mappedInput.isPressed(button) || mappedInput.wasReleased(button)"), std::string::npos);
}

TEST_F(PositionsDiffer, TheSameChapterWithoutItsLayoutStaysStagedUnappliedAndUndecided) {
  // Parent's manual-sync case: same chapter, incomplete/outdated layout. Nothing can be decided or
  // applied here; the handoff stays for the reader (manual sync: PULL_PENDING, never "applied").
  for (const uint8_t ask : {uint8_t{1}, uint8_t{2}}) {
    SetUp();
    SETTINGS.bookOrbitWhenAhead = ask;
    SETTINGS.bookOrbitWhenBehind = ask;
    localAt(1, 0, 20, 1800000000 - 600);
    ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));  // interior anchor in chapter 2 (spine 1)
    Epub::defaultCachedPages = 20;
    Epub::partialLayout = true;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::NotApplied);
    EXPECT_TRUE(APP_STATE.deferredProgress.valid());
    EXPECT_EQ(EpubReaderUtils::saves, 0);
    ProgressSyncDeferred::PositionChoice choice;
    EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
    // Once laid out (the reader's open), the page decides: ahead of page 0 -> asked or kept.
    Epub::partialLayout = false;
    EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ask == 1 ? ProgressSyncDeferred::ApplyResult::AwaitingChoice
                                                                 : ProgressSyncDeferred::ApplyResult::Kept);
    EXPECT_EQ(EpubReaderUtils::saves, 0);
  }
}

TEST_F(PositionsDiffer, AnAnswerThatCannotBeSavedIsReportedAndChangesNothingItCannotKeep) {
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 1, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  APP_STATE.saveWorks = false;
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", false), ProgressSyncDeferred::AnswerResult::NotSaved);
  EXPECT_TRUE(APP_STATE.deferredProgress.valid()) << "Stay not saved: still staged, nothing changed";
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_TRUE(ProgressSyncDeferred::pendingChoice("/book.epub", choice)) << "and still awaiting an answer";
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::NotSaved);
  EXPECT_TRUE(APP_STATE.deferredProgress.userChoseJump) << "Jump still applies this session";
  APP_STATE.saveWorks = true;
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
}

// Review fe64733 P2-1: the local page was saved with an ESTIMATED count while its chapter was still
// being laid out (page 1 of 2) and the remote maps into the finished layout (page 4 of 73). The page
// start recorded for that very event places it at page 1 of the finished layout: BookOrbit is AHEAD
// (Jump). The chapter fraction (1/2 against 4/73) would have called it behind; it is only the last
// resort, when no recorded page start exists.
TEST_F(PositionsDiffer, ASavedEstimateIsPlacedByItsRecordedPageStartNotByFraction) {
  std::vector<uint32_t> starts(73);
  for (uint32_t i = 0; i < 73; ++i) starts[i] = i;
  Epub::defaultPageStarts = {{}, starts};
  Epub::defaultCachedPages = 73;
  const uint64_t localTs = 1800000000 - 600;
  localAt(1, 1, 2, localTs);
  ASSERT_TRUE(PageStartRecord::savePageStart("/cache", PageStartRecord::PageStart{1, 1, 2, localTs, 1}));
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));  // p[2]/text().1: offset 4 -> page 4 of 73
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "ahead: Jump (default)";
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::page, 4);
  EXPECT_EQ(EpubReaderUtils::pages, 73);

  // The same saved place without a recorded page start: the fraction decides (behind -> Stay).
  SetUp();
  Epub::defaultPageStarts = {{}, starts};
  Epub::defaultCachedPages = 73;
  localAt(1, 1, 2, localTs);
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(EpubReaderUtils::saves, 0);

  // Equal counts compare pages directly; the same page is "same" (applied as before, no choice).
  SetUp();
  Epub::defaultPageStarts = {{}, starts};
  Epub::defaultCachedPages = 73;
  SETTINGS.bookOrbitWhenAhead = 2;
  SETTINGS.bookOrbitWhenBehind = 2;
  localAt(1, 4, 73, localTs);
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "same page: no direction to keep";
  EXPECT_EQ(EpubReaderUtils::page, 4);
}

// Review fe64733 P2-2: progress.bin holds account A's reading event; the configured account B's newer
// remote is behind it. A's place is not B's to keep or ask about: B's remote is applied as before
// this setting existed, after A's event is held for A (never shown to or uploaded by B).
TEST_F(PositionsDiffer, AnotherAccountsLocalPlaceNeverDecidesStayOrAsk) {
  for (const uint8_t behind : {uint8_t{1}, uint8_t{2}}) {
    SetUp();
    SETTINGS.bookOrbitWhenBehind = behind;
    localEventOfA(1800000000 - 600);
    EpubReaderUtils::spine = 1;  // A read further, into chapter 2
    ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(0)));  // B's newer place: chapter 1
    auto book = std::make_shared<Epub>("/book.epub", "/cache");
    EXPECT_EQ(ProgressSyncDeferred::readerSpine(book), 0) << "the reader goes to B's place";
    ProgressSyncDeferred::PositionChoice choice;
    EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice));
    EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
    EXPECT_EQ(EpubReaderUtils::spine, 0);
    EXPECT_EQ(BookOrbitSyncState::ownerHexOf(EpubReaderUtils::owner), std::string(32, 'c'));
    BookOrbitSyncState::LocalSnapshot held;
    ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld("/cache", kAccountA, std::string(32, 'a'), held));
    EXPECT_EQ(held.spine, 1) << "A's place is held for A";
    EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile));
  }
}

// Below-threshold review note: a page turned after the question was armed makes the question stale.
TEST_F(PositionsDiffer, ALateLocalTurnWithdrawsTheQuestionBeforeItIsShownOrAnswered) {
  SETTINGS.bookOrbitWhenAhead = 1;
  localAt(0, 0, 2, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(chapterStart(1)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EpubReaderUtils::timestamp = 1800000000 - 30;  // the reader turned a page (still older than BookOrbit)
  EpubReaderUtils::page = 1;
  ProgressSyncDeferred::PositionChoice choice;
  EXPECT_FALSE(ProgressSyncDeferred::pendingChoice("/book.epub", choice)) << "not shown";
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", false), ProgressSyncDeferred::AnswerResult::NotAwaiting);
  EXPECT_EQ(ProgressSyncDeferred::answer("/book.epub", true), ProgressSyncDeferred::AnswerResult::NotAwaiting);
  EXPECT_FALSE(APP_STATE.deferredProgress.userChoseJump);
  EXPECT_FALSE(HalStorage::hasTestFile(kKeptFile)) << "nothing kept for a comparison that no longer holds";
}

// ---- CrossPoint #4688: indexed CREngine heads on the deferred / direction / KOReader paths -------
namespace {
DeferredProgress indexedStart(int spine, float percentage) {
  auto p = chapterStart(spine);
  p.xpath = "/body[1]/DocFragment[" + std::to_string(spine + 1) + "]/body[1]";
  p.percentage = percentage;  // deliberately pointing at the other chapter
  return p;
}
}  // namespace

TEST_F(PositionsDiffer, IndexedChapterStartIsAheadAndJumpsLikeThePlainForm) {
  // Parent probe: "/body[1]/DocFragment[2]/body[1]" at 1% stayed in chapter 1 on 1260499.
  localAt(0, 0, 0, 1800000000 - 600);
  const auto remote = indexedStart(1, 0.01f);
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote));
  EXPECT_EQ(ProgressSyncDeferred::readerSpine(std::make_shared<Epub>("/book.epub", "/cache")), std::optional<int>(1));
  EXPECT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(EpubReaderUtils::spine, 1);
  EXPECT_EQ(EpubReaderUtils::page, 0);
  EXPECT_EQ(EpubReaderUtils::timestamp, remote.timestamp);  // origin time kept, not restamped
}

TEST_F(PositionsDiffer, IndexedChapterStartBehindStaysBehindByDefault) {
  localAt(1, 0, 0, 1800000000 - 600);
  ASSERT_TRUE(ProgressSyncDeferred::stage(indexedStart(0, 0.99f)));
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  EXPECT_EQ(ProgressSyncDeferred::lastApplyResult(), ProgressSyncDeferred::ApplyResult::Kept);
  EXPECT_EQ(ProgressSyncDeferred::lastKeptDirection(), PositionDifferencePolicy::Direction::Behind);
  EXPECT_EQ(EpubReaderUtils::saves, 0);
}

TEST_F(PositionsDiffer, MalformedIndexedHeadIsNotTrustedAsAChapter) {
  localAt(0, 0, 0, 1800000000 - 600);
  auto bad = indexedStart(1, 0.01f);
  bad.xpath = "/body[2]/DocFragment[2]/body[1]";
  ASSERT_TRUE(ProgressSyncDeferred::stage(bad));
  // By percentage (1%) this is chapter 1: not decided as "ahead into chapter 2".
  EXPECT_EQ(ProgressSyncDeferred::readerSpine(std::make_shared<Epub>("/book.epub", "/cache")), std::optional<int>(0));
}

TEST_F(SyncRepair, StagedIndexedXPathKeepsItsWireFormForSameEventComparisons) {
  auto a = remote(true);
  a.xpath = "/body[1]/DocFragment[2]/body[1]";
  ASSERT_TRUE(ProgressSyncDeferred::stage(a));
  EXPECT_EQ(APP_STATE.deferredProgress.xpath, "/body[1]/DocFragment[2]/body[1]");
  auto plain = a;
  plain.xpath = "/body/DocFragment[2]/body";
  EXPECT_FALSE(APP_STATE.deferredProgress.samePositionAs(plain));  // wire identity, not normalized
  EXPECT_TRUE(APP_STATE.deferredProgress.covers(a));
}

// --- Reading sync modes, review 3a21740 #4: an applied pull is the server's record ---------------
namespace {
BookOrbitSyncState::Record storedRecord() {
  BookOrbitSyncState::Record r;
  EXPECT_TRUE(BookOrbitSyncStateStore::load("/cache", std::string(32, 'c'), KOReaderDocumentId::identity, r));
  return r;
}
bool outstandingNow() {
  BookOrbitSyncState::Record r;
  const bool has = BookOrbitSyncStateStore::load("/cache", std::string(32, 'c'), KOReaderDocumentId::identity, r);
  auto local = BookOrbitSyncStateStore::readLocal("/cache");
  return BookOrbitSyncState::uploadOutstanding(has ? &r : nullptr, std::string(32, 'c'),
                                               KOReaderDocumentId::identity, local, /*foreign=*/false);
}
}  // namespace

TEST_F(SyncRepair, AnAppliedPullIsTheServersRecordNotAnUploadStillOwed) {
  GfxRenderer renderer;
  // The device's own event before the pull: never synced, so an upload is owed.
  EpubReaderUtils::haveProgress = true;
  EpubReaderUtils::spine = 2;
  EpubReaderUtils::timestamp = remote().timestamp - 600;
  EpubReaderUtils::owner = BookOrbitSyncState::ownerFromHex(std::string(32, 'c'));
  EXPECT_TRUE(outstandingNow());
  // A newer remote (staged by an open, close, sleep, resume compare or timer wake) is applied --
  // by the reader's adoption, an automatic apply or a normal open: all go through applyForBook().
  const auto candidate = remote(true);
  ASSERT_TRUE(ProgressSyncDeferred::stage(candidate));
  ASSERT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  ASSERT_EQ(EpubReaderUtils::timestamp, candidate.timestamp);
  EXPECT_FALSE(outstandingNow()) << "no Smart retry for a position that came from BookOrbit";
  const auto record = storedRecord();
  EXPECT_EQ(record.equivalentXpath, candidate.xpath);
  EXPECT_EQ(record.equivalentTimestamp, candidate.timestamp);
  // A later offline sync of the same event writes Pending/Offline: still nothing owed.
  BookOrbitSyncState::Record offline;
  offline.owner = std::string(32, 'c');
  offline.document = KOReaderDocumentId::identity;
  offline.state = BookOrbitSyncState::State::Pending;
  offline.reason = BookOrbitSyncState::Reason::Offline;
  offline.local = BookOrbitSyncStateStore::readLocal("/cache");
  ASSERT_TRUE(BookOrbitSyncStateStore::save("/cache", offline));
  EXPECT_FALSE(outstandingNow());
  // A real page turn afterwards is a new event: its upload is owed and retried as usual.
  EpubReaderUtils::page += 1;
  EpubReaderUtils::timestamp += 30;
  EXPECT_TRUE(outstandingNow());
}

TEST_F(SyncRepair, AnAppliedWebResetIsNotRememberedAsTheServersRecord) {
  GfxRenderer renderer;
  auto reset = remote(true);
  reset.bookOrbitReset = true;
  ASSERT_TRUE(ProgressSyncDeferred::stage(reset));
  ASSERT_TRUE(ProgressSyncDeferred::applyForBook("/book.epub", renderer));
  BookOrbitSyncState::Record r;
  if (BookOrbitSyncStateStore::load("/cache", std::string(32, 'c'), KOReaderDocumentId::identity, r)) {
    EXPECT_TRUE(r.equivalentXpath.empty()) << "the reset's acknowledgement handshake still runs";
  }
}

TEST_F(SyncRepair, AnotherAccountsPullIsNeverRecordedForThisAccount) {
  GfxRenderer renderer;
  auto mine = remote(true);
  ASSERT_TRUE(ProgressSyncDeferred::stage(mine));
  g_testBookOrbitOwner = std::string(32, 'd');  // the account changed before the apply
  EXPECT_FALSE(ProgressSyncDeferred::applyForBook("/book.epub", renderer)) << "kept, never applied";
  BookOrbitSyncState::Record r;
  EXPECT_FALSE(BookOrbitSyncStateStore::load("/cache", std::string(32, 'd'), KOReaderDocumentId::identity, r));
}

// --- Review 3a21740 #8: a closed book's retry leaves the open book's Quick Resume alone -----------
TEST_F(SyncRepair, StagingAnotherBooksRemoteKeepsTheOpenBooksQuickResumeFrame) {
  const std::string frame = "/.crosspoint/sleep_frame.bin";
  APP_STATE.openEpubPath = "/open.epub";
  APP_STATE.quickResumeSkipRenderEligible = true;
  HalStorage::registerTestFile(frame, {1, 2, 3});
  ASSERT_TRUE(ProgressSyncDeferred::stage(remote()));  // "/book.epub": the closed book's retry
  EXPECT_TRUE(APP_STATE.quickResumeSkipRenderEligible);
  EXPECT_TRUE(HalStorage::hasTestFile(frame));
  // The open book's own newer remote still drops the stale frame and the skip-render flag.
  auto open = remote();
  open.path = "/open.epub";
  open.timestamp += 60;
  ASSERT_TRUE(ProgressSyncDeferred::stage(open));
  EXPECT_FALSE(APP_STATE.quickResumeSkipRenderEligible);
  EXPECT_FALSE(HalStorage::hasTestFile(frame));
}

TEST_F(SyncRepair, AHeadlessRetryNeverEvictsTheOpenBooksStagedRemote) {
  auto open = remote();
  open.path = "/open.epub";
  APP_STATE.openEpubPath = "/open.epub";
  ASSERT_TRUE(ProgressSyncDeferred::stage(open));
  auto closed = remote();
  closed.timestamp += 600;  // newer, but for the closed book
  EXPECT_TRUE(ProgressSyncDeferred::wouldEvictOpenBook(closed));
  auto same = open;
  same.timestamp += 60;
  EXPECT_FALSE(ProgressSyncDeferred::wouldEvictOpenBook(same)) << "the open book's own newer remote replaces it";
  APP_STATE.openEpubPath = "/book.epub";
  EXPECT_FALSE(ProgressSyncDeferred::wouldEvictOpenBook(closed)) << "nothing of the open book is staged";
  // The headless transaction (no renderer) checks it before staging.
  std::ifstream file(std::string(REPO_ROOT) + "/src/util/BookOrbitAutoSync.cpp");
  const std::string src((std::istreambuf_iterator<char>(file)), {});
  const auto guard = src.find("renderer == nullptr && ProgressSyncDeferred::wouldEvictOpenBook(remoteCandidate)");
  ASSERT_NE(guard, std::string::npos);
  EXPECT_LT(guard, src.find("!evicts && ProgressSyncDeferred::stage(remoteCandidate)"));
}
