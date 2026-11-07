#pragma once
#include <cstdint>
inline int esp_reset_reason() { return 8; }
inline uint32_t esp_random() { return 0x12345678; }
