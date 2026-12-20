#pragma once
#include <cstdint>
#include <cstdio>
// What lib/hal/HalClock.cpp and both SDKs' Rtc.cpp use of Arduino.
inline unsigned long hostMillis = 0;
inline unsigned long millis() { return hostMillis; }
inline void delay(unsigned long ms) { hostMillis += ms; }
inline void configTzTime(const char*, const char*, const char* = nullptr, const char* = nullptr) {}
