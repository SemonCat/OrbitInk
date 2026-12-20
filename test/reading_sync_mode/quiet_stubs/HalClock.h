#pragma once
#include <cstdint>
// lib/hal/HalClock.h as SyncQuietHours.cpp uses it: a present RTC with a settable reading.
struct HostClock {
  bool available = true;  // what begin() finds
  bool valid = true;      // getEpochSeconds(): a running oscillator and a 2024-2099 date
  uint64_t seconds = 0;
  int begins = 0;
  mutable int reads = 0;
  bool begun = false;
  void begin() {
    ++begins;
    begun = true;
  }
  bool isAvailable() const { return begun && available; }
  bool getEpochSeconds(uint64_t& out) const {
    ++reads;
    if (!begun || !available || !valid) return false;
    out = seconds;
    return true;
  }
};
inline HostClock halClock;
