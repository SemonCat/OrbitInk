#pragma once

#include <ProgressMapper.h>

#include "PageStartRecord.h"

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

// What 5c88962 pushed for this saved position, proved from that firmware's OWN files only, for the
// upgrade echo check (BookOrbitAutoSync, review 4ed173d #3). Never used for rendering or as a
// current LUT. In order:
//   1. its sync_position.json (cache v3): the exact anchor and percentage it pushed, accepted only
//      when the key is exactly <document>:<spine>:<page>:<count>:<FNV-1a of the first 64 bytes of
//      the section file now on the card> -- the same position on the same (old) layout. Must be
//      read before resolve() rewrites that file.
//   2. its section file (v34 exactly, not its partial, v35 or v36), read-only and bounds-checked:
//      a finished page count equal to the saved one, then paragraphIndexForPage(page - 1) and the
//      paragraph-start XPath it produced (the paragraph resolver is unchanged since).
// Empty when neither proves it (e.g. the book was reopened and re-laid out since the upgrade).
struct LegacyPush {
  std::string xpath;
  float percentage = 0.0f;
  bool fromCache = false;  // (1); otherwise (2), whose percentage the caller supplies
};
std::optional<LegacyPush> legacyPushedAnchor(const std::shared_ptr<Epub>& epub, const CrossPointPosition& position,
                                             const std::string& binaryDocument);

// The proof above, kept for this very event once found: <epub cache>/bosync_legacy.json holds the
// document, the event's origin time and spine, and the anchor and percentage that firmware pushed
// (review cc4751f P2-2). The reader calls this at open, before its first layout replaces the v34
// section (offline too); the sync calls it before resolve(). It matches only the same document
// and event time (sameLocal semantics: page and page-count estimates may change with the event
// unchanged); a reread is a new time and never matches. The bosync_ prefix keeps it under the
// library's replacement guard. One small write per event, none once recorded.
// `eventTimestamp`: progress.bin's origin time; callers pass only events older firmware saved.
std::optional<LegacyPush> provenLegacyPush(const std::shared_ptr<Epub>& epub, const CrossPointPosition& position,
                                           const std::string& binaryDocument, uint64_t eventTimestamp);
// True when a record for this event time is already on the card (no hash or chapter work needed).
bool legacyPushRecorded(const std::string& cachePath, uint64_t eventTimestamp);

// The exact page start the reader showed for a saved event (PageStartRecord.h): written beside
// progress.bin while the chapter's layout is incomplete (or its cache was just cleared).
using PageStart = PageStartRecord::PageStart;
inline bool savePageStart(const std::string& cachePath, const PageStart& start) {
  return PageStartRecord::savePageStart(cachePath, start);
}
inline std::optional<uint32_t> loadPageStart(const std::string& cachePath, uint16_t spine, uint16_t page,
                                             uint16_t pages, uint64_t timestamp) {
  return PageStartRecord::loadPageStart(cachePath, spine, page, pages, timestamp);
}
}
