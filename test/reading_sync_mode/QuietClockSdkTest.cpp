// The clock the quiet hours trust, through the real drivers: each SDK's Rtc.cpp (freeink-sdk for the
// X3's DS3231, freeink-sdk-x4c for the X4 Classic's BM8563/PCF8563) under the real lib/hal/HalClock.cpp
// and SyncQuietHours.cpp, over a register-level I2C stand-in. Built twice (QUIET_CLOCK_SDK_X4C=0/1).
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "BoardConfig.h"
#include "CrossPointSettings.h"
#include "HalClock.h"
#include "ProgressSyncReceipt.h"
#include "ProgressSyncSchedule.h"
#include "SyncQuietHours.h"
#include "WiFi.h"
#include "Wire.h"

namespace ProgressSyncReceipt {
Quiet noted = Quiet::None;
void noteQuiet(Quiet quiet) { noted = quiet; }
}  // namespace ProgressSyncReceipt

namespace {
using namespace ProgressSyncSchedule;

std::string source(const std::string& path) {
  std::ifstream file(std::string(REPO_ROOT) + path);
  std::ostringstream out;
  out << file.rdbuf();
  return out.str();
}

uint8_t bcd(int v) { return static_cast<uint8_t>((v / 10) << 4 | (v % 10)); }

#if QUIET_CLOCK_SDK_X4C
const char* const SDK = "/freeink-sdk-x4c";
const char* const PROFILE = "constexpr BoardProfile XTEINK_X4_CLASSIC = {";
const char* const SENSORS = "{39, 38, 400000, 0x51, 0, 0x6B, 0, RtcType::Pcf8563, ImuType::Qmi8658}";
const char* const DEVICE = "FREEINK_DEVICE_X4CLASSIC";
constexpr uint8_t ADDR = 0x51;
// PCF8563 / BM8563: seconds (bit 7 VL: the oscillator stopped) .. years from register 0x02.
void setTime(int y, int mo, int d, int h, int mi, int s, bool stopped = false) {
  Wire.regs[0x02] = static_cast<uint8_t>(bcd(s) | (stopped ? 0x80 : 0));
  Wire.regs[0x03] = bcd(mi);
  Wire.regs[0x04] = bcd(h);
  Wire.regs[0x05] = bcd(d);
  Wire.regs[0x06] = 0;
  Wire.regs[0x07] = bcd(mo);  // century bit clear: 20xx
  Wire.regs[0x08] = bcd(y % 100);
}
#else
const char* const SDK = "/freeink-sdk";
const char* const PROFILE = "constexpr BoardProfile XTEINK_X3 = {";
const char* const SENSORS = "{20, 0, 400000, 0x68, 0, 0x6B, 0, RtcType::Ds3231, ImuType::Qmi8658}";
const char* const DEVICE = "FREEINK_DEVICE_X3";
constexpr uint8_t ADDR = 0x68;
// DS3231: seconds .. years from register 0x00 (24-hour), status 0x0F bit 7 OSF (oscillator stopped).
void setTime(int y, int mo, int d, int h, int mi, int s, bool stopped = false) {
  Wire.regs[0x00] = bcd(s);
  Wire.regs[0x01] = bcd(mi);
  Wire.regs[0x02] = bcd(h);
  Wire.regs[0x03] = 1;
  Wire.regs[0x04] = bcd(d);
  Wire.regs[0x05] = bcd(mo);
  Wire.regs[0x06] = bcd(y % 100);
  Wire.regs[0x0F] = stopped ? 0x80 : 0x00;
}
#endif

class QuietClockSdk : public ::testing::Test {
 protected:
  void SetUp() override {
    Wire = TwoWire{};
    Wire.device = ADDR;
    SETTINGS = {};
    SETTINGS.readingSyncMode = Aggressive;
    SETTINGS.aggressiveQuietHours = 1;
    SETTINGS.clockUtcOffsetQ = 80;  // UTC+8
    ProgressSyncReceipt::noted = ProgressSyncReceipt::Quiet::None;
    WiFi.statusCalls = 0;
  }
};

TEST_F(QuietClockSdk, TheBoardHasThisRtcInItsSdkProfileAndTheDriverIsCompiledIn) {
  const auto config = source(std::string(SDK) + "/libs/hardware/BoardConfig/include/BoardConfig.h");
  const auto profile = config.find(PROFILE);
  ASSERT_NE(profile, std::string::npos);
  const auto end = config.find("};", config.find(SENSORS, profile));
  const auto sensors = config.find(SENSORS, profile);
  ASSERT_NE(sensors, std::string::npos) << SENSORS;
  EXPECT_LT(sensors, end);
  EXPECT_EQ(config.find("constexpr BoardProfile", profile + 1) > sensors, true) << "inside that profile";
  const auto cap = config.substr(config.find("#ifndef FREEINK_CAP_RTC"), 400);
  EXPECT_NE(cap.find(DEVICE), std::string::npos) << "the Rtc driver is built for this board";
  // The stand-in BoardConfig used here carries the same address and chip.
  EXPECT_EQ(BoardConfig::ACTIVE.sensors.rtcAddr, ADDR);
  // Each driver refuses a stopped oscillator, so "trusted" means the chip says its time is valid.
  const auto rtc = source(std::string(SDK) + "/libs/hardware/Rtc/src/Rtc.cpp");
#if QUIET_CLOCK_SDK_X4C
  EXPECT_NE(rtc.find("if (raw[0] & PCF8563_VL_FLAG) return false;"), std::string::npos);
#else
  EXPECT_NE(rtc.find("(status & DS3231_STATUS_OSF)) return false;"), std::string::npos);
#endif
}

TEST_F(QuietClockSdk, ARunningClockGivesTheLocalTimeTheStatusBarShows) {
  setTime(2026, 12, 20, 19, 0, 0);  // 19:00 UTC = 03:00 at UTC+8
  halClock.begin();
  ASSERT_TRUE(halClock.isAvailable());
  const auto clock = SyncQuietHours::readClock();
  EXPECT_TRUE(clock.trusted);
  EXPECT_EQ(clock.utcSeconds, 1797724800ULL + 19 * 3600);
  EXPECT_EQ(localSecondOfDay(clock.utcSeconds, clock.offsetQ), 3U * 3600U);
  char shown[8];
  ASSERT_TRUE(halClock.formatTime(shown, sizeof(shown), SETTINGS.clockUtcOffsetQ));
  EXPECT_STREQ(shown, "03:00") << "the window follows the clock the user sees";
}

TEST_F(QuietClockSdk, TheTimerWakeReadsTheChipOnBothBoundarySeconds) {
  setTime(2026, 12, 20, 17, 59, 59);  // 01:59:59 local
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::Run);
  setTime(2026, 12, 20, 18, 0, 0);  // 02:00:00
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::InsideHours);
  setTime(2026, 12, 20, 23, 59, 59);  // 07:59:59
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::InsideHours);
  setTime(2026, 12, 21, 0, 0, 0);  // 08:00:00, across the UTC date change
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::Run);
  EXPECT_EQ(WiFi.statusCalls, 0) << "never a time-sync connection";
}

