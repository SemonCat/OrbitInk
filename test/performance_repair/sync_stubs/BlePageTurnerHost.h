#pragma once
// Host stand-in for src/BlePageTurnerHost.h: counts the Wi-Fi arbitration calls and lets a test
// make the radio refuse to stop.
namespace pageturner {
inline int prepareForWifiCalls = 0;
inline bool prepareForWifiResult = true;
inline bool prepareForWifi() {
  ++prepareForWifiCalls;
  return prepareForWifiResult;
}
}  // namespace pageturner
