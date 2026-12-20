#pragma once

#include <cstdint>

// Which boards may arm a deep-sleep timer wake, and the X4C battery rule for unattended work.
// Pure and host-tested (test/reading_sync_mode); HalPowerManager.cpp supplies the target and the
// two gauge readings.
//
//   X3   ESP32-C3, BQ27220. Deep sleep keeps the MCU powered; X3BatteryGuard gates the timer.
//   X4C  ESP32-S3 X4 Classic, CW2017. Deep sleep with ext1 power-key wake; the SDK's
//        PowerManager::armWakeOnPins()/deepSleep() never disable another wake source, so a timer
//        armed before deepSleepUntilPowerButton() stays armed. Gated by x4cBatteryAllows() below.
//        A timer wake keeps the panel rail (GPIO1), panel RESET and SD enable at the levels the
//        sleep held them at, without a gap (x4c_timer_wake::keepSleepPinsForTimerWake()).
//   Other  The C3 X4 (and anything else): on battery its GPIO13 latch cuts the MCU in "sleep", so a
//        timer can never fire. Never armed, as before.
namespace timer_wake {

enum class Target : uint8_t { X3, X4C, Other };

constexpr bool supported(const Target target) { return target == Target::X3 || target == Target::X4C; }

// X4C: one fresh read-only look at the CW2017 (x4c_timer_wake::readGauge(), lib/hal/X4cTimerWake.h):
// VCELL (registers 0x02/0x03) twice through BatteryMonitor::readMillivolts(), and between them MODE
// (0x08) and VERSION (0x00) read directly. No profile upload, mode write or reset, unlike
// BatteryMonitor::readPercentageChecked(), whose first call per boot may rewrite the battery
// profile and restart the gauge. The CW2017's SoC uses the X4 Pro's profile and is not trusted for
// the X4 Classic's 920 mAh cell, so only voltage decides, and only from a gauge that is running:
// a sleeping or restarting gauge can hold a stale VCELL. A failed read is 0 mV / not read. Both
// voltages must be plausible, agree, and the lower one must be at least the SDK curve's 20 % notch
// at rest (3,740 mV). Anything else is "unknown or low": no radio, no timer. Nothing is cached.
constexpr uint16_t X4C_MIN_PLAUSIBLE_MV = 3000;
constexpr uint16_t X4C_MAX_PLAUSIBLE_MV = 4400;
constexpr uint16_t X4C_UNATTENDED_MIN_MV = 3740;
constexpr uint16_t X4C_MAX_SPREAD_MV = 60;
// CW2017 register values the SDK itself requires before trusting a reading (BatteryMonitor.cpp
// readGaugeSoc(): MODE normal, VERSION 0x0D/0x0F).
constexpr uint8_t CW2017_MODE_NORMAL = 0x00;
constexpr bool cw2017VersionRunning(const uint8_t version) { return (version & 0xFD) == 0x0D; }

struct X4cGaugeReading {
  uint16_t firstMv = 0;
  uint16_t secondMv = 0;
  bool modeRead = false;
  uint8_t mode = 0xFF;
  bool versionRead = false;
  uint8_t version = 0;
};

constexpr bool x4cGaugeRunning(const X4cGaugeReading& r) {
  return r.modeRead && r.mode == CW2017_MODE_NORMAL && r.versionRead && cw2017VersionRunning(r.version);
}

constexpr bool x4cBatteryAllows(const uint16_t first, const uint16_t second) {
  const uint16_t low = first < second ? first : second;
  const uint16_t high = first < second ? second : first;
  return low >= X4C_MIN_PLAUSIBLE_MV && high <= X4C_MAX_PLAUSIBLE_MV && high - low <= X4C_MAX_SPREAD_MV &&
         low >= X4C_UNATTENDED_MIN_MV;
}

constexpr bool x4cBatteryAllows(const X4cGaugeReading& r) {
  return x4cGaugeRunning(r) && x4cBatteryAllows(r.firstMv, r.secondMv);
}

// The delay startDeepSleep() actually arms. `x3Gated` is X3BatteryGuard::gateTimer()'s answer
// (only consulted on the X3), `x4cBattery` the X4C check (only on the X4C).
constexpr uint64_t armedDelay(const Target target, const uint64_t requested, const uint64_t x3Gated,
                              const bool x4cBattery) {
  if (requested == 0 || !supported(target)) return 0;
  if (target == Target::X3) return x3Gated;
  return x4cBattery ? requested : 0;
}

}  // namespace timer_wake
