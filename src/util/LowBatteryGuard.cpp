#include "LowBatteryGuard.h"

#ifndef SIMULATOR
#include <Arduino.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <X3BatteryGuard.h>

#include "BatteryDiagnostics.h"
#include "activities/RenderLock.h"

namespace LowBatteryGuard {
namespace {
using X3BatteryGuard::Level;
bool polled = false;
uint32_t lastPoll = 0;
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
// X4C timer wake only: the fresh read-only CW2017 check of this headless run (checkTimerWake(), again
// after the sync in recheck()). A timer wake never becomes an interactive boot, so this never
// outlives the run it was read for; interactive boots keep the X4C's ungated behaviour.
bool timerWake = false;
bool timerWakeBatteryOk = true;
#endif

const char* name(Level level) {
  switch (level) {
    case Level::Normal:
      return "normal";
    case Level::Low:
      return "low";
    case Level::Critical:
      return "critical";
    default:
      return "unknown";
  }
}

void note(const X3BatteryGuard::Assessment& before, const X3BatteryGuard::Assessment& after) {
  if (before.level == after.level && before.trusted == after.trusted) return;
  LOG_INF("BAT", "X3 battery guard %s%s", name(after.level), after.trusted ? "" : " (untrusted reading)");
}
}  // namespace

bool checkAtBoot() {
  if (!gpio.deviceIsX3()) return false;
  // Before any render task exists: no RenderLock needed or available yet.
  const auto before = X3BatteryGuard::current();
  const auto now = X3BatteryGuard::check(true);
  note(before, now);
  polled = true;
  lastPoll = millis();
  return X3BatteryGuard::sleepsNow(now);
}

void checkTimerWake() {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // Before SD, stores, receipt and radio (main.cpp synchronizeProgressHeadlessly()). Low,
  // implausible or unreadable: the wake syncs nothing and arms no new timer.
  timerWake = true;
  timerWakeBatteryOk = HalPowerManager::unattendedBatteryCheck();
#endif
}

void recheck(bool rendering) {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  if (timerWake) timerWakeBatteryOk = HalPowerManager::unattendedBatteryCheck();
#endif
  if (!gpio.deviceIsX3() || BatteryDiagnostics::gaugeBusy()) return;
  const auto before = X3BatteryGuard::current();
  if (!rendering) {
    note(before, X3BatteryGuard::check(false));
    return;
  }
  RenderLock lock(true);
  note(before, X3BatteryGuard::check(false));
}

void pollSoon() { polled = false; }

void poll() {
  if (!gpio.deviceIsX3()) return;
  const auto before = X3BatteryGuard::current();
  const uint32_t now = millis();
  const uint32_t interval = X3BatteryGuard::pollInterval(before);
  if (polled && static_cast<uint32_t>(now - lastPoll) < interval) return;
  // The loader's own CONFIG UPDATE would read as Unknown: keep the assessment
  // it started under (it already required trusted Normal) until it closes.
  if (BatteryDiagnostics::gaugeBusy()) return;
  RenderLock lock(false);
  if (!lock.locked()) return;
  polled = true;
  lastPoll = now;
  note(before, X3BatteryGuard::check(false));
}

bool unattendedAllowed() {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  if (timerWake && !timerWakeBatteryOk) return false;
#endif
  return X3BatteryGuard::allowsUnattended(X3BatteryGuard::current());
}

bool backgroundAllowed() { return unattendedAllowed() && HalPowerManager::unattendedBatteryCheck(); }

bool critical() { return X3BatteryGuard::sleepsNow(X3BatteryGuard::current()); }

bool warning() { return X3BatteryGuard::warns(X3BatteryGuard::current()); }
}  // namespace LowBatteryGuard
#else
namespace LowBatteryGuard {
bool checkAtBoot() { return false; }
void checkTimerWake() {}
void recheck(bool) {}
void poll() {}
void pollSoon() {}
bool unattendedAllowed() { return true; }
bool backgroundAllowed() { return true; }
bool critical() { return false; }
bool warning() { return false; }
}  // namespace LowBatteryGuard
#endif
