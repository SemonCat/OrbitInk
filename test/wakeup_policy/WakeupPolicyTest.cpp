#include <gtest/gtest.h>

#include "WakeupPolicy.h"

using namespace wakeup_policy;

namespace {
const Reset RESETS[] = {Reset::PowerOn, Reset::DeepSleep, Reset::Unknown, Reset::Other};
const Cause CAUSES[] = {Cause::Undefined, Cause::Timer, Cause::Gpio, Cause::Ext1, Cause::Other};

// Verbatim transcription of HalGPIO::getWakeupReason() at 52a3695 (the X3 behaviour to preserve).
Reason legacy(Reset reset, Cause cause, bool usb) {
  if (reset == Reset::DeepSleep && cause == Cause::Timer) return Reason::Timer;
  if (reset == Reset::DeepSleep && (cause == Cause::Gpio || cause == Cause::Ext1)) return Reason::PowerButton;
  if (cause == Cause::Undefined && reset == Reset::PowerOn && !usb) return Reason::PowerButton;
  if (cause == Cause::Undefined && reset == Reset::Unknown && usb) return Reason::AfterFlash;
  if (cause == Cause::Undefined && reset == Reset::PowerOn && usb) return Reason::AfterUSBPower;
  return Reason::Other;
}
}  // namespace

TEST(WakeupPolicy, X3ClassificationIsUnchangedForEveryInput) {
  for (const Reset r : RESETS)
    for (const Cause c : CAUSES)
      for (const bool usb : {false, true})
        EXPECT_EQ(classify(r, c, true, [&] { return usb; }), legacy(r, c, usb))
            << int(r) << "/" << int(c) << "/" << usb;
}

TEST(WakeupPolicy, X4cPowerOnResetBootsEvenWhenUsbReadsAbsent) {
  // Full battery on USB: CW2017 cannot observe charging and GPIO21 STAT is inactive, so USB reads
  // absent. Before this fix that power-on reset was a "PowerButton" wake that went back to sleep.
  EXPECT_EQ(classify(Reset::PowerOn, Cause::Undefined, false, [] { return false; }), Reason::Other);
  EXPECT_EQ(classify(Reset::PowerOn, Cause::Undefined, false, [] { return true; }), Reason::AfterUSBPower);
  EXPECT_EQ(classify(Reset::PowerOn, Cause::Undefined, true, [] { return false; }), Reason::PowerButton);
}

TEST(WakeupPolicy, X4cKeepsTheHoldGuardForRealDeepSleepButtonWakes) {
  for (const bool usb : {false, true}) {
    EXPECT_EQ(classify(Reset::DeepSleep, Cause::Ext1, false, [&] { return usb; }), Reason::PowerButton);
    EXPECT_EQ(classify(Reset::DeepSleep, Cause::Gpio, false, [&] { return usb; }), Reason::PowerButton);
  }
  EXPECT_EQ(classify(Reset::Unknown, Cause::Undefined, false, [] { return true; }), Reason::AfterFlash);
  EXPECT_EQ(classify(Reset::Other, Cause::Undefined, false, [] { return false; }), Reason::Other);
}

TEST(WakeupPolicy, TimerWakeNeverQueriesUsb) {
  int calls = 0;
  EXPECT_EQ(classify(Reset::DeepSleep, Cause::Timer, true, [&] { return ++calls, true; }), Reason::Timer);
  EXPECT_EQ(classify(Reset::DeepSleep, Cause::Timer, false, [&] { return ++calls, true; }), Reason::Timer);
  EXPECT_EQ(calls, 0);
}

// Only power-on is relaxed on the X4C; every non-power-on outcome matches X3.
TEST(WakeupPolicy, X4cDiffersFromX3OnlyOnPowerOnWithoutUsb) {
  for (const Reset r : RESETS)
    for (const Cause c : CAUSES)
      for (const bool usb : {false, true}) {
        const Reason x3 = classify(r, c, true, [&] { return usb; });
        const Reason x4c = classify(r, c, false, [&] { return usb; });
        if (r == Reset::PowerOn && c == Cause::Undefined && !usb) {
          EXPECT_EQ(x3, Reason::PowerButton);
          EXPECT_EQ(x4c, Reason::Other);
        } else {
          EXPECT_EQ(x3, x4c) << int(r) << "/" << int(c) << "/" << usb;
        }
      }
}

// The X3 boot-key settle's "known deep-sleep button wake": exactly the deep-sleep half of the
// PowerButton classification. The C3 cold power-on that classify() also calls PowerButton (the
// latch path) is not one, nor is any other reset or cause, with or without USB.
TEST(WakeupPolicy, KnownDeepSleepButtonWakeIsOnlyADeepSleepResetWithAButtonCause) {
  int known = 0;
  for (const Reset r : RESETS)
    for (const Cause c : CAUSES) {
      const bool expected = r == Reset::DeepSleep && (c == Cause::Gpio || c == Cause::Ext1);
      EXPECT_EQ(deepSleepButtonWake(r, c), expected) << int(r) << "/" << int(c);
      known += deepSleepButtonWake(r, c);
      for (const bool usb : {false, true}) {
        if (deepSleepButtonWake(r, c)) {
          EXPECT_EQ(classify(r, c, true, [&] { return usb; }), Reason::PowerButton);
        }
      }
    }
  EXPECT_EQ(known, 2);
  EXPECT_EQ(classify(Reset::PowerOn, Cause::Undefined, true, [] { return false; }), Reason::PowerButton);
  EXPECT_FALSE(deepSleepButtonWake(Reset::PowerOn, Cause::Undefined)) << "a cold latch boot stays uncertain";
  static_assert(deepSleepButtonWake(Reset::DeepSleep, Cause::Gpio), "usable at compile time");
}
