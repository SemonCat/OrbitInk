#pragma once
#include <cstdint>
struct HalFile {
  bool isOpen() const { return false; }
  uint64_t fileSize64() { return 0; }
  bool close() { return true; }
};
struct HostResumeStorage {
  HalFile open(const char*) { return {}; }
};
inline HostResumeStorage Storage;
