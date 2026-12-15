#pragma once

#include <ProgressMapper.h>

namespace ProgressSyncPosition {
// A persisted chapter start may have no pagination yet. Other positions need a
// positive denominator before they can take part in provider timestamp ordering.
std::optional<float> chapterProgress(const CrossPointPosition& position, int spineCount);

// The cache is shared by both providers and survives headless resets. It is disposable:
// an identity/layout/position mismatch or any I/O failure falls back to normal mapping.
//
// The outbound anchor of a page is its first visible character (VisibleText.h), from, in order:
//   1. the page start the reader itself recorded for this very saved event (savePageStart), the
//      provenance of what was on screen -- needed while the chapter is still being laid out, when
//      only an estimated page count was saved;
//   2. a finalized section whose page count equals the saved one (the same layout);
//   3. a suspended (partial) section's LUT, which covers its watermark pages exactly; its page
//      count is a watermark, never compared with the saved estimate.
// Otherwise the older paragraph/ratio fallbacks apply, and such an anchor is not cached, so a
// later resolve with an exact page start replaces it. `eventTimestamp` is the saved event's origin
// time (progress.bin); it binds (1) to that event.
SavedProgressPosition resolve(const std::shared_ptr<Epub>& epub, CrossPointPosition position,
                               const std::string& binaryDocument, uint64_t eventTimestamp = 0);

// The exact page start the reader showed for a saved event: <epub cache>/page_start.bin, written
// atomically beside progress.bin while the chapter's layout is incomplete (or its cache was just
// cleared). Matches only the same spine, page, page count and event time.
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
}
