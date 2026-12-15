#pragma once

#include <BlePageTurner.h>

// Firmware side of the Bluetooth page turner (lib/BlePageTurner): settings persistence, the
// boot-time controller memory decision, the main-loop scene and the radio/Wi-Fi/sleep arbitration.
namespace pageturner {

// Loads /.crosspoint/ble-page-turner.json and hands the module its host. Call once in setup(),
// after the SD card and settings are up.
void begin();
// Once per main-loop pass, after gpio.update(). Queues a delivered press as a one-loop page-turn
// button frame (MappedInputManager) and returns true when one was delivered (user activity).
bool tick();

// Every Wi-Fi start goes through here first: the radio is stopped and kept off while Wi-Fi runs.
// False when the radio did not stop in time; the caller then must not start Wi-Fi.
bool prepareForWifi();
// Same hold, without waiting: the radio's stop is started and finishes over the next tick()s.
// For a screen change that waits for it (ScreenChangeGate.h) instead of blocking the main loop.
void prepareForWifiAsync();
// Before deep sleep.
void beforeSleep();
// While true the CPU must stay at full speed (radio up or stopping).
bool holdsCpu();

bleturner::Config& config();
bool saveConfig();
// Enables or disables the page turner and records the boot-time memory decision for the next
// boot. True when the radio can be used in this boot without a restart.
bool setEnabled(bool enabled);
// Whether this boot reserved the BT controller memory (decided before setup() from NVS).
bool memoryReservedThisBoot();

}  // namespace pageturner
