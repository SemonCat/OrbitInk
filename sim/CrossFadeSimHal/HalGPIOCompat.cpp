// Owned simulator adapter: the timer-aware wake reason. See sim/CrossFadeSimHal/HalGPIO.h.

#include <HalGPIO.h>

#include <cstdlib>
#include <cstring>

// This file needs the simulator's own definition, not the firmware-facing alias.
#undef getWakeupReason

HalGPIO::WakeupReason HalGPIO::crossfadeWakeupReason() const {
  // Resolved once per process and returned on every call, like the device's stable reset cause.
  // The simulator's own getter consumes its power-button marker (it unsets the env), so
  // calling it again would answer Other: setup() asks several times (timer check, X4C recovery,
  // the wake switch), and only the first caller would otherwise see PowerButton.
  static const WakeupReason reason = [this] {
    // Set by HalPowerManagerCompat.cpp right before an accelerated timer relaunch.
    const char* value = std::getenv("CROSSFADE_SIM_TIMER_WAKE");
    const bool timerWake = value && std::strcmp(value, "1") == 0;
    unsetenv("CROSSFADE_SIM_TIMER_WAKE");
    // The relaunch went through rebootAsPowerWake(); a timer wake consumes its power-button marker
    // too, so it can never surface as a PowerButton reason in this process.
    const WakeupReason simulated = getWakeupReason();
    return timerWake ? WakeupReason::Timer : simulated;
  }();
  return reason;
}
