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
    page.hasNext = start + pageSize < books.size();
    if (page.hasNext) page.nextCursor = "c" + std::to_string(start + pageSize);
    return Client::OK;
  }
  Client::Error download(const std::string& fileId, const std::string& dest, Client::TempVerifier verify,
                         void* ctx) override {
    downloads.push_back(fileId);
    if (authFailOn >= 0 && static_cast<int>(downloads.size()) - 1 == authFailOn) return Client::AUTH_FAILED;
    const ServerBook* b = nullptr;
    for (const auto& c : books) if (c.fileId == fileId) b = &c;
    if (!b) return Client::UNSUPPORTED;
    if (b->status == 403) return Client::FORBIDDEN;
    const std::string tmp = dest + ".tmp";
    testStorage().files[tmp] = bytesOf(b->content);
    if (verify && !verify(ctx, tmp)) {
      testStorage().files.erase(tmp);
      return Client::VERIFY_FAILED;
    }
    testStorage().files[dest] = testStorage().files[tmp];
    testStorage().files.erase(tmp);
    return Client::OK;
  }
  bool freeBytes(uint64_t& out) override {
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

TEST_F(BulkTest, AnotherAccountNeverSeesOrResumesTheJob) {
  series(3);
  auto alice = job("alice");
  ASSERT_TRUE(alice->create(seriesScope(), 1));
  ASSERT_EQ(plan(*alice, ports).status, PlanStatus::Complete);
  auto bob = job("bob");
  EXPECT_FALSE(bob->exists());
  EXPECT_FALSE(bob->load());
  EXPECT_NE(bob->directory(), alice->directory());
  // Even a job copied into bob's directory names alice as owner and does not load.
  for (const auto& name : {"/job.bin", "/scope.bin", "/plan.cursor", "/progress.log"}) {
    testStorage().files[bob->directory() + name] = testStorage().files[alice->directory() + name];
  }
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

}  // namespace
