#pragma once
#include "X4cStubLog.h"
constexpr int OUTPUT = 3, HIGH = 1, LOW = 0;
inline void pinMode(int pin, int mode) { x4cEvents.push_back({"pinMode", pin, mode}); }
inline void digitalWrite(int pin, int level) { x4cEvents.push_back({"write", pin, level}); }
inline void delay(unsigned long) {}
