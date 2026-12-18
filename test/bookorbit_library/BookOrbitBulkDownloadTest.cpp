// Resumable bulk EPUB download (src/util/BookOrbitBulkDownload) over the in-memory HalStorage stub:
// cursor planning, per-book checkpoints, resume, owner isolation, size/hash/version evidence,
// conflicts, permissions, storage reserve, and the guarantee that no EPUB is ever deleted.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "BookOrbitBulkDownload.h"
#include "BookOrbitLocalState.h"
#include "BookmarkUtil.h"
#include "BookOrbitRankSort.h"
#include "HalStorage.h"

namespace {

using namespace BookOrbitBulk;
using BookOrbitLibrary::Entry;

void digest(const uint8_t* data, const size_t len, uint8_t out[32]) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; i++) h = (h ^ data[i]) * 16777619u;
  for (int i = 0; i < 32; i++) {
    h = (h ^ static_cast<uint32_t>(i + 1) * 2654435761u) * 16777619u;
    out[i] = static_cast<uint8_t>(h >> 13);
  }
}
BookOrbitOwnerId owner(const char* user) { return BookOrbitOwnerId::derive("https://bo.example", user, &digest); }

// Stand-in for KOReader's partial MD5: 32 lowercase hex derived from the bytes.
std::string fakeMd5(const std::vector<uint8_t>& bytes) {
  const uint64_t a = BookOrbitRank::fnv64(std::string(bytes.begin(), bytes.end()));
  const uint64_t b = BookOrbitRank::fnv64(std::to_string(a));
  char buf[33];
  snprintf(buf, sizeof(buf), "%016llx%016llx", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
  return buf;
}
std::vector<uint8_t> bytesOf(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

struct ServerBook {
  std::string id, fileId, title, series = "Saga";
  std::string content;          // what the download route streams now
  std::string plannedContent;   // what the manifest describes (differs after a server-side change)
  bool hash = true, size = true;
  int status = 200;
};

class FakePorts : public Ports {
 public:
  std::vector<ServerBook> books;
  int pageSize = 20;
  std::vector<std::string> cursors;
  std::vector<std::string> downloads;
  std::vector<std::string> clears;
  int freeCalls = 0;
  int serverErrorsFor = -1;  // index into books: that book answers 500
  bool repeatCursor = false;  // a broken server: the same nextCursor forever
  bool rejectCursorOnce = false;
  int authFailOn = -1;
  bool freeKnown = true;
  uint64_t free = 1ull << 40;
  int stopAfterDownloads = -1;

  Client::Error fetchManifest(const Client::ManifestQuery& q, Client::ManifestPage& page) override {
    cursors.push_back(q.cursor);
    if (rejectCursorOnce && !q.cursor.empty()) {
      rejectCursorOnce = false;
      return Client::BAD_REQUEST;
    }
    const size_t start = q.cursor.empty() ? 0 : std::stoul(q.cursor.substr(1));
    for (size_t i = start; i < books.size() && i < start + pageSize; ++i) {
      const auto& b = books[i];
      if (!q.ids.empty() && std::find(q.ids.begin(), q.ids.end(), b.id) == q.ids.end()) continue;
      Client::ManifestBook mb;
      mb.id = b.id;
      mb.title = b.title;
      mb.seriesName = b.series;
      mb.seriesIndex = std::to_string(i + 1);
      Client::ManifestFile f;
      f.id = b.fileId;
      const std::string& described = b.plannedContent.empty() ? b.content : b.plannedContent;
      f.sizeKnown = b.size;
      f.sizeBytes = b.size ? described.size() : 0;
      if (b.hash) f.fileHash = fakeMd5(bytesOf(described));
      f.contentVersion = "v-" + std::to_string(described.size());
      mb.files.push_back(f);
      page.items.push_back(mb);
    }
    page.hasNext = repeatCursor || start + pageSize < books.size();
    if (page.hasNext) page.nextCursor = repeatCursor ? (q.cursor.empty() ? "c0" : q.cursor) : "c" + std::to_string(start + pageSize);
    return Client::OK;
  }
  Client::Error download(const std::string& fileId, const std::string& dest, Client::TempVerifier verify,
                         void* ctx, const bool clearReaderCache) override {
    downloads.push_back(fileId);
    if (authFailOn >= 0 && static_cast<int>(downloads.size()) - 1 == authFailOn) return Client::AUTH_FAILED;
    const ServerBook* b = nullptr;
    for (const auto& c : books) if (c.fileId == fileId) b = &c;
    if (!b) return Client::UNSUPPORTED;
    if (b->status == 403) return Client::FORBIDDEN;
    if (b->status == 500) return Client::SERVER_ERROR;
    const std::string tmp = dest + ".tmp";
    testStorage().files[tmp] = bytesOf(b->content);
    if (verify && !verify(ctx, tmp)) {
      testStorage().files.erase(tmp);
      return Client::VERIFY_FAILED;
    }
    testStorage().files[dest] = testStorage().files[tmp];
    testStorage().files.erase(tmp);
    if (clearReaderCache) {
      // Like clearBookCache(): the whole cache directory of `dest` goes.
      clears.push_back(dest);
      const std::string prefix = BookOrbitLocalState::cachePathFor(dest) + "/";
      for (auto it = testStorage().files.begin(); it != testStorage().files.end();) {
        it = it->first.compare(0, prefix.size(), prefix) == 0 ? testStorage().files.erase(it) : std::next(it);
      }
    }
    return Client::OK;
  }
  bool localStateAt(const std::string& path) override { return BookOrbitLocalState::probe(path, false).any(); }
  bool freeBytes(uint64_t& out) override {
    freeCalls++;
    out = free;
    return freeKnown;
  }
  std::string partialMd5(const std::string& path) override {
    const auto it = testStorage().files.find(path);
    return it == testStorage().files.end() ? "" : fakeMd5(it->second);
  }
  bool fileSize(const std::string& path, uint64_t& out) override {
    const auto it = testStorage().files.find(path);
    if (it == testStorage().files.end()) return false;
    out = it->second.size();
    return true;
  }
  uint32_t now() override { return 1765800000u; }
  bool shouldStop() override { return stopAfterDownloads >= 0 && static_cast<int>(downloads.size()) >= stopAfterDownloads; }
};

class BulkTest : public ::testing::Test {
 protected:
  void SetUp() override { testStorage().reset(); }
  void series(int n) {
    for (int i = 0; i < n; ++i) {
      ServerBook b;
      b.id = std::to_string(100 + i);
      b.fileId = std::to_string(9000 + i);
      b.title = "Saga " + std::to_string(i + 1);
      b.content = "epub-" + std::to_string(i) + std::string(static_cast<size_t>(i % 5), '#');
      ports.books.push_back(b);
    }
  }
  Scope seriesScope() {
    Scope s;
    s.kind = ScopeKind::Series;
    s.id = "8";
    s.label = "Saga";
    return s;
  }
  std::unique_ptr<Job> job(const char* user = "alice") { return std::make_unique<Job>(owner(user), &digest); }
  std::unique_ptr<BookOrbitLibrary::Store> lib(const char* user = "alice") {
    return std::make_unique<BookOrbitLibrary::Store>(owner(user), &digest);
  }
  std::string dest(const ServerBook& b, const char* user = "alice") {
    return BookOrbitLibrary::downloadPath(owner(user), b.id, b.fileId, b.title, &digest);
  }
  // Runs until the runner reports anything other than progress.
  StepStatus runAll(Job& j, BookOrbitLibrary::Store& l, const char* user = "alice") {
    Runner runner(j, l, ports, owner(user), &digest);
    for (;;) {
      const auto r = runner.step();
      if (r.status != StepStatus::Downloaded && r.status != StepStatus::Skipped) return r.status;
    }
  }
  FakePorts ports;
};

TEST_F(BulkTest, A600BookSeriesIsPlannedDownloadedIndexedAndNeverRefetched) {
  series(600);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  const auto planned = plan(*j, ports);
  ASSERT_EQ(planned.status, PlanStatus::Complete);
  EXPECT_EQ(j->size(), 600u);
  EXPECT_EQ(ports.cursors.size(), 30u);
  auto l = lib();
  const auto p = preflight(*j, *l, ports);
  EXPECT_EQ(p.toDownload, 600u);
  EXPECT_EQ(p.newIndexEntries, 600u);
  EXPECT_TRUE(p.spaceOk);
  EXPECT_TRUE(p.indexOk);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->summary().done, 600u);
  EXPECT_EQ(l->count(), 600u) << "no 512-entry eviction";
  Entry e;
  ASSERT_TRUE(l->find("100", e));
  EXPECT_TRUE(e.hashVerified);
  EXPECT_TRUE(e.sizeVerified);
  EXPECT_EQ(e.series, "Saga");
  // Reboot: a fresh load sees the checkpoints, and a re-planned job finds every book local.
  auto again = job();
  ASSERT_TRUE(again->load());
  EXPECT_EQ(again->summary().done, 600u);
  ports.downloads.clear();
  ASSERT_TRUE(again->create(seriesScope(), 2));
  ASSERT_EQ(plan(*again, ports).status, PlanStatus::Complete);
  auto l2 = lib();
  EXPECT_EQ(preflight(*again, *l2, ports).toDownload, 0u);
  EXPECT_EQ(runAll(*again, *l2), StepStatus::Finished);
  EXPECT_TRUE(ports.downloads.empty()) << "verified books are not fetched again";
  EXPECT_EQ(again->summary().alreadyLocal, 600u);
}

TEST_F(BulkTest, AnInterruptedRunResumesAtTheFirstUnfinishedBook) {
  series(12);
  {
    auto j = job();
    ASSERT_TRUE(j->create(seriesScope(), 1));
    ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
    ports.stopAfterDownloads = 5;  // Back / low battery after five books
    auto l = lib();
    EXPECT_EQ(runAll(*j, *l), StepStatus::Paused);
  }
  ports.stopAfterDownloads = -1;
  ports.downloads.clear();
  auto j = job();
  ASSERT_TRUE(j->load());
  EXPECT_EQ(j->summary().done, 5u);
  auto l = lib();
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  ASSERT_EQ(ports.downloads.size(), 7u);
  EXPECT_EQ(ports.downloads.front(), "9005");
  EXPECT_EQ(l->count(), 12u);
}

TEST_F(BulkTest, AnInterruptedPlanResumesItsCursorAndARejectedCursorRestartsWithoutDuplicates) {
  series(60);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ports.rejectCursorOnce = true;  // e.g. the device id or filter behind the cursor changed
  const auto r = plan(*j, ports);
  ASSERT_EQ(r.status, PlanStatus::Complete);
  EXPECT_TRUE(r.restarted);
  EXPECT_EQ(j->size(), 60u) << "the first page planned twice is kept once";
  auto reloaded = job();
  ASSERT_TRUE(reloaded->load());
  EXPECT_TRUE(reloaded->planComplete());
  EXPECT_EQ(reloaded->size(), 60u);
}

TEST_F(BulkTest, AChangedServerFileFailsVerificationAndNeverReplacesTheExistingCopy) {
  series(2);
  ports.books[0].plannedContent = ports.books[0].content;
  ports.books[0].content = "new edition bytes";  // changed after planning: size and hash differ
  const std::string path0 = dest(ports.books[0]);
  testStorage().files[path0] = bytesOf("user's existing copy");
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Conflict) << "an unknown file at the destination is never overwritten";
  EXPECT_EQ(testStorage().files[path0], bytesOf("user's existing copy"));
  EXPECT_EQ(j->state(1), ItemState::Done);
  // Same server change, but nothing at the destination: the temp fails its check and is discarded.
  testStorage().files.erase(path0);
  ASSERT_TRUE(j->retryFailed());
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Failed);
  EXPECT_FALSE(testStorage().files.count(path0));
  EXPECT_FALSE(testStorage().files.count(path0 + ".tmp"));
}

