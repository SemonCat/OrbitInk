#pragma once
#include <cstdint>
// The two fields ProgressSyncRetry.cpp reads (src/CrossPointSettings.h).
struct HostRetrySettings {
  uint8_t readingSyncMode = 1;        // Smart
  uint8_t periodicSyncInterval = 2;   // 1 h
};
inline HostRetrySettings SETTINGS;
