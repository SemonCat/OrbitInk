#pragma once

#include <cstdint>

#include "TimerWakePolicy.h"

// X4 Classic (ORBITINK_TARGET_X4C) I/O for unattended timer wakes. The decisions are pure
// (TimerWakePolicy.h); this file only reads the CW2017 and hands the pins the sleep held over to
// their drivers. Built into every image but empty outside the X4C target; host-tested in
// test/reading_sync_mode with stubbed GPIO, Wire and BatteryMonitor.
namespace x4c_timer_wake {

// One pin the deep sleep held at a level, and keeps at that level through a timer wake.
struct HeldPin {
  int8_t pin = -1;
  uint8_t level = 0;
};
constexpr uint8_t MAX_HELD_PINS = 4;

// The pins whose sleep hold a headless timer wake must not drop, with the level the sleep held:
// the GPIO1 panel/peripheral rail (power.latch0/1, held HIGH by HalPowerManager::startDeepSleep()),
// the panel RESET (held by the SDK's powerDownRailsForSleep(): LOW with a switched panel rail, else
// HIGH, so the panel stays in the deep-sleep mode the user's sleep commanded) and the SD enable
// (held at its OFF level). Same formulas as the code that held them; unassigned pins are skipped.
template <typename Profile>
constexpr uint8_t heldPins(const Profile& p, HeldPin (&out)[MAX_HELD_PINS]) {
  uint8_t n = 0;
  const auto add = [&](const int8_t pin, const uint8_t level) {
    if (pin >= 0 && n < MAX_HELD_PINS) out[n++] = HeldPin{pin, level};
  };
  add(p.power.latch0, 1);
  add(p.power.latch1, 1);
  add(p.display.rst, p.display.powerEnable >= 0 ? 0 : 1);
  add(p.sd.powerEnable, p.sd.powerActiveHigh ? 0 : 1);
  return n;
}

// Timer wake only, first thing in setup() before BoardConfig::holdPowerRails(): each held pin gets
// its output level set and enabled while the pad hold still drives it, and only then is the hold
// released, so the pad never floats (the SDK's own Picco order in driveReleasingHold()). After this
// holdPowerRails(), SD mount and the next sleep's re-hold find driven outputs at the same level:
// the panel never sees its rail or RESET move, and is never re-initialised by a headless wake.
void keepSleepPinsForTimerWake();

// Reads the CW2017 once (TimerWakePolicy.h, X4cGaugeReading). Read-only, nothing cached.
timer_wake::X4cGaugeReading readGauge();
// readGauge() + timer_wake::x4cBatteryAllows(), logged without any identifying data.
bool batteryAllows();

// The reset is a timer wake from deep sleep. Only the ESP-IDF reset/wake cause: no I2C or GPIO
// (HalGPIO::getWakeupReason() would read the gauge for USB presence on other wakes).
bool isTimerWakeReset();

}  // namespace x4c_timer_wake
