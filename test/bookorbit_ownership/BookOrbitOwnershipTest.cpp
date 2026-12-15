// Account ownership of local reading events, through the real progress.bin and store code.
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <limits>
#include <string>

#include "BookOrbitSyncStateStore.h"
#include "activities/reader/EpubReaderUtils.h"

extern std::string g_owner;

namespace {
using BookOrbitSyncState::ClaimDecision;
const std::string kA(32, 'a');
const std::string kB(32, 'b');
const std::string kCache = "/.crosspoint/epub_test";
const std::string kClaim = kCache + "/bosync_claim.json";

class Ownership : public ::testing::Test {
 protected:
  void SetUp() override {
    HalStorage::resetTestFiles();
    g_owner.clear();
  }
  Epub book{"/book.epub", "/.crosspoint"};

  // A genuine reading save as the reader makes it: owner bound when the event happened.
  void readAs(const std::string& owner, int page, uint64_t ts) {
    g_owner = owner;
    ASSERT_TRUE(EpubReaderUtils::saveProgress(book, 1, page, 9, ts, false,
                                              BookOrbitSyncStateStore::currentEventOwner()));
  }
  ClaimDecision syncAs(const std::string& owner) {
    g_owner = owner;
    return BookOrbitSyncStateStore::ownership(kCache, owner, BookOrbitSyncStateStore::readLocal(kCache));
  }
};
}  // namespace

TEST_F(Ownership, OfflineReadUnderAThenSwitchToBBeforeTheFirstTransaction) {
  // No Wi-Fi / low battery: A reads, no transaction ever ran. Then the account is switched.
  readAs(kA, 3, 1800000000);
  EXPECT_EQ(HalStorage::readTestFile(kCache + "/progress.bin").size(), ProgressRecord::OWNED_SIZE);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);  // never uploaded with B's credentials
  EXPECT_EQ(syncAs(kA), ClaimDecision::Own);
  EXPECT_FALSE(HalStorage::hasTestFile(kClaim));  // decided from progress.bin: no extra SD write
  // B reads on (including a deliberate reread backwards): B's own event.
  readAs(kB, 2, 1800000060);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Own);
  EXPECT_EQ(syncAs(kA), ClaimDecision::Foreign);
}

TEST_F(Ownership, ReSavingTheSameEventKeepsItsOwnerAndPositionAcrossReload) {
  readAs(kA, 3, 1800000000);
  int spine = 0, page = 0, pages = 0;
  uint64_t ts = 0;
  bool legacy = true;
  ProgressRecord::Owner owner;
  ASSERT_TRUE(EpubReaderUtils::loadProgress(kCache, spine, page, pages, ts, legacy, owner));
  EXPECT_EQ(page, 3);
  EXPECT_EQ(ts, 1800000000u);
  EXPECT_FALSE(legacy);
  // Reflow under B rewrites the same event with the owner it was loaded with.
  g_owner = kB;
  ASSERT_TRUE(EpubReaderUtils::saveProgress(book, spine, 5, 14, ts, false, owner));
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);
}

TEST_F(Ownership, OlderFirmwareRecordsStayReadableAndUseTheFirstTransactionClaim) {
  // 14-byte record written by 5c88962: position intact, owner unknown.
  ProgressRecord::Value v{1, 4, 9, 1800000000};
  uint8_t data[ProgressRecord::TIMESTAMPED_SIZE];
  ProgressRecord::encode(v, data);
  HalStorage::registerTestFile(kCache + "/progress.bin", {data, data + sizeof(data)});
  const auto local = BookOrbitSyncStateStore::readLocal(kCache);
  ASSERT_TRUE(local.has);
  EXPECT_EQ(local.page, 4);
  EXPECT_FALSE(local.owner.known);
  EXPECT_EQ(syncAs(kA), ClaimDecision::Take);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);
  // And a new owned record read by older firmware (14-byte buffer) still gives the position.
  readAs(kA, 6, 1800000100);
  const auto bytes = HalStorage::readTestFile(kCache + "/progress.bin");
  ProgressRecord::Value old;
  ASSERT_TRUE(ProgressRecord::decode(bytes.data(), ProgressRecord::TIMESTAMPED_SIZE, old));
  EXPECT_EQ(old.pageNumber, 6);
  EXPECT_EQ(old.timestamp, 1800000100u);
}

TEST_F(Ownership, ReadingWithNoAccountIsClaimedByTheFirstAccount) {
  readAs("", 2, 1800000000);  // recorded as "no account configured"
  EXPECT_EQ(syncAs(kA), ClaimDecision::Take);
  EXPECT_EQ(syncAs(kA), ClaimDecision::Own);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);
}

