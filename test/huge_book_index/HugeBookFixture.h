#pragma once
// Shared by HugeBookIndexTest and HugeBookIndexBench. Include from exactly one .cpp per executable
// (it replaces global operator new/delete to measure live heap and allocation counts).
#include <HalStorage.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "Epub/BookMetadataCache.h"
#include "ZipFile.h"

namespace hugebook {
inline size_t gLive = 0, gPeak = 0, gCount = 0;
inline size_t gCap = 0;       // >0: allocations past this many live bytes fail (models the X3 heap)
inline size_t gFailures = 0;  // allocations refused by gCap
inline bool gTrack = false;
}  // namespace hugebook

constexpr size_t kTrackedBit = size_t{1} << (sizeof(size_t) * 8 - 1);
void* operator new(size_t n) {
  const bool track = hugebook::gTrack && hostStorageAllocDepth == 0;  // the fake SD card is not heap
  if (track && hugebook::gCap > 0 && hugebook::gLive + n > hugebook::gCap) {
    hugebook::gFailures++;
    throw std::bad_alloc();  // firmware: -fno-exceptions => abort() for throwing allocations
  }
  auto* p = static_cast<size_t*>(std::malloc(n + sizeof(size_t)));
  if (!p) throw std::bad_alloc();
  *p = n | (track ? kTrackedBit : 0);
  if (track) {
    hugebook::gLive += n;
    hugebook::gCount++;
    if (hugebook::gLive > hugebook::gPeak) hugebook::gPeak = hugebook::gLive;
  }
  return p + 1;
}
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept {
  try {
    return operator new(n);
  } catch (...) {
    return nullptr;
  }
}
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return operator new(n, std::nothrow); }
void operator delete(void* q) noexcept {
  if (!q) return;
  auto* p = static_cast<size_t*>(q) - 1;
  if ((*p & kTrackedBit) != 0) {
    const size_t n = *p & ~kTrackedBit;
    hugebook::gLive = hugebook::gLive >= n ? hugebook::gLive - n : 0;
  }
  std::free(p);
}
void operator delete[](void* q) noexcept { operator delete(q); }
void operator delete(void* q, size_t) noexcept { operator delete(q); }
void operator delete[](void* q, size_t) noexcept { operator delete(q); }

