#include <gtest/gtest.h>

#include <PositionDifferencePolicy.h>

using namespace PositionDifferencePolicy;

namespace {
constexpr uint64_t LOCAL_TS = 1800000000;
constexpr uint64_t REMOTE_TS = LOCAL_TS + 600;

Kept kept(Direction direction, bool answered) {
  Kept k;
  k.remoteTimestamp = REMOTE_TS;
  k.remoteXpath = "/body/DocFragment[3]/body/p[4]/text().0";
  k.localTimestamp = LOCAL_TS;
  k.direction = direction;
  k.answered = answered;
  return k;
}

bool holds(const Kept& k, Action ahead, Action behind, bool bookOpen) {
  return keptStillHolds(k, REMOTE_TS, "/body/DocFragment[3]/body/p[4]/text().0", LOCAL_TS, false, ahead, behind,
                        bookOpen);
}
}  // namespace

TEST(PositionDifferencePolicy, DefaultsAreJumpAheadAndStayBehindAlsoForMissingOrCorruptSettings) {
  EXPECT_EQ(DEFAULT_AHEAD, Action::Jump);
  EXPECT_EQ(DEFAULT_BEHIND, Action::Stay);
  EXPECT_EQ(fromStored(0, false, DEFAULT_AHEAD), Action::Jump) << "missing (settings from older firmware)";
  EXPECT_EQ(fromStored(0, false, DEFAULT_BEHIND), Action::Stay);
  EXPECT_EQ(fromStored(258, true, DEFAULT_BEHIND), Action::Stay) << "never wraps into another option";
  EXPECT_EQ(fromStored(3, true, DEFAULT_AHEAD), Action::Jump);
  EXPECT_EQ(fromStored(1, true, DEFAULT_AHEAD), Action::Ask);
  EXPECT_EQ(fromStored(2, true, DEFAULT_AHEAD), Action::Stay);
  EXPECT_EQ(fromStored(0, true, DEFAULT_BEHIND), Action::Jump);
}

TEST(PositionDifferencePolicy, DirectionIsTheReadingPlaceInThisLayoutNeverPercentOrTime) {
  EXPECT_EQ(byChapter(2, 5), Direction::Ahead);
  EXPECT_EQ(byChapter(5, 2), Direction::Behind);
  EXPECT_EQ(byChapter(3, 3), Direction::Unknown) << "same chapter: the page decides once laid out";
  EXPECT_EQ(byPage(3, 4, 20, 3, 9, 20), Direction::Ahead);
  EXPECT_EQ(byPage(3, 9, 20, 3, 4, 20), Direction::Behind);
  EXPECT_EQ(byPage(3, 4, 20, 3, 4, 20), Direction::Same);
  EXPECT_EQ(byPage(3, 10, 20, 3, 10, 40), Direction::Behind) << "saved in an older layout: fractions compare";
  EXPECT_EQ(byPage(3, 10, 20, 3, 21, 40), Direction::Ahead);
  EXPECT_EQ(byPage(3, 10, 20, 3, 20, 40), Direction::Same);
  EXPECT_EQ(byPage(3, 2, 20, 3, 0, 0), Direction::Behind) << "a chapter start mapped without layout";
  EXPECT_EQ(byPage(1, 30, 40, 2, 0, 0), Direction::Ahead);
}

TEST(PositionDifferencePolicy, OnlyANewerRemoteOverAnExistingLocalPlaceIsDecided) {
  EXPECT_TRUE(applies(true, false, false, LOCAL_TS, REMOTE_TS));
  EXPECT_FALSE(applies(false, false, false, 0, REMOTE_TS)) << "no local position: resumed as before";
  EXPECT_FALSE(applies(true, true, false, LOCAL_TS, REMOTE_TS)) << "a BookOrbit web reset always applies";
  EXPECT_FALSE(applies(true, false, false, LOCAL_TS, LOCAL_TS)) << "same event: echo and tie rules";
  EXPECT_FALSE(applies(true, false, false, REMOTE_TS, LOCAL_TS)) << "older remote: never pulled";
  EXPECT_TRUE(applies(true, false, true, 0, REMOTE_TS)) << "a legacy record without time is a real place";
}

