// The Bluetooth settings screen's row model (src/activities/settings/BleSettingsRows.h): review
// 4ed173d #2 -- a second Confirm after pairing landed on the paired row, which erased the bond,
// the chosen remote and its learned keys.
#include <gtest/gtest.h>

#include "BleSettingsRows.h"

namespace {
using blesettings::Row;

TEST(BleSettingsRows, ThePairedRowIsHarmlessAndUnpairIsItsOwnRow) {
  Row rows[blesettings::MAX_FIXED_ROWS];
  const int n = blesettings::fixedRows(true, true, true, rows);
  ASSERT_EQ(n, 7);
  EXPECT_EQ(rows[0], Row::Enabled);
  EXPECT_EQ(rows[1], Row::Paired);
  EXPECT_EQ(rows[blesettings::focusAfterPairing()], Row::Paired) << "a finished pairing focuses the harmless row";
  EXPECT_EQ(rows[5], Row::Unpair);
  EXPECT_EQ(rows[6], Row::Pair) << "changing remotes stays at the end";
  EXPECT_EQ(blesettings::fixedRows(true, true, false, rows), 2);
  EXPECT_EQ(rows[1], Row::Pair);
  EXPECT_EQ(blesettings::fixedRows(true, false, true, rows), 2);
  EXPECT_EQ(rows[1], Row::Restart);
  EXPECT_EQ(blesettings::fixedRows(false, true, true, rows), 1);
}

TEST(BleSettingsRows, UnpairNeedsTwoPressesWithinTheWindowAndAnythingElseDisarms) {
  blesettings::UnpairGuard g;
  EXPECT_FALSE(g.press(1000)) << "the first press only arms";
  EXPECT_TRUE(g.armed(1500));
  EXPECT_TRUE(g.press(2000)) << "the second press erases";
  EXPECT_FALSE(g.armed(2001));

  EXPECT_FALSE(g.press(10000));
  g.cancel();  // focus moved / Back / another row / screen left
  EXPECT_FALSE(g.press(10100)) << "after a cancel the next press arms again";

  blesettings::UnpairGuard late;
  EXPECT_FALSE(late.press(0));
  EXPECT_FALSE(late.armed(blesettings::UnpairGuard::ARM_MS + 1));
  EXPECT_FALSE(late.press(blesettings::UnpairGuard::ARM_MS + 2)) << "an expired arm is a new first press";
  EXPECT_TRUE(late.press(blesettings::UnpairGuard::ARM_MS + 3));
}
}  // namespace