TEST_F(BulkTest, AFileAlreadyOnTheCardWithTheRightHashIsLinkedNotFetched) {
  series(1);
  const std::string path = dest(ports.books[0]);
  testStorage().files[path] = bytesOf(ports.books[0].content);  // index lost, file kept
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_TRUE(ports.downloads.empty());
  EXPECT_EQ(j->state(0), ItemState::AlreadyLocal);
  Entry e;
  ASSERT_TRUE(l->find(ports.books[0].id, e));
  EXPECT_EQ(e.path, path);
}

TEST_F(BulkTest, AnOlderServerVersionOfOurOwnCopyIsReplacedOnlyAfterVerification) {
  series(1);
  auto& b = ports.books[0];
  const std::string path = dest(b);
  auto l = lib();
  Entry old;
  old.bookId = b.id;
  old.fileId = b.fileId;
  old.fileHash = fakeMd5(bytesOf("old edition"));
  old.contentVersion = "v-old";
  old.path = path;
  old.title = b.title;
  testStorage().files[path] = bytesOf("old edition");
  ASSERT_EQ(l->upsert(old), BookOrbitLibrary::Upsert::Ok);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Done);
  EXPECT_EQ(testStorage().files[path], bytesOf(b.content));
  Entry now;
  ASSERT_TRUE(l->find(b.id, now));
  EXPECT_EQ(now.contentVersion, "v-" + std::to_string(b.content.size()));
}

