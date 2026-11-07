#pragma once
#include <cstdint>
struct FakeClock {
  bool known = false;
  bool getEpochSeconds(uint64_t& out) {
    if (!known) return false;
    out = 1794000000;
    return true;
  }
};
inline FakeClock halClock;
