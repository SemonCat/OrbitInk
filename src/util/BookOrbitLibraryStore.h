#pragma once

#include <BookOrbitOwnerId.h>
#include <HalStorage.h>

#include "BookOrbitBounded.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Owner-scoped index of BookOrbit books downloaded to this device: the "已下載" view of the single
// BookOrbit library, its offline browse/search/sort, and the reopen/offline lookup for a book's
// local copy (docs/bookorbit-library.md, "Phase 2").
//
// Scope and privacy: every file lives under /.crosspoint/bookorbit/lib_<key>/ where <key> is a
// one-way 16-hex derivative of the current BookOrbit owner (server + account), and every file
// header carries the full owner, which reads verify. Another server/account therefore sees an empty
// index and can never alias, open or reveal this account's entries; switching credentials moves
// nothing on SD.
//
// Version 2 layout (replaces the 512-entry index.bin, which is read for migration and never
// deleted):
//   index2.bin   512-byte header, then fixed 512-byte records, one per book. A new book is an
//                append; replacing a book's entry rewrites the file (tmp -> verify -> promote) and
//                bumps the header generation. A torn append tail is compacted on the next open.
//   ids/<h>.id   one identity sidecar per book (owner + the full record), written atomically
//                BEFORE the index changes. A lost, corrupt or foreign index is rebuilt from these
//                sidecars (plus a legacy index.bin), never from file names on the card.
//   keys.bin     derived: per record a 32-bit bookId hash and path hash, for one sequential read
//                per lookup instead of one sector per record.
//   view_<s>.bin derived: the ordinal permutation for one sort, built on first use with one
//                fallible 14-byte-per-book allocation (see BookOrbitRankSort.h).
// Derived files carry (generation, record count) and are rebuilt when either differs.
//
// Capacity is MAX_ENTRIES books. A full index refuses a new book (Upsert::Full) -- it never drops
// an older entry -- so a 513th or 4097th download is reported, not silently lost from the index.
// Nothing here ever deletes or rewrites an EPUB.
//
// Identifiers are never truncated: an upsert whose bookId/fileId/fileHash/version/path does not fit
// its field is rejected. Only title/authors/series (display) are truncated, on a UTF-8 boundary.
namespace BookOrbitLibrary {

constexpr size_t BOOK_ID_BYTES = 24;  // NUL-padded; numeric server ids are <= 20 digits
constexpr size_t FILE_ID_BYTES = 24;
constexpr size_t FILE_HASH_BYTES = 33;  // 32 lowercase hex + NUL, or empty
constexpr size_t VERSION_BYTES = 40;    // server contentVersion (an ISO timestamp), or empty
constexpr size_t PATH_BYTES = 128;
constexpr size_t TITLE_BYTES = 112;
constexpr size_t AUTHORS_BYTES = 64;
constexpr size_t SERIES_BYTES = 56;
constexpr size_t SERIES_INDEX_BYTES = 12;

constexpr size_t OFF_BOOK_ID = 0;
constexpr size_t OFF_FILE_ID = OFF_BOOK_ID + BOOK_ID_BYTES;
constexpr size_t OFF_FILE_HASH = OFF_FILE_ID + FILE_ID_BYTES;
constexpr size_t OFF_VERSION = OFF_FILE_HASH + FILE_HASH_BYTES;
constexpr size_t OFF_PATH = OFF_VERSION + VERSION_BYTES;
constexpr size_t OFF_TITLE = OFF_PATH + PATH_BYTES;
constexpr size_t OFF_AUTHORS = OFF_TITLE + TITLE_BYTES;
constexpr size_t OFF_SERIES = OFF_AUTHORS + AUTHORS_BYTES;
constexpr size_t OFF_SERIES_INDEX = OFF_SERIES + SERIES_BYTES;
constexpr size_t OFF_SIZE = OFF_SERIES_INDEX + SERIES_INDEX_BYTES;  // u32 LE
constexpr size_t OFF_DOWNLOADED_AT = OFF_SIZE + 4;                 // u32 LE, Unix seconds (0 = unknown)
constexpr size_t OFF_FLAGS = OFF_DOWNLOADED_AT + 4;                // u8
constexpr size_t OFF_RESERVED = OFF_FLAGS + 1;                     // zero
constexpr size_t RECORD_BYTES = 512;
constexpr size_t OFF_CHECKSUM = RECORD_BYTES - 1;  // u8 over [0, OFF_CHECKSUM)
static_assert(OFF_RESERVED < OFF_CHECKSUM, "record fields overflow the 512-byte stride");

constexpr size_t HEADER_BYTES = 512;  // keeps every record on its own SD sector
constexpr uint8_t INDEX_VERSION = 2;
constexpr size_t MAX_ENTRIES = 4096;  // ordinals are 16-bit; 2 MiB of index at most

// Legacy (version 1) layout, read only by migration. Kept byte-exact with the shipped format.
namespace legacy {
constexpr size_t TITLE_BYTES = 96;
constexpr size_t AUTHORS_BYTES = 48;
constexpr size_t RECORD_BYTES = 368;
constexpr size_t HEADER_BYTES = 4 + 1 + BookOrbitOwnerId::BYTES;
constexpr uint8_t INDEX_VERSION = 1;
constexpr size_t MAX_ENTRIES = 512;
}  // namespace legacy

struct Entry {
  std::string bookId;
  std::string fileId;
  std::string fileHash;        // server's KOReader partial MD5, or empty when unknown
  std::string contentVersion;  // server's file contentVersion, or empty when unknown
  std::string path;            // local EPUB path on SD
  std::string title;           // display only
  std::string authors;         // display only
  std::string series;          // display only
  std::string seriesIndex;     // display only
  uint32_t sizeBytes = 0;      // server-reported (and, when sizeVerified, checked) size; 0 = unknown
  uint32_t downloadedAt = 0;
  bool hashVerified = false;  // the promoted file's partial MD5 equalled fileHash
  bool sizeVerified = false;  // the promoted file's size equalled sizeBytes
};

// Pure codec, host-testable. encode() returns false (and writes nothing meaningful) when an
// identifier does not fit; decode() returns false on a checksum or field-contract failure.
bool encode(const Entry& e, uint8_t (&out)[RECORD_BYTES]);
bool decode(const uint8_t (&in)[RECORD_BYTES], Entry& out);
// Version 1 codec: decodeLegacy() for migration, encodeLegacy() so tests can write old indexes.
bool encodeLegacy(const Entry& e, uint8_t (&out)[legacy::RECORD_BYTES]);
bool decodeLegacy(const uint8_t (&in)[legacy::RECORD_BYTES], Entry& out);

// 16 lowercase hex: first 8 bytes of SHA-256("bo-lib-dir\0" || owner.bytes). One-way: the raw
// fingerprint never appears in a path.
std::string ownerKey(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);
// /.crosspoint/bookorbit/lib_<ownerKey>: the directory every owner-scoped BookOrbit file lives in.
std::string ownerDirectory(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);

// New downloads: /BookOrbit/<title sanitized, <= 60 bytes> [<16 hex>].epub where the hex is the first
// 8 bytes of SHA-256("bo-dl\0" || owner || len-framed bookId || len-framed fileId). The title part is
// display-only; identity comes from the hash, so two accounts or two editions never share a path.
// Always <= PATH_BYTES - 1.
constexpr size_t DOWNLOAD_TITLE_BYTES = 60;
std::string downloadPath(const BookOrbitOwnerId& owner, const std::string& bookId, const std::string& fileId,
                         const std::string& title, BookOrbitSha256Fn sha256);
constexpr char DOWNLOAD_DIR[] = "/BookOrbit";
static_assert(sizeof(DOWNLOAD_DIR) - 1 + 1 + DOWNLOAD_TITLE_BYTES + 2 + 16 + 1 + 5 < PATH_BYTES,
              "the longest download path must fit the index path field");

enum class Sort : uint8_t { Recent, Title, Author, Series };
constexpr size_t SORT_COUNT = 4;

enum class Upsert : uint8_t { Ok, Full, Invalid, IoError, Disabled };
enum class Lookup : uint8_t { Found, NotFound, IoError };

struct RebuildStats {
  bool ok = false;
  size_t sidecars = 0;        // decodable sidecars owned by this account
  size_t fromIndex = 0;       // valid index records with no sidecar (sidecar written now)
  size_t fromLegacy = 0;      // legacy index.bin records adopted (sidecar written now)
  size_t foreignOrCorrupt = 0;
  size_t total = 0;  // entries in the rebuilt index
};

// Owner-scoped store. A zero owner (no BookOrbit credentials) disables it: nothing is read or
// written. Construct on the heap (makeUniqueNoThrow) in firmware code: the record buffers are
// members, not stack locals.
class Store {
 public:
  Store(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);

