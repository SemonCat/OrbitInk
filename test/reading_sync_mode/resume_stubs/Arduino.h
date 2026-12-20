#pragma once
#include <cstdint>
inline unsigned long testResumeMillis = 0;
inline unsigned long millis() { return testResumeMillis; }
inline void delay(unsigned long ms) { testResumeMillis += ms; }
struct HostEsp {
  uint32_t freeHeap = 120000, largest = 60000;
  uint32_t getFreeHeap() const { return freeHeap; }
  uint32_t getMaxAllocHeap() const { return largest; }
};
inline HostEsp ESP;
