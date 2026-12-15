// Sync state indicator logic, including BookOrbit 3.11 behaviours observed on a stock server:
// a 200 that echoes our timestamp while the server drops a late push that is not further, and
// an older-but-further push from another device overwriting a deliberate reread.
#include <gtest/gtest.h>

#include "BookOrbitSyncState.h"

using namespace BookOrbitSyncState;

namespace {
const std::string kOwner(32, 'a');
const std::string kDoc(32, 'd');
constexpr uint64_t T = 1'800'000'000ULL;

LocalSnapshot local(uint64_t ts, const std::string& xpath, uint16_t page = 3) {
  LocalSnapshot l;
  l.has = true;
  l.timestamp = ts;
  l.spine = 1;
  l.page = page;
  l.pages = 9;
  l.xpath = xpath;
  return l;
}
}  // namespace

TEST(BookOrbitSyncState, ReadbackEqualIsVerifiedAndReadingOnMakesItPending) {
  const auto mine = local(T, "/body/DocFragment[2]/body/p[2]/text()[1].3");
  const Record r = afterPush(kOwner, kDoc, mine, PushResult::Confirmed, "", 0, 0);
  EXPECT_EQ(effective(&r, kOwner, kDoc, mine), State::Verified);
  EXPECT_EQ(effective(&r, kOwner, kDoc, local(T + 60, "/body/DocFragment[2]/body/p[3]/text()[1].0")), State::Pending);
  // Reflow repositions without restamping: same event, still verified.
  LocalSnapshot reflowed = mine;
  reflowed.page = 5;
  reflowed.pages = 14;
  reflowed.xpath.clear();
  EXPECT_EQ(effective(&r, kOwner, kDoc, reflowed), State::Verified);
}

TEST(BookOrbitSyncState, DroppedLatePushIsAConflictThatKeepsTheRemoteAndStopsLooping) {
  // Device B pushed an older-but-further position; our newer reread was dropped despite 200.
  const auto reread = local(T, "/body/DocFragment[2]/body/p[2]/text()[1].0");
  const Record r = afterPush(kOwner, kDoc, reread, PushResult::NotConfirmed, "/body/DocFragment[2]/body/p[9]/text()[1].0",
                             0.6f, T - 300);
  EXPECT_EQ(r.state, State::Conflict);
  EXPECT_EQ(r.reason, Reason::ServerKeptOther);
  EXPECT_EQ(r.remoteXpath, "/body/DocFragment[2]/body/p[9]/text()[1].0");  // recoverable
  EXPECT_EQ(effective(&r, kOwner, kDoc, reread), State::Conflict);
  EXPECT_TRUE(suppressRepeatPush(&r, kOwner, kDoc, reread, r.remoteXpath, r.remoteTimestamp));
  // Fresh remote state changed, or a new local reading event: compare and push again.
  EXPECT_FALSE(suppressRepeatPush(&r, kOwner, kDoc, reread, r.remoteXpath, T + 5));
  EXPECT_FALSE(suppressRepeatPush(&r, kOwner, kDoc, local(T + 30, reread.xpath, 4), r.remoteXpath, r.remoteTimestamp));
}

TEST(BookOrbitSyncState, NewerReadbackMeansPullNextNotConflict) {
  const auto mine = local(T, "/body/DocFragment[2]/body/p[2]/text()[1].3");
  const Record r = afterPush(kOwner, kDoc, mine, PushResult::NotConfirmed, "/body/DocFragment[2]/body/p[2]/text()[1].0",
                             0.2f, T + 30);
  EXPECT_EQ(r.state, State::Pending);
  EXPECT_EQ(r.reason, Reason::RemoteNewerStaged);
}

TEST(BookOrbitSyncState, OfflineNeverErasesAConfirmationOrConflict) {
  const auto mine = local(T, "/body/DocFragment[2]/body/p[2]/text()[1].3");
  const Record verified = afterPush(kOwner, kDoc, mine, PushResult::Confirmed, "", 0, 0);
  const Record offline = afterPush(kOwner, kDoc, mine, PushResult::Failed, "", 0, 0);
  EXPECT_EQ(offline.state, State::Pending);
  EXPECT_FALSE(shouldReplace(&verified, offline));
  EXPECT_TRUE(shouldReplace(&verified, afterPush(kOwner, kDoc, local(T + 1, mine.xpath), PushResult::Failed, "", 0, 0)));
  const Record readbackLost = afterPush(kOwner, kDoc, mine, PushResult::NotConfirmed, "", 0, 0);
  EXPECT_EQ(readbackLost.reason, Reason::ReadbackUnavailable);
}

TEST(BookOrbitSyncState, OtherAccountOrFileShowsLocalOnly) {
  const auto mine = local(T, "/x");
  const Record r = afterPush(kOwner, kDoc, mine, PushResult::Confirmed, "", 0, 0);
  EXPECT_EQ(effective(&r, std::string(32, 'b'), kDoc, mine), State::Local);
  EXPECT_EQ(effective(&r, kOwner, std::string(32, 'e'), mine), State::Local);
  EXPECT_EQ(effective(&r, "", kDoc, mine), State::Local);
  EXPECT_EQ(effective(nullptr, kOwner, kDoc, mine), State::Local);
  EXPECT_FALSE(suppressRepeatPush(&r, std::string(32, 'b'), kDoc, mine, "", 0));
}

TEST(BookOrbitSyncState, CodecRoundTripsAndRejectsDamage) {
  Record r = afterPush(kOwner, kDoc, local(T, "/body/DocFragment[1]/body/p[1]/text()[1].0"), PushResult::NotConfirmed,
                       "/body/DocFragment[3]/body", 0.75f, T - 1);
  Record back;
  ASSERT_TRUE(decode(encode(r), back));
  EXPECT_EQ(back.state, r.state);
  EXPECT_EQ(back.reason, r.reason);
  EXPECT_EQ(back.owner, kOwner);
  EXPECT_TRUE(sameLocal(back.local, r.local));
  EXPECT_EQ(back.remoteXpath, r.remoteXpath);
  EXPECT_FLOAT_EQ(back.remotePercentage, 0.75f);
  EXPECT_EQ(back.remoteTimestamp, T - 1);
  EXPECT_FALSE(decode("{", back));
  EXPECT_FALSE(decode(R"({"v":1,"owner":"","doc":"x","state":0,"reason":0})", back));
  EXPECT_FALSE(decode(R"({"v":1,"owner":"a","doc":"x","state":9,"reason":0})", back));
  EXPECT_FALSE(decode(R"({"v":2,"owner":"a","doc":"x","state":0,"reason":0})", back));
}
