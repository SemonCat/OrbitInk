#pragma once
#include <cstdint>
#include "esp_timer.h"
inline void delay(uint32_t ms) { testMillis += ms; }
inline void delayMicroseconds(uint32_t) {}
