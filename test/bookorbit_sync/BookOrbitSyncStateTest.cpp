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

TEST(BookOrbitSyncState, LocalEventBelongsToTheFirstAccountThatSawIt) {
  const std::string ownerB(32, 'b');
  const auto event = local(T, "/body/DocFragment[2]/body/p[2]/text()[1].3");
  EXPECT_EQ(claimFor(nullptr, kOwner, event), ClaimDecision::Take);
  Record claim;
  claim.owner = kOwner;
  claim.local = eventIdentity(event);
  EXPECT_EQ(claimFor(&claim, kOwner, event), ClaimDecision::Own);
  // A recomputed anchor (cache rebuilt) is the same event.
  EXPECT_EQ(claimFor(&claim, kOwner, local(T, "/body/DocFragment[2]/body/p[2]")), ClaimDecision::Own);
  // Another account sees A's pending event: never uploaded with B's credentials.
  EXPECT_EQ(claimFor(&claim, ownerB, event), ClaimDecision::Foreign);
  // A deliberate reread or any new reading event under B is B's own.
  EXPECT_EQ(claimFor(&claim, ownerB, local(T + 30, event.xpath, 1)), ClaimDecision::Take);
  // Untimed (legacy) events are distinguished by page.
  auto legacy = local(0, "", 4);
  legacy.legacy = true;
  claim.local = eventIdentity(legacy);
  EXPECT_EQ(claimFor(&claim, ownerB, legacy), ClaimDecision::Foreign);
  auto moved = legacy;
  moved.page = 5;
  EXPECT_EQ(claimFor(&claim, ownerB, moved), ClaimDecision::Take);
}

TEST(BookOrbitSyncState, AccountChangedReasonRoundTrips) {
  Record r;
  r.owner = kOwner;
  r.document = kDoc;
  r.state = State::Conflict;
  r.reason = Reason::AccountChanged;
  r.local = local(T, "/x");
  Record back;
  ASSERT_TRUE(decode(encode(r), back));
  EXPECT_EQ(back.reason, Reason::AccountChanged);
  EXPECT_EQ(effective(&back, kOwner, kDoc, r.local), State::Conflict);
}

TEST(BookOrbitSyncState, KeptLocalReasonAndKeptRecordRoundTrip) {
  Record r;
  r.owner = kOwner;
  r.document = kDoc;
  r.state = State::Conflict;
  r.reason = Reason::KeptLocal;
  r.local = local(T, "/x");
  Record back;
  ASSERT_TRUE(decode(encode(r), back));
  EXPECT_EQ(back.reason, Reason::KeptLocal);
  std::string tooNew = encode(r);
  tooNew.replace(tooNew.find("\"reason\":8"), 10, "\"reason\":9");
  EXPECT_FALSE(decode(tooNew, back));

  PositionDifferencePolicy::Kept kept;
  kept.remoteTimestamp = T + 60;
  kept.remoteXpath = "/body/DocFragment[2]/body";
  kept.localTimestamp = T;
  kept.localLegacy = true;
  kept.direction = PositionDifferencePolicy::Direction::Behind;
  kept.answered = true;
  PositionDifferencePolicy::Kept read;
  ASSERT_TRUE(decodeKept(encodeKept(kept), read));
  EXPECT_EQ(read.remoteTimestamp, kept.remoteTimestamp);
  EXPECT_EQ(read.remoteXpath, kept.remoteXpath);
  EXPECT_EQ(read.localTimestamp, kept.localTimestamp);
  EXPECT_TRUE(read.localLegacy);
  EXPECT_EQ(read.direction, kept.direction);
  EXPECT_TRUE(read.answered);
  kept.direction = PositionDifferencePolicy::Direction::Same;
  EXPECT_FALSE(decodeKept(encodeKept(kept), read)) << "only a direction that was decided is a kept record";
  EXPECT_FALSE(decodeKept("{\"v\":1}", read));
  EXPECT_FALSE(decodeKept("not json", read));
}

