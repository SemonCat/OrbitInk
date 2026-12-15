#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

// SD capacity / used / available for the About screen (CrossPoint 2.1.0 AboutActivity rows, MIT),
// computed robustly from what HalStorage::getSpace() reports. Pure, host-tested in test/cp21_ux.
namespace sd_space {

// "14.5 GB" / "35 MB": GiB with one decimal, MiB below 1 GiB, as upstream's formatBytes().
inline std::string formatBytes(const uint64_t bytes) {
  char buf[24];
  constexpr uint64_t MIB = 1024ull * 1024ull;
  constexpr uint64_t GIB = 1024ull * MIB;
  if (bytes >= GIB) {
    const uint64_t tenths = (bytes * 10 + GIB / 2) / GIB;
    snprintf(buf, sizeof(buf), "%llu.%u GB", static_cast<unsigned long long>(tenths / 10),
             static_cast<unsigned>(tenths % 10));
  } else {
    snprintf(buf, sizeof(buf), "%u MB", static_cast<unsigned>((bytes + MIB / 2) / MIB));
  }
  return buf;
}

struct Rows {
  bool known = false;  // false: show "Unknown" in all three rows
  std::string total;
  std::string used;
  std::string available;
};

// `ok` is getSpace()'s result. A card that reports no capacity, or more free space than capacity,
// is not believed: the rows say "unknown" rather than show a wrong figure.
inline Rows rows(const bool ok, const uint64_t totalBytes, const uint64_t freeBytes) {
  Rows r;
  if (!ok || totalBytes == 0 || freeBytes > totalBytes) return r;
  r.known = true;
  r.total = formatBytes(totalBytes);
  r.used = formatBytes(totalBytes - freeBytes);
  r.available = formatBytes(freeBytes);
  return r;
}

}  // namespace sd_space
