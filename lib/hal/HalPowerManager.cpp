#include "HalPowerManager.h"

#include <BoardConfig.h>
#include <Logging.h>
#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE
#include <PerfTrace.h>
#endif
#include <PowerManager.h>
#include <WiFi.h>
#include <esp_rtc_time.h>
#include <esp_sleep.h>
#include <soc/soc_caps.h>

#include <cassert>

#include "HalGPIO.h"
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
#include "HalStorage.h"
#endif
#include "TimerWakePolicy.h"
#include "X3Battery.h"
#include "X3BatteryGuard.h"

HalPowerManager powerManager;  // Singleton instance

namespace {
// RTC_DATA_ATTR is reinitialized (to 0) by every boot except a deep-sleep wake.
RTC_DATA_ATTR uint64_t rtcArmedTimerDelayMicros = 0;
RTC_DATA_ATTR uint32_t rtcSleepCycles = 0;
RTC_DATA_ATTR uint64_t rtcWords[HalPowerManager::RETAINED_WORDS] = {};
}  // namespace

uint64_t HalPowerManager::retainedWord(const uint8_t slot) { return slot < RETAINED_WORDS ? rtcWords[slot] : 0; }
void HalPowerManager::setRetainedWord(const uint8_t slot, const uint64_t value) {
  if (slot < RETAINED_WORDS) rtcWords[slot] = value;
}
uint64_t HalPowerManager::rtcClockMicros() { return esp_rtc_get_time_us(); }

bool HalPowerManager::unattendedBatteryCheck() {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // Read-only: CW2017 VCELL only (timer_wake::x4cBatteryAllows), two fresh reads, nothing cached.
  static const BatteryMonitor battery;
  const uint16_t first = battery.readMillivolts();
  delay(5);
  const uint16_t second = battery.readMillivolts();
  const bool allowed = timer_wake::x4cBatteryAllows(first, second);
  LOG_INF("PWR", "X4C battery %u/%u mV: unattended work %s", static_cast<unsigned>(first),
          static_cast<unsigned>(second), allowed ? "allowed" : "refused");
  return allowed;
#else
  return true;  // X3: X3BatteryGuard decides (LowBatteryGuard, gateTimer)
#endif
}

timer_wake::Target HalPowerManager::timerTarget(const HalGPIO& gpio) {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  (void)gpio;
  return timer_wake::Target::X4C;
#else
  return gpio.deviceIsX3() ? timer_wake::Target::X3 : timer_wake::Target::Other;
#endif
}

uint64_t HalPowerManager::retainedTimerDelayMicros() { return rtcArmedTimerDelayMicros; }
uint32_t HalPowerManager::retainedSleepCycles() { return rtcSleepCycles; }

void HalPowerManager::begin() {
  if (BoardConfig::ACTIVE.batteryAdc >= 0) {
    pinMode(BoardConfig::ACTIVE.batteryAdc, INPUT);
  }
  normalFreq = getCpuFrequencyMhz();
  modeMutex = xSemaphoreCreateMutex();
  assert(modeMutex != nullptr);
}

void HalPowerManager::setPowerSaving(bool enabled) {
  if (normalFreq <= 0 || !modeMutex) return;
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  updateFrequency(enabled);
  xSemaphoreGive(modeMutex);
}

void HalPowerManager::updateFrequency(bool idle) {
  bool protectedWork = false;
  for (auto* lock = locks; lock; lock = lock->next) {
    if (busyDepth == 0 || lock->owner != busyTask) protectedWork = true;
  }
  const bool enabled = (idle || busyDepth > 0) && !protectedWork && WiFi.getMode() == WIFI_MODE_NULL;
  if (enabled && !isLowPower) {
    LOG_DBG("PWR", "Going to low-power mode");
    if (!setCpuFrequencyMhz(LOW_POWER_FREQ)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", LOW_POWER_FREQ);
      return;
    }
    isLowPower = true;

  } else if (!enabled && isLowPower) {
    LOG_DBG("PWR", "Restoring normal CPU frequency");
    if (!setCpuFrequencyMhz(normalFreq)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", normalFreq);
      return;
    }
    isLowPower = false;
  }

  // Otherwise, no change needed
}

void HalPowerManager::beginDisplayBusyWait() {
#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE
  // The SDK calls this only once a BUSY wait passes ~20 ms, so the trace's busy interval starts that
  // late; display.begin/display.end bracket the whole refresh including SPI transfer.
  PERF_MARK("busy.begin");
#endif
  auto& pm = powerManager;
  if (!pm.modeMutex) return;
  xSemaphoreTake(pm.modeMutex, portMAX_DELAY);
  if (pm.busyDepth++ == 0) pm.busyTask = xTaskGetCurrentTaskHandle();
  pm.updateFrequency(false);
  xSemaphoreGive(pm.modeMutex);
}

void HalPowerManager::endDisplayBusyWait() {
#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE
  PERF_MARK("busy.end");
#endif
  auto& pm = powerManager;
  if (!pm.modeMutex) return;
  xSemaphoreTake(pm.modeMutex, portMAX_DELAY);
  if (pm.busyDepth > 0 && --pm.busyDepth == 0) pm.busyTask = nullptr;
  pm.updateFrequency(false);
  xSemaphoreGive(pm.modeMutex);
}

