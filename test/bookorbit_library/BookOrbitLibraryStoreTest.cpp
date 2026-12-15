// Owner-scoped BookOrbit library index (src/util/BookOrbitLibraryStore) and the shared replace
// state machine (src/util/AtomicFileReplace.h), over the in-memory HalStorage stub.
#include <gtest/gtest.h>

#include <cstring>
#include <memory>
#include <string>

#include "AtomicFileReplace.h"
#include "BookOrbitLibraryStore.h"
#include "HalStorage.h"

namespace {

using BookOrbitLibrary::Entry;
using BookOrbitLibrary::Sort;
using BookOrbitLibrary::Store;
using BookOrbitLibrary::Upsert;

void digest(const uint8_t* data, const size_t len, uint8_t out[32]) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; i++) {
    h ^= data[i];
    h *= 16777619u;
  }
  for (int i = 0; i < 32; i++) {
    h ^= static_cast<uint32_t>(i + 1) * 2654435761u;
    h *= 16777619u;
    out[i] = static_cast<uint8_t>((h >> 13) & 0xFF);
  }
}

BookOrbitOwnerId owner(const char* user) { return BookOrbitOwnerId::derive("https://bo.example", user, &digest); }

Entry entry(const std::string& bookId, const std::string& title = "書名") {
  Entry e;
  e.bookId = bookId;
  e.fileId = "f" + bookId;
  e.fileHash = "0123456789abcdef0123456789abcdef";
  e.path = "/BookOrbit/" + bookId + ".epub";
  e.title = title;
  e.authors = "作者";
  e.sizeBytes = 1234;
  e.downloadedAt = 1760000000u;
  return e;
}

class LibraryStoreTest : public ::testing::Test {
 protected:
  void SetUp() override { testStorage().reset(); }
  std::unique_ptr<Store> store(const char* user = "alice") { return std::make_unique<Store>(owner(user), &digest); }
  static bool ok(const Upsert u) { return u == Upsert::Ok; }
  // Every EPUB a test put on the card, so "no file deletion" can be checked at the end.
  void putBook(const std::string& path, size_t size = 1234) { testStorage().files[path] = std::vector<uint8_t>(size, 7); }
};

TEST(LibraryCodecTest, RoundTripsEveryField) {
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  const Entry in = entry("42");
  ASSERT_TRUE(BookOrbitLibrary::encode(in, rec));
  Entry out;
  ASSERT_TRUE(BookOrbitLibrary::decode(rec, out));
  EXPECT_EQ(out.bookId, in.bookId);
  EXPECT_EQ(out.fileId, in.fileId);
  EXPECT_EQ(out.fileHash, in.fileHash);
  EXPECT_EQ(out.path, in.path);
  EXPECT_EQ(out.title, in.title);
  EXPECT_EQ(out.authors, in.authors);
  EXPECT_EQ(out.sizeBytes, in.sizeBytes);
  EXPECT_EQ(out.downloadedAt, in.downloadedAt);
}

TEST(LibraryCodecTest, IdentifiersThatDoNotFitAreRejectedNeverTruncated) {
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  Entry e = entry("1");
  e.path = "/" + std::string(BookOrbitLibrary::PATH_BYTES, 'x');
  EXPECT_FALSE(BookOrbitLibrary::encode(e, rec));
  e = entry(std::string(BookOrbitLibrary::BOOK_ID_BYTES, '9'));
  EXPECT_FALSE(BookOrbitLibrary::encode(e, rec));
  e = entry("1");
  e.fileHash = "NOT-HEX";
  EXPECT_FALSE(BookOrbitLibrary::encode(e, rec));
}

TEST(LibraryCodecTest, DisplayTextIsTruncatedOnAUtf8Boundary) {
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  std::string longTitle;
  for (int i = 0; i < 60; i++) longTitle += "書";  // 180 bytes > TITLE_BYTES
  ASSERT_TRUE(BookOrbitLibrary::encode(entry("1", longTitle), rec));
  Entry out;
  ASSERT_TRUE(BookOrbitLibrary::decode(rec, out));
  EXPECT_LT(out.title.size(), BookOrbitLibrary::TITLE_BYTES);
  EXPECT_EQ(out.title.size() % 3, 0u) << "no severed multi-byte sequence";
}

