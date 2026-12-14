#pragma once

namespace BatteryDiagnostics {
// Main task only. No-op outside physical X3; creates no tasks or wake timers.
void begin();
void poll(bool usbProxyChanged);
void beforeSleep();
// A capacity load holds the gauge (CONFIG UPDATE or its sealed readback).
bool gaugeBusy();
}  // namespace BatteryDiagnostics
