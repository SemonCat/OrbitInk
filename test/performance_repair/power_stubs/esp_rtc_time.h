#pragma once
#include <cstdint>
// Host stand-in: the RTC counter is not modelled in this suite.
inline uint64_t esp_rtc_get_time_us() { return 0; }