TEST(LibraryCodecTest, AFlippedByteFailsTheChecksum) {
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  ASSERT_TRUE(BookOrbitLibrary::encode(entry("1"), rec));
  rec[BookOrbitLibrary::OFF_PATH + 3] ^= 0x01;
  Entry out;
  EXPECT_FALSE(BookOrbitLibrary::decode(rec, out));
}

TEST(LibraryPathTest, DownloadPathsAreOwnerScopedStableAndBounded) {
  std::string title;
  for (int i = 0; i < 80; i++) title += "長";
  const std::string a = BookOrbitLibrary::downloadPath(owner("alice"), "7", "70", title, &digest);
  const std::string a2 = BookOrbitLibrary::downloadPath(owner("alice"), "7", "70", title, &digest);
  const std::string b = BookOrbitLibrary::downloadPath(owner("bob"), "7", "70", title, &digest);
  const std::string other = BookOrbitLibrary::downloadPath(owner("alice"), "7", "71", title, &digest);
  EXPECT_EQ(a, a2) << "stable";
  EXPECT_NE(a, b) << "another account never shares a path";
  EXPECT_NE(a, other) << "another file/edition never shares a path";
  EXPECT_LT(a.size(), BookOrbitLibrary::PATH_BYTES);
  EXPECT_EQ(a.rfind("/BookOrbit/", 0), 0u);
  EXPECT_EQ(a.substr(a.size() - 5), ".epub");
  // Framing: ("1","23") and ("12","3") must differ.
  EXPECT_NE(BookOrbitLibrary::downloadPath(owner("a"), "1", "23", "t", &digest),
            BookOrbitLibrary::downloadPath(owner("a"), "12", "3", "t", &digest));
}


TEST(LibraryCodecTest, VersionTwoKeepsIdentityVersionSeriesAndVerificationFlags) {
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  Entry in = entry("9");
  in.contentVersion = "2026-12-01T10:00:00.000Z";
  in.series = "三體";
  in.seriesIndex = "2.5";
  in.hashVerified = true;
  ASSERT_TRUE(BookOrbitLibrary::encode(in, rec));
  Entry out;
  ASSERT_TRUE(BookOrbitLibrary::decode(rec, out));
  EXPECT_EQ(out.contentVersion, in.contentVersion);
  EXPECT_EQ(out.series, "三體");
  EXPECT_EQ(out.seriesIndex, "2.5");
  EXPECT_TRUE(out.hashVerified);
  EXPECT_FALSE(out.sizeVerified);
  in.contentVersion = std::string(BookOrbitLibrary::VERSION_BYTES, 'v');
  EXPECT_FALSE(BookOrbitLibrary::encode(in, rec)) << "a version token is identity: never truncated";
}

TEST_F(LibraryStoreTest, UpsertFindAndNewestFirstPaging) {
  auto s = store();
  for (int i = 1; i <= 5; i++) ASSERT_TRUE(ok(s->upsert(entry(std::to_string(i)))));
  Entry e;
  ASSERT_TRUE(s->find("3", e));
  EXPECT_EQ(e.path, "/BookOrbit/3.epub");
  ASSERT_TRUE(s->findByPath("/BookOrbit/4.epub", e));
  EXPECT_EQ(e.bookId, "4");
  Entry page[2];
  ASSERT_EQ(s->page(0, page, 2), 2u);
  EXPECT_EQ(page[0].bookId, "5");
  EXPECT_EQ(page[1].bookId, "4");
  ASSERT_EQ(s->page(4, page, 2), 1u);
  EXPECT_EQ(page[0].bookId, "1");
}

