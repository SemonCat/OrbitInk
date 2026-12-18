// Offline catalog snapshot (src/util/BookOrbitCatalogSnapshot) over the in-memory HalStorage stub:
// cursor-paged refresh, resume after interruption, restart on a changed cursor contract, account
// isolation, and the rule that a partial enumeration is never reported complete.
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "BookOrbitCatalogSnapshot.h"
#include "HalStorage.h"

namespace {

using Client = BookOrbitCatalogClient;
using BookOrbitCatalogSnapshot::Store;

void digest(const uint8_t* data, const size_t len, uint8_t out[32]) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; i++) h = (h ^ data[i]) * 16777619u;
  for (int i = 0; i < 32; i++) {
    h = (h ^ static_cast<uint32_t>(i + 1) * 2654435761u) * 16777619u;
    out[i] = static_cast<uint8_t>(h >> 13);
  }
}
BookOrbitOwnerId owner(const char* user) { return BookOrbitOwnerId::derive("https://bo.example", user, &digest); }

Client::ManifestBook book(int id, const std::string& title) {
  Client::ManifestBook b;
  b.id = std::to_string(id);
  b.title = title;
  b.authors = "Author " + std::to_string(id % 7);
  Client::ManifestFile f;
  f.id = std::to_string(id * 10);
  f.sizeBytes = 1000u + id;
  f.sizeKnown = true;
  f.contentVersion = "v1";
  b.files.push_back(f);
  return b;
}

// Serves `total` books in pages of `pageSize`, keyed by an opaque cursor "c<n>".
class FakeSource : public BookOrbitCatalogSnapshot::ManifestSource {
 public:
  explicit FakeSource(int total, int pageSize = 20) : total_(total), pageSize_(pageSize) {}
  Client::Error fetch(const Client::ManifestQuery& query, Client::ManifestPage& page) override {
    queries.push_back(query.cursor);
    if (failAt >= 0 && static_cast<int>(queries.size()) == failAt + 1) return failWith;
    if (!query.cursor.empty() && rejectCursors) return Client::BAD_REQUEST;
    if (restartOnce && !query.cursor.empty()) {
      restartOnce = false;
      page.restartRequired = true;
      return Client::OK;
    }
    const int start = query.cursor.empty() ? 0 : std::stoi(query.cursor.substr(1));
    for (int i = start; i < std::min(total_, start + pageSize_); ++i) page.items.push_back(book(i + 1, title(i)));
    page.hasNext = start + pageSize_ < total_;
    if (page.hasNext) page.nextCursor = "c" + std::to_string(start + pageSize_);
    page.manifestVersion = "m";
    return Client::OK;
  }
  bool shouldStop() override { return stopAfter >= 0 && static_cast<int>(queries.size()) >= stopAfter; }
  static std::string title(int i) { return "Title " + std::to_string(10000 + (i * 7919) % 10000); }

  std::vector<std::string> queries;
  int failAt = -1;
  Client::Error failWith = Client::NETWORK_ERROR;
  int stopAfter = -1;
  bool rejectCursors = false;
  bool restartOnce = false;

 private:
  int total_;
  int pageSize_;
};

class SnapshotTest : public ::testing::Test {
 protected:
  void SetUp() override { testStorage().reset(); }
  std::unique_ptr<Store> store(const char* user = "alice") { return std::make_unique<Store>(owner(user), &digest); }
};

TEST_F(SnapshotTest, AFullRefreshOf513PlusBooksIsCompleteSortedAndSearchable) {
  auto s = store();
  FakeSource source(530);
  const auto r = BookOrbitCatalogSnapshot::refresh(*s, source, "dev", 1765800000u);
  ASSERT_EQ(r.error, Client::OK);
  EXPECT_TRUE(r.complete);
  EXPECT_EQ(r.pages, 27u);
  const auto st = s->status();
  EXPECT_TRUE(st.available);
  EXPECT_TRUE(st.complete);
  EXPECT_FALSE(st.partial);
  EXPECT_EQ(st.count, 530u);
  EXPECT_EQ(st.savedAt, 1765800000u);
  BookOrbitBounded::OrdinalList order;
  ASSERT_TRUE(s->ordered("", order));
  ASSERT_EQ(order.size(), 530u);
  BookOrbitCatalogSnapshot::Item a, b;
  for (size_t i = 1; i < order.size(); ++i) {
    ASSERT_TRUE(s->readAt(order[i - 1], a));
    ASSERT_TRUE(s->readAt(order[i], b));
    EXPECT_LE(a.title, b.title);
  }
  ASSERT_TRUE(s->ordered("author 3", order));
  EXPECT_EQ(order.size(), 76u) << "search spans every page of the snapshot";
  ASSERT_TRUE(s->readAt(order[0], a));
  EXPECT_EQ(a.sizeBytes, 1000u + std::stoul(a.bookId));
  EXPECT_TRUE(a.sizeKnown);
}

