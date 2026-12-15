#pragma once

#include <string>

// Local reading state tied to an EPUB *path* on this device (review finding #8).
//
// The reader keys its cache directory, and everything in it, by the book's path:
//   /.crosspoint/epub_<std::hash(path)>/progress.bin       reading position
//                                     /stats.bin          per-book reading stats
//                                     /sync_position.json BookOrbit position-sync state
//                                     /bosync_*           BookOrbit owner/edition sync records
//                                                         (bosync_<owner>_<doc>.json, incl. a
//                                                         remembered equivalent remote;
//                                                         bosync_claim.json; another account's
//                                                         held reading event,
//                                                         bosync_held_<owner>_<doc>.json; and
//                                                         their .tmp/.bak)
// and the bookmarks file by a path-derived name (/.crosspoint/bookmarks/<flat path>.json); the
// deferred progress handoff and the standing reset marker in CrossPointState also name a path
// (CrossPointState::syncStateNamesPath, passed in as `deferredPending`). clearBookCache() removes that
// whole cache directory recursively, and new bytes at the same path would inherit the rest.
//
// So a download that would put DIFFERENT bytes at a path with any of this state is refused before
// any file moves: the original EPUB and its state stay exactly as they are, and the book is
// reported as needing attention. Identical bytes (proved by the server's partial MD5) may keep
// the state, because it still describes the same text.
namespace BookOrbitLocalState {

struct Probe {
  bool progress = false;
  bool stats = false;
  bool syncPosition = false;
  bool syncRecords = false;  // any bosync_* entry, whatever account or edition it names
  bool bookmarks = false;
  bool deferred = false;  // a staged remote position or a standing reset marker names this path
  bool unknown = false;   // a probe failed: treated as state present
  bool any() const { return progress || stats || syncPosition || syncRecords || bookmarks || deferred || unknown; }
};

// Directory entries examined in the cache directory before giving up. A directory with more is
// reported `unknown` (fail closed: treated as holding state).
constexpr size_t MAX_SCANNED_ENTRIES = 512;
constexpr char SYNC_RECORD_PREFIX[] = "bosync_";

// Same derivation as Epub's constructor (lib/Epub/Epub.h) and RecentBookProgress::cachePathFor.
std::string cachePathFor(const std::string& epubPath);

// `deferredPending`: the caller's APP_STATE.deferredProgress names this path (kept out of here so
// this stays host-testable).
Probe probe(const std::string& epubPath, bool deferredPending);

}  // namespace BookOrbitLocalState
