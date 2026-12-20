#pragma once
#include <cstdint>
// lib/hal/HalClock.h as SyncQuietHours.cpp uses it: a present RTC with a settable reading.
struct HostClock {
  bool available = true;  // what begin() finds
  bool valid = true;      // getEpochSeconds(): a running oscillator and a 2024-2099 date
  uint64_t seconds = 0;
  int begins = 0;
  mutable int reads = 0;
  int failFromRead = 0;          // 1-based: this read and later ones fail (0: never)
  mutable uint64_t stepPerRead = 0;  // seconds the clock moves between reads
  bool begun = false;
  void begin() {
    ++begins;
    begun = true;
  }
  bool isAvailable() const { return begun && available; }
  bool getEpochSeconds(uint64_t& out) const {
    ++reads;
    if (!begun || !available || !valid || (failFromRead != 0 && reads >= failFromRead)) return false;
    out = seconds + stepPerRead * static_cast<uint64_t>(reads - 1);
    return true;
  }
};
inline HostClock halClock;
