// Account ownership of local reading events, through the real progress.bin and store code.
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <limits>
#include <string>

#include "BookOrbitSyncStateStore.h"
#include "PageStartRecord.h"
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

// Review 810e8e7 #5: B's pull (or web reset) over A's unsynced offline event, and A-B-A recovery,
// through the real progress.bin and store. `pullAs` is what ProgressSyncDeferred::applyForBook does
// before it saves: hold the replaced event for its own account, then save the pulled position.
namespace {
const std::string kDoc(32, 'd');
const std::string kC(32, 'e');
std::string heldPath(const std::string& owner) { return kCache + "/bosync_held_" + owner + "_" + kDoc + ".json"; }
}  // namespace

class HeldEvents : public Ownership {
 protected:
  bool pullAs(const std::string& owner, int page, uint64_t ts) {
    g_owner = owner;
    if (!BookOrbitSyncStateStore::holdBeforeReplace(kCache, kDoc, BookOrbitSyncStateStore::readLocal(kCache), owner)) {
      return false;
    }
    return EpubReaderUtils::saveProgress(book, 1, page, 9, ts, false, BookOrbitSyncState::ownerFromHex(owner));
  }
  BookOrbitSyncStateStore::RestoreResult syncStartAs(const std::string& owner) {
    g_owner = owner;
    return BookOrbitSyncStateStore::restoreHeld(kCache, owner, kDoc, BookOrbitSyncStateStore::readLocal(kCache));
  }
};

TEST_F(HeldEvents, APullOfAnotherAccountHoldsTheOfflineEventAndARecoversItAfterABA) {
  using R = BookOrbitSyncStateStore::RestoreResult;
  readAs(kA, 3, 1800000000);                  // A reads offline, never synced
  ASSERT_TRUE(pullAs(kB, 7, 1800000500));     // switched to B: B's newer position applied
  auto local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 7);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kB);
  ASSERT_TRUE(HalStorage::hasTestFile(heldPath(kA)));

  // Private to A: B and a third account C never see, restore or decide on it.
  BookOrbitSyncState::LocalSnapshot seen;
  EXPECT_FALSE(BookOrbitSyncStateStore::loadHeld(kCache, kB, kDoc, seen));
  EXPECT_EQ(syncStartAs(kB), R::None);
  EXPECT_EQ(syncStartAs(kC), R::None);
  EXPECT_EQ(BookOrbitSyncStateStore::readLocal(kCache).page, 7);

  // Back to A: A's event returns with its own time and owner, and B's is held for B.
  EXPECT_EQ(syncStartAs(kA), R::Restored);
  local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 3);
  EXPECT_EQ(local.timestamp, 1800000000u);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kA);
  EXPECT_EQ(syncAs(kA), ClaimDecision::Own);  // so A's sync may push it
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kB, kDoc, seen));
  EXPECT_EQ(seen.page, 7);
  EXPECT_EQ(seen.timestamp, 1800000500u);

  // A's next sync sees its own event: the held copy is superseded and goes.
  EXPECT_EQ(syncStartAs(kA), R::None);
  EXPECT_FALSE(HalStorage::hasTestFile(heldPath(kA)));
  // And B, configured again, gets its own event back.
  EXPECT_EQ(syncStartAs(kB), R::Restored);
  EXPECT_EQ(BookOrbitSyncStateStore::readLocal(kCache).page, 7);
}

TEST_F(HeldEvents, AnUnheldEventIsNeverReplacedAndARestoreFailureChangesNothing) {
  readAs(kA, 3, 1800000000);
  HalStorage::failWriteOpen(heldPath(kA) + ".tmp");
  EXPECT_FALSE(pullAs(kB, 7, 1800000500));  // hold failed: B's position is not applied
  auto local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 3);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kA);
  HalStorage::allowWriteOpen(heldPath(kA) + ".tmp");
  ASSERT_TRUE(pullAs(kB, 7, 1800000500));

  // Restoring A would replace B's event: when B's cannot be held, nothing moves.
  HalStorage::failWriteOpen(heldPath(kB) + ".tmp");
  EXPECT_EQ(syncStartAs(kA), BookOrbitSyncStateStore::RestoreResult::Failed);
  EXPECT_EQ(BookOrbitSyncStateStore::readLocal(kCache).page, 7);
  HalStorage::allowWriteOpen(heldPath(kB) + ".tmp");
  // progress.bin write failure: nothing restored either.
  HalStorage::failWriteOpen(kCache + "/progress.bin.tmp");
  EXPECT_EQ(syncStartAs(kA), BookOrbitSyncStateStore::RestoreResult::Failed);
  EXPECT_EQ(BookOrbitSyncStateStore::readLocal(kCache).page, 7);
}