TEST_F(LibraryStoreTest, UpsertReplacesTheBooksEntryAndMovesItToNewest) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("1"))));
  ASSERT_TRUE(ok(s->upsert(entry("2"))));
  const uint32_t before = s->generation();
  Entry updated = entry("1");
  updated.path = "/BookOrbit/1-new.epub";
  ASSERT_TRUE(ok(s->upsert(updated)));
  EXPECT_EQ(s->count(), 2u);
  EXPECT_GT(s->generation(), before) << "a replacement is a new generation: derived views rebuild";
  Entry page[1];
  ASSERT_EQ(s->page(0, page, 1), 1u);
  EXPECT_EQ(page[0].path, "/BookOrbit/1-new.epub");
  Entry e;
  ASSERT_TRUE(s->findByPath("/BookOrbit/1-new.epub", e));
  EXPECT_FALSE(s->findByPath("/BookOrbit/1.epub", e)) << "keys follow the replacement";
}

TEST_F(LibraryStoreTest, AnotherAccountSeesNothingAndCannotAlias) {
  ASSERT_TRUE(ok(store("alice")->upsert(entry("1"))));
  auto bob = store("bob");
  Entry e;
  EXPECT_FALSE(bob->find("1", e)) << "same bookId under another account must not alias";
  EXPECT_EQ(bob->count(), 0u);
  ASSERT_TRUE(ok(bob->upsert(entry("1", "Bob's copy"))));
  ASSERT_TRUE(store("alice")->find("1", e));
  EXPECT_EQ(e.title, "書名") << "bob's write did not touch alice's index";
  EXPECT_NE(store("alice")->indexPath(), bob->indexPath());
  EXPECT_NE(store("alice")->sidecarPath("1"), bob->sidecarPath("1"));
}

TEST_F(LibraryStoreTest, NoCredentialsMeansNothingIsReadOrWritten) {
  Store s(BookOrbitOwnerId{}, &digest);
  EXPECT_FALSE(s.enabled());
  EXPECT_EQ(s.upsert(entry("1")), Upsert::Disabled);
  EXPECT_TRUE(testStorage().files.empty());
}

// The former 512-entry cap evicted the oldest index record. 600 downloads now all stay indexed,
// findable and browsable, and every EPUB stays on the card.
TEST_F(LibraryStoreTest, MoreThan512BooksAreAllKeptFindableAndBrowsable) {
  auto s = store();
  constexpr int N = 600;
  for (int i = 0; i < N; i++) {
    Entry e = entry(std::to_string(i), "Book " + std::to_string(1000 + i));
    putBook(e.path);
    ASSERT_TRUE(ok(s->upsert(e))) << i;
  }
  EXPECT_EQ(s->count(), static_cast<size_t>(N));
  Entry e;
  EXPECT_TRUE(s->find("0", e)) << "the oldest is not evicted";
  EXPECT_TRUE(s->find("512", e));
  EXPECT_TRUE(s->find(std::to_string(N - 1), e));
  BookOrbitBounded::OrdinalList order;
  ASSERT_TRUE(s->ordered(Sort::Title, "", order));
  ASSERT_EQ(order.size(), static_cast<size_t>(N));
  ASSERT_TRUE(s->readAt(order[0], e));
  EXPECT_EQ(e.title, "Book 1000");
  ASSERT_TRUE(s->readAt(order[N - 1], e));
  EXPECT_EQ(e.title, "Book 1599");
  ASSERT_TRUE(s->ordered(Sort::Title, "book 1513", order));
  ASSERT_EQ(order.size(), 1u) << "offline search crosses every page";
  ASSERT_TRUE(s->readAt(order[0], e));
  EXPECT_EQ(e.bookId, "513");
  std::string ids[3] = {"0", "599", "nope"};
  uint8_t flags[3];
  s->markDownloaded(ids, 3, flags);
  EXPECT_EQ(flags[0], 1);
  EXPECT_EQ(flags[1], 1);
  EXPECT_EQ(flags[2], 0);
}