TEST_F(BulkTest, OurOwnCopyChangedOnTheCardOrWithoutHashEvidenceIsLeftAlone) {
  series(2);
  ports.books[1].hash = false;  // a server-built variant: no hash, no size
  ports.books[1].size = false;
  auto l = lib();
  for (int i = 0; i < 2; ++i) {
    auto& b = ports.books[i];
    Entry e;
    e.bookId = b.id;
    e.fileId = b.fileId;
    e.fileHash = i == 0 ? fakeMd5(bytesOf(b.content)) : "";
    e.contentVersion = i == 0 ? "v-" + std::to_string(b.content.size()) : "v-older";
    e.path = dest(b);
    e.title = b.title;
    testStorage().files[e.path] = bytesOf("edited on a computer");
    ASSERT_EQ(l->upsert(e), BookOrbitLibrary::Upsert::Ok);
  }
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Conflict) << "same recorded identity, different bytes";
  EXPECT_EQ(j->state(1), ItemState::Conflict) << "no hash: not enough evidence to overwrite";
  for (int i = 0; i < 2; ++i) EXPECT_EQ(testStorage().files[dest(ports.books[i])], bytesOf("edited on a computer"));
  EXPECT_TRUE(ports.downloads.empty());
}

TEST_F(BulkTest, PermissionDeniedSkipsTheBookButAuthFailureStopsTheRunWithoutLosingIt) {
  series(4);
  ports.books[1].status = 403;
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  ports.authFailOn = 2;  // the third download attempt gets a 401
  EXPECT_EQ(runAll(*j, *l), StepStatus::AuthFailed);
  EXPECT_EQ(j->state(0), ItemState::Done);
  EXPECT_EQ(j->state(1), ItemState::Forbidden);
  EXPECT_EQ(j->state(2), ItemState::Pending) << "an auth failure is not a failed book";
  ports.authFailOn = -1;
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->summary().done, 3u);
  EXPECT_EQ(j->summary().forbidden, 1u);
}

TEST_F(BulkTest, StoragePreflightAndEachBookKeepTheSyncReserveFree) {
  series(3);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  ports.free = SYNC_RESERVE_BYTES + 3;  // room for the reserve, not for a 6-byte book
  const auto p = preflight(*j, *l, ports);
  EXPECT_TRUE(p.freeKnown);
  EXPECT_FALSE(p.spaceOk);
  EXPECT_GT(p.neededBytes, SYNC_RESERVE_BYTES);
  EXPECT_EQ(runAll(*j, *l), StepStatus::NoSpace);
  EXPECT_TRUE(ports.downloads.empty());
  EXPECT_EQ(j->state(0), ItemState::Pending);
  ports.free = 1ull << 30;
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  ports.freeKnown = false;  // unknown free space never blocks; a failed write pauses instead
  EXPECT_TRUE(preflight(*j, *l, ports).spaceOk);
}

TEST_F(BulkTest, AFullLibraryIndexPausesInsteadOfDroppingEntries) {
  series(2);
  auto l = lib();
  ASSERT_EQ(l->upsert([] {
              Entry e;
              e.bookId = "seed";
              e.path = "/BookOrbit/seed.epub";
              return e;
            }()),
            BookOrbitLibrary::Upsert::Ok);
  auto& bytes = testStorage().files[l->indexPath()];
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  for (size_t i = 1; i < BookOrbitLibrary::MAX_ENTRIES; i++) {
    Entry e;
    e.bookId = "x" + std::to_string(i);
    e.path = "/BookOrbit/x.epub";
    ASSERT_TRUE(BookOrbitLibrary::encode(e, rec));
    bytes.insert(bytes.end(), rec, rec + sizeof(rec));
  }
  auto full = lib();
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_FALSE(preflight(*j, *full, ports).indexOk);
  EXPECT_EQ(runAll(*j, *full), StepStatus::IndexFull);
  EXPECT_TRUE(ports.downloads.empty());
}

// Review 4ed173d: a book already on the card with the right hash is linked by an index upsert;
// with the index full that upsert answers Full, which was reported as a file error and resumed
// into the same book again. It is the index-full pause, with the book still pending.
TEST_F(BulkTest, LinkingAKnownFileIntoAFullIndexIsAnIndexFullPauseNotAFileErrorLoop) {
  series(1);
  const std::string path = dest(ports.books[0]);
  testStorage().files[path] = bytesOf(ports.books[0].content);  // the right bytes, not indexed
  auto l = lib();
  ASSERT_EQ(l->upsert([] {
              Entry e;
              e.bookId = "seed";
              e.path = "/BookOrbit/seed.epub";
              return e;
            }()),
            BookOrbitLibrary::Upsert::Ok);
  auto& bytes = testStorage().files[l->indexPath()];
  uint8_t rec[BookOrbitLibrary::RECORD_BYTES];
  for (size_t i = 1; i < BookOrbitLibrary::MAX_ENTRIES; i++) {
    Entry e;
    e.bookId = "x" + std::to_string(i);
    e.path = "/BookOrbit/x.epub";
    ASSERT_TRUE(BookOrbitLibrary::encode(e, rec));
    bytes.insert(bytes.end(), rec, rec + sizeof(rec));
  }
  auto full = lib();
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  Runner runner(*j, *full, ports, owner("alice"), &digest);
  const auto first = runner.step();
  EXPECT_EQ(first.status, StepStatus::IndexFull);
  EXPECT_NE(first.error, Client::FILE_ERROR);
  EXPECT_EQ(j->state(0), ItemState::Pending) << "the book is neither failed nor counted";
  EXPECT_EQ(runner.step().status, StepStatus::IndexFull) << "a resume reports the same pause";
  EXPECT_TRUE(ports.downloads.empty());
}