TEST_F(HeldEvents, OwnUnattributedAndClaimedEventsAreHeldOnlyForTheirAccount) {
  // Same account's own event: an ordinary pull, nothing held.
  readAs(kA, 3, 1800000000);
  ASSERT_TRUE(pullAs(kA, 5, 1800000100));
  EXPECT_FALSE(HalStorage::hasTestFile(heldPath(kA)));

  // Older firmware event, never claimed: no account to hold it for.
  HalStorage::resetTestFiles();
  ProgressRecord::Value v{1, 4, 9, 1800000000};
  uint8_t data[ProgressRecord::TIMESTAMPED_SIZE];
  ProgressRecord::encode(v, data);
  HalStorage::registerTestFile(kCache + "/progress.bin", {data, data + sizeof(data)});
  ASSERT_TRUE(pullAs(kB, 7, 1800000500));
  EXPECT_FALSE(HalStorage::hasTestFile(heldPath(kA)));

  // The same unattributed event claimed by A's first transaction is A's: held for A.
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(kCache + "/progress.bin", {data, data + sizeof(data)});
  EXPECT_EQ(syncAs(kA), ClaimDecision::Take);
  ASSERT_TRUE(pullAs(kB, 7, 1800000500));
  BookOrbitSyncState::LocalSnapshot held;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kA, kDoc, held));
  EXPECT_EQ(held.page, 4);
}

TEST_F(HeldEvents, ANewerHeldEventOfThatAccountIsKept) {
  readAs(kA, 6, 1800000900);
  ASSERT_TRUE(pullAs(kB, 7, 1800001000));
  // An older A event appears (e.g. restored backup) and B's pull replaces it again.
  readAs(kA, 2, 1800000100);
  ASSERT_TRUE(pullAs(kB, 7, 1800001000));
  BookOrbitSyncState::LocalSnapshot held;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kA, kDoc, held));
  EXPECT_EQ(held.page, 6);
  EXPECT_EQ(held.timestamp, 1800000900u);
}

// Review 810e8e7 (below threshold): a torn owned record of 15 to 30 bytes keeps its position (as
// the short-read branch already did) and holds every upload; 4/6/14/31 bytes decode as before.
TEST_F(Ownership, TornOwnedRecordsKeepThePositionAndHoldUploads) {
  readAs(kA, 3, 1800000000);
  const auto full = HalStorage::readTestFile(kCache + "/progress.bin");
  ASSERT_EQ(full.size(), ProgressRecord::OWNED_SIZE);
  for (size_t size = ProgressRecord::TIMESTAMPED_SIZE + 1; size < ProgressRecord::OWNED_SIZE; ++size) {
    HalStorage::registerTestFile(kCache + "/progress.bin", {full.begin(), full.begin() + size});
    const auto local = BookOrbitSyncStateStore::readLocal(kCache);
    ASSERT_TRUE(local.has) << size;
    EXPECT_EQ(local.page, 3) << size;
    EXPECT_EQ(local.timestamp, 1800000000u) << size;
    EXPECT_TRUE(local.owner.damaged) << size;
    EXPECT_EQ(syncAs(kA), ClaimDecision::Foreign) << size;
    EXPECT_EQ(syncAs(kB), ClaimDecision::Foreign) << size;
  }
  for (const size_t size : {size_t{1}, size_t{5}, size_t{13}}) {
    HalStorage::registerTestFile(kCache + "/progress.bin", {full.begin(), full.begin() + size});
    EXPECT_FALSE(BookOrbitSyncStateStore::readLocal(kCache).has) << size;
  }
}

