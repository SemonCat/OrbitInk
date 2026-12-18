// Local reading state tied to an EPUB path (src/util/BookOrbitLocalState), review finding #8:
// every kind of state, including BookOrbit sync records (bosync_*) as the only state, makes the
// probe report "present", and every probe failure fails closed.
#include <gtest/gtest.h>

#include <string>

#include "BookOrbitLocalState.h"
#include "BookmarkUtil.h"
#include "HalStorage.h"

namespace {

using BookOrbitLocalState::cachePathFor;
using BookOrbitLocalState::probe;

const std::string BOOK = "/BookOrbit/Saga [0011223344556677].epub";

class LocalStateTest : public ::testing::Test {
 protected:
  void SetUp() override { testStorage().reset(); }
  void put(const std::string& path) { testStorage().files[path] = {1}; }
  std::string cache() const { return cachePathFor(BOOK); }
};

TEST_F(LocalStateTest, AFreshPathOrOnlyRebuildableCachesHoldNoState) {
  EXPECT_FALSE(probe(BOOK, false).any());
  put(cache() + "/book.bin");
  put(cache() + "/sections/0.bin");
  put(cache() + "/.cover.jpg");
  EXPECT_FALSE(probe(BOOK, false).any()) << "metadata, sections and covers are rebuilt from the EPUB";
}

TEST_F(LocalStateTest, ProgressStatsSyncPositionAndTheirSidecarsAreState) {
  for (const char* name : {"/progress.bin", "/stats.bin", "/sync_position.json", "/progress.bin.bak",
                           "/progress.bin.tmp", "/stats.bin.tmp", "/sync_position.json.bak"}) {
    testStorage().reset();
    put(cache() + "/book.bin");
    put(cache() + name);
    EXPECT_TRUE(probe(BOOK, false).any()) << name;
  }
}

TEST_F(LocalStateTest, BookmarksAndAPendingProgressUploadAreState) {
  put(BookmarkUtil::getBookmarkPath(BOOK));
  EXPECT_TRUE(probe(BOOK, false).bookmarks);
  testStorage().reset();
  EXPECT_TRUE(probe(BOOK, /*deferredPending=*/true).any());
}

// Integration correction: BookOrbit owner/edition sync records may be the ONLY state left, e.g.
// an outstanding hold after an interrupted save with no progress.bin.
TEST_F(LocalStateTest, ABookOrbitSyncRecordAloneIsState) {
  const char* records[] = {
      "/bosync_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json",
      "/bosync_claim.json",
      "/bosync_claim.json.tmp",
      "/bosync_ffffffffffffffffffffffffffffffff_00000000000000000000000000000000.json.bak",
      // Reader+sync integration (review #5): another account's held reading event.
      "/bosync_held_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json",
      "/bosync_held_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json.tmp",
      // The kept proof of a pre-upgrade push (review cc4751f P2-2).
      "/bosync_legacy.json",
  };
  for (const char* name : records) {
    testStorage().reset();
    put(cache() + name);  // sole file in the cache directory
    const auto p = probe(BOOK, false);
    EXPECT_TRUE(p.syncRecords) << name;
    EXPECT_TRUE(p.any()) << name;
    EXPECT_FALSE(p.progress) << name;
  }
}

TEST_F(LocalStateTest, ProbeFailuresFailClosed) {
  put(cache() + "/book.bin");
  testStorage().failPathProbes.insert(cache());
  EXPECT_TRUE(probe(BOOK, false).unknown) << "an unreadable cache directory";
  testStorage().reset();
  put(cache() + "/book.bin");
  testStorage().failOpenDir = true;
  EXPECT_TRUE(probe(BOOK, false).any()) << "a directory that cannot be listed";
  testStorage().reset();
  put(cache() + "/book.bin");
  put(cache() + "/img_1.bmp");
  testStorage().failDirectoryReadAfter = 1;
  EXPECT_TRUE(probe(BOOK, false).any()) << "an enumeration error before the end";
  testStorage().reset();
  testStorage().failPathProbes.insert(BookmarkUtil::getBookmarkPath(BOOK));
  EXPECT_TRUE(probe(BOOK, false).any()) << "a bookmark probe error";
}

TEST_F(LocalStateTest, AnOversizedCacheDirectoryIsTreatedAsHoldingState) {
  for (size_t i = 0; i <= BookOrbitLocalState::MAX_SCANNED_ENTRIES; ++i) put(cache() + "/img_" + std::to_string(i));
  EXPECT_TRUE(probe(BOOK, false).unknown) << "bounded scan: more entries than the limit is not proof of absence";
  testStorage().reset();
  for (size_t i = 0; i + 1 < BookOrbitLocalState::MAX_SCANNED_ENTRIES; ++i) put(cache() + "/img_" + std::to_string(i));
  EXPECT_FALSE(probe(BOOK, false).any()) << "a large but fully scanned directory without state";
}

TEST_F(LocalStateTest, AnotherBooksStateDoesNotCount) {
  put(cachePathFor("/BookOrbit/Other.epub") + "/progress.bin");
  put(cachePathFor("/BookOrbit/Other.epub") + "/bosync_claim.json");
  EXPECT_FALSE(probe(BOOK, false).any());
}

}  // namespace
