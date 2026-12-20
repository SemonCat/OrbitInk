// lib/hal/X4cTimerWake.cpp compiled for the X4C target (ORBITINK_TARGET_X4C=1) over recorded GPIO,
// Wire and BatteryMonitor stand-ins: the pins a timer wake hands over, and the gauge look that
// gates unattended work.
#include <gtest/gtest.h>

#include "Arduino.h"
#include "BatteryMonitor.h"
#include "BoardConfig.h"
#include "Wire.h"
#include "X4cStubLog.h"
#include "X4cTimerWake.h"
#include "esp_sleep.h"
#include "esp_system.h"

namespace {

class X4cTimerWake : public ::testing::Test {
 protected:
  void SetUp() override {
    x4cEvents.clear();
    BoardConfig::ACTIVE = {};
    Wire = {};
    Wire.registers = {{0x00, 0x0D}, {0x08, 0x00}};  // VERSION running, MODE normal
    BatteryMonitor::millivolts = {3912, 3908};
    freeink::I2cBusLock::taken = 0;
  }
};

TEST_F(X4cTimerWake, HeldPinsAreTheRailResetAndSdEnableAtTheLevelsTheSleepHeldThem) {
  x4c_timer_wake::HeldPin pins[x4c_timer_wake::MAX_HELD_PINS];
  const auto n = x4c_timer_wake::heldPins(BoardConfig::ACTIVE, pins);
  ASSERT_EQ(n, 3);
  EXPECT_EQ(pins[0].pin, 1);
  EXPECT_EQ(pins[0].level, 1) << "GPIO1 rail held HIGH by startDeepSleep()";
  EXPECT_EQ(pins[1].pin, 10);
  EXPECT_EQ(pins[1].level, 1) << "RESET held HIGH: no switched panel rail (powerDownRailsForSleep)";
  EXPECT_EQ(pins[2].pin, 6);
  EXPECT_EQ(pins[2].level, 1) << "active-low SD enable held at its OFF level";
  // A board with a switched panel rail holds RESET LOW, an active-high SD enable LOW.
  auto other = BoardConfig::ACTIVE;
  other.display.powerEnable = 7;
  other.sd.powerActiveHigh = true;
  x4c_timer_wake::heldPins(other, pins);
  EXPECT_EQ(pins[1].level, 0);
  EXPECT_EQ(pins[2].level, 0);
}

TEST_F(X4cTimerWake, EachHeldPinIsDrivenAtItsLevelBeforeItsHoldIsReleased) {
  x4c_timer_wake::keepSleepPinsForTimerWake();
  // Per pin: level register, output enable, level, then hold release -- never another level.
  std::map<int, std::vector<std::string>> order;
  for (const auto& e : x4cEvents) {
    order[e.pin].push_back(e.what);
    if (e.what == "setLevel" || e.what == "write") EXPECT_EQ(e.value, 1) << "pin " << e.pin << " would move";
    if (e.what == "pinMode") EXPECT_EQ(e.value, OUTPUT);
  }
  for (const int pin : {1, 10, 6}) {
    EXPECT_EQ(order[pin], (std::vector<std::string>{"setLevel", "pinMode", "write", "holdDis"})) << "pin " << pin;
  }
  EXPECT_EQ(order.size(), 3u) << "no other pin is touched";
}

TEST_F(X4cTimerWake, TheGaugeLookReadsTwoVoltagesAndModeAndVersionWithoutWriting) {
  const auto r = x4c_timer_wake::readGauge();
  EXPECT_EQ(r.firstMv, 3912);
  EXPECT_EQ(r.secondMv, 3908);
  EXPECT_TRUE(r.modeRead);
  EXPECT_EQ(r.mode, 0x00);
  EXPECT_TRUE(r.versionRead);
  EXPECT_EQ(r.version, 0x0D);
  // Order: VCELL, MODE, VERSION, VCELL. Each I2C transaction sends one byte: a register pointer.
  std::vector<std::string> kinds;
  for (const auto& e : x4cEvents) kinds.push_back(e.what);
  EXPECT_EQ(kinds, (std::vector<std::string>{"vcell", "i2cWrite", "i2cWrite", "vcell"}));
  ASSERT_EQ(Wire.transactions.size(), 2u);
  EXPECT_EQ(Wire.transactions[0], std::vector<uint8_t>{0x08});
  EXPECT_EQ(Wire.transactions[1], std::vector<uint8_t>{0x00});
  EXPECT_EQ(Wire.unlockedTransfers, 0) << "under the SDK's I2C bus lock";
  BatteryMonitor::millivolts = {3912, 3908};  // a fresh look reads the gauge again: nothing cached
  EXPECT_TRUE(x4c_timer_wake::batteryAllows());
  EXPECT_FALSE(x4c_timer_wake::batteryAllows()) << "no readings left: unknown, never the last answer";
}

TEST_F(X4cTimerWake, ASleepingRestartingOrSilentGaugeFailsClosed) {
  Wire.registers[0x08] = 0xC0;  // sleep: VCELL may be stale
  EXPECT_FALSE(x4c_timer_wake::batteryAllows());
  SetUp();
  Wire.registers[0x00] = 0xA0;  // still starting
  EXPECT_FALSE(x4c_timer_wake::batteryAllows());
  SetUp();
  Wire.nack = true;
  EXPECT_FALSE(x4c_timer_wake::batteryAllows()) << "MODE/VERSION unreadable";
  SetUp();
  BatteryMonitor::millivolts = {0, 3900};
  EXPECT_FALSE(x4c_timer_wake::batteryAllows()) << "a failed VCELL read";
  SetUp();
  BatteryMonitor::millivolts = {3700, 3702};
  EXPECT_FALSE(x4c_timer_wake::batteryAllows()) << "below 3,740 mV";
  SetUp();
  BoardConfig::ACTIVE.batteryGauge.gaugeType = BoardConfig::GaugeType::Bq27220;
  EXPECT_FALSE(x4c_timer_wake::batteryAllows()) << "not the CW2017 this code reads";
  EXPECT_TRUE(Wire.transactions.empty());
}

TEST_F(X4cTimerWake, OnlyADeepSleepTimerResetIsATimerWake) {
  hostResetReason = ESP_RST_DEEPSLEEP;
  hostWakeCause = ESP_SLEEP_WAKEUP_TIMER;
  EXPECT_TRUE(x4c_timer_wake::isTimerWakeReset());
  hostWakeCause = ESP_SLEEP_WAKEUP_EXT1;
  EXPECT_FALSE(x4c_timer_wake::isTimerWakeReset()) << "power button";
  hostResetReason = ESP_RST_POWERON;
  hostWakeCause = ESP_SLEEP_WAKEUP_TIMER;
  EXPECT_FALSE(x4c_timer_wake::isTimerWakeReset()) << "cold boot";
  hostResetReason = ESP_RST_SW;
  EXPECT_FALSE(x4c_timer_wake::isTimerWakeReset()) << "restart";
  EXPECT_TRUE(x4cEvents.empty()) << "no GPIO or I2C to decide";
}

}  // namespace