// Review 810e8e7 (below threshold): every failed attempt notes Pending/Offline; the same record
// again is not rewritten.
TEST_F(Ownership, TheSameSyncStateRecordIsNotRewritten) {
  BookOrbitSyncState::Record r;
  r.owner = kA;
  r.document = std::string(32, 'd');
  r.state = BookOrbitSyncState::State::Pending;
  r.reason = BookOrbitSyncState::Reason::Offline;
  r.local.has = true;
  r.local.timestamp = 1800000000;
  const std::string tmp = kCache + "/bosync_" + kA + "_" + r.document + ".json.tmp";
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, r));
  const size_t writes = HalStorage::writeOpenAttempts(tmp);
  EXPECT_GT(writes, 0u);
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, r));
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, r));
  EXPECT_EQ(HalStorage::writeOpenAttempts(tmp), writes);
  r.local.timestamp += 60;  // a new event: written
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, r));
  EXPECT_GT(HalStorage::writeOpenAttempts(tmp), writes);
}

// Review 4ed173d #1: A read offline at this path, the account is switched to B and B turns a page
// in the reader (no pull at all). The reader's save goes through prepareReaderReplace: A's event
// is held for A before B's replaces it, a failed hold keeps A's event and lets B retry, and A,
// configured again, gets its event back.
class ReaderTurns : public HeldEvents {
 protected:
  // EpubReaderActivity::saveProgress for a new event of `owner` over what progress.bin holds.
  bool turnAs(const std::string& owner, int page, uint64_t ts) {
    g_owner = owner;
    const auto persisted = BookOrbitSyncStateStore::readLocal(kCache);
    const auto next = BookOrbitSyncStateStore::currentEventOwner();
    if (!BookOrbitSyncStateStore::prepareReaderReplace(kCache, kDoc, persisted, next)) return false;
    return EpubReaderUtils::saveProgress(book, 1, page, 9, ts, false, next);
  }
};

TEST_F(ReaderTurns, BsPageTurnHoldsAsOfflineEventAndARecoversIt) {
  readAs(kA, 12, 1800000000);  // A's unsynced offline reading
  HalStorage::failWriteOpen(heldPath(kA) + ".tmp");
  EXPECT_FALSE(turnAs(kB, 13, 1800000300)) << "a hold that is not durable must not let B replace A's event";
  auto local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 12);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kA);
  HalStorage::allowWriteOpen(heldPath(kA) + ".tmp");
  ASSERT_TRUE(turnAs(kB, 13, 1800000300)) << "B's own save retries and succeeds once the hold is durable";
  local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 13);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kB);
  BookOrbitSyncState::LocalSnapshot held;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kA, kDoc, held));
  EXPECT_EQ(held.page, 12);
  EXPECT_EQ(held.timestamp, 1800000000u);

  // B's next pages: same account, nothing held, no claim or held file even opened.
  const size_t claimReads = HalStorage::readOpenAttempts(kClaim);
  const size_t heldWrites = HalStorage::writeOpenAttempts(heldPath(kA) + ".tmp");
  ASSERT_TRUE(turnAs(kB, 14, 1800000360));
  ASSERT_TRUE(turnAs(kB, 15, 1800000420));
  EXPECT_EQ(HalStorage::readOpenAttempts(kClaim), claimReads);
  EXPECT_EQ(HalStorage::writeOpenAttempts(heldPath(kA) + ".tmp"), heldWrites);

  // A configured again: A's offline event comes back before A's sync decides; B's is held for B.
  EXPECT_EQ(syncStartAs(kA), BookOrbitSyncStateStore::RestoreResult::Restored);
  local = BookOrbitSyncStateStore::readLocal(kCache);
  EXPECT_EQ(local.page, 12);
  EXPECT_EQ(local.timestamp, 1800000000u);
  EXPECT_EQ(BookOrbitSyncState::ownerHexOf(local.owner), kA);
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kB, kDoc, held));
  EXPECT_EQ(held.page, 15);
}

