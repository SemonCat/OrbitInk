#pragma once
// HalClock::syncFromNTP() only; the quiet-hours path never calls it (no time-sync Wi-Fi).
constexpr int WL_CONNECTED = 3;
struct HostWiFi {
  inline static int statusCalls = 0;
  int status() {
    ++statusCalls;
    return 0;
  }
};
inline HostWiFi WiFi;