TEST_F(BulkTest, AnotherAccountNeverSeesOrResumesTheJob) {
  series(3);
  auto alice = job("alice");
  ASSERT_TRUE(alice->create(seriesScope(), 1));
  ASSERT_EQ(plan(*alice, ports).status, PlanStatus::Complete);
  auto bob = job("bob");
  EXPECT_FALSE(bob->exists());
  EXPECT_FALSE(bob->load());
  EXPECT_NE(bob->directory(), alice->directory());
  // Even a job (marker and slots) copied into bob's directory names alice as owner and does not load.
  const std::string from = alice->directory() + "/", to = bob->directory() + "/";
  std::vector<std::pair<std::string, std::vector<uint8_t>>> copies;
  for (const auto& [path, bytes] : testStorage().files) {
    if (path.rfind(from, 0) == 0) copies.emplace_back(to + path.substr(from.size()), bytes);
  }
  ASSERT_FALSE(copies.empty());
  for (auto& [path, bytes] : copies) testStorage().files[path] = bytes;
  EXPECT_FALSE(bob->load());
}

TEST_F(BulkTest, ATornCheckpointIsSkippedAndTheLogRealigned) {
  series(3);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  ASSERT_TRUE(j->setState(0, ItemState::Done, 0));
  testStorage().files[j->logPath()].push_back(0x01);  // power lost mid-append
  auto again = job();
  ASSERT_TRUE(again->load());
  EXPECT_EQ(again->state(0), ItemState::Done);
  EXPECT_EQ(testStorage().files[again->logPath()].size() % 8, 0u);
  ASSERT_TRUE(again->setState(1, ItemState::Done, 0));
  auto third = job();
  ASSERT_TRUE(third->load());
  EXPECT_EQ(third->state(1), ItemState::Done);
}

TEST_F(BulkTest, ASelectionPlansOnlyTheChosenBooksAndNothingIsEverDeleted) {
  series(30);
  for (size_t i = 0; i < ports.books.size(); ++i) testStorage().files["/Books/user-" + std::to_string(i) + ".epub"] = {1};
  const auto before = testStorage().files;
  Scope s;
  s.kind = ScopeKind::Selection;
  s.ids = {"101", "125", "129"};
  EXPECT_EQ(toQuery(s).ids, s.ids);
  auto j = job();
  ASSERT_TRUE(j->create(s, 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(j->size(), 3u);
  auto l = lib();
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  for (const auto& [path, bytes] : before) {
    EXPECT_TRUE(testStorage().files.count(path)) << path;
  }
  Scope empty;
  EXPECT_FALSE(job()->create(empty, 1)) << "an empty selection is not a job";
}

// ---- Review fixes (independent review of 5cca9e2) ------------------------------------------

Entry indexed(const ServerBook& b, const std::string& path, const std::string& bytes, const std::string& version) {
  Entry e;
  e.bookId = b.id;
  e.fileId = b.fileId;
  e.fileHash = fakeMd5(bytesOf(bytes));
  e.contentVersion = version;
  e.path = path;
  e.title = b.title;
  return e;
}

// Finding #1: a checkpoint that cannot be written pauses the run; nothing is fetched twice.
TEST_F(BulkTest, AFailedCheckpointWritePausesInsteadOfRefetchingTheSameBook) {
  series(3);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  testStorage().failWritePaths.insert(j->logPath());
  Runner runner(*j, *l, ports, owner("alice"), &digest);
  const auto r = runner.step();
  EXPECT_EQ(r.status, StepStatus::Paused);
  EXPECT_EQ(r.error, Client::FILE_ERROR);
  EXPECT_EQ(ports.downloads.size(), 1u);
  // Resuming without fixing the card: the verified file is linked by hash, never fetched again.
  const auto again = runner.step();
  EXPECT_EQ(again.status, StepStatus::Paused);
  EXPECT_EQ(ports.downloads.size(), 1u) << "no download loop";
  testStorage().failWritePaths.clear();
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(ports.downloads.size(), 3u);
  EXPECT_EQ(j->summary().done + j->summary().alreadyLocal, 3u);
}

TEST_F(BulkTest, NoFileForbiddenAndUnreadableRecordsNeverSpinWhenTheLogFails) {
  series(2);
  ports.books[0].status = 403;
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  testStorage().failWritePaths.insert(j->logPath());
  Runner runner(*j, *l, ports, owner("alice"), &digest);
  EXPECT_EQ(runner.step().status, StepStatus::Paused);
  EXPECT_EQ(runner.step().status, StepStatus::Paused);
  EXPECT_EQ(ports.downloads.size(), 2u) << "one attempt per step, never a tight loop";
  // A malformed planned record: Failed, checkpointed, and the run moves on.
  testStorage().failWritePaths.clear();
  auto& bytes = testStorage().files[j->jobPath()];
  bytes[128 + 10] ^= 0x55;  // record #0 checksum
  auto reloaded = job();
  ASSERT_TRUE(reloaded->load());
  EXPECT_EQ(reloaded->state(0), ItemState::Failed);
}

// Finding #4: a new batch never destroys an unfinished one by accident.
TEST_F(BulkTest, AFailedCreateKeepsThePreviousJobAndItsCheckpoints) {
  series(5);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  ASSERT_TRUE(j->setState(0, ItemState::Done, 0));
  EXPECT_TRUE(j->resumable());
  const auto before = testStorage().files;
  Scope other;
  other.kind = ScopeKind::Collection;
  other.id = "3";
  const std::string staging = j->slotDirectory(j->activeSlot() == 'a' ? 'b' : 'a');
  testStorage().failWritePaths.insert(staging + "/job.bin");
  EXPECT_FALSE(job()->create(other, 2));
  testStorage().failWritePaths.clear();
  for (const auto& path : {j->jobPath(), j->logPath()}) EXPECT_EQ(testStorage().files[path], before.at(path)) << path;
  auto reloaded = job();
  ASSERT_TRUE(reloaded->load());
  EXPECT_EQ(reloaded->kind(), ScopeKind::Series);
  ASSERT_EQ(reloaded->size(), 5u);
  EXPECT_EQ(reloaded->state(0), ItemState::Done);
  for (const auto& [path, unused] : testStorage().files) {
    (void)unused;
    EXPECT_NE(path.rfind(staging + "/", 0), 0u) << "the abandoned staging slot is cleaned up: " << path;
  }
  ASSERT_TRUE(job()->create(other, 3)) << "an explicit replacement still works";
  auto replaced = job();
  ASSERT_TRUE(replaced->load());
  EXPECT_EQ(replaced->kind(), ScopeKind::Collection);
  EXPECT_EQ(replaced->size(), 0u);
}

// Finding #8: an implicit replacement never touches a book with local reading state.
class ReplaceStateTest : public BulkTest,
                         public ::testing::WithParamInterface<const char*> {};

TEST_P(ReplaceStateTest, AnOlderCopyWithReadingStateIsKeptWithItsStateAndReported) {
  series(1);
  auto& b = ports.books[0];
  const std::string path = dest(b);
  auto l = lib();
  testStorage().files[path] = bytesOf("old edition");
  ASSERT_EQ(l->upsert(indexed(b, path, "old edition", "v-old")), BookOrbitLibrary::Upsert::Ok);
  const std::string statePath = std::string(GetParam()) == "bookmarks"
                                    ? BookmarkUtil::getBookmarkPath(path)
                                    : BookOrbitLocalState::cachePathFor(path) + GetParam();
  testStorage().files[statePath] = bytesOf("state");
  testStorage().files[BookOrbitLocalState::cachePathFor(path) + "/book.bin"] = bytesOf("meta");
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  const auto p = preflight(*j, *l, ports);
  EXPECT_EQ(p.keptForState, 1u);
  EXPECT_EQ(p.replacements, 0u);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::LocalState);
  EXPECT_EQ(j->summary().attention(), 1u);
  EXPECT_TRUE(ports.downloads.empty()) << "decided before any transfer or file move";
  EXPECT_EQ(testStorage().files[path], bytesOf("old edition"));
  EXPECT_EQ(testStorage().files[statePath], bytesOf("state"));
  EXPECT_TRUE(testStorage().files.count(BookOrbitLocalState::cachePathFor(path) + "/book.bin"));
  Entry e;
  ASSERT_TRUE(l->find(b.id, e));
  EXPECT_EQ(e.contentVersion, "v-old") << "the index still describes the kept copy";
}

INSTANTIATE_TEST_SUITE_P(EveryKindOfState, ReplaceStateTest,
                         ::testing::Values("/progress.bin", "/stats.bin", "/sync_position.json", "bookmarks",
                                           "/progress.bin.bak",
                                           "/bosync_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json",
                                           "/bosync_claim.json", "/bosync_claim.json.tmp",
                                           // Reader+sync integration: progress.bin's own atomic sidecar,
                                           // and another account's held reading event (review #5) with
                                           // its sidecars, each as the only state at the path.
                                           "/progress.bin.tmp",
                                           "/bosync_held_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json",
                                           "/bosync_held_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json.tmp",
                                           "/bosync_held_0123456789abcdef0123456789abcdef_fedcba9876543210fedcba9876543210.json.bak"));

TEST_F(BulkTest, AnOlderCopyWithoutReadingStateIsReplacedAndOnlyItsRebuildableCacheCleared) {
  series(1);
  auto& b = ports.books[0];
  const std::string path = dest(b);
  auto l = lib();
  testStorage().files[path] = bytesOf("old edition");
  ASSERT_EQ(l->upsert(indexed(b, path, "old edition", "v-old")), BookOrbitLibrary::Upsert::Ok);
  testStorage().files[BookOrbitLocalState::cachePathFor(path) + "/book.bin"] = bytesOf("old meta");
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(preflight(*j, *l, ports).replacements, 1u);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Done);
  EXPECT_EQ(testStorage().files[path], bytesOf(b.content));
  EXPECT_EQ(ports.clears, std::vector<std::string>{path});
  EXPECT_FALSE(testStorage().files.count(BookOrbitLocalState::cachePathFor(path) + "/book.bin"));
}

