#pragma once

namespace BatteryDiagnostics {
// Main task only. No-op outside physical X3; creates no tasks or wake timers.
void begin();
void poll(bool usbProxyChanged);
void beforeSleep();
}  // namespace BatteryDiagnostics
