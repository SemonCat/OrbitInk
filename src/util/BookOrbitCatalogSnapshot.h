#pragma once

#include <BookOrbitCatalogClient.h>
#include <BookOrbitOwnerId.h>
#include <HalStorage.h>

#include "BookOrbitBounded.h"

#include <cstdint>
#include <string>
#include <vector>

// Optional, owner-scoped snapshot of the BookOrbit catalog (title, authors, series, first EPUB
// file's id/size/version/hash) for offline browsing: "僅有書目" rows beside the downloaded books.
// Filled from the cursor-paged bulk manifest, one page at a time.
//
// Files under /.crosspoint/bookorbit/lib_<key>/:
//   snapshot.part    in-progress enumeration, append-only fixed records, header flag never COMPLETE
//   snapshot.cursor  resume point for the part (owner, start time, next cursor), replaced atomically
//                    after each appended page
//   snapshot.bin     the last finished snapshot, promoted (tmp -> verify -> promote) from the part
//   snapshot_title.bin  derived title order of snapshot.bin
//
// A snapshot is COMPLETE only when the server reported the last page (hasNext false) without
// restartRequired. A refresh that stops early leaves the previous snapshot.bin as it was and its
// part resumable; an enumeration that exceeds MAX_ITEMS is promoted marked TRUNCATED, never
// COMPLETE. Nothing here is read as "this book was deleted on the server".
namespace BookOrbitCatalogSnapshot {

constexpr size_t MAX_ITEMS = 4096;
constexpr size_t RECORD_BYTES = 384;
constexpr size_t HEADER_BYTES = 128;
constexpr size_t DEDUPE_WINDOW = 256;  // >= the manifest DTO's 200-book page maximum
// Manifest requests per refresh() call, whatever maxPages says: a full catalog in 20-book pages,
// plus a restart.
constexpr uint32_t MAX_REFRESH_PAGES = 2 * (MAX_ITEMS / 20) + 8;

struct Item {
  std::string bookId;
  std::string title;
  std::string authors;
  std::string series;
  std::string seriesIndex;
  std::string fileId;  // first EPUB file; empty when the book lists none
  std::string fileHash;
  std::string contentVersion;
  uint32_t sizeBytes = 0;
  bool sizeKnown = false;
};

struct Status {
  bool available = false;  // snapshot.bin readable
  bool complete = false;   // ... and the enumeration finished
  bool truncated = false;  // ... stopped at MAX_ITEMS
  uint32_t savedAt = 0;    // Unix seconds the snapshot finished (0 = clock unknown)
  uint32_t count = 0;
  bool partial = false;  // an interrupted refresh can be resumed
  uint32_t partialCount = 0;
  uint32_t partialStartedAt = 0;
};

bool encode(const Item& item, uint8_t (&out)[RECORD_BYTES]);
bool decode(const uint8_t (&in)[RECORD_BYTES], Item& out);
Item fromManifest(const BookOrbitCatalogClient::ManifestBook& book);

class Store {
 public:
  Store(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);
  bool enabled() const { return !owner_.isZero(); }

  Status status();

  // Refresh protocol. begin() discards an older part and starts a new one. resume() reports the
  // part's next cursor (empty = first page). appendPage() appends the page's books, then records
  // its next cursor. finish() promotes the part: complete when `lastPage`, truncated otherwise.
  bool begin(uint32_t now);
  bool resume(std::string& cursor, uint32_t& startedAt);
  bool appendPage(const BookOrbitCatalogClient::ManifestPage& page);
  bool finish(uint32_t now, bool lastPage);
  void abandon();
  uint32_t partCount();

  // Browsing (snapshot.bin only): title-ordered ordinals, optionally filtered (ASCII
  // case-insensitive over title/authors/series), and single records.
  // False also when the ordinal list (2 bytes per book) cannot be allocated.
  bool ordered(const std::string& search, BookOrbitBounded::OrdinalList& out);
  bool readAt(uint16_t ordinal, Item& out);

  const std::string& livePath() const { return livePath_; }
  const std::string& partPath() const { return partPath_; }
  const std::string& cursorPath() const { return cursorPath_; }

 private:
  bool readHeader(const std::string& path, uint8_t& flags, uint32_t& savedAt, uint32_t& startedAt, size_t& records);
  void encodeHeader(uint8_t* out, uint8_t flags, uint32_t savedAt, uint32_t startedAt, uint32_t count) const;
  bool saveCursor(const std::string& cursor, uint32_t startedAt);

  BookOrbitOwnerId owner_;
  std::string dir_;
  std::string livePath_;
  std::string partPath_;
  std::string cursorPath_;
  std::string viewPath_;
  uint8_t record_[RECORD_BYTES] = {};
  uint8_t header_[HEADER_BYTES] = {};
};

// Drives one refresh to its end or first stop. `source` performs the manifest GET.
class ManifestSource {
 public:
  virtual ~ManifestSource() = default;
  virtual BookOrbitCatalogClient::Error fetch(const BookOrbitCatalogClient::ManifestQuery& query,
                                              BookOrbitCatalogClient::ManifestPage& page) = 0;
  virtual bool shouldStop() { return false; }
};

struct RefreshResult {
  BookOrbitCatalogClient::Error error = BookOrbitCatalogClient::OK;
  bool complete = false;  // a new complete snapshot is live
  bool stopped = false;   // stopped by the caller; the part stays resumable
  bool restarted = false;
  uint32_t pages = 0;
};
RefreshResult refresh(Store& store, ManifestSource& source, const std::string& deviceId, uint32_t now,
                      uint32_t maxPages = 0xFFFFFFFFu);

}  // namespace BookOrbitCatalogSnapshot
