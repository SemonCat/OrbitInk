#pragma once
#include <cstdint>
// The fields ProgressSyncRetry.cpp and SyncQuietHours.cpp read (src/CrossPointSettings.h).
struct HostRetrySettings {
  uint8_t readingSyncMode = 1;        // Smart
  uint8_t periodicSyncInterval = 2;   // 1 h
  uint8_t aggressiveQuietHours = 0;   // off
  uint8_t clockUtcOffsetQ = 48;       // UTC+0
};
inline HostRetrySettings SETTINGS;