TEST(PositionDifferencePolicy, EachDirectionHasItsOwnIndependentSetting) {
  for (const Action ahead : {Action::Jump, Action::Ask, Action::Stay}) {
    for (const Action behind : {Action::Jump, Action::Ask, Action::Stay}) {
      const auto expected = [](Action a) {
        return a == Action::Jump ? Step::Apply : a == Action::Stay ? Step::Keep : Step::AwaitChoice;
      };
      EXPECT_EQ(decide(Direction::Ahead, ahead, behind, false), expected(ahead));
      EXPECT_EQ(decide(Direction::Behind, ahead, behind, false), expected(behind));
      EXPECT_EQ(decide(Direction::Same, ahead, behind, false), Step::Apply) << "same page: nothing to choose";
      EXPECT_EQ(decide(Direction::Unknown, ahead, behind, false), Step::NeedLayout);
      EXPECT_EQ(decide(Direction::Ahead, ahead, behind, true), Step::Apply) << "answered Jump";
      EXPECT_EQ(decide(Direction::Behind, ahead, behind, true), Step::Apply);
    }
  }
}

TEST(PositionDifferencePolicy, AStaySettingIsReEvaluatedOnceTheSettingChanges) {
  const Kept bySetting = kept(Direction::Behind, /*answered=*/false);
  EXPECT_TRUE(holds(bySetting, Action::Jump, Action::Stay, false));
  EXPECT_TRUE(holds(bySetting, Action::Jump, Action::Stay, true)) << "Stay stays Stay on open too";
  EXPECT_FALSE(holds(bySetting, Action::Jump, Action::Jump, false)) << "changed to Jump: the next sync jumps";
  EXPECT_FALSE(holds(bySetting, Action::Jump, Action::Ask, false)) << "changed to Ask: staged, then asked";
  EXPECT_FALSE(holds(bySetting, Action::Jump, Action::Ask, true));
  EXPECT_TRUE(holds(kept(Direction::Ahead, false), Action::Stay, Action::Jump, false)) << "per direction";
  EXPECT_FALSE(holds(kept(Direction::Ahead, false), Action::Jump, Action::Stay, false));
}

TEST(PositionDifferencePolicy, AnAnsweredStayNeverLocksTheRemoteOut) {
  const Kept answered = kept(Direction::Ahead, /*answered=*/true);
  // Still Ask: close, sleep and timer syncs neither ask nor stage nor upload; the next open asks.
  EXPECT_TRUE(holds(answered, Action::Ask, DEFAULT_BEHIND, /*bookOpen=*/false));
  EXPECT_FALSE(holds(answered, Action::Ask, DEFAULT_BEHIND, /*bookOpen=*/true));
  // Changed to Jump: jumps on the next sync or open. Changed to Stay: kept.
  EXPECT_FALSE(holds(answered, Action::Jump, DEFAULT_BEHIND, false));
  EXPECT_FALSE(holds(answered, Action::Jump, DEFAULT_BEHIND, true));
  EXPECT_TRUE(holds(answered, Action::Stay, DEFAULT_BEHIND, true));
}

TEST(PositionDifferencePolicy, AKeptRecordNamesOneRemoteEventAndOneLocalEvent) {
  const Kept k = kept(Direction::Behind, false);
  const auto at = [&](uint64_t remoteTs, const char* xpath, uint64_t localTs, bool legacy) {
    return keptStillHolds(k, remoteTs, xpath, localTs, legacy, DEFAULT_AHEAD, Action::Stay, false);
  };
  const char* xp = "/body/DocFragment[3]/body/p[4]/text().0";
  EXPECT_TRUE(at(REMOTE_TS, xp, LOCAL_TS, false));
  EXPECT_FALSE(at(REMOTE_TS + 1, xp, LOCAL_TS, false)) << "a newer BookOrbit event is decided afresh";
  EXPECT_FALSE(at(REMOTE_TS, "/body/DocFragment[1]/body", LOCAL_TS, false));
  EXPECT_FALSE(at(REMOTE_TS, xp, LOCAL_TS + 900, false)) << "a page turned since syncs normally";
  EXPECT_FALSE(at(REMOTE_TS, xp, LOCAL_TS, true));
  Kept damaged = k;
  damaged.direction = Direction::Same;
  EXPECT_FALSE(keptStillHolds(damaged, REMOTE_TS, xp, LOCAL_TS, false, Action::Stay, Action::Stay, false));
}