TEST_F(Ownership, FailedClaimPersistenceHoldsTheUploadInsteadOfGuessing) {
  ProgressRecord::Value v{1, 4, 9, 1800000000};
  uint8_t data[ProgressRecord::TIMESTAMPED_SIZE];
  ProgressRecord::encode(v, data);
  HalStorage::registerTestFile(kCache + "/progress.bin", {data, data + sizeof(data)});
  HalStorage::failWriteOpen(kClaim + ".tmp");
  EXPECT_EQ(syncAs(kA), ClaimDecision::Foreign);  // not pushed while ownership is unrecorded
  EXPECT_FALSE(HalStorage::hasTestFile(kClaim));
  HalStorage::allowWriteOpen(kClaim + ".tmp");
  EXPECT_EQ(syncAs(kA), ClaimDecision::Take);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);
}

TEST_F(Ownership, FailedProgressSaveKeepsThePreviousEventAndItsOwner) {
  readAs(kA, 3, 1800000000);
  HalStorage::failWriteOpen(kCache + "/progress.bin.tmp");
  g_owner = kB;
  EXPECT_FALSE(EpubReaderUtils::saveProgress(book, 1, 4, 9, 1800000060, false,
                                             BookOrbitSyncStateStore::currentEventOwner()));
  const auto local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 3);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kA);
}

TEST_F(Ownership, CorruptOwnerTagKeepsThePositionButNoAccountMayUploadIt) {
  readAs(kA, 3, 1800000000);
  auto bytes = HalStorage::readTestFile(kCache + "/progress.bin");
  ASSERT_EQ(bytes.size(), ProgressRecord::OWNED_SIZE);
  bytes[ProgressRecord::TIMESTAMPED_SIZE] = 0x17;  // damaged tag
  HalStorage::registerTestFile(kCache + "/progress.bin", bytes);
  const auto local = BookOrbitSyncStateStore::readLocal(kCache);
  ASSERT_TRUE(local.has);
  EXPECT_EQ(local.page, 3);                      // reader still opens on the same page
  EXPECT_TRUE(local.owner.damaged);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);  // not claimable by B ...
  EXPECT_EQ(syncAs(kA), ClaimDecision::Foreign);  // ... nor guessed to be A's
  EXPECT_FALSE(HalStorage::hasTestFile(kClaim));  // and no extra write
  // A re-save of that same event (reflow) keeps the verdict instead of becoming claimable.
  ASSERT_TRUE(EpubReaderUtils::saveProgress(book, 1, 5, 14, 1800000000, false, local.owner));
  EXPECT_EQ(HalStorage::readTestFile(kCache + "/progress.bin").size(), ProgressRecord::OWNED_SIZE);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);
  // The next genuine reading event records its owner again.
  readAs(kB, 6, 1800000060);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Own);
}

TEST_F(Ownership, ShortReadOfAnOwnedRecordIsNotMistakenForAnOldRecord) {
  readAs(kA, 3, 1800000000);
  HalStorage::setReadFailure(kCache + "/progress.bin", ProgressRecord::TIMESTAMPED_SIZE);  // 14 of 31
  const auto local = BookOrbitSyncStateStore::readLocal(kCache);
  ASSERT_TRUE(local.has);
  EXPECT_EQ(local.page, 3);
  EXPECT_TRUE(local.owner.damaged);
  EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign);
  HalStorage::setReadFailure(kCache + "/progress.bin", std::numeric_limits<size_t>::max());
  EXPECT_EQ(syncAs(kA), ClaimDecision::Own);
  // A read that cannot even reach the position fails as before (no progress, no guess).
  HalStorage::setReadFailure(kCache + "/progress.bin", 5);
  EXPECT_FALSE(BookOrbitSyncStateStore::readLocal(kCache).has);
}

TEST_F(Ownership, LegacyFourSixAndFourteenByteRecordsStayReadableAndUnattributed) {
  for (const size_t size : {ProgressRecord::LEGACY_SIZE, ProgressRecord::PAGINATION_SIZE,
                            ProgressRecord::TIMESTAMPED_SIZE}) {
    std::vector<uint8_t> bytes(size, 0);
    bytes[0] = 2;  // spine 2
    bytes[2] = 7;  // page 7
    HalStorage::registerTestFile(kCache + "/progress.bin", bytes);
    const auto local = BookOrbitSyncStateStore::readLocal(kCache);
    ASSERT_TRUE(local.has) << size;
    EXPECT_EQ(local.spine, 2) << size;
    EXPECT_EQ(local.page, 7) << size;
    EXPECT_FALSE(local.owner.known) << size;
    EXPECT_FALSE(local.owner.damaged) << size;
  }
  // A truncated file of no known size is not progress (unchanged behaviour).
  HalStorage::registerTestFile(kCache + "/progress.bin", std::vector<uint8_t>(9, 0));
  EXPECT_FALSE(BookOrbitSyncStateStore::readLocal(kCache).has);
}
