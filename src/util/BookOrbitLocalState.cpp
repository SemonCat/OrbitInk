#include "BookOrbitLocalState.h"

#include <HalStorage.h>

#include <cstring>
#include <functional>
#include <memory>
#include <new>

#include "BookmarkUtil.h"

namespace BookOrbitLocalState {

std::string cachePathFor(const std::string& epubPath) {
  return "/.crosspoint/epub_" + std::to_string(std::hash<std::string>{}(epubPath));
}

namespace {
// Present, or (Error) unknown: either way the state must be assumed to exist.
bool present(const std::string& path, bool& unknown) {
  const HalStorage::PathStatus s = Storage.probePath(path.c_str());
  if (s == HalStorage::PathStatus::Error) unknown = true;
  return s == HalStorage::PathStatus::Present;
}
// A file or its interrupted-replace sidecars (.tmp/.bak hold the only copy after a power cut).
bool presentWithSidecars(const std::string& path, bool& unknown) {
  return present(path, unknown) || present(path + ".bak", unknown) || present(path + ".tmp", unknown);
}
// Any bosync_ entry (records, the claim, interrupted-replace sidecars) in `dir`. Bounded and fail
// closed: an unreadable directory, a failed name read, an enumeration error, no memory for the
// name buffer, or more than MAX_SCANNED_ENTRIES entries all report `unknown`.
bool hasSyncRecords(const std::string& dir, bool& unknown) {
  constexpr size_t NAME_BYTES = 4 * 255 + 1;  // FAT/exFAT long-name bound
  std::unique_ptr<char[]> name(new (std::nothrow) char[NAME_BYTES]);
  if (!name) {
    unknown = true;
    return false;
  }
  auto handle = Storage.open(dir.c_str());
  if (!handle || !handle.isDirectory()) {
    unknown = true;
    return false;
  }
  handle.rewindDirectory();
  const size_t prefix = sizeof(SYNC_RECORD_PREFIX) - 1;
  size_t seen = 0;
  for (auto entry = handle.openNextFile(); entry; entry = handle.openNextFile()) {
    if (++seen > MAX_SCANNED_ENTRIES) {
      unknown = true;
      return false;
    }
    if (entry.getName(name.get(), NAME_BYTES) == 0) {
      unknown = true;
      return false;
    }
    if (strncmp(name.get(), SYNC_RECORD_PREFIX, prefix) == 0) return true;
  }
  if (handle.getError() != 0) unknown = true;
  return false;
}
}  // namespace

Probe probe(const std::string& epubPath, const bool deferredPending) {
  Probe p;
  p.deferred = deferredPending;
  const std::string cache = cachePathFor(epubPath);
  const HalStorage::PathStatus dir = Storage.probePath(cache.c_str());
  if (dir == HalStorage::PathStatus::Error) p.unknown = true;
  if (dir == HalStorage::PathStatus::Present) {
    p.progress = presentWithSidecars(cache + "/progress.bin", p.unknown);
    p.stats = presentWithSidecars(cache + "/stats.bin", p.unknown);
    p.syncPosition = presentWithSidecars(cache + "/sync_position.json", p.unknown);
    p.syncRecords = hasSyncRecords(cache, p.unknown);
  }
  p.bookmarks = presentWithSidecars(BookmarkUtil::getBookmarkPath(epubPath), p.unknown);
  return p;
}

}  // namespace BookOrbitLocalState
