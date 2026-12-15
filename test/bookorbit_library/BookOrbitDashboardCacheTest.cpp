// Journal Home dashboard cache (src/util/BookOrbitDashboardCache) and the local-first shelf
// selection (src/activities/home/BookOrbitHomeShelf.h).
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "activities/home/BookOrbitHomeShelf.h"
#include "util/BookOrbitDashboardCache.h"

namespace {

using namespace BookOrbitDashboard;

void digest(const uint8_t* data, const size_t len, uint8_t out[32]) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; i++) h = (h ^ data[i]) * 16777619u;
  for (int i = 0; i < 32; i++) {
    h = (h ^ static_cast<uint32_t>(i + 1) * 2654435761u) * 16777619u;
    out[i] = static_cast<uint8_t>(h >> 13);
  }
}
BookOrbitOwnerId owner(const char* user) { return BookOrbitOwnerId::derive("https://bo.example", user, &digest); }

Client::DashboardBook book(const std::string& id, const std::string& title) {
  Client::DashboardBook b;
  b.id = id;
  b.title = title;
  b.authors = "作者";
  b.progressPercent = 12.5f;
  return b;
}

class FakeSource : public Source {
 public:
  Client::Error widgetsError = Client::OK;
  std::map<std::string, Client::Error> sectionErrors;
  std::vector<std::string> calls;
  int stopAfter = -1;
  Client::Error widgets(Client::DashboardWidgets& out) override {
    calls.push_back("widgets");
    if (widgetsError != Client::OK) return widgetsError;
    out.hasGoal = true;
    out.goalBooks = 12;
    out.completedBooks = 4;
    out.hasStreak = true;
    out.currentStreak = 6;
    out.totalBooks = 900;
    out.continueReading = {book("1", "Elsewhere")};
    return Client::OK;
  }
  Client::Error section(const char* type, std::vector<Client::DashboardBook>& out) override {
    calls.push_back(type);
    const auto it = sectionErrors.find(type);
    if (it != sectionErrors.end()) return it->second;
    out = {book(std::string(type).substr(0, 2) + "1", type), book("1", "dup of continue")};
    return Client::OK;
  }
  bool shouldStop() override { return stopAfter >= 0 && static_cast<int>(calls.size()) >= stopAfter; }
};

class DashboardTest : public ::testing::Test {
 protected:
  void SetUp() override { testStorage().reset(); }
  std::unique_ptr<Cache> cache(const char* user = "alice") { return std::make_unique<Cache>(owner(user), &digest); }
};

TEST_F(DashboardTest, ARefreshCachesWidgetsAndEveryRowForOfflineHome) {
  FakeSource source;
  Data data;
  auto c = cache();
  EXPECT_EQ(refresh(*c, source, 5000, data), Client::OK);
  EXPECT_EQ(source.calls, (std::vector<std::string>{"widgets", "up-next-in-series", "recently-added", "want-to-read"}));
  Data loaded;
  ASSERT_TRUE(cache()->load(loaded)) << "Home reads the file, never the network";
  EXPECT_EQ(loaded.savedAt, 5000u);
  EXPECT_EQ(loaded.widgets.goalBooks, 12);
  EXPECT_EQ(loaded.widgets.currentStreak, 6);
  EXPECT_EQ(loaded.rows[CONTINUE].size(), 1u);
  EXPECT_EQ(loaded.rows[UP_NEXT][0].title, "up-next-in-series");
  EXPECT_FLOAT_EQ(loaded.rows[UP_NEXT][0].progressPercent, 12.5f);
  EXPECT_FALSE(loaded.authFailed());
  EXPECT_FALSE(stale(loaded, 5000 + 60, 900));
  EXPECT_TRUE(stale(loaded, 5000 + 901, 900));
}

