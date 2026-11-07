#pragma once
#include <cstdint>
class HalPowerManager {
 public:
  static uint32_t retainedSleepCycles() { return 3; }
};