TEST_F(LibraryStoreTest, AFullIndexRefusesANewBookButStillReplacesAnExistingOne) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("0"))));
  // Fill to capacity by appending encoded records directly (fast; same bytes upsert appends).
  auto& bytes = testStorage().files[s->indexPath()];
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  for (size_t i = 1; i < BookOrbitLibrary::MAX_ENTRIES; i++) {
    ASSERT_TRUE(BookOrbitLibrary::encode(entry(std::to_string(i)), rec));
    bytes.insert(bytes.end(), rec, rec + sizeof(rec));
  }
  auto full = store();
  EXPECT_EQ(full->count(), BookOrbitLibrary::MAX_ENTRIES);
  EXPECT_TRUE(full->full());
  EXPECT_EQ(full->upsert(entry("new")), Upsert::Full) << "never evicts to make room";
  Entry e;
  EXPECT_TRUE(full->find("0", e)) << "the oldest stays";
  EXPECT_FALSE(full->find("new", e));
  EXPECT_FALSE(testStorage().files.count(full->sidecarPath("new"))) << "no identity for a refused book";
  Entry replaced = entry("7");
  replaced.title = "Second edition";
  EXPECT_TRUE(ok(full->upsert(replaced)));
  ASSERT_TRUE(full->find("7", e));
  EXPECT_EQ(e.title, "Second edition");
  EXPECT_EQ(full->count(), BookOrbitLibrary::MAX_ENTRIES);
}

TEST_F(LibraryStoreTest, OfflineSortsByAuthorSeriesPositionAndRecency) {
  auto s = store();
  const auto add = [&](const std::string& id, const std::string& author, const std::string& series,
                       const std::string& index, uint32_t at) {
    Entry e = entry(id, "T" + id);
    e.authors = author;
    e.series = series;
    e.seriesIndex = index;
    e.downloadedAt = at;
    ASSERT_TRUE(ok(s->upsert(e)));
  };
  add("a", "zed", "Saga", "10", 300);
  add("b", "Amy", "Saga", "2", 100);
  add("c", "", "", "", 200);
  add("d", "bob", "Saga", "2.5", 400);
  const auto ids = [&](Sort sort) {
    BookOrbitBounded::OrdinalList order;
    EXPECT_TRUE(s->ordered(sort, "", order));
    std::string out;
    for (const uint16_t o : order) {
      Entry e;
      EXPECT_TRUE(s->readAt(o, e));
      out += e.bookId;
    }
    return out;
  };
  EXPECT_EQ(ids(Sort::Author), "bdac") << "case-folded; no author last";
  EXPECT_EQ(ids(Sort::Series), "bdac") << "2 < 2.5 < 10; no series last";
  EXPECT_EQ(ids(Sort::Recent), "dacb");
  EXPECT_TRUE(testStorage().files.count(s->viewPath(Sort::Series))) << "the permutation is persisted";
  BookOrbitBounded::OrdinalList found;
  ASSERT_TRUE(s->ordered(Sort::Title, "saga", found));
  EXPECT_EQ(found.size(), 3u) << "search covers series names";
}

TEST_F(LibraryStoreTest, AStaleViewFromAnOlderGenerationIsNeverUsed) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("1", "B"))));
  ASSERT_TRUE(ok(s->upsert(entry("2", "A"))));
  BookOrbitBounded::OrdinalList order;
  ASSERT_TRUE(s->ordered(Sort::Title, "", order));
  Entry renamed = entry("2", "C");  // replacement: same count, new generation
  ASSERT_TRUE(ok(s->upsert(renamed)));
  ASSERT_TRUE(s->ordered(Sort::Title, "", order));
  Entry first;
  ASSERT_TRUE(s->readAt(order[0], first));
  EXPECT_EQ(first.title, "B");
}

std::vector<uint8_t> legacyIndex(const BookOrbitOwnerId& o, const std::vector<Entry>& entries) {
  std::vector<uint8_t> bytes = {'B', 'O', 'L', 'I', BookOrbitLibrary::legacy::INDEX_VERSION};
  bytes.insert(bytes.end(), o.bytes, o.bytes + BookOrbitOwnerId::BYTES);
  for (const auto& e : entries) {
    uint8_t rec[BookOrbitLibrary::legacy::RECORD_BYTES];
    EXPECT_TRUE(BookOrbitLibrary::encodeLegacy(e, rec));
    bytes.insert(bytes.end(), rec, rec + sizeof(rec));
  }
  return bytes;
}

