#include "PageStartRecord.h"

#include <HalStorage.h>

#include <cstring>

#include "AtomicFileReplace.h"

namespace PageStartRecord {
namespace {
constexpr char PAGE_START_MAGIC[4] = {'P', 'G', 'S', '1'};
constexpr size_t PAGE_START_BYTES = 4 + 2 + 2 + 2 + 8 + 4 + 1;
uint8_t pageStartChecksum(const uint8_t* data, size_t len) {
  uint8_t sum = 0x5A;
  for (size_t i = 0; i < len; ++i) sum = static_cast<uint8_t>((sum << 1 | sum >> 7) ^ data[i]);
  return sum;
}
}  // namespace

bool savePageStart(const std::string& cachePath, const PageStart& start) {
  if (cachePath.empty() || (start.visibleOffset & NO_TEXT_FLAG) != 0) return false;
  uint8_t data[PAGE_START_BYTES];
  memcpy(data, PAGE_START_MAGIC, 4);
  memcpy(data + 4, &start.spine, 2);
  memcpy(data + 6, &start.page, 2);
  memcpy(data + 8, &start.pages, 2);
  memcpy(data + 10, &start.timestamp, 8);
  memcpy(data + 18, &start.visibleOffset, 4);
  data[22] = pageStartChecksum(data, 22);
  const std::string path = cachePath + "/page_start.bin";
  if (!AtomicFileReplace::recover("SyncPos", path)) return false;
  HalFile file;
  if (!Storage.openFileForWrite("SyncPos", AtomicFileReplace::tmpPath(path), file)) return false;
  const bool written = file.write(data, sizeof(data)) == sizeof(data);
  const bool closed = file.close();
  return written && closed && AtomicFileReplace::verifyTmp("SyncPos", path, sizeof(data)) &&
         AtomicFileReplace::promote("SyncPos", path);
}

std::optional<uint32_t> loadPageStart(const std::string& cachePath, const uint16_t spine, const uint16_t page,
                                      const uint16_t pages, const uint64_t timestamp) {
  const std::string path = cachePath + "/page_start.bin";
  if (cachePath.empty() || !AtomicFileReplace::recover("SyncPos", path)) return std::nullopt;
  HalFile file;
  if (!Storage.openFileForRead("SyncPos", path, file) || file.size() != PAGE_START_BYTES) return std::nullopt;
  uint8_t data[PAGE_START_BYTES];
  if (file.read(data, sizeof(data)) != static_cast<int>(sizeof(data)) || memcmp(data, PAGE_START_MAGIC, 4) != 0 ||
      data[22] != pageStartChecksum(data, 22)) {
    return std::nullopt;
  }
  PageStart s;
  memcpy(&s.spine, data + 4, 2);
  memcpy(&s.page, data + 6, 2);
  memcpy(&s.pages, data + 8, 2);
  memcpy(&s.timestamp, data + 10, 8);
  memcpy(&s.visibleOffset, data + 18, 4);
  if (s.spine != spine || s.page != page || s.pages != pages || s.timestamp != timestamp ||
      (s.visibleOffset & NO_TEXT_FLAG) != 0) {
    return std::nullopt;
  }
  return s.visibleOffset;
}

}  // namespace PageStartRecord
