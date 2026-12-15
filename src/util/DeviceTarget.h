#pragma once

#include <HalGPIO.h>

// Build-target identity for app code. Kept out of HalGPIO's interface on purpose: the native
// simulator replaces HalGPIO wholesale (crosspoint-simulator), so app code may only rely on the
// members both HALs share (deviceIsX3()).
namespace device_target {

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
inline constexpr bool X4C = true;
#else
inline constexpr bool X4C = false;
#endif

// Short hardware name for logs, the web status page and the default device name.
inline const char* name() { return X4C ? "X4C" : gpio.deviceIsX3() ? "X3" : "X4"; }

// Stock BookOrbit thumbnails (400x600, often progressive JPEG, routinely > 96 KiB): admitted on the
// X3, where they were proven, and on the X4C, whose ESP32-S3 has more internal RAM than the X3's C3
// plus 8 MB PSRAM. The combined C3 X4 build keeps the 96 KiB baseline-JPEG/PNG limit.
inline bool supportsStockBookOrbitThumbnails() { return X4C || gpio.deviceIsX3(); }

}  // namespace device_target