TEST_F(BulkTest, StateWhoseFileIsGoneIsInheritedOnlyByProvedIdenticalBytes) {
  series(2);
  auto l = lib();
  // Book 0: our index says the same hash the server now reports; the file was removed by the user.
  const std::string path0 = dest(ports.books[0]);
  ASSERT_EQ(l->upsert(indexed(ports.books[0], path0, ports.books[0].content, "v")), BookOrbitLibrary::Upsert::Ok);
  testStorage().files[BookOrbitLocalState::cachePathFor(path0) + "/progress.bin"] = bytesOf("p0");
  // Book 1: state at the path, but no proof the new bytes are the ones it was made from.
  const std::string path1 = dest(ports.books[1]);
  testStorage().files[BookOrbitLocalState::cachePathFor(path1) + "/bosync_claim.json"] = bytesOf("claim");
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Done);
  EXPECT_EQ(testStorage().files[path0], bytesOf(ports.books[0].content));
  EXPECT_EQ(testStorage().files[BookOrbitLocalState::cachePathFor(path0) + "/progress.bin"], bytesOf("p0"))
      << "same verified bytes: the reading position still applies and is kept";
  EXPECT_TRUE(ports.clears.empty());
  EXPECT_EQ(j->state(1), ItemState::LocalState);
  EXPECT_FALSE(testStorage().files.count(path1));
  EXPECT_EQ(testStorage().files[BookOrbitLocalState::cachePathFor(path1) + "/bosync_claim.json"], bytesOf("claim"));
}

TEST_F(BulkTest, OneServerErrorDoesNotStopTheRunAndTheBookIsRetriedAfterTheOthers) {
  series(3);
  ports.books[0].status = 500;
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(ports.downloads, (std::vector<std::string>{"9000", "9001", "9002", "9000", "9000"}))
      << "the failing book goes behind the others, then gives up after MAX_ATTEMPTS";
  EXPECT_EQ(j->state(0), ItemState::Failed);
  EXPECT_EQ(j->summary().done, 2u);
}

TEST_F(BulkTest, AVariantWithoutHashIsAlreadyLocalWhenOurCopyOfThatFileIsThere) {
  series(1);
  auto& b = ports.books[0];
  b.hash = false;
  b.size = false;
  const std::string path = dest(b);
  auto l = lib();
  Entry e = indexed(b, path, b.content, "");  // a single download recorded no version
  e.fileHash.clear();
  testStorage().files[path] = bytesOf(b.content);
  ASSERT_EQ(l->upsert(e), BookOrbitLibrary::Upsert::Ok);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(preflight(*j, *l, ports).localMatches, 1u);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::AlreadyLocal);
  EXPECT_TRUE(ports.downloads.empty());
}