TEST_F(SnapshotTest, AnInterruptedRefreshIsNeverCompleteKeepsTheOldSnapshotAndResumesAtItsCursor) {
  auto s = store();
  FakeSource first(30);
  ASSERT_TRUE(BookOrbitCatalogSnapshot::refresh(*s, first, "dev", 100).complete);
  FakeSource second(100);
  second.failAt = 2;  // third page: the link drops
  const auto cut = BookOrbitCatalogSnapshot::refresh(*s, second, "dev", 200);
  EXPECT_EQ(cut.error, Client::NETWORK_ERROR);
  EXPECT_FALSE(cut.complete);
  auto st = s->status();
  EXPECT_TRUE(st.complete) << "the previous snapshot stays live and labeled as it was";
  EXPECT_EQ(st.count, 30u);
  EXPECT_EQ(st.savedAt, 100u);
  EXPECT_TRUE(st.partial);
  EXPECT_EQ(st.partialCount, 40u);
  FakeSource third(100);
  const auto done = BookOrbitCatalogSnapshot::refresh(*s, third, "dev", 300);
  ASSERT_TRUE(done.complete);
  EXPECT_EQ(third.queries.front(), "c40") << "resumed, not restarted";
  st = s->status();
  EXPECT_EQ(st.count, 100u);
  EXPECT_FALSE(st.partial);
}

TEST_F(SnapshotTest, AStoppedRefreshWithNoPriorSnapshotHasNothingCompleteToShow) {
  auto s = store();
  FakeSource source(100);
  source.stopAfter = 2;
  const auto r = BookOrbitCatalogSnapshot::refresh(*s, source, "dev", 100);
  EXPECT_TRUE(r.stopped);
  const auto st = s->status();
  EXPECT_FALSE(st.available);
  EXPECT_FALSE(st.complete);
  EXPECT_TRUE(st.partial);
  BookOrbitBounded::OrdinalList order;
  EXPECT_FALSE(s->ordered("", order)) << "a part is never browsed as a snapshot";
}

TEST_F(SnapshotTest, ARejectedCursorOrAChangedCursorContractRestartsOnce) {
  auto s = store();
  FakeSource cut(60);
  cut.failAt = 1;
  BookOrbitCatalogSnapshot::refresh(*s, cut, "dev", 100);
  FakeSource rejecting(60);
  rejecting.rejectCursors = true;  // e.g. the account behind the cursor changed
  auto r = BookOrbitCatalogSnapshot::refresh(*s, rejecting, "dev", 200);
  EXPECT_TRUE(r.restarted);
  EXPECT_EQ(r.error, Client::BAD_REQUEST) << "a second rejection is reported, not looped";
  EXPECT_FALSE(s->status().available);
  FakeSource contract(60);
  contract.restartOnce = true;
  BookOrbitCatalogSnapshot::refresh(*s, cut, "dev", 300);  // leaves a part at c20
  r = BookOrbitCatalogSnapshot::refresh(*s, contract, "dev", 400);
  EXPECT_TRUE(r.restarted);
  ASSERT_TRUE(r.complete);
  EXPECT_EQ(s->status().count, 60u) << "restarted from the first page, no duplicates";
}

TEST_F(SnapshotTest, AuthAndPermissionFailuresAreReportedNotTreatedAsOffline) {
  auto s = store();
  FakeSource ok(20);
  ASSERT_TRUE(BookOrbitCatalogSnapshot::refresh(*s, ok, "dev", 100).complete);
  for (const auto e : {Client::AUTH_FAILED, Client::FORBIDDEN}) {
    FakeSource denied(20);
    denied.failAt = 0;
    denied.failWith = e;
    const auto r = BookOrbitCatalogSnapshot::refresh(*s, denied, "dev", 200);
    EXPECT_EQ(r.error, e);
    EXPECT_FALSE(r.complete);
    EXPECT_EQ(s->status().savedAt, 100u) << "no refresh is claimed";
  }
}