TEST_F(DashboardTest, AFailedRefreshKeepsTheLastRowsAndAnAuthFailureIsRecorded) {
  FakeSource ok;
  Data data;
  ASSERT_EQ(refresh(*cache(), ok, 5000, data), Client::OK);
  FakeSource denied;
  denied.widgetsError = Client::AUTH_FAILED;
  Data after;
  EXPECT_EQ(refresh(*cache(), denied, 6000, after), Client::AUTH_FAILED);
  EXPECT_EQ(denied.calls.size(), 1u) << "no further requests after a 401";
  Data loaded;
  ASSERT_TRUE(cache()->load(loaded));
  EXPECT_TRUE(loaded.authFailed()) << "Home says so; stale rows are not presented as current";
  EXPECT_EQ(loaded.savedAt, 5000u);
  EXPECT_EQ(loaded.attemptAt, 6000u);
  EXPECT_EQ(loaded.rows[UP_NEXT].size(), 2u);
}

TEST_F(DashboardTest, AnOlderServerWithoutRowsKeepsTheExistingEntriesOnly) {
  FakeSource old;
  old.widgetsError = Client::UNSUPPORTED;
  for (const char* t : {Client::SECTION_UP_NEXT, Client::SECTION_RECENTLY_ADDED, Client::SECTION_WANT_TO_READ}) {
    old.sectionErrors[t] = Client::UNSUPPORTED;
  }
  Data data;
  EXPECT_EQ(refresh(*cache(), old, 5000, data), Client::OK);
  EXPECT_FALSE(data.hasWidgets);
  for (const auto& row : data.rows) EXPECT_TRUE(row.empty());
  EXPECT_EQ(data.savedAt, 0u) << "nothing was fetched, so nothing is fresh";
}

TEST_F(DashboardTest, APressedButtonStopsTheRefreshBetweenRequests) {
  FakeSource source;
  source.stopAfter = 2;
  Data data;
  EXPECT_EQ(refresh(*cache(), source, 5000, data), Client::ABORTED);
  EXPECT_EQ(source.calls.size(), 2u);
}

TEST_F(DashboardTest, AnotherAccountNeverReadsTheCache) {
  FakeSource source;
  Data data;
  ASSERT_EQ(refresh(*cache("alice"), source, 5000, data), Client::OK);
  testStorage().files[cache("bob")->path()] = testStorage().files[cache("alice")->path()];
  Data bob;
  EXPECT_FALSE(cache("bob")->load(bob));
}

TEST(HomeShelfTest, LocalBooksComeFirstThenContinueUpNextWantAndRecentWithoutDuplicates) {
  Data d;
  d.rows[CONTINUE] = {book("7", "local already"), book("8", "other device")};
  d.rows[UP_NEXT] = {book("8", "dup"), book("9", "next in series")};
  d.rows[WANT_TO_READ] = {book("10", "want")};
  d.rows[RECENTLY_ADDED] = {book("11", "new")};
  const auto picks = bookorbit_home::pickRemote({"7", ""}, d, 3);
  ASSERT_EQ(picks.size(), 3u);
  EXPECT_EQ(picks[0].row, CONTINUE);
  EXPECT_EQ(d.rows[picks[0].row][picks[0].index].id, "8");
  EXPECT_EQ(d.rows[picks[1].row][picks[1].index].id, "9");
  EXPECT_EQ(d.rows[picks[2].row][picks[2].index].id, "10");
  EXPECT_TRUE(bookorbit_home::pickRemote({"1", "2", "3"}, d, 0).empty()) << "a full local shelf takes no remote book";
}

TEST(HomeShelfTest, TheSummaryUsesServerGoalStreakAndLocalReadingTime) {
  Data d;
  d.hasWidgets = true;
  d.widgets.hasGoal = true;
  d.widgets.goalBooks = 20;
  d.widgets.completedBooks = 5;
  d.widgets.hasStreak = true;
  d.widgets.currentStreak = 3;
  auto s = bookorbit_home::summarize(&d, 7300);
  EXPECT_EQ(s.goalDone, 5);
  EXPECT_EQ(s.goalTarget, 20);
  EXPECT_EQ(s.streakDays, 3);
  EXPECT_EQ(s.readingHours, 2);
  s = bookorbit_home::summarize(nullptr, 600);
  EXPECT_EQ(s.goalTarget, -1);
  EXPECT_EQ(s.readingMinutes, 10);
  d.widgets.goalBooks = -1;
  EXPECT_EQ(bookorbit_home::summarize(&d, 0).goalTarget, -1) << "no goal set: not shown";
}

}  // namespace
