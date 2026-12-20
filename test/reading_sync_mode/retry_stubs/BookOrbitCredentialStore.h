#pragma once
struct HostRetryBookOrbitStore {
  bool credentials = true;
  bool hasCredentials() const { return credentials; }
};
inline HostRetryBookOrbitStore BOOKORBIT_STORE;