TEST_F(LibraryStoreTest, ALegacyIndexIsMigratedWithSidecarsAndLeftUntouched) {
  const std::string legacyPath = store()->legacyIndexPath();
  Entry old = entry("1", "Old title");
  Entry newer = entry("1", "Newer title");  // v1 kept one entry per book; the last one wins
  newer.path = "/BookOrbit/1b.epub";
  const auto bytes = legacyIndex(owner("alice"), {old, entry("2"), newer});
  testStorage().files[legacyPath] = bytes;
  auto s = store();
  EXPECT_EQ(s->count(), 2u);
  Entry e;
  ASSERT_TRUE(s->find("1", e));
  EXPECT_EQ(e.title, "Newer title");
  EXPECT_TRUE(testStorage().files.count(s->sidecarPath("1")));
  EXPECT_TRUE(testStorage().files.count(s->sidecarPath("2")));
  EXPECT_EQ(testStorage().files[legacyPath], bytes) << "the old index is read, never rewritten or deleted";
  ASSERT_TRUE(ok(s->upsert(entry("3"))));
  EXPECT_EQ(store()->count(), 3u) << "migration runs once; later opens use index2";
}

TEST_F(LibraryStoreTest, AnotherAccountsLegacyIndexIsNotAdopted) {
  const std::string legacyPath = store()->legacyIndexPath();
  testStorage().files[legacyPath] = legacyIndex(owner("bob"), {entry("1")});
  EXPECT_EQ(store()->count(), 0u);
}

TEST_F(LibraryStoreTest, ALostIndexIsRebuiltFromIdentitySidecarsNotFileNames) {
  {
    auto s = store();
    for (int i = 1; i <= 4; i++) ASSERT_TRUE(ok(s->upsert(entry(std::to_string(i)))));
  }
  auto& files = testStorage().files;
  const std::string index = store()->indexPath();
  files.erase(index);
  files.erase(store()->keysPath());
  files["/BookOrbit/stranger [0000000000000000].epub"] = {1};  // looks like ours; no sidecar
  auto s = store();
  EXPECT_EQ(s->count(), 4u);
  Entry e;
  ASSERT_TRUE(s->find("3", e));
  EXPECT_EQ(e.fileId, "f3");
  EXPECT_FALSE(s->findByPath("/BookOrbit/stranger [0000000000000000].epub", e)) << "never guessed from a name";
}

TEST_F(LibraryStoreTest, ASidecarCopiedFromAnotherAccountIsIgnoredOnRebuild) {
  ASSERT_TRUE(ok(store("bob")->upsert(entry("9"))));
  ASSERT_TRUE(ok(store("alice")->upsert(entry("1"))));
  auto& files = testStorage().files;
  const auto bob = store("bob");
  const auto alice = store("alice");
  files[alice->sidecarPath("9")] = files[bob->sidecarPath("9")];
  files.erase(alice->indexPath());
  auto s = store("alice");
  const auto stats = s->rebuild();
  EXPECT_TRUE(stats.ok);
  EXPECT_EQ(stats.foreignOrCorrupt, 1u);
  Entry e;
  EXPECT_FALSE(s->find("9", e));
  EXPECT_TRUE(s->find("1", e));
}

TEST_F(LibraryStoreTest, AForeignHeaderIsSetAsideAndTheIndexRebuiltFromSidecars) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("1"))));
  auto& files = testStorage().files;
  auto bytes = files[s->indexPath()];
  bytes[5] ^= 0xFF;  // corrupt the recorded owner
  files[s->indexPath()] = bytes;
  auto again = store();
  Entry e;
  EXPECT_TRUE(again->find("1", e)) << "restored from the sidecar";
  ASSERT_TRUE(files.count(s->indexPath().substr(0, s->indexPath().rfind('/')) + "/index2.unreadable"));
}