namespace hugebook {
inline void u16(std::vector<uint8_t>& o, uint16_t v) {
  o.push_back(v & 0xFF);
  o.push_back(v >> 8);
}
inline void u32(std::vector<uint8_t>& o, uint32_t v) {
  for (int i = 0; i < 4; ++i) o.push_back((v >> (8 * i)) & 0xFF);
}

inline std::string chapterName(int i) {
  char b[48];
  std::snprintf(b, sizeof(b), "OEBPS/Text/ch%05d.xhtml", i);
  return b;
}
inline uint32_t chapterSize(int i) { return 40 + static_cast<uint32_t>(i % 97); }

// Stored (method 0) ZIP: `count` chapters plus a few non-spine entries mixed in, central
// directory in an order different from the spine (so lookups wrap and skip).
inline std::vector<uint8_t> buildZip(int count, size_t* centralDirBytes = nullptr, bool reversed = true) {
  struct Entry {
    std::string name;
    uint32_t size, offset;
  };
  std::vector<Entry> entries;
  for (int i = 0; i < count; ++i) {
    const int c = reversed ? count - 1 - i : i;  // reversed = adversarial; spine order = typical EPUB
    entries.push_back({chapterName(c), chapterSize(c), 0});
  }
  entries.insert(entries.begin() + entries.size() / 2, {"OEBPS/content.opf", 10, 0});
  entries.push_back({"OEBPS/Images/" + std::string(300, 'x') + ".png", 12, 0});
  std::vector<uint8_t> z;
  for (auto& e : entries) {
    e.offset = static_cast<uint32_t>(z.size());
    u32(z, 0x04034b50);
    u16(z, 20); u16(z, 0); u16(z, 0); u16(z, 0); u16(z, 0);
    u32(z, 0); u32(z, e.size); u32(z, e.size);
    u16(z, static_cast<uint16_t>(e.name.size())); u16(z, 0);
    z.insert(z.end(), e.name.begin(), e.name.end());
    z.insert(z.end(), e.size, 'a');
  }
  const uint32_t cd = static_cast<uint32_t>(z.size());
  for (const auto& e : entries) {
    u32(z, 0x02014b50);
    u16(z, 20); u16(z, 20); u16(z, 0); u16(z, 0); u16(z, 0); u16(z, 0);
    u32(z, 0); u32(z, e.size); u32(z, e.size);
    u16(z, static_cast<uint16_t>(e.name.size())); u16(z, 0); u16(z, 0); u16(z, 0); u16(z, 0);
    u32(z, 0); u32(z, e.offset);
    z.insert(z.end(), e.name.begin(), e.name.end());
  }
  const uint32_t cdSize = static_cast<uint32_t>(z.size()) - cd;
  if (centralDirBytes) *centralDirBytes = cdSize;
  u32(z, 0x06054b50); u16(z, 0); u16(z, 0);
  u16(z, static_cast<uint16_t>(entries.size())); u16(z, static_cast<uint16_t>(entries.size()));
  u32(z, cdSize); u32(z, cd); u16(z, 0);
  return z;
}

struct IndexRun {
  bool built = false;      // buildBookBin() succeeded
  bool verified = false;   // book.bin reloads with exact cumulative sizes for every spine item
  size_t peakBytes = 0;    // peak live heap during buildBookBin()
  size_t allocations = 0;  // operator new calls during buildBookBin()
  size_t zipBytesRead = 0;  // bytes read from the EPUB during buildBookBin()
  size_t readCalls = 0;     // HalFile::read() calls during buildBookBin() (all files)
  size_t refused = 0;       // allocations refused by the heap cap
  bool aborted = false;     // a throwing allocation failed (a reboot on the device)
  double ms = 0;
};

inline IndexRun runIndex(int count, size_t heapCap = 0, bool reversed = true, int tocEvery = 50) {
  HalStorage::resetTestFiles();
  const std::string epub = "/books/huge.epub";
  const std::string cache = "/.crosspoint/epub_huge";
  HalStorage::registerTestFile(epub, buildZip(count, nullptr, reversed));
  IndexRun run;
  {
    BookMetadataCache meta(cache);
    if (!meta.beginWrite() || !meta.beginContentOpfPass()) return run;
    for (int i = 0; i < count; ++i) meta.createSpineEntry(chapterName(i));
    if (!meta.endContentOpfPass() || !meta.beginTocPass()) return run;
    for (int i = 0; i < count; i += tocEvery) meta.createTocEntry("Chapter " + std::to_string(i), chapterName(i), "", 1);
    if (!meta.endTocPass() || !meta.endWrite()) return run;
    BookMetadataCache::BookMetadata md;
    md.title = "Huge";
    const size_t readsBefore = HalStorage::bytesRead(epub);
    gLive = gPeak = gCount = gFailures = 0;
    const size_t callsBefore = hostReadCalls;
    gCap = heapCap;
    gTrack = true;
    const auto t0 = std::chrono::steady_clock::now();
    try {
      run.built = meta.buildBookBin(epub, md);
    } catch (const std::bad_alloc&) {
      run.aborted = true;
    }
    const auto t1 = std::chrono::steady_clock::now();
    gTrack = false;
    gCap = 0;
    run.refused = gFailures;
    run.readCalls = hostReadCalls - callsBefore;
    run.peakBytes = gPeak;
    run.allocations = gCount;
    run.zipBytesRead = HalStorage::bytesRead(epub) - readsBefore;
    run.ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    meta.cleanupTmpFiles();
  }
  if (!run.built) return run;
  BookMetadataCache loaded(cache);
  if (!loaded.load() || loaded.getSpineCount() != count) return run;
  uint32_t cumulative = 0;
  for (int i = 0; i < count; ++i) {
    cumulative += chapterSize(i);
    if (loaded.getSpineEntry(i).cumulativeSize != cumulative) return run;
  }
  run.verified = true;
  return run;
}
}  // namespace hugebook