// Review 810e8e7 #2/#3 helpers.
TEST(BookOrbitSyncState, OwnEventNeedsOurDeviceAndTheSameEventTime) {
  LocalSnapshot local;
  local.has = true;
  local.timestamp = 1800000000;
  EXPECT_TRUE(remoteIsOwnEvent(local, "dev-1", 1800000000, "dev-1"));
  EXPECT_FALSE(remoteIsOwnEvent(local, "dev-2", 1800000000, "dev-1"));  // another device
  EXPECT_FALSE(remoteIsOwnEvent(local, "dev-1", 1800000060, "dev-1"));  // a newer event
  EXPECT_FALSE(remoteIsOwnEvent(local, "", 1800000000, ""));
  local.legacy = true;
  EXPECT_FALSE(remoteIsOwnEvent(local, "dev-1", 1800000000, "dev-1"));  // no trustworthy event time
}

TEST(BookOrbitSyncState, WebResetIsNeverTheSamePosition) {
  EXPECT_FALSE(sameAsRemote(true, true, true, true));
  EXPECT_TRUE(sameAsRemote(true, false, false, false));
  EXPECT_TRUE(sameAsRemote(false, false, true, false));
  EXPECT_TRUE(sameAsRemote(false, false, false, true));
  EXPECT_FALSE(sameAsRemote(false, false, false, false));
}

TEST(BookOrbitSyncState, EquivalentRemoteRoundTripsAndOlderRecordsStillDecode) {
  Record r;
  r.owner = std::string(32, 'c');
  r.document = std::string(32, 'a');
  r.state = State::Verified;
  r.local.has = true;
  r.local.timestamp = 1800000000;
  r.equivalentXpath = "/body/DocFragment[2]/body/p[3]/text()[1].12";
  r.equivalentTimestamp = 1800000000;
  Record back;
  ASSERT_TRUE(decode(encode(r), back));
  EXPECT_EQ(back.equivalentXpath, r.equivalentXpath);
  EXPECT_EQ(back.equivalentTimestamp, r.equivalentTimestamp);
  EXPECT_TRUE(remoteKnownEquivalent(&back, r.owner, r.document, r.local, r.equivalentXpath, r.equivalentTimestamp));
  EXPECT_FALSE(remoteKnownEquivalent(&back, std::string(32, 'd'), r.document, r.local, r.equivalentXpath,
                                     r.equivalentTimestamp));  // another account's partition
  r.equivalentXpath.clear();
  ASSERT_TRUE(decode(encode(r), back));  // a record written before this field
  EXPECT_TRUE(back.equivalentXpath.empty());
}

// Review 4ed173d #3: an equivalence remembered for the shared echo (served at server time, after
// the event) still matches that exact record; any other remote or a new local event does not.
TEST(BookOrbitSyncState, AnEchoAtServerTimeStaysEquivalentButNothingElseDoes) {
  Record r;
  r.owner = std::string(32, 'c');
  r.document = std::string(32, 'a');
  r.state = State::Verified;
  r.local.has = true;
  r.local.timestamp = 1800000000;
  r.equivalentXpath = "/body/DocFragment[3]/body/p[7]";
  r.equivalentTimestamp = 1800003000;
  EXPECT_TRUE(remoteKnownEquivalent(&r, r.owner, r.document, r.local, r.equivalentXpath, 1800003000));
  EXPECT_FALSE(remoteKnownEquivalent(&r, r.owner, r.document, r.local, r.equivalentXpath, 1800003060))
      << "a newer record at the same anchor (a web reread) is a pull";
  EXPECT_FALSE(remoteKnownEquivalent(&r, r.owner, r.document, r.local, "/body/DocFragment[3]/body/p[2]", 1800003000));
  LocalSnapshot reread = r.local;
  reread.timestamp = 1800004000;
  EXPECT_FALSE(remoteKnownEquivalent(&r, r.owner, r.document, reread, r.equivalentXpath, 1800003000));
}

TEST(BookOrbitSyncState, OnlyOwnerlessTimestampedEventsAreOlderFirmwareEvents) {
  LocalSnapshot l;
  l.has = true;
  l.timestamp = 1800000000;
  EXPECT_TRUE(savedByOlderFirmware(l));
  l.owner.known = true;  // saved by this firmware (an account or "no account")
  EXPECT_FALSE(savedByOlderFirmware(l));
  l.owner = {};
  l.owner.damaged = true;
  EXPECT_FALSE(savedByOlderFirmware(l));
  l.owner = {};
  l.legacy = true;  // 4/6-byte record: no event time, handled by decideLegacy
  EXPECT_FALSE(savedByOlderFirmware(l));
}