// Finding #7: free space is read once while the margin is comfortable, never once per book.
TEST_F(BulkTest, FreeSpaceIsQueriedOnceWhileTheMarginLasts) {
  series(40);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  ports.freeCalls = 0;
  Runner runner(*j, *l, ports, owner("alice"), &digest);
  while (runner.step().status == StepStatus::Downloaded) {}
  EXPECT_EQ(j->summary().done, 40u);
  EXPECT_EQ(ports.freeCalls, 1);
  EXPECT_EQ(runner.freeQueries(), 1u);
}

TEST_F(BulkTest, TheReserveStillHoldsWhenTheMarginIsTight) {
  series(3);
  ports.books[0].content = std::string(300, 'a');
  ports.books[1].content = std::string(300, 'b');
  ports.books[2].content = std::string(300, 'c');
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  auto l = lib();
  ports.free = SYNC_RESERVE_BYTES + 700;  // room for two 300-byte books, not three
  EXPECT_EQ(runAll(*j, *l), StepStatus::NoSpace) << "the card's count is cached; this run's writes are subtracted";
  EXPECT_EQ(j->summary().done, 2u);
}

TEST_F(BulkTest, APlannerFacingAServerThatNeverEndsStops) {
  series(5);
  ports.repeatCursor = true;
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  const auto r = plan(*j, ports);
  EXPECT_EQ(r.status, PlanStatus::Error);
  EXPECT_EQ(r.error, Client::SERVER_ERROR);
  EXPECT_LE(ports.cursors.size(), 3u) << "a repeated cursor ends planning at once";
  EXPECT_LE(MAX_PLAN_PAGES, 200u);
}

TEST_F(BulkTest, PlanningReleasesItsSeenSetAndAReplannedJobRebuildsIt) {
  series(25);
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(j->size(), 25u);
  ASSERT_TRUE(j->restartPlan());  // e.g. the server asked for a restart after planning
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(j->size(), 25u) << "books planned before are not added twice";
  j->releaseMemory();
  EXPECT_EQ(j->size(), 0u);
  ASSERT_TRUE(j->load());
  EXPECT_EQ(j->size(), 25u);
}
// ---- Job switch: recoverable across failures and power loss (follow-up to aa0d06e) ----------

// An unfinished Series job (5 books, book 0 Done) for alice, plus files the switch must never touch.
class JobSwitchTest : public BulkTest {
 protected:
  void SetUp() override {
    BulkTest::SetUp();
    series(5);
    auto j = job();
    ASSERT_TRUE(j->create(seriesScope(), 1));
    ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
    ASSERT_TRUE(j->setState(0, ItemState::Done, 0));
    other.kind = ScopeKind::Collection;
    other.id = "3";
    other.label = "Collection 3";
    testStorage().files["/BookOrbit/unrelated.epub"] = bytesOf("user book");
    testStorage().files[BookOrbitLocalState::cachePathFor("/BookOrbit/unrelated.epub") + "/progress.bin"] = bytesOf("p");
    auto l = lib();
    Entry e;
    e.bookId = "777";
    e.path = "/BookOrbit/unrelated.epub";
    ASSERT_EQ(l->upsert(e), BookOrbitLibrary::Upsert::Ok);
    unrelated = snapshotOutside(job()->directory());
  }
  // Every file outside `dir`: the library index, sidecars, EPUBs, reader caches, other accounts.
  static std::map<std::string, std::vector<uint8_t>> snapshotOutside(const std::string& dir) {
    std::map<std::string, std::vector<uint8_t>> out;
    for (const auto& [path, bytes] : testStorage().files) {
      if (path.rfind(dir + "/", 0) != 0) out[path] = bytes;
    }
    return out;
  }
  enum class Seen { Old, New, Missing, Mixed };
  // A fresh boot: what does the card hold?
  Seen reboot() {
    auto j = job();
    if (!j->exists() || !j->load()) return Seen::Missing;
    if (j->kind() == ScopeKind::Series && j->size() == 5 && j->state(0) == ItemState::Done && j->planComplete())
      return Seen::Old;
    if (j->kind() == ScopeKind::Collection && j->size() == 0 && !j->planComplete() && j->label() == "Collection 3")
      return Seen::New;
    return Seen::Mixed;
  }
  void expectUnrelatedUntouched() {
    EXPECT_EQ(snapshotOutside(job()->directory()), unrelated) << "the switch touched files outside the job";
  }
  size_t filesUnder(const std::string& dir) {
    size_t n = 0;
    for (const auto& [path, unused] : testStorage().files) n += path.rfind(dir + "/", 0) == 0 ? 1 : 0;
    return n;
  }
  Scope other;
  std::map<std::string, std::vector<uint8_t>> unrelated;
};

// Power loss before every single mutating operation of create(): every reboot finds a complete
// job, the old one until the commit and the new one after it. Never missing, never mixed.
TEST_F(JobSwitchTest, PowerLossAtEveryStepOfTheSwitchLeavesTheOldOrTheNewJob) {
  const auto baseline = testStorage().files;
  bool sawNew = false;
  long step = 0;
  for (;; ++step) {
    testStorage().files = baseline;
    testStorage().mutationsBeforePowerLoss = step;
    bool finished = false;
    try {
      auto j = job();
      finished = j->create(other, 2);
    } catch (const SimulatedPowerLoss&) {
    }
    testStorage().mutationsBeforePowerLoss = -1;
    const Seen seen = reboot();
    ASSERT_NE(seen, Seen::Missing) << "power loss before mutation " << step;
    ASSERT_NE(seen, Seen::Mixed) << "power loss before mutation " << step;
    if (seen == Seen::New) sawNew = true;
    if (sawNew) EXPECT_EQ(seen, Seen::New) << "once committed, never back to the old job (step " << step << ")";
    expectUnrelatedUntouched();
    // Restart and retry: a second create always completes and is the new job.
    auto retry = job();
    ASSERT_TRUE(retry->create(other, 3)) << step;
    EXPECT_EQ(reboot(), Seen::New) << step;
    if (finished) break;
    ASSERT_LT(step, 400) << "create() never completed";
  }
  EXPECT_TRUE(sawNew);
  EXPECT_GT(step, 10) << "the switch has many steps; each one was interrupted once";
}