  bool enabled() const { return !owner_.isZero(); }
  // Recovers interrupted replacements, migrates a legacy index or rebuilds a missing/foreign one
  // from identity sidecars, and compacts a torn tail. Every other call runs it once per Store.
  // False when storage state is unresolved; the store then reads empty and refuses writes.
  bool prepare();
  // Home's paint path: read what is there, never migrate, rebuild or compact (the library does).
  void setNoRepair(bool noRepair) { noRepair_ = noRepair; }
  // True when prepare() would migrate, rebuild or compact (which can take a while): the caller
  // shows a status first (review finding #3). Cheap: a few path probes and one header read.
  bool prepareNeedsWork();
  // Called every 32 books a rebuild or migration adopts, with the running count.
  using ProgressFn = void (*)(void* context, size_t books);
  void setProgress(ProgressFn fn, void* context) {
    progress_ = fn;
    progressContext_ = context;
  }

  size_t count();  // books in the index
  bool full() { return count() >= MAX_ENTRIES; }
  bool find(const std::string& bookId, Entry& out);
  // Like find(), but tells "not indexed" apart from "could not read the index".
  Lookup lookup(const std::string& bookId, Entry& out);
  bool findByPath(const std::string& path, Entry& out);
  // Inserts or replaces the entry for e.bookId (one entry per book): sidecar first, then the
  // index. A replaced entry moves to the newest position. A new book when full is refused.
  Upsert upsert(const Entry& e);
  // One lookup pass for a whole list page: flags[i] = 1 when bookIds[i] has an entry whose file
  // still exists on SD. Used for list badges instead of one scan per row.
  void markDownloaded(const std::string* bookIds, size_t count, uint8_t* flags);
  // One lookup pass for several books: out[i]/found[i] for bookIds[i]. Returns the hit count.
  size_t findMany(const std::string* bookIds, size_t count, Entry* out, uint8_t* found);
  // Newest-first paging: fills up to `max` entries starting `skip` entries from the newest.
  size_t page(size_t skip, Entry* out, size_t max);

