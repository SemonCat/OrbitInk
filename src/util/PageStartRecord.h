#pragma once

#include <cstdint>
#include <optional>
#include <string>

// The exact page start the reader showed for a saved reading event: <epub cache>/page_start.bin
// (23 bytes: "PGS1", spine, page, page count, event time, visible-text offset, checksum), written
// atomically (AtomicFileReplace). It binds to that event only: the same spine, page, saved page
// count and event time. The offset is a code-point index into the chapter's visible text
// (lib/Epub/Epub/VisibleText.h), so it does not depend on the layout that measured it. Kept apart
// from ProgressSyncPosition so the sync-state store can carry it with a held event.
namespace PageStartRecord {

constexpr uint32_t NO_TEXT_FLAG = 0x80000000u;  // VisibleText.h: a page without text has no start

struct PageStart {
  uint16_t spine = 0;
  uint16_t page = 0;
  uint16_t pages = 0;
  uint64_t timestamp = 0;
  uint32_t visibleOffset = 0;
};

bool savePageStart(const std::string& cachePath, const PageStart& start);
std::optional<uint32_t> loadPageStart(const std::string& cachePath, uint16_t spine, uint16_t page, uint16_t pages,
                                      uint64_t timestamp);

}  // namespace PageStartRecord