TEST_F(SnapshotTest, APageFetchedTwiceAcrossACrashIsKeptOnce) {
  auto s = store();
  ASSERT_TRUE(s->begin(100));
  FakeSource source(40);
  Client::ManifestQuery q;
  Client::ManifestPage page;
  ASSERT_EQ(source.fetch(q, page), Client::OK);
  ASSERT_TRUE(s->appendPage(page));
  // Crash after the next page's records but before its cursor: model by appending it twice.
  q.cursor = "c20";
  Client::ManifestPage second;
  ASSERT_EQ(source.fetch(q, second), Client::OK);
  ASSERT_TRUE(s->appendPage(second));
  ASSERT_TRUE(s->appendPage(second));
  ASSERT_TRUE(s->finish(200, true));
  EXPECT_EQ(s->status().count, 40u);
  EXPECT_TRUE(s->status().complete);
}

TEST_F(SnapshotTest, AnotherAccountNeverSeesOrResumesTheSnapshot) {
  FakeSource source(20);
  ASSERT_TRUE(BookOrbitCatalogSnapshot::refresh(*store("alice"), source, "dev", 100).complete);
  auto bob = store("bob");
  EXPECT_FALSE(bob->status().available);
  EXPECT_NE(bob->livePath(), store("alice")->livePath());
  auto& files = testStorage().files;
  files[bob->livePath()] = files[store("alice")->livePath()];  // copied across accounts
  EXPECT_FALSE(bob->status().available) << "the header names the owner";
}

// ---- Review fixes (independent review of 5cca9e2) ------------------------------------------

class EndlessSource : public BookOrbitCatalogSnapshot::ManifestSource {
 public:
  bool sameCursor = false;
  int calls = 0;
  Client::Error fetch(const Client::ManifestQuery& q, Client::ManifestPage& page) override {
    calls++;
    page.items.push_back(book(calls, "Endless " + std::to_string(calls)));
    page.hasNext = true;
    page.nextCursor = sameCursor ? (q.cursor.empty() ? "c" : q.cursor) : "c" + std::to_string(calls);
    return Client::OK;
  }
};

TEST_F(SnapshotTest, AServerThatNeverEndsTheEnumerationIsCapped) {
  auto s = store();
  EndlessSource endless;
  auto r = BookOrbitCatalogSnapshot::refresh(*s, endless, "dev", 100);
  EXPECT_EQ(r.error, Client::SERVER_ERROR);
  EXPECT_FALSE(r.complete);
  EXPECT_LE(static_cast<uint32_t>(endless.calls), BookOrbitCatalogSnapshot::MAX_REFRESH_PAGES + 1);
  EXPECT_FALSE(s->status().complete) << "a capped enumeration is never complete";
  EndlessSource stuck;
  stuck.sameCursor = true;
  auto fresh = store("bob");
  r = BookOrbitCatalogSnapshot::refresh(*fresh, stuck, "dev", 100);
  EXPECT_EQ(r.error, Client::SERVER_ERROR);
  EXPECT_LE(stuck.calls, 2) << "the same cursor twice ends it at once";
}

// Finding #2: duplicates are dropped with a bounded window, and every distinct book is kept even
// when the catalog is much larger than the window.
TEST_F(SnapshotTest, ARepeatedPageIsDroppedWithABoundedWindowOverALargeCatalog) {
  auto s = store();
  ASSERT_TRUE(s->begin(100));
  FakeSource source(1200, 20);
  std::string cursor;
  for (int page = 0; page < 60; ++page) {
    Client::ManifestQuery q;
    q.cursor = cursor;
    Client::ManifestPage p;
    ASSERT_EQ(source.fetch(q, p), Client::OK);
    ASSERT_TRUE(s->appendPage(p));
    if (page % 7 == 3) ASSERT_TRUE(s->appendPage(p));  // checkpoint lost: the same page again
    cursor = p.nextCursor;
  }
  ASSERT_TRUE(s->finish(200, true));
  EXPECT_EQ(s->status().count, 1200u);
  EXPECT_TRUE(s->status().complete);
  BookOrbitBounded::OrdinalList order;
  ASSERT_TRUE(s->ordered("", order));
  EXPECT_EQ(order.size(), 1200u);
}

}  // namespace