  // Record ordinals in `sort` order, filtered to those whose title, authors or series contain
  // `search` (ASCII case-insensitive; empty = all). At most MAX_ENTRIES * 2 bytes. `degraded` is
  // set when the sort allocation failed and record order was used instead.
  // False also when the ordinal list (2 bytes per book) cannot be allocated.
  bool ordered(Sort sort, const std::string& search, BookOrbitBounded::OrdinalList& out, bool* degraded = nullptr);
  bool readAt(uint16_t ordinal, Entry& out);

  // Rewrites the index from every identity source this owner has: sidecars, then still-valid
  // index records, then the legacy index. Sidecars missing for adopted entries are written.
  RebuildStats rebuild();

  // Exposed for tests.
  const std::string& indexPath() const { return indexPath_; }
  const std::string& legacyIndexPath() const { return legacyPath_; }
  const std::string& sidecarDirectory() const { return idsDir_; }
  std::string sidecarPath(const std::string& bookId) const;
  std::string viewPath(Sort sort) const;
  const std::string& keysPath() const { return keysPath_; }
  uint32_t generation() const { return generation_; }

 private:
  bool openIndex(HalFile& f, size_t& records);
  bool readRecord(HalFile& f, size_t index, Entry& out);
  // Rewrites the index from its own valid records (minus `skipOrdinal`), optionally followed by
  // pending_, under a new generation.
  bool writeFreshIndex(size_t skipOrdinal, bool withPending);
  bool appendPending(size_t recordsBefore);
  bool writeSidecar(const std::string& bookId, const uint8_t (&record)[RECORD_BYTES]);
  bool ensureKeys(size_t& records);  // may rebuild (corrupt records); updates `records`
  enum class RecordRead : uint8_t { Ok, Corrupt, IoError };
  RecordRead readRecordStatus(HalFile& f, size_t index, Entry& out);
  Lookup findOrdinal(const std::string& bookId, const std::string& path, size_t& ordinal, Entry& out);
  bool loadView(Sort sort, size_t records, BookOrbitBounded::OrdinalList& out, bool& degraded);
  bool readHeader(HalFile& f, uint32_t& generation, bool& owned);
  void encodeHeader(uint8_t* out, uint32_t generation) const;
  uint32_t nextGeneration();
  RebuildStats rebuildImpl();
  bool sidecarNames(const std::string& bookId);  // a valid sidecar of this owner names bookId

  BookOrbitOwnerId owner_;
  BookOrbitSha256Fn sha256_ = nullptr;
  std::string dir_;
  std::string indexPath_;
  std::string legacyPath_;
  std::string idsDir_;
  std::string keysPath_;
  bool prepared_ = false;
  bool prepareOk_ = false;
  bool rebuilding_ = false;
  bool noRepair_ = false;
  uint32_t generation_ = 0;
  uint8_t record_[RECORD_BYTES] = {};
  uint8_t pending_[RECORD_BYTES] = {};
  uint8_t scratch_[RECORD_BYTES] = {};
  static constexpr size_t NO_SIDECAR_SLOTS = 32;
  uint64_t noSidecar_[NO_SIDECAR_SLOTS] = {};
  size_t noSidecarCount_ = 0;
  ProgressFn progress_ = nullptr;
  void* progressContext_ = nullptr;
};

}  // namespace BookOrbitLibrary
