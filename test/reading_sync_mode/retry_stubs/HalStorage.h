#pragma once
#include <set>
#include <string>
// The card as far as ProgressSyncRetry.cpp asks: does the pending book still exist.
struct HostRetryStorage {
  std::set<std::string> files;
  bool exists(const char* path) const { return files.count(path) != 0; }
};
inline HostRetryStorage Storage;
