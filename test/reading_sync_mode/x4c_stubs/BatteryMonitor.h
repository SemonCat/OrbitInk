#pragma once
#include <cstdint>
#include <deque>
#include "X4cStubLog.h"
// Scripted VCELL readings (0 = the SDK's failed read).
class BatteryMonitor {
 public:
  inline static std::deque<uint16_t> millivolts;
  uint16_t readMillivolts() const {
    x4cEvents.push_back({"vcell", 0, 0});
    if (millivolts.empty()) return 0;
    const uint16_t mv = millivolts.front();
    millivolts.pop_front();
    return mv;
  }
};