TEST_F(LibraryStoreTest, ATornAppendTailIsCompactedAndTheNextAppendLandsOnARecordBoundary) {
  {
    auto s = store();
    ASSERT_TRUE(ok(s->upsert(entry("1"))));
    ASSERT_TRUE(ok(s->upsert(entry("2"))));
  }
  auto& bytes = testStorage().files[store()->indexPath()];
  bytes.insert(bytes.end(), 100, 0xAB);  // power lost mid-append
  auto s = store();
  EXPECT_EQ(s->count(), 2u);
  ASSERT_TRUE(ok(s->upsert(entry("3"))));
  EXPECT_EQ((testStorage().files[s->indexPath()].size() - BookOrbitLibrary::HEADER_BYTES) %
                BookOrbitLibrary::RECORD_BYTES,
            0u);
  Entry e;
  EXPECT_TRUE(store()->find("3", e));
}

TEST_F(LibraryStoreTest, ACorruptRecordIsRestoredFromItsSidecar) {
  {
    auto s = store();
    for (int i = 1; i <= 3; i++) ASSERT_TRUE(ok(s->upsert(entry(std::to_string(i)))));
  }
  auto& files = testStorage().files;
  const std::string index = store()->indexPath();
  files[index][BookOrbitLibrary::HEADER_BYTES + BookOrbitLibrary::RECORD_BYTES + 10] ^= 0x40;  // record #2
  files.erase(store()->keysPath());
  auto s = store();
  Entry e;
  EXPECT_TRUE(s->find("2", e)) << "the scan that met the bad checksum rebuilt from sidecars";
  EXPECT_TRUE(s->find("1", e));
  EXPECT_TRUE(s->find("3", e));
  EXPECT_EQ(s->count(), 3u);
}

TEST_F(LibraryStoreTest, AFailedSidecarWriteLeavesTheIndexUntouched) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("1"))));
  const auto before = testStorage().files[s->indexPath()];
  testStorage().failFlush = true;
  EXPECT_EQ(s->upsert(entry("2")), Upsert::IoError);
  testStorage().failFlush = false;
  EXPECT_EQ(testStorage().files[s->indexPath()], before);
  Entry e;
  EXPECT_FALSE(store()->find("2", e));
}

TEST_F(LibraryStoreTest, AFailedReplacementPromotionKeepsTheLastCommittedIndex) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("1"))));
  ASSERT_TRUE(ok(s->upsert(entry("2"))));
  Entry updated = entry("1", "Updated");
  // Sidecar promote takes renames 1-2; the index stage-aside is 3 and its promote 4.
  testStorage().failRenameAt = testStorage().renameCount + 4;
  EXPECT_EQ(s->upsert(updated), Upsert::IoError);
  EXPECT_FALSE(testStorage().files.count(AtomicFileReplace::tmpPath(s->indexPath())));
  Entry e;
  auto again = store();
  ASSERT_TRUE(again->find("1", e)) << "live restored from backup";
  EXPECT_TRUE(again->find("2", e));
}

TEST_F(LibraryStoreTest, RecoveryRestoresTheBackupWhenLiveIsMissing) {
  auto s = store();
  ASSERT_TRUE(ok(s->upsert(entry("1"))));
  auto& files = testStorage().files;
  files[AtomicFileReplace::bakPath(s->indexPath())] = files[s->indexPath()];
  files.erase(s->indexPath());
  files[AtomicFileReplace::tmpPath(s->indexPath())] = {9, 9, 9};
  Entry e;
  EXPECT_TRUE(store()->find("1", e));
  EXPECT_FALSE(files.count(AtomicFileReplace::tmpPath(s->indexPath())));
}

