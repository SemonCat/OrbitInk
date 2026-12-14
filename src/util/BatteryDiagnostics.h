#pragma once

namespace BatteryDiagnostics {
// Main task only. No-op outside physical X3; creates no tasks or wake timers.
void begin();
void poll(bool usbProxyChanged);
void beforeSleep();
// A capacity load holds the gauge (CONFIG UPDATE or its sealed readback).
bool gaugeBusy();
// Closes an active capacity load (exit, seal, readback): gauge I/O only, no SD.
// Takes RenderLock only when a load is active, which never happens headless.
void closeGauge();
}  // namespace BatteryDiagnostics
