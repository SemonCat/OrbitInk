#pragma once
struct HostRetryWifiStore {
  int count = 1;
  int getCredentialCount() const { return count; }
};
inline HostRetryWifiStore WIFI_STORE;
