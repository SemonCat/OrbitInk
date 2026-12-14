#include "X3BatteryGuard.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <esp_sleep.h>

namespace X3BatteryGuard {
namespace {
// RTC_DATA_ATTR survives deep sleep only: a cold boot starts from Unknown.
RTC_DATA_ATTR uint8_t retainedLevel = static_cast<uint8_t>(Level::Unknown);
RTC_DATA_ATTR uint8_t blindTimerWakes = 0;
bool checked = false;
Assessment last;
X3Battery::CapacityLoader::Outcome bootRecovery = X3Battery::CapacityLoader::Pending;

bool isX3() { return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3; }

Level retained() {
  return retainedLevel <= static_cast<uint8_t>(Level::Critical) ? static_cast<Level>(retainedLevel) : Level::Unknown;
}

X3Battery::Field readRetried(uint8_t reg) {
  X3Battery::Field field;
  for (uint8_t attempt = 0; attempt < READ_ATTEMPTS; ++attempt) {
    field = X3Battery::readRegister(reg);
    if (field.valid()) break;
  }
  return field;
}

Reading read(bool boot) {
  Reading r;
  r.operation = readRetried(0x3A);
  if (boot && r.operation.valid() && (r.operation.raw & CFGUPDATE)) {
    // An interrupted capacity load: exit and seal (no keys or data), then read again.
    bootRecovery = X3Battery::CapacityLoader{}.recover();
    r.operation = readRetried(0x3A);
  }
  // Only an answering, still-initializing gauge is waited for, never a dead bus.
  for (uint32_t waited = 0; boot && r.operation.valid() && !(r.operation.raw & INITCOMP) && waited < INIT_WAIT_MS;
       waited += INIT_POLL_MS) {
    delay(INIT_POLL_MS);
    r.operation = readRetried(0x3A);
  }
  r.status = readRetried(0x0A);
  r.voltage = readRetried(0x08);
  r.current = readRetried(0x0C);
  return r;
}
}  // namespace

Assessment check(bool boot) {
  if (!isX3()) {
    last = {Level::Normal, true, false};
  } else {
    last = assess(read(boot), retained());
    retainedLevel = static_cast<uint8_t>(last.level);
  }
  checked = true;
  return last;
}

Assessment current() {
  if (!isX3()) return {Level::Normal, true, false};
  if (checked) return last;
  Assessment a;
  a.level = retained();
  return a;
}

X3Battery::CapacityLoader::Outcome takeBootRecovery() {
  const auto outcome = bootRecovery;
  bootRecovery = X3Battery::CapacityLoader::Pending;
  return outcome;
}

#ifdef X3_BATTERY_GUARD_HOST_TEST
void hostReset(bool powerOn) {
  checked = false;
  last = {};
  bootRecovery = X3Battery::CapacityLoader::Pending;
  if (powerOn) {
    retainedLevel = static_cast<uint8_t>(Level::Unknown);
    blindTimerWakes = 0;
  }
}
#endif

uint64_t gateTimer(uint64_t requestedMicros) {
  if (!isX3() || requestedMicros == 0) return requestedMicros;
  const Assessment a = current();
  if (allowsUnattended(a)) {
    blindTimerWakes = 0;
    return requestedMicros;
  }
  if (rearmsBlind(a, blindTimerWakes)) {
    ++blindTimerWakes;
    return requestedMicros;
  }
  return 0;
}
}  // namespace X3BatteryGuard
