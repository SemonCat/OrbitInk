#pragma once

#include <cstdint>

// Boot classification shared by HalGPIO::getWakeupReason() (pure; host-tested in
// test/wakeup_policy). The caller maps ESP-IDF's esp_reset_reason()/esp_sleep_get_wakeup_cause()
// onto these enums and supplies USB presence lazily, so a timer wake never touches the I2C gauge.
namespace wakeup_policy {

enum class Reset : uint8_t { PowerOn, DeepSleep, Unknown, Other };
enum class Cause : uint8_t { Undefined, Timer, Gpio, Ext1, Other };
enum class Reason : uint8_t { PowerButton, AfterFlash, AfterUSBPower, Other, Timer };

// `coldBootImpliesPowerButton`: true on the C3 Xteink X3/X4, whose power button energizes the rail
// until firmware latches it, so a power-on reset without USB can only be a still-held button. False
// on the X4C: it sleeps in ESP32 deep sleep (button wake = a DEEPSLEEP reset) and has no USB-detect
// pin -- USB presence is inferred from the CW2017/GPIO21 STAT line, which reads "not charging" at
// full charge -- so a power-on reset must boot rather than demand a button hold and go back to
// sleep. Same rule as CrossPoint 2.0.0 HalGPIO::coldBootImpliesPowerButton().
template <typename UsbFn>
Reason classify(const Reset reset, const Cause cause, const bool coldBootImpliesPowerButton, UsbFn&& usbConnected) {
  if (reset == Reset::DeepSleep && cause == Cause::Timer) return Reason::Timer;
  const bool usb = usbConnected();
  if (reset == Reset::DeepSleep && (cause == Cause::Gpio || cause == Cause::Ext1)) return Reason::PowerButton;
  if (cause == Cause::Undefined && reset == Reset::PowerOn && !usb && coldBootImpliesPowerButton) {
    return Reason::PowerButton;
  }
  if (cause == Cause::Undefined && reset == Reset::Unknown && usb) return Reason::AfterFlash;
  if (cause == Cause::Undefined && reset == Reset::PowerOn && usb) return Reason::AfterUSBPower;
  return Reason::Other;
}

// A wake the power button raised from the firmware's own deep sleep: the reset says DEEPSLEEP and
// the wake source is the button's GPIO. Unlike classify(), a cold power-on (the C3 X3/X4 latch
// path), a flash, USB power, a timer or an unknown reset never counts, so a caller can keep its
// cautious handling for every boot it cannot place. main.cpp's X3 boot-key settle reads it.
constexpr bool deepSleepButtonWake(const Reset reset, const Cause cause) {
  return reset == Reset::DeepSleep && (cause == Cause::Gpio || cause == Cause::Ext1);
}

}  // namespace wakeup_policy
