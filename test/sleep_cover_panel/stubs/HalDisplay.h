#pragma once

#include <cstdint>

// Host stand-in for lib/hal/HalDisplay.h: the portrait-swapped geometry the legacy cover
// converters read, and the refresh enum other host stubs expect.
struct HalDisplay {
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
  uint16_t width = 800;
  uint16_t height = 480;
  uint16_t getDisplayWidth() const { return width; }
  uint16_t getDisplayHeight() const { return height; }
};

inline HalDisplay display;
