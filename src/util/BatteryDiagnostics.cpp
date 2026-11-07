#include "BatteryDiagnostics.h"

#ifndef SIMULATOR
#include <BoardConfig.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <esp_app_desc.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>

#include "BatteryDiagnosticRecord.h"
#include "activities/RenderLock.h"

namespace BatteryDiagnostics {
namespace {
// RTC_DATA_ATTR resets on cold/software/panic reset, survives deep sleep only.
RTC_DATA_ATTR bool retainedKnown = false;
RTC_DATA_ATTR uint16_t retainedPercentage = 0;
X3Battery::State state;
Pending pending;
bool enabled = false;
bool polled = false;
bool attemptedWrite = false;
bool writeFailed = false;
uint32_t lastPoll = 0, lastRecord = 0, lastWrite = 0;
uint32_t bootId = 0;
uint16_t requestedEvents = 0;

bool append(const Record& record) {
  if (!Storage.ready() || !Storage.ensureDirectoryExists("/.crosspoint")) return false;
  char line[LINE_BYTES];
  const size_t length = format(record, line, sizeof(line));
  if (!length) return false;
  auto file = Storage.open(CURRENT_PATH, O_WRONLY | O_CREAT | O_APPEND);
  if (!file) return false;
  if (needsRotation(file.fileSize(), length)) {
    if (!file.close()) return false;
    // Never delete the active evidence if rotation fails. A power cut after
    // rename leaves .1 intact and O_CREAT recovers the active file next boot.
    const auto previous = Storage.probePath(PREVIOUS_PATH);
    if (previous == HalStorage::PathStatus::Error ||
        (previous == HalStorage::PathStatus::Present && !Storage.remove(PREVIOUS_PATH)) ||
        !Storage.rename(CURRENT_PATH, PREVIOUS_PATH)) return false;
    file = Storage.open(CURRENT_PATH, O_WRONLY | O_CREAT | O_APPEND);
    if (!file) return false;
  }
  const bool written = file.write(line, length) == length;
  const bool noError = file.getError() == 0;
  return file.close() && written && noError;
}

void flush(bool force = false) {
  if (!pending.ready) return;
  const uint32_t now = millis();
  if (attemptedWrite && !elapsed(now, lastWrite, writeFailed ? RETRY_MS : WRITE_MS) &&
      (!force || writeFailed)) return;
  attemptedWrite = true;
  lastWrite = now;
  writeFailed = !append(pending.record);
  if (!writeFailed) pending.ready = false;
}

void sample(uint16_t requested, bool beforeRenderer = false) {
  const uint32_t now = millis();
  requestedEvents |= requested;
  if (!(requestedEvents & (X3Battery::Boot | X3Battery::Sleep)) &&
      polled && !elapsed(now, lastPoll, POLL_MS)) return;
  Record record;
  {
    // Boot runs before any render task; awake/sleep sampling never waits for
    // a busy render. Keep all Wire reads, including RTC time, in this scope.
    RenderLock lock(false);
    if (!beforeRenderer && !lock.locked()) return;
    polled = true;
    lastPoll = now;
    record.previous = state.known ? state.accepted : -1;
    record.sample.soc = X3Battery::readSoc();
    record.events = state.observe(record.sample.soc) | requestedEvents;
    requestedEvents = 0;
    X3Battery::publish(state);
    retainedKnown = state.known;
    retainedPercentage = state.accepted;
    if (elapsed(now, lastRecord, PERIOD_MS)) record.events |= X3Battery::Periodic;
    if (!record.events) return;
    X3Battery::readDetails(record.sample);
    record.timeKnown = halClock.getEpochSeconds(record.epochSeconds);
  }
  record.accepted = state.known ? state.accepted : -1;
  record.boot = bootId;
  record.cycle = HalPowerManager::retainedSleepCycles();
  record.reset = esp_reset_reason();
  record.wake = esp_sleep_get_wakeup_cause();
  record.uptimeMs = esp_timer_get_time() / 1000;
  snprintf(record.firmware, sizeof(record.firmware), "%.31s", esp_app_get_description()->version);
  lastRecord = now;
  pending.offer(record);
}
}  // namespace

void begin() {
  enabled = gpio.deviceIsX3();
  if (!enabled) return;
  bootId = esp_random();
  state.known = retainedKnown && retainedPercentage <= 100;
  state.accepted = state.known ? retainedPercentage : 0;
  X3Battery::publish(state);
  sample(X3Battery::Boot, true);
  flush();
}

void poll(bool usbProxyChanged) {
  if (!enabled) return;
  sample(usbProxyChanged ? X3Battery::UsbChange : 0);
  flush();
}

void beforeSleep() {
  if (!enabled) return;
  flush(true);
  sample(X3Battery::Sleep);
  flush(true);
}
}  // namespace BatteryDiagnostics
#else
namespace BatteryDiagnostics {
void begin() {}
void poll(bool) {}
void beforeSleep() {}
}  // namespace BatteryDiagnostics
#endif
