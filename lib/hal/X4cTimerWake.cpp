#include "X4cTimerWake.h"

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <I2cBusLock.h>
#include <Logging.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_system.h>

namespace x4c_timer_wake {
namespace {
// CW2017 registers (the SDK's BatteryMonitor.cpp map): read here, never written.
constexpr uint8_t REG_VERSION = 0x00;
constexpr uint8_t REG_MODE = 0x08;

// One register read on the gauge's bus: address, register, repeated start, one byte. The single
// write() is the register pointer of a read transaction; no register value is ever sent.
bool readRegister(const uint8_t reg, uint8_t& out) {
  const auto& g = BoardConfig::ACTIVE.batteryGauge;
  // X4C: CW2017 at 0x63 on Wire (src/platform/X4cBoardContract.cpp). Anything else: not read.
  if (g.gaugeType != BoardConfig::GaugeType::Cw2017 || g.gaugeAddr == 0 || g.i2cBus != 0) return false;
  const freeink::I2cBusLock busLock;
  Wire.beginTransmission(g.gaugeAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(g.gaugeAddr, static_cast<uint8_t>(1), static_cast<uint8_t>(true)) < 1) return false;
  out = static_cast<uint8_t>(Wire.read());
  return true;
}
}  // namespace

void keepSleepPinsForTimerWake() {
  HeldPin pins[MAX_HELD_PINS];
  const uint8_t n = heldPins(BoardConfig::ACTIVE, pins);
  for (uint8_t i = 0; i < n; ++i) {
    const auto g = static_cast<gpio_num_t>(pins[i].pin);
    gpio_set_level(g, pins[i].level);  // output register first: the hold still drives the pad
    pinMode(pins[i].pin, OUTPUT);
    digitalWrite(pins[i].pin, pins[i].level);
    gpio_hold_dis(g);  // the pad now follows the same level, with no gap
  }
}

timer_wake::X4cGaugeReading readGauge() {
  static const BatteryMonitor battery;  // the SDK's own bus bring-up (ensureWire) on first read
  timer_wake::X4cGaugeReading r;
  r.firstMv = battery.readMillivolts();
  r.modeRead = readRegister(REG_MODE, r.mode);
  r.versionRead = readRegister(REG_VERSION, r.version);
  delay(5);
  r.secondMv = battery.readMillivolts();
  return r;
}

bool batteryAllows() {
  const auto r = readGauge();
  const bool allowed = timer_wake::x4cBatteryAllows(r);
  LOG_INF("PWR", "X4C gauge mode=%02x%s version=%02x%s %u/%u mV: unattended work %s", r.mode,
          r.modeRead ? "" : "(unread)", r.version, r.versionRead ? "" : "(unread)", static_cast<unsigned>(r.firstMv),
          static_cast<unsigned>(r.secondMv), allowed ? "allowed" : "refused");
  return allowed;
}

bool isTimerWakeReset() {
  return esp_reset_reason() == ESP_RST_DEEPSLEEP && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
}

}  // namespace x4c_timer_wake

#endif
