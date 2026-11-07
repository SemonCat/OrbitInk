#pragma once
#include <cstdint>
inline uint32_t testMillis = 100;
inline uint32_t millis() { return testMillis; }
inline int64_t esp_timer_get_time() { return static_cast<int64_t>(testMillis) * 1000; }
