#pragma once
#include <cstdint>
// RTC memory words (lib/hal/HalPowerManager.h). A test "power cycle" clears them.
struct HalPowerManager {
  static constexpr uint8_t RETAINED_WORDS = 3;
  inline static uint64_t words[RETAINED_WORDS] = {};
  static uint64_t retainedWord(uint8_t slot) { return slot < RETAINED_WORDS ? words[slot] : 0; }
  static void setRetainedWord(uint8_t slot, uint64_t value) {
    if (slot < RETAINED_WORDS) words[slot] = value;
  }
};