// A failed rename at each point of the switch: create() reports failure and the old job is still
// complete, or it reports success and the new job is. A retry without the fault then succeeds.
TEST_F(JobSwitchTest, ARenameFailureAtEachPromotionBoundaryKeepsAWholeJobAndRetries) {
  const auto baseline = testStorage().files;
  int created = 0;
  for (int at = 1; at <= 24; ++at) {
    testStorage().files = baseline;
    testStorage().renameCount = 0;
    testStorage().failRenameAt = at;
    const bool ok = job()->create(other, 2);
    testStorage().failRenameAt = 0;
    const Seen seen = reboot();
    EXPECT_EQ(seen, ok ? Seen::New : Seen::Old) << "rename #" << at;
    if (ok) created++;
    ASSERT_TRUE(job()->create(other, 3)) << "retry after rename #" << at;
    EXPECT_EQ(reboot(), Seen::New);
    expectUnrelatedUntouched();
  }
  EXPECT_LT(created, 24) << "some rename failures must have been inside the switch";
}

TEST_F(JobSwitchTest, AMissingCursorInTheLiveSlotIsNeverReplacedByAGuess) {
  auto j = job();
  ASSERT_TRUE(j->load());
  const std::string liveCursor = j->slotDirectory(j->activeSlot()) + "/plan.cursor";
  testStorage().files.erase(liveCursor);
  EXPECT_EQ(reboot(), Seen::Missing) << "a live slot without its cursor does not load";
  // The marker still names that slot, so a new batch goes into the other one and commits.
  ASSERT_TRUE(job()->create(other, 2));
  EXPECT_EQ(reboot(), Seen::New);
}

TEST_F(JobSwitchTest, AnUnreadableMarkerBlocksReplacementUntilDiscard) {
  auto j = job();
  ASSERT_TRUE(j->load());
  testStorage().files[j->markerPath()][10] ^= 0x5A;  // owner bytes no longer match / checksum fails
  auto again = job();
  EXPECT_TRUE(again->exists()) << "something is there: the UI asks before replacing";
  EXPECT_FALSE(again->load());
  EXPECT_FALSE(again->create(other, 2)) << "never replaced by guessing which slot is live";
  EXPECT_EQ(filesUnder(again->slotDirectory('a')) + filesUnder(again->slotDirectory('b')), 4u)
      << "the unreadable job's files are kept";
  again->discard();  // explicit: the user chose to drop the batch
  EXPECT_FALSE(job()->exists());
  ASSERT_TRUE(job()->create(other, 3));
  EXPECT_EQ(reboot(), Seen::New);
  expectUnrelatedUntouched();
}

TEST_F(JobSwitchTest, AnInterruptedMarkerReplacementIsRecoveredOnBoot) {
  auto k = job();
  ASSERT_TRUE(k->load());
  const std::string marker = k->markerPath();
  const std::string oldSlot = k->slotDirectory(k->activeSlot());
  const auto keep = testStorage().files;
  ASSERT_TRUE(job()->create(other, 2));
  const auto committed = testStorage().files[marker];
  // Model power loss inside the marker's own replacement (live -> .bak done, tmp -> live not yet),
  // before the old slot was cleaned: the old slot's files and the old marker as .bak are back.
  for (const auto& [path, bytes] : keep) {
    if (path.rfind(oldSlot + "/", 0) == 0) testStorage().files[path] = bytes;
  }
  testStorage().files.erase(marker);
  testStorage().files[marker + ".bak"] = keep.at(marker);
  testStorage().files[marker + ".tmp"] = committed;
  EXPECT_EQ(reboot(), Seen::Old) << "a .bak with no live marker is the last committed one";
  EXPECT_FALSE(testStorage().files.count(marker + ".tmp")) << "an unverified temp is never promoted";
  ASSERT_TRUE(job()->create(other, 3)) << "and the switch can simply be retried";
  EXPECT_EQ(reboot(), Seen::New);
  expectUnrelatedUntouched();
}

// The flat layout of earlier builds (files directly in bulk/, no marker), made from the current job.
void toFlatLayout(Job& probe) {
  ASSERT_TRUE(probe.load());
  const std::string slot = probe.slotDirectory(probe.activeSlot()) + "/";
  const std::string flat = probe.directory() + "/";
  std::vector<std::pair<std::string, std::vector<uint8_t>>> moved;
  for (auto it = testStorage().files.begin(); it != testStorage().files.end();) {
    if (it->first.rfind(slot, 0) == 0) {
      moved.emplace_back(flat + it->first.substr(slot.size()), it->second);
      it = testStorage().files.erase(it);
    } else {
      ++it;
    }
  }
  testStorage().files.erase(probe.markerPath());
  for (auto& [path, bytes] : moved) testStorage().files[path] = bytes;
}

TEST_F(JobSwitchTest, TheFlatLayoutOfEarlierBuildsStillLoadsAndMigratesSafely) {
  {
    auto probe = job();
    toFlatLayout(*probe);
  }
  EXPECT_EQ(reboot(), Seen::Old) << "old format loadable";
  auto loaded = job();
  ASSERT_TRUE(loaded->load());
  EXPECT_EQ(loaded->activeSlot(), 0);
  ASSERT_TRUE(loaded->setState(1, ItemState::Done, 0)) << "and resumable in place";
  ASSERT_TRUE(job()->load());
  // Power loss at every step of the first switch away from the flat layout.
  const auto baseline = testStorage().files;
  bool done = false;
  for (long step = 0; !done; ++step) {
    testStorage().files = baseline;
    testStorage().mutationsBeforePowerLoss = step;
    try {
      done = job()->create(other, 2);
    } catch (const SimulatedPowerLoss&) {
    }
    testStorage().mutationsBeforePowerLoss = -1;
    auto j = job();
    ASSERT_TRUE(j->exists() && j->load()) << "step " << step;
    const bool old = j->kind() == ScopeKind::Series && j->size() == 5 && j->state(1) == ItemState::Done;
    const bool fresh = j->kind() == ScopeKind::Collection && j->size() == 0;
    ASSERT_TRUE(old || fresh) << "step " << step;
    if (done) EXPECT_TRUE(fresh);
    ASSERT_LT(step, 400);
  }
  auto j = job();
  ASSERT_TRUE(j->load());
  EXPECT_NE(j->activeSlot(), 0) << "migrated to a slot";
  EXPECT_FALSE(testStorage().files.count(j->directory() + "/job.bin")) << "the flat copy is cleaned";
  expectUnrelatedUntouched();
}