// Same chapter, page not laid out (direction unknown): a Stay on either side may keep it silently at
// open, so the manual sync screen never promises a question then.
TEST(PositionDifferencePolicy, AnUnlaidPendingEventIsDescribedByWhatEitherSideWouldDo) {
  const Action actions[] = {Action::Jump, Action::Ask, Action::Stay};
  for (const Action ahead : actions)
    for (const Action behind : actions) {
      const PendingAtOpen outcome = pendingAtOpen(ahead, behind);
      const bool anyKeep = decide(Direction::Ahead, ahead, behind, false) == Step::Keep ||
                           decide(Direction::Behind, ahead, behind, false) == Step::Keep;
      const bool bothApply = decide(Direction::Ahead, ahead, behind, false) == Step::Apply &&
                             decide(Direction::Behind, ahead, behind, false) == Step::Apply;
      EXPECT_EQ(outcome == PendingAtOpen::MayKeep, anyKeep) << int(ahead) << int(behind);
      EXPECT_EQ(outcome == PendingAtOpen::Applied, bothApply) << int(ahead) << int(behind);
    }
  EXPECT_EQ(pendingAtOpen(Action::Stay, Action::Jump), PendingAtOpen::MayKeep) << "the reported settings";
  EXPECT_EQ(pendingAtOpen(DEFAULT_AHEAD, DEFAULT_BEHIND), PendingAtOpen::MayKeep) << "the defaults stay behind";
  // A manual sync decides nothing more without a direction: still NeedLayout, no question.
  EXPECT_EQ(decideOnManualSync(Direction::Unknown, Action::Stay, Action::Stay, false), Step::NeedLayout);
}

// Manual "Sync now": a Stay setting asks (Stay preselected on screen) instead of keeping silently;
// every other outcome is decide()'s, for every direction, setting pair and earlier answer. The
// reported case: BookOrbit further ahead set to Stay, further behind set to Jump.
TEST(PositionDifferencePolicy, ManualSyncAsksOnlyWhereTheSettingWouldKeep) {
  const Direction directions[] = {Direction::Unknown, Direction::Same, Direction::Ahead, Direction::Behind};
  const Action actions[] = {Action::Jump, Action::Ask, Action::Stay};
  int asked = 0;
  for (const Direction direction : directions)
    for (const Action ahead : actions)
      for (const Action behind : actions)
        for (const bool chose : {false, true}) {
          const Step automatic = decide(direction, ahead, behind, chose);
          const Step manual = decideOnManualSync(direction, ahead, behind, chose);
          if (automatic == Step::Keep) {
            EXPECT_EQ(manual, Step::AwaitChoice);
            ++asked;
          } else {
            EXPECT_EQ(manual, automatic) << int(direction) << int(ahead) << int(behind) << chose;
          }
          EXPECT_NE(manual, Step::Keep) << "a manual sync never keeps without asking";
        }
  // Stay in the direction found, no Jump answer yet: 2 directions x 3 settings of the other one.
  EXPECT_EQ(asked, 6);
  // The reported settings: ahead Stay, behind Jump.
  EXPECT_EQ(decide(Direction::Ahead, Action::Stay, Action::Jump, false), Step::Keep) << "automatic: kept";
  EXPECT_EQ(decideOnManualSync(Direction::Ahead, Action::Stay, Action::Jump, false), Step::AwaitChoice);
  EXPECT_EQ(decide(Direction::Behind, Action::Stay, Action::Jump, false), Step::Apply);
  EXPECT_EQ(decideOnManualSync(Direction::Behind, Action::Stay, Action::Jump, false), Step::Apply);
  EXPECT_EQ(decideOnManualSync(Direction::Ahead, Action::Stay, Action::Jump, true), Step::Apply)
      << "the reader's Jump answer on that screen applies";
  static_assert(decideOnManualSync(Direction::Same, Action::Stay, Action::Stay, false) == Step::Apply);
}

// Which local event an automatic sync matches a kept record against: a usable place as before, or the
// reader-valid raw record (page outside its count) that is this account's with a known time.
TEST(PositionDifferencePolicy, AKeptRecordMatchesARawLocalEventOnlyWhenItIsThisAccountsWithAKnownTime) {
  int eligible = 0;
  for (const bool usable : {false, true})
    for (const bool reader : {false, true})
      for (const bool other : {false, true})
        for (const bool known : {false, true}) {
          const bool expected = usable || (reader && !other && known);
          EXPECT_EQ(keptLocalEvent(usable, reader, other, known), expected) << usable << reader << other << known;
          eligible += expected;
        }
  EXPECT_EQ(eligible, 9);  // all 8 usable rows, plus the one raw row
  EXPECT_FALSE(keptLocalEvent(false, true, true, true)) << "never another account's event";
  EXPECT_FALSE(keptLocalEvent(false, true, false, false)) << "never an unknown time";
  EXPECT_FALSE(keptLocalEvent(false, false, false, true)) << "no record the reader uses";
  static_assert(keptLocalEvent(false, true, false, true));
}