TEST_F(LibraryStoreTest, NoOperationEverRemovesAnEpub) {
  auto s = store();
  for (int i = 1; i <= 5; i++) {
    Entry e = entry(std::to_string(i));
    putBook(e.path);
    ASSERT_TRUE(ok(s->upsert(e)));
  }
  Entry moved = entry("2");
  moved.path = "/BookOrbit/2-v2.epub";
  putBook(moved.path);
  ASSERT_TRUE(ok(s->upsert(moved)));
  testStorage().files.erase(s->indexPath());
  EXPECT_TRUE(store()->rebuild().ok);
  for (int i = 1; i <= 5; i++) EXPECT_TRUE(testStorage().files.count("/BookOrbit/" + std::to_string(i) + ".epub"));
  EXPECT_TRUE(testStorage().files.count("/BookOrbit/2-v2.epub"));
}

TEST_F(LibraryStoreTest, HomesNoRepairStoreNeverMigratesOrRebuilds) {
  const std::string legacyPath = store()->legacyIndexPath();
  testStorage().files[legacyPath] = legacyIndex(owner("alice"), {entry("1")});
  auto home = store();
  home->setNoRepair(true);
  Entry e;
  EXPECT_FALSE(home->find("1", e)) << "Home's paint path reads only what is already there";
  EXPECT_FALSE(testStorage().files.count(home->indexPath()));
  EXPECT_FALSE(testStorage().files.count(home->sidecarPath("1")));
  EXPECT_TRUE(store()->find("1", e)) << "the library entry migrates it";
  auto again = store();
  again->setNoRepair(true);
  EXPECT_TRUE(again->find("1", e));
}

// ---- Review fixes (independent review of 5cca9e2) ------------------------------------------

// Below-threshold item: an index that cannot be read is never taken as "not indexed", so an upsert
// cannot append a second entry for the same book.
TEST_F(LibraryStoreTest, AnUnreadableIndexIsAnIoErrorNotADuplicateAppend) {
  {
    auto s = store();
    for (int i = 1; i <= 3; i++) ASSERT_TRUE(ok(s->upsert(entry(std::to_string(i)))));
  }
  auto s = store();
  Entry e;
  ASSERT_EQ(s->lookup("3", e), BookOrbitLibrary::Lookup::Found);
  const size_t before = testStorage().files[s->indexPath()].size();
  testStorage().failReadErrorAfter = BookOrbitLibrary::HEADER_BYTES + 10;  // records unreadable
  EXPECT_EQ(s->lookup("3", e), BookOrbitLibrary::Lookup::IoError);
  EXPECT_EQ(s->upsert(entry("3", "again")), Upsert::IoError);
  testStorage().failReadErrorAfter = SIZE_MAX;
  EXPECT_EQ(testStorage().files[s->indexPath()].size(), before) << "nothing appended";
  EXPECT_EQ(store()->count(), 3u);
}

TEST_F(LibraryStoreTest, AShortKeysFileFallsBackToTheRecords) {
  {
    auto s = store();
    for (int i = 1; i <= 70; i++) ASSERT_TRUE(ok(s->upsert(entry(std::to_string(i)))));
  }
  auto s = store();
  Entry e;
  ASSERT_TRUE(s->find("1", e));  // builds keys.bin
  auto& keys = testStorage().files[s->keysPath()];
  keys.resize(keys.size() - 8 * 10);  // the last ten key entries are lost
  EXPECT_EQ(s->lookup("70", e), BookOrbitLibrary::Lookup::Found);
  ASSERT_TRUE(ok(s->upsert(entry("70", "replaced"))));
  EXPECT_EQ(s->count(), 70u) << "replaced in place, not appended twice";
}

// Finding #2: the rebuild finds duplicates on the card (sidecars), not in a RAM set.
TEST_F(LibraryStoreTest, ARebuildKeepsOneEntryPerBookAcrossSidecarsIndexAndLegacy) {
  const std::string legacyPath = store()->legacyIndexPath();
  Entry a = entry("1", "Legacy A");
  Entry a2 = entry("1", "Legacy A newer");
  a2.path = "/BookOrbit/1b.epub";
  testStorage().files[legacyPath] = legacyIndex(owner("alice"), {a, entry("2"), a2, entry("3")});
  auto s = store();
  ASSERT_EQ(s->count(), 3u);
  Entry e;
  ASSERT_TRUE(s->find("1", e));
  EXPECT_EQ(e.title, "Legacy A newer");
  // Rebuild again with index, sidecars and legacy all naming the same books.
  const auto stats = store()->rebuild();
  ASSERT_TRUE(stats.ok);
  EXPECT_EQ(stats.total, 3u);
  EXPECT_EQ(stats.sidecars, 3u);
  EXPECT_EQ(stats.fromIndex + stats.fromLegacy, 0u);
}