void HalPowerManager::startDeepSleep(HalGPIO& gpio, uint64_t retryDelayMicros) const {
#ifdef ENABLE_SERIAL_LOG
  // Tear down HWCDC so the host sees a clean disconnect and the peripheral
  // doesn't hold power domains that interfere with USB-powered GPIO wake.
  // logSerial is the raw HWCDC reference; Serial is the MySerialImpl proxy
  // (which doesn't expose end()).
  logSerial.end();
#endif

#if !SOC_PM_SUPPORT_EXT1_WAKEUP
  if (gpio.isXteinkDevice() && !gpio.deviceIsX3()) {
    // X4 GPIO13 is connected to the battery latch MOSFET. Keeping it low powers
    // the MCU off on battery, while the SDK wake source still handles USB power.
    constexpr gpio_num_t GPIO_SPIWP = GPIO_NUM_13;
    gpio_set_direction(GPIO_SPIWP, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_SPIWP, 0);
    gpio_hold_en(GPIO_SPIWP);
  }
#endif

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // X4C: release the SDMMC card first (no SD access follows on this path; startDeepSleep never
  // returns), then the GPIO6 enable is held off by powerDownRailsForSleep() below.
  Storage.prepareForDeepSleep();
  // X4C: hold the GPIO1 master peripheral/panel rail (power.latch0) HIGH through deep sleep.
  // PowerManager::deepSleep() isolates every pad (esp_sleep_config_gpio_isolate), so an unheld
  // latch floats: the panel rail drops while the SDK still holds display RESET HIGH (it assumes a
  // powered panel, display.powerEnable is unassigned), back-powering the controller. Same fix as
  // CrossPoint 2.0.0 (crosspoint-reader#3215). hold_dis first: a held pad ignores the drive.
  for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
    if (pin < 0) continue;
    const auto g = static_cast<gpio_num_t>(pin);
    gpio_hold_dis(g);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
    gpio_hold_en(g);
  }
#endif

  // Cut the gated peripheral rails (touch/SD/EPD on boards like the Sticky) and
  // hold the enables off through deep sleep — otherwise the GT911 and SD card
  // stay powered all through "off" and drain the battery. No-op on boards with
  // no switched rails (X4/X3). Trade-off: no touch-to-wake; wake is the power
  // button. Must run after display.deepSleep() so the panel controller gets its
  // deep-sleep command while its rail is still up (enterDeepSleep() in main.cpp
  // guarantees that ordering).
  freeink::PowerManager::powerDownRailsForSleep();

  // The SDK adds button wake without clearing other wake sources. Explicitly
  // remove any old timer when all progress has been confirmed. The C3 X4 cuts MCU
  // power on battery, so only the X3 and the X4C arm a timer (timer_wake::Target).
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  rtcArmedTimerDelayMicros = 0;
  // Every sleep (interactive, rejected/USB boot, headless, retained re-arm) passes here. X3: TDA,
  // SYSDWN, FD or an untrusted gauge arms no timer. X4C: a fresh read-only CW2017 voltage check
  // that is low, implausible or unreadable arms none. Button wake stays either way.
  const timer_wake::Target target = timerTarget(gpio);
  if (gpio.deviceIsX3()) retryDelayMicros = X3BatteryGuard::gateTimer(retryDelayMicros);
  retryDelayMicros = timer_wake::armedDelay(
      target, retryDelayMicros, retryDelayMicros,
      target == timer_wake::Target::X4C && retryDelayMicros != 0 && unattendedBatteryCheck());
  if (timer_wake::supported(target) && retryDelayMicros != 0 &&
      esp_sleep_enable_timer_wakeup(retryDelayMicros) == ESP_OK) {
    rtcArmedTimerDelayMicros = retryDelayMicros;
  }
  rtcSleepCycles++;

  // Waits for the power button to be physically released (so holding it doesn't
  // immediately wake the device again), then arms the wake source and sleeps.
  freeink::PowerManager::deepSleepUntilPowerButton();
}

uint16_t HalPowerManager::getBatteryPercentage() const {
  // X3 is sampled on main, never from rendering or SD/logging callbacks.
  // Its raw SOC is validated before publication, bypassing the SDK's clamp.
  if (BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3) return X3Battery::percentage();
  static const BatteryMonitor battery;
  if (BoardConfig::ACTIVE.batteryGauge.gaugeAddr != 0) {
    const unsigned long now = millis();
    if (_batteryLastPollMs != 0 && (now - _batteryLastPollMs) < BATTERY_POLL_MS) {
      return _batteryCachedPercent;
    }

    _batteryLastPollMs = now;
    uint16_t percent = 0;
    if (!battery.readPercentageChecked(percent)) {
      return _batteryCachedPercent;
    }
    _batteryCachedPercent = percent;
    return _batteryCachedPercent;
  }

  // smooth the battery %.
  if (_batteryCachedPercent == 0) {
    _batteryCachedPercent = 10 * battery.readPercentage();
  } else {
    _batteryCachedPercent = (_batteryCachedPercent * 9 + battery.readPercentage() * 10) / 10;
  }
  return _batteryCachedPercent / 10;
}

HalPowerManager::Lock::Lock() {
  owner = xTaskGetCurrentTaskHandle();
  xSemaphoreTake(powerManager.modeMutex, portMAX_DELAY);
  next = powerManager.locks;
  powerManager.locks = this;
  powerManager.updateFrequency(false);
  xSemaphoreGive(powerManager.modeMutex);
}

HalPowerManager::Lock::~Lock() {
  xSemaphoreTake(powerManager.modeMutex, portMAX_DELAY);
  auto** link = &powerManager.locks;
  while (*link && *link != this) link = &(*link)->next;
  if (*link) *link = next;
  powerManager.updateFrequency(false);
  xSemaphoreGive(powerManager.modeMutex);
}