TEST_F(QuietClockSdk, AStoppedOscillatorANeverSetDateOrAMissingChipIsNoClock) {
  setTime(2026, 12, 20, 19, 0, 0, /*stopped=*/true);
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::NoClock) << "oscillator-stop flag";
  EXPECT_EQ(ProgressSyncReceipt::noted, ProgressSyncReceipt::Quiet::NoClock);
  setTime(2000, 1, 1, 3, 0, 0);
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::NoClock) << "a chip that was never set";
  setTime(2026, 12, 20, 19, 0, 0);
  Wire.device = 0x00;  // nothing answers at the RTC's address
  EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::NoClock);
  EXPECT_FALSE(halClock.isAvailable());
  EXPECT_EQ(WiFi.statusCalls, 0);
}

TEST_F(QuietClockSdk, OtherModesNeverTouchTheBus) {
  setTime(2026, 12, 20, 19, 0, 0);
  for (const auto& [mode, quiet] : {std::pair<uint8_t, uint8_t>{Saver, 1}, {Smart, 1}, {Aggressive, 0}}) {
    SETTINGS.readingSyncMode = mode;
    SETTINGS.aggressiveQuietHours = quiet;
    Wire.transactions = 0;
    EXPECT_EQ(SyncQuietHours::checkTimerWake().wake, QuietWake::Run);
    EXPECT_EQ(SyncQuietHours::sleepDelayMicros(3600ULL * 1000000ULL), 3600ULL * 1000000ULL);
    EXPECT_EQ(Wire.transactions, 0) << int(mode) << "/" << int(quiet);
  }
}

}  // namespace