TEST_F(ReaderTurns, NoAccountAndUnattributedEventsKeepTheirSemantics) {
  // Read with no account configured, then B turns: "no account" is not an account to hold for.
  readAs("", 4, 1800000000);
  ASSERT_TRUE(turnAs(kB, 5, 1800000100));
  EXPECT_FALSE(HalStorage::hasTestFile(heldPath(kA)));
  // Older-firmware event claimed by A's first transaction: held for A when B turns.
  HalStorage::resetTestFiles();
  ProgressRecord::Value v{1, 6, 9, 1800000000};
  uint8_t data[ProgressRecord::TIMESTAMPED_SIZE];
  ProgressRecord::encode(v, data);
  HalStorage::registerTestFile(kCache + "/progress.bin", {data, data + sizeof(data)});
  EXPECT_EQ(syncAs(kA), ClaimDecision::Take);
  ASSERT_TRUE(turnAs(kB, 7, 1800000100));
  BookOrbitSyncState::LocalSnapshot held;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kA, kDoc, held));
  EXPECT_EQ(held.page, 6);
}

// Review b759168: one page_start.bin per book. A's proven page start (A read mid-layout) would be
// overwritten by B's own partial pages; it travels with A's held event and is rebound to A's event
// on restore -- never B's start, and never for an event it was not recorded for.
namespace {
PageStartRecord::PageStart startOf(uint16_t page, uint16_t pages, uint64_t ts, uint32_t offset) {
  PageStartRecord::PageStart s;
  s.spine = 1;
  s.page = page;
  s.pages = pages;
  s.timestamp = ts;
  s.visibleOffset = offset;
  return s;
}
}  // namespace

TEST_F(ReaderTurns, AsProvenPageStartTravelsWithItsHeldEventAndIsRebound) {
  readAs(kA, 12, 1800000000);  // A's event, pages=9 in A's layout
  ASSERT_TRUE(PageStartRecord::savePageStart(kCache, startOf(12, 9, 1800000000, 2373)));
  ASSERT_TRUE(turnAs(kB, 3, 1800000300));  // B's own page, in B's (different) layout
  ASSERT_TRUE(PageStartRecord::savePageStart(kCache, startOf(3, 9, 1800000300, 512)));
  EXPECT_FALSE(PageStartRecord::loadPageStart(kCache, 1, 12, 9, 1800000000)) << "A's start is gone from the slot";
  std::optional<uint32_t> held;
  BookOrbitSyncState::LocalSnapshot event;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kA, kDoc, event, &held));
  EXPECT_EQ(held, std::optional<uint32_t>(2373u));

  EXPECT_EQ(syncStartAs(kA), BookOrbitSyncStateStore::RestoreResult::Restored);
  EXPECT_EQ(PageStartRecord::loadPageStart(kCache, 1, 12, 9, 1800000000), std::optional<uint32_t>(2373u))
      << "rebound to A's restored event";
  EXPECT_FALSE(PageStartRecord::loadPageStart(kCache, 1, 3, 9, 1800000300)) << "B's start is not taken as A's";
  // B's start went with B's held event.
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kB, kDoc, event, &held));
  EXPECT_EQ(held, std::optional<uint32_t>(512u));
}