TEST_F(LibraryStoreTest, SidecarWriteFailuresDuringMigrationAreBoundedAndNeverDuplicate) {
  const std::string legacyPath = store()->legacyIndexPath();
  std::vector<Entry> entries;
  for (int i = 0; i < 10; i++) {
    entries.push_back(entry(std::to_string(i)));
    entries.push_back(entry(std::to_string(i), "duplicate"));  // v1 newest-last duplicates
  }
  testStorage().files[legacyPath] = legacyIndex(owner("alice"), entries);
  testStorage().failOpenWrite = false;
  auto s = store();
  // Every sidecar write fails (the ids directory is full, say); the index itself can be written.
  for (int i = 0; i < 10; i++) testStorage().failWritePaths.insert(AtomicFileReplace::tmpPath(s->sidecarPath(std::to_string(i))));
  ASSERT_EQ(s->count(), 10u) << "remembered in the fixed list: each book once";
  testStorage().failWritePaths.clear();
  // More failures than the fixed list holds: the rebuild is abandoned, the old index stays.
  std::vector<Entry> many;
  for (int i = 0; i < 40; i++) many.push_back(entry("m" + std::to_string(i)));
  testStorage().files[legacyPath] = legacyIndex(owner("alice"), many);
  testStorage().files.erase(s->indexPath());
  for (int i = 0; i < 40; i++) testStorage().failWritePaths.insert(AtomicFileReplace::tmpPath(s->sidecarPath("m" + std::to_string(i))));
  for (int i = 0; i < 10; i++) testStorage().files.erase(s->sidecarPath(std::to_string(i)));
  EXPECT_FALSE(store()->rebuild().ok);
}

// Finding #3: the library can tell, cheaply, that opening it will migrate or rebuild first.
TEST_F(LibraryStoreTest, PrepareNeedsWorkOnlyForMigrationRebuildOrATornTail) {
  EXPECT_FALSE(store()->prepareNeedsWork()) << "a fresh account";
  const std::string legacyPath = store()->legacyIndexPath();
  testStorage().files[legacyPath] = legacyIndex(owner("alice"), {entry("1"), entry("2")});
  EXPECT_TRUE(store()->prepareNeedsWork()) << "a legacy index to migrate";
  size_t calls = 0, last = 0;
  struct Ctx {
    size_t* calls;
    size_t* last;
  } ctx{&calls, &last};
  auto s = store();
  s->setProgress([](void* c, size_t books) { ++*static_cast<Ctx*>(c)->calls; *static_cast<Ctx*>(c)->last = books; }, &ctx);
  ASSERT_TRUE(s->prepare());
  EXPECT_FALSE(store()->prepareNeedsWork()) << "migrated";
  testStorage().files[s->indexPath()].push_back(0x01);
  EXPECT_TRUE(store()->prepareNeedsWork()) << "a torn tail to compact";
  EXPECT_EQ(calls, 0u) << "progress is reported every 32 books";
}

TEST_F(LibraryStoreTest, AMigrationReportsProgressEvery32Books) {
  std::vector<Entry> many;
  for (int i = 0; i < 70; i++) many.push_back(entry(std::to_string(i)));
  testStorage().files[store()->legacyIndexPath()] = legacyIndex(owner("alice"), many);
  std::vector<size_t> seen;
  auto s = store();
  s->setProgress([](void* c, size_t books) { static_cast<std::vector<size_t>*>(c)->push_back(books); }, &seen);
  ASSERT_TRUE(s->prepare());
  EXPECT_EQ(seen, (std::vector<size_t>{32, 64}));
  EXPECT_EQ(s->count(), 70u);
}

}  // namespace