// aa0d06e switched in place: old cursor removed, then each <name>.new renamed over its live file,
// cursor last. Power lost in the middle left neither cursor; the staged job is the complete one.
TEST_F(JobSwitchTest, ASwitchInterruptedByTheEarlierInPlaceSchemeIsFinishedOnBoot) {
  // The new job, staged as aa0d06e did: <flat>/<name>.new.
  ASSERT_TRUE(job()->create(other, 2));
  std::map<std::string, std::vector<uint8_t>> staged;
  {
    auto j = job();
    ASSERT_TRUE(j->load());
    const std::string slot = j->slotDirectory(j->activeSlot()) + "/";
    for (const auto& [path, bytes] : testStorage().files) {
      if (path.rfind(slot, 0) == 0) staged[path.substr(slot.size())] = bytes;
    }
  }
  SetUp();  // back to the old Series job
  auto probe = job();
  toFlatLayout(*probe);
  const std::string flat = probe->directory() + "/";
  // Interrupted after: cursor removed, job.bin renamed, progress.log removed (not yet renamed).
  testStorage().files.erase(flat + "plan.cursor");
  testStorage().files[flat + "job.bin"] = staged.at("job.bin");
  testStorage().files.erase(flat + "progress.log");
  testStorage().files[flat + "progress.log.new"] = staged.at("progress.log");
  testStorage().files[flat + "scope.bin.new"] = staged.at("scope.bin");
  testStorage().files[flat + "plan.cursor.new"] = staged.at("plan.cursor");
  EXPECT_EQ(reboot(), Seen::New) << "the only complete job is the staged one: finished, not lost";
  for (const char* name : {"job.bin.new", "progress.log.new", "scope.bin.new", "plan.cursor.new"}) {
    EXPECT_FALSE(testStorage().files.count(flat + name)) << name;
  }
}

TEST_F(JobSwitchTest, StagedFilesBesideALiveFlatCursorAreAnInterruptedStagingAndAreDropped) {
  auto probe = job();
  toFlatLayout(*probe);
  const std::string flat = probe->directory() + "/";
  testStorage().files[flat + "job.bin.new"] = bytesOf("partial");
  testStorage().files[flat + "plan.cursor.new"] = bytesOf("partial");
  EXPECT_EQ(reboot(), Seen::Old);
  EXPECT_FALSE(testStorage().files.count(flat + "job.bin.new"));
}

TEST_F(JobSwitchTest, AnotherAccountsJobIsUntouchedByThisAccountsInterruptedSwitch) {
  auto bob = job("bob");
  Scope bobScope = seriesScope();
  bobScope.label = "bob";
  ASSERT_TRUE(bob->create(bobScope, 1));
  const std::string bobDir = bob->directory() + "/";
  std::map<std::string, std::vector<uint8_t>> bobFiles;
  for (const auto& [path, bytes] : testStorage().files) {
    if (path.rfind(bobDir, 0) == 0) bobFiles[path] = bytes;
  }
  const auto baseline = testStorage().files;
  for (long step = 0; step < 40; ++step) {
    testStorage().files = baseline;
    testStorage().mutationsBeforePowerLoss = step;
    try {
      job()->create(other, 2);
    } catch (const SimulatedPowerLoss&) {
    }
    testStorage().mutationsBeforePowerLoss = -1;
    for (const auto& [path, bytes] : bobFiles) ASSERT_EQ(testStorage().files[path], bytes) << step << " " << path;
  }
  auto reloaded = job("bob");
  ASSERT_TRUE(reloaded->load());
  EXPECT_EQ(reloaded->label(), "bob");
}

TEST_F(JobSwitchTest, RepeatedFailedAndSuccessfulSwitchesStayWithinTwoGenerations) {
  const std::string dir = job()->directory();
  for (int round = 0; round < 12; ++round) {
    testStorage().renameCount = 0;
    testStorage().failRenameAt = round % 3 == 0 ? 2 : 0;  // every third switch fails mid-commit
    Scope s = other;
    s.label = "round " + std::to_string(round);
    job()->create(s, static_cast<uint32_t>(round));
    testStorage().failRenameAt = 0;
    auto j = job();
    ASSERT_TRUE(j->exists() && j->load()) << round;
  }
  // At most two slots of four files, the marker, and no staging or flat leftovers.
  EXPECT_LE(filesUnder(dir), 9u);
  for (const auto& [path, unused] : testStorage().files) {
    if (path.rfind(dir + "/", 0) != 0) continue;
    EXPECT_EQ(path.find(".new"), std::string::npos) << path;
    EXPECT_EQ(path.find(".tmp"), std::string::npos) << path;
  }
  expectUnrelatedUntouched();
}
}  // namespace

// Reader+sync integration: when proved-identical bytes inherit the state, every sync-lane recovery
// file survives byte for byte -- the owner-tagged progress record, the per-account sync record
// (with its remembered equivalent remote), another account's held event and the claim.
TEST_F(BulkTest, ProvedIdenticalBytesKeepOwnerTaggedProgressAndEveryHeldRecoveryFile) {
  series(1);
  auto l = lib();
  const std::string path = dest(ports.books[0]);
  ASSERT_EQ(l->upsert(indexed(ports.books[0], path, ports.books[0].content, "v")), BookOrbitLibrary::Upsert::Ok);
  const std::string cache = BookOrbitLocalState::cachePathFor(path);
  std::vector<uint8_t> owned(31, 0x5a);  // ProgressRecord::OWNED_SIZE: position, time, tag, owner
  const std::vector<std::pair<std::string, std::vector<uint8_t>>> state = {
      {cache + "/progress.bin", owned},
      {cache + "/bosync_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa_dddddddddddddddddddddddddddddddd.json", bytesOf("{equiv}")},
      {cache + "/bosync_held_bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb_dddddddddddddddddddddddddddddddd.json", bytesOf("{held}")},
      {cache + "/bosync_claim.json", bytesOf("{claim}")},
  };
  for (const auto& [name, bytes] : state) testStorage().files[name] = bytes;
  auto j = job();
  ASSERT_TRUE(j->create(seriesScope(), 1));
  ASSERT_EQ(plan(*j, ports).status, PlanStatus::Complete);
  EXPECT_EQ(runAll(*j, *l), StepStatus::Finished);
  EXPECT_EQ(j->state(0), ItemState::Done);
  EXPECT_TRUE(ports.clears.empty());
  for (const auto& [name, bytes] : state) EXPECT_EQ(testStorage().files[name], bytes) << name;
}