TEST_F(ReaderTurns, AHeldEventWithoutAProvenStartRestoresWithoutBorrowingOne) {
  readAs(kA, 12, 1800000000);  // no page start recorded (finished layout, or an older record)
  ASSERT_TRUE(turnAs(kB, 3, 1800000300));
  ASSERT_TRUE(PageStartRecord::savePageStart(kCache, startOf(3, 9, 1800000300, 512)));
  std::optional<uint32_t> held = 7u;
  BookOrbitSyncState::LocalSnapshot event;
  ASSERT_TRUE(BookOrbitSyncStateStore::loadHeld(kCache, kA, kDoc, event, &held));
  EXPECT_FALSE(held.has_value());
  EXPECT_EQ(syncStartAs(kA), BookOrbitSyncStateStore::RestoreResult::Restored);
  EXPECT_FALSE(PageStartRecord::loadPageStart(kCache, 1, 12, 9, 1800000000)) << "nothing proven for A's event";
  // A held record written before the field existed still restores the event.
  HalStorage::resetTestFiles();
  readAs(kB, 3, 1800000300);
  const std::string old = "{\"v\":1,\"owner\":\"" + kA + "\",\"doc\":\"" + kDoc +
                          "\",\"state\":1,\"reason\":7,\"local\":{\"has\":true,\"ts\":1800000000,\"legacy\":false,"
                          "\"spine\":1,\"page\":12,\"pages\":9,\"xpath\":\"\"}}";
  HalStorage::registerTestFile(heldPath(kA), std::vector<uint8_t>(old.begin(), old.end()));
  EXPECT_EQ(syncStartAs(kA), BookOrbitSyncStateStore::RestoreResult::Restored);
  EXPECT_EQ(BookOrbitSyncStateStore::readLocal(kCache).page, 12);
}

// Review cc4751f P2-1 (real v34 upgrade replay): the remembered equivalence of the shared echo was
// erased by the very next state save of the same event (note.state(Verified) after recordEquivalent),
// so the close sync pulled the echo again. It survives every later save of THIS event -- also once
// the reader re-saved it with a changed page-count estimate (73 -> 60) -- and only of this event.
TEST_F(HeldEvents, TheRememberedEchoSurvivesLaterSavesOfTheSameEventOnly) {
  const std::string echoXpath = "/body/DocFragment[2]/body/p[14]";
  BookOrbitSyncState::LocalSnapshot event;
  event.has = true;
  event.timestamp = 1797323298;
  event.spine = 1;
  event.page = 8;
  event.pages = 73;
  ASSERT_TRUE(BookOrbitSyncStateStore::recordEquivalent(kCache, kA, kDoc, event, echoXpath, 1797329602));
  BookOrbitSyncState::Record verified;
  verified.owner = kA;
  verified.document = kDoc;
  verified.state = BookOrbitSyncState::State::Verified;
  verified.local = event;
  verified.local.xpath = "/body/DocFragment[2]/body/p[14]/text()[1].88";
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, verified));  // the note.state(Verified) that erased it
  auto reopened = event;
  reopened.pages = 60;  // the reader replaced v34 and re-saved the same event with a new estimate
  BookOrbitSyncState::Record stored;
  ASSERT_TRUE(BookOrbitSyncStateStore::load(kCache, kA, kDoc, stored));
  EXPECT_TRUE(BookOrbitSyncState::remoteKnownEquivalent(&stored, kA, kDoc, reopened, echoXpath, 1797329602));
  verified.local = reopened;
  verified.state = BookOrbitSyncState::State::Pending;
  verified.reason = BookOrbitSyncState::Reason::Offline;
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, verified));
  ASSERT_TRUE(BookOrbitSyncStateStore::load(kCache, kA, kDoc, stored));
  EXPECT_TRUE(BookOrbitSyncState::remoteKnownEquivalent(&stored, kA, kDoc, reopened, echoXpath, 1797329602));

  // A new reading event (a deliberate reread) replaces the record and drops the old equivalence.
  auto reread = event;
  reread.timestamp = 1797330000;
  verified.local = reread;
  verified.state = BookOrbitSyncState::State::Pending;
  verified.reason = BookOrbitSyncState::Reason::LocalChanged;
  ASSERT_TRUE(BookOrbitSyncStateStore::save(kCache, verified));
  ASSERT_TRUE(BookOrbitSyncStateStore::load(kCache, kA, kDoc, stored));
  EXPECT_TRUE(stored.equivalentXpath.empty());
  EXPECT_FALSE(BookOrbitSyncState::remoteKnownEquivalent(&stored, kA, kDoc, reread, echoXpath, 1797329602));
  // And another account's partition never sees it.
  EXPECT_FALSE(BookOrbitSyncStateStore::load(kCache, kB, kDoc, stored));
}
