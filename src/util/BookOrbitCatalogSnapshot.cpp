#include "BookOrbitCatalogSnapshot.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

#include "AtomicFileReplace.h"
#include "BookOrbitLibraryStore.h"
#include "BookOrbitRankSort.h"

namespace BookOrbitCatalogSnapshot {

namespace {
constexpr char MODULE[] = "BOSnap";
constexpr uint8_t MAGIC[4] = {'B', 'O', 'C', 'S'};
constexpr uint8_t CURSOR_MAGIC[4] = {'B', 'O', 'C', 'C'};
constexpr uint8_t VIEW_MAGIC[4] = {'B', 'O', 'C', 'V'};
constexpr uint8_t FLAG_COMPLETE = 0x01;
constexpr uint8_t FLAG_TRUNCATED = 0x02;
constexpr uint8_t REC_VALID = 0x01;
constexpr uint8_t REC_SIZE_KNOWN = 0x02;

constexpr size_t OFF_BOOK = 0, N_BOOK = 24;
constexpr size_t OFF_TITLE = 24, N_TITLE = 112;
constexpr size_t OFF_AUTHORS = 136, N_AUTHORS = 64;
constexpr size_t OFF_SERIES = 200, N_SERIES = 56;
constexpr size_t OFF_SERIES_INDEX = 256, N_SERIES_INDEX = 12;
constexpr size_t OFF_FILE = 268, N_FILE = 24;
constexpr size_t OFF_HASH = 292, N_HASH = 33;
constexpr size_t OFF_VERSION = 325, N_VERSION = 40;
constexpr size_t OFF_SIZE = 365;
constexpr size_t OFF_FLAGS = 369;
constexpr size_t OFF_CHECKSUM = RECORD_BYTES - 1;
static_assert(OFF_FLAGS < OFF_CHECKSUM, "snapshot record overflow");

uint8_t checksum(const uint8_t* data, const size_t len) {
  uint8_t sum = 0x5A;
  for (size_t i = 0; i < len; i++) sum = static_cast<uint8_t>((sum << 1 | sum >> 7) ^ data[i]);
  return sum;
}
void putU32(uint8_t* p, const uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t getU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}
bool putId(uint8_t* field, const size_t cap, const std::string& v) {
  if (v.size() >= cap || v.find('\0') != std::string::npos) return false;
  memcpy(field, v.data(), v.size());
  return true;
}
void putText(uint8_t* field, const size_t cap, const std::string& v) {
  size_t n = v.size() < cap ? v.size() : cap - 1;
  if (n < v.size()) n = static_cast<size_t>(utf8SafeTruncateBuffer(v.data(), static_cast<int>(n)));
  memcpy(field, v.data(), n);
}
bool getString(const uint8_t* field, const size_t cap, std::string& out) {
  const void* nul = memchr(field, 0, cap);
  if (!nul) return false;
  out.assign(reinterpret_cast<const char*>(field), static_cast<const uint8_t*>(nul) - field);
  return true;
}
}  // namespace

bool encode(const Item& item, uint8_t (&out)[RECORD_BYTES]) {
  memset(out, 0, RECORD_BYTES);
  if (item.bookId.empty() || !putId(out + OFF_BOOK, N_BOOK, item.bookId) || !putId(out + OFF_FILE, N_FILE, item.fileId) ||
      !putId(out + OFF_HASH, N_HASH, item.fileHash) || !putId(out + OFF_VERSION, N_VERSION, item.contentVersion)) {
    memset(out, 0, RECORD_BYTES);
    return false;
  }
  putText(out + OFF_TITLE, N_TITLE, item.title);
  putText(out + OFF_AUTHORS, N_AUTHORS, item.authors);
  putText(out + OFF_SERIES, N_SERIES, item.series);
  putText(out + OFF_SERIES_INDEX, N_SERIES_INDEX, item.seriesIndex);
  putU32(out + OFF_SIZE, item.sizeBytes);
  out[OFF_FLAGS] = static_cast<uint8_t>(REC_VALID | (item.sizeKnown ? REC_SIZE_KNOWN : 0));
  out[OFF_CHECKSUM] = checksum(out, OFF_CHECKSUM);
  return true;
}

bool decode(const uint8_t (&in)[RECORD_BYTES], Item& out) {
  if (checksum(in, OFF_CHECKSUM) != in[OFF_CHECKSUM] || (in[OFF_FLAGS] & REC_VALID) == 0) return false;
  Item i;
  if (!getString(in + OFF_BOOK, N_BOOK, i.bookId) || i.bookId.empty() || !getString(in + OFF_TITLE, N_TITLE, i.title) ||
      !getString(in + OFF_AUTHORS, N_AUTHORS, i.authors) || !getString(in + OFF_SERIES, N_SERIES, i.series) ||
      !getString(in + OFF_SERIES_INDEX, N_SERIES_INDEX, i.seriesIndex) || !getString(in + OFF_FILE, N_FILE, i.fileId) ||
      !getString(in + OFF_HASH, N_HASH, i.fileHash) || !getString(in + OFF_VERSION, N_VERSION, i.contentVersion)) {
    return false;
  }
  i.sizeBytes = getU32(in + OFF_SIZE);
  i.sizeKnown = (in[OFF_FLAGS] & REC_SIZE_KNOWN) != 0;
  out = std::move(i);
  return true;
}

Item fromManifest(const BookOrbitCatalogClient::ManifestBook& book) {
  Item item;
  item.bookId = book.id;
  item.title = book.title;
  item.authors = book.authors;
  item.series = book.seriesName;
  item.seriesIndex = book.seriesIndex;
  if (!book.files.empty()) {
    const auto& f = book.files.front();
    item.fileId = f.id;
    item.fileHash = f.fileHash;
    item.contentVersion = f.contentVersion;
    item.sizeKnown = f.sizeKnown && f.sizeBytes <= 0xFFFFFFFFull;
    item.sizeBytes = item.sizeKnown ? static_cast<uint32_t>(f.sizeBytes) : 0;
  }
  return item;
}

Store::Store(const BookOrbitOwnerId& owner, const BookOrbitSha256Fn sha256) : owner_(owner) {
  if (owner_.isZero()) return;
  dir_ = BookOrbitLibrary::ownerDirectory(owner_, sha256);
  livePath_ = dir_ + "/snapshot.bin";
  partPath_ = dir_ + "/snapshot.part";
  cursorPath_ = dir_ + "/snapshot.cursor";
  viewPath_ = dir_ + "/snapshot_title.bin";
}

void Store::encodeHeader(uint8_t* out, const uint8_t flags, const uint32_t savedAt, const uint32_t startedAt,
                         const uint32_t count) const {
  memset(out, 0, HEADER_BYTES);
  memcpy(out, MAGIC, 4);
  out[4] = 1;
  memcpy(out + 5, owner_.bytes, BookOrbitOwnerId::BYTES);
  out[21] = flags;
  putU32(out + 22, savedAt);
  putU32(out + 26, startedAt);
  putU32(out + 30, count);
  out[HEADER_BYTES - 1] = checksum(out, HEADER_BYTES - 1);
}

bool Store::readHeader(const std::string& path, uint8_t& flags, uint32_t& savedAt, uint32_t& startedAt,
                       size_t& records) {
  records = 0;
  HalFile f;
  if (!enabled() || !Storage.exists(path.c_str()) || !Storage.openFileForRead(MODULE, path, f)) return false;
  if (f.read(header_, HEADER_BYTES) != static_cast<int>(HEADER_BYTES) || memcmp(header_, MAGIC, 4) != 0 ||
      header_[4] != 1 || memcmp(header_ + 5, owner_.bytes, BookOrbitOwnerId::BYTES) != 0 ||
      checksum(header_, HEADER_BYTES - 1) != header_[HEADER_BYTES - 1]) {
    return false;
  }
  flags = header_[21];
  savedAt = getU32(header_ + 22);
  startedAt = getU32(header_ + 26);
  records = std::min((f.fileSize() - HEADER_BYTES) / RECORD_BYTES, MAX_ITEMS);
  // The live file states its count; one that disagrees with its size is not trusted.
  if (path == livePath_ && getU32(header_ + 30) != records) return false;
  return true;
}

Status Store::status() {
  Status s;
  if (!enabled()) return s;
  AtomicFileReplace::recover(MODULE, livePath_);
  uint8_t flags = 0;
  uint32_t savedAt = 0, startedAt = 0;
  size_t records = 0;
  if (readHeader(livePath_, flags, savedAt, startedAt, records)) {
    s.available = true;
    s.complete = (flags & FLAG_COMPLETE) != 0;
    s.truncated = (flags & FLAG_TRUNCATED) != 0;
    s.savedAt = savedAt;
    s.count = static_cast<uint32_t>(records);
  }
  if (Storage.exists(cursorPath_.c_str()) && readHeader(partPath_, flags, savedAt, startedAt, records)) {
    s.partial = true;
    s.partialCount = static_cast<uint32_t>(records);
    s.partialStartedAt = startedAt;
  }
  return s;
}

void Store::abandon() {
  // App-owned enumeration state only; snapshot.bin and every book file are untouched.
  Storage.remove(cursorPath_.c_str());
  Storage.remove(partPath_.c_str());
  Storage.remove(AtomicFileReplace::tmpPath(cursorPath_).c_str());
  Storage.remove(AtomicFileReplace::bakPath(cursorPath_).c_str());
}

bool Store::saveCursor(const std::string& cursor, const uint32_t startedAt) {
  if (cursor.size() > BookOrbitCatalogClient::MAX_CURSOR_CHARS) return false;
  if (!AtomicFileReplace::recover(MODULE, cursorPath_)) return false;
  const std::string tmp = AtomicFileReplace::tmpPath(cursorPath_);
  Storage.remove(tmp.c_str());
  uint8_t head[27] = {};
  memcpy(head, CURSOR_MAGIC, 4);
  head[4] = 1;
  memcpy(head + 5, owner_.bytes, BookOrbitOwnerId::BYTES);
  putU32(head + 21, startedAt);
  head[25] = static_cast<uint8_t>(cursor.size());
  head[26] = static_cast<uint8_t>(cursor.size() >> 8);
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return false;
    bool ok = out.write(head, sizeof(head)) == sizeof(head);
    ok = ok && out.write(reinterpret_cast<const uint8_t*>(cursor.data()), cursor.size()) == cursor.size();
    if (!out.close() || !ok) {
      Storage.remove(tmp.c_str());
      return false;
    }
  }
  return AtomicFileReplace::verifyTmp(MODULE, cursorPath_, sizeof(head) + cursor.size()) &&
         AtomicFileReplace::promote(MODULE, cursorPath_);
}

bool Store::begin(const uint32_t now) {
  if (!enabled()) return false;
  abandon();
  Storage.ensureDirectoryExists("/.crosspoint/bookorbit");
  Storage.ensureDirectoryExists(dir_.c_str());
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, partPath_, out)) return false;
    encodeHeader(header_, 0, 0, now, 0);  // a part is never COMPLETE
    const bool ok = out.write(header_, HEADER_BYTES) == HEADER_BYTES;
    if (!out.close() || !ok) {
      Storage.remove(partPath_.c_str());
      return false;
    }
  }
  return saveCursor("", now);
}

bool Store::resume(std::string& cursor, uint32_t& startedAt) {
  cursor.clear();
  startedAt = 0;
  if (!enabled() || !AtomicFileReplace::recover(MODULE, cursorPath_)) return false;
  uint8_t flags = 0;
  uint32_t savedAt = 0;
  size_t records = 0;
  if (!readHeader(partPath_, flags, savedAt, startedAt, records)) return false;
  HalFile f;
  uint8_t head[27];
  if (!Storage.openFileForRead(MODULE, cursorPath_, f) || f.read(head, sizeof(head)) != static_cast<int>(sizeof(head)) ||
      memcmp(head, CURSOR_MAGIC, 4) != 0 || head[4] != 1 ||
      memcmp(head + 5, owner_.bytes, BookOrbitOwnerId::BYTES) != 0 || getU32(head + 21) != startedAt) {
    return false;
  }
  const size_t len = static_cast<size_t>(head[25]) | static_cast<size_t>(head[26]) << 8;
  if (len > BookOrbitCatalogClient::MAX_CURSOR_CHARS || f.fileSize() != sizeof(head) + len) return false;
  cursor.resize(len);
  if (len && f.read(&cursor[0], len) != static_cast<int>(len)) return false;
  {
    HalFile part;
    if (!Storage.openFileForRead(MODULE, partPath_, part)) return false;
    // A torn append cannot be resumed in place; the caller starts over.
    if ((part.fileSize() - HEADER_BYTES) % RECORD_BYTES != 0) return false;
  }
  return true;
}

uint32_t Store::partCount() {
  uint8_t flags = 0;
  uint32_t savedAt = 0, startedAt = 0;
  size_t records = 0;
  return readHeader(partPath_, flags, savedAt, startedAt, records) ? static_cast<uint32_t>(records) : 0;
}

bool Store::appendPage(const BookOrbitCatalogClient::ManifestPage& page) {
  uint8_t flags = 0;
  uint32_t savedAt = 0, startedAt = 0;
  size_t records = 0;
  if (!readHeader(partPath_, flags, savedAt, startedAt, records)) return false;
  bool ok = true;
  {
    HalFile out = Storage.open(partPath_.c_str(), O_WRONLY | O_CREAT | O_APPEND);
    if (!out) return false;
    for (const auto& book : page.items) {
      if (records >= MAX_ITEMS) break;
      if (!encode(fromManifest(book), record_)) continue;  // an id that does not fit is not listed
      ok = out.write(record_, RECORD_BYTES) == RECORD_BYTES;
      if (!ok) break;
      records++;
    }
    ok = out.close() && ok;
  }
  // The cursor moves only after its page is on the card; a crash in between re-fetches the page,
  // and finish() drops the duplicates.
  return ok && saveCursor(page.nextCursor, startedAt);
}

bool Store::finish(const uint32_t now, const bool lastPage) {
  uint8_t flags = 0;
  uint32_t savedAt = 0, startedAt = 0;
  size_t records = 0;
  if (!readHeader(partPath_, flags, savedAt, startedAt, records)) return false;
  if (!AtomicFileReplace::recover(MODULE, livePath_)) return false;
  const std::string tmp = AtomicFileReplace::tmpPath(livePath_);
  Storage.remove(tmp.c_str());
  // Duplicates come only from a page appended again after its cursor checkpoint was lost, and that
  // copy always lands right after the first one. A ring of the last DEDUPE_WINDOW kept ids (2 KiB,
  // at least one maximum-size manifest page) therefore finds every duplicate without a RAM set
  // that grows with the catalog (review finding #2).
  std::unique_ptr<uint64_t[]> window(new (std::nothrow) uint64_t[DEDUPE_WINDOW]);
  if (!window) return false;
  size_t windowCount = 0, windowNext = 0;
  size_t kept = 0;
  {
    HalFile in, out;
    if (!Storage.openFileForRead(MODULE, partPath_, in) || !Storage.openFileForWrite(MODULE, tmp, out)) return false;
    encodeHeader(header_, 0, 0, 0, 0);  // placeholder: the count is known after the copy
    bool ok = out.write(header_, HEADER_BYTES) == HEADER_BYTES;
    Item item;
    for (size_t i = 0; ok && i < records; ++i) {
      if (!in.seekSet(HEADER_BYTES + i * RECORD_BYTES) ||
          in.read(record_, RECORD_BYTES) != static_cast<int>(RECORD_BYTES) || !decode(record_, item)) {
        continue;
      }
      const uint64_t h = BookOrbitRank::fnv64(item.bookId);
      bool dup = false;
      for (size_t k = 0; k < windowCount && !dup; ++k) dup = window[k] == h;
      if (dup) continue;  // a page fetched twice across an interruption
      window[windowNext] = h;
      windowNext = (windowNext + 1) % DEDUPE_WINDOW;
      if (windowCount < DEDUPE_WINDOW) windowCount++;
      ok = out.write(record_, RECORD_BYTES) == RECORD_BYTES;
      kept++;
    }
    // Only a finished enumeration that fit is COMPLETE; anything else is labeled truncated.
    const bool complete = lastPage && records < MAX_ITEMS;
    encodeHeader(header_, complete ? FLAG_COMPLETE : FLAG_TRUNCATED, now, startedAt, static_cast<uint32_t>(kept));
    ok = ok && out.seekSet(0) && out.write(header_, HEADER_BYTES) == HEADER_BYTES;
    if (!out.close() || !ok) {
      Storage.remove(tmp.c_str());
      return false;
    }
  }
  if (!AtomicFileReplace::verifyTmp(MODULE, livePath_, HEADER_BYTES + kept * RECORD_BYTES) ||
      !AtomicFileReplace::promote(MODULE, livePath_)) {
    return false;
  }
  Storage.remove(viewPath_.c_str());
  abandon();
  return true;
}

bool Store::readAt(const uint16_t ordinal, Item& out) {
  HalFile f;
  if (!enabled() || !Storage.openFileForRead(MODULE, livePath_, f)) return false;
  if (!f.seekSet(HEADER_BYTES + static_cast<size_t>(ordinal) * RECORD_BYTES)) return false;
  return f.read(record_, RECORD_BYTES) == static_cast<int>(RECORD_BYTES) && decode(record_, out);
}

bool Store::ordered(const std::string& search, BookOrbitBounded::OrdinalList& out) {
  out.release();
  uint8_t flags = 0;
  uint32_t savedAt = 0, startedAt = 0;
  size_t records = 0;
  if (!readHeader(livePath_, flags, savedAt, startedAt, records)) return false;
  bool haveView = false;
  {
    HalFile v;
    uint8_t head[16];
    if (Storage.exists(viewPath_.c_str()) && Storage.openFileForRead(MODULE, viewPath_, v) &&
        v.read(head, sizeof(head)) == static_cast<int>(sizeof(head)) && memcmp(head, VIEW_MAGIC, 4) == 0 &&
        getU32(head + 8) == savedAt && getU32(head + 12) == records && v.fileSize() == sizeof(head) + 2 * records) {
      if (!out.assign(records, 0)) return false;
      haveView = true;
      for (size_t i = 0; haveView && i < records; ++i) {
        uint8_t b[2];
        haveView = v.read(b, 2) == 2;
        out[i] = static_cast<uint16_t>(b[0] | b[1] << 8);
        haveView = haveView && out[i] < records;
      }
      if (!haveView) out.release();
    }
  }
  if (!haveView) {
    std::unique_ptr<BookOrbitRank::SortKey[]> keys(new (std::nothrow) BookOrbitRank::SortKey[records ? records : 1]);
    HalFile in;
    if (!Storage.openFileForRead(MODULE, livePath_, in)) return false;
    Item item;
    size_t n = 0;
    for (size_t i = 0; i < records; ++i) {
      if (!in.seekSet(HEADER_BYTES + i * RECORD_BYTES) ||
          in.read(record_, RECORD_BYTES) != static_cast<int>(RECORD_BYTES) || !decode(record_, item)) {
        continue;
      }
      if (keys) {
        BookOrbitRank::textKey(item.title, keys[n]);
        keys[n].ordinal = static_cast<uint16_t>(i);
      } else {
        // No sort memory: server (book id) order, in a list sized once for every record.
        if (out.capacity() == 0 && !out.reserve(records)) return false;
        out.push(static_cast<uint16_t>(i), records);
      }
      n++;
    }
    if (keys) {
      BookOrbitRank::sortKeys(keys.get(), n);
      std::unique_ptr<uint16_t[]> sorted(new (std::nothrow) uint16_t[n ? n : 1]);
      if (!sorted) return false;
      for (size_t i = 0; i < n; ++i) sorted[i] = keys[i].ordinal;
      keys.reset();  // before the list is allocated: peak use stays at the keys
      if (!out.assign(n, 0)) return false;
      for (size_t i = 0; i < n; ++i) out[i] = sorted[i];
      sorted.reset();
      HalFile v;
      if (n == records && Storage.openFileForWrite(MODULE, viewPath_, v)) {
        uint8_t head[16] = {};
        memcpy(head, VIEW_MAGIC, 4);
        head[4] = 1;
        putU32(head + 8, savedAt);
        putU32(head + 12, static_cast<uint32_t>(records));
        bool ok = v.write(head, sizeof(head)) == sizeof(head);
        for (size_t i = 0; ok && i < n; ++i) {
          const uint8_t b[2] = {static_cast<uint8_t>(out[i]), static_cast<uint8_t>(out[i] >> 8)};
          ok = v.write(b, 2) == 2;
        }
        if (!v.close() || !ok) Storage.remove(viewPath_.c_str());  // derived: rebuilt next time
      }
    }
  }
  if (search.empty()) return true;
  size_t kept = 0;
  Item item;
  HalFile in;
  if (!Storage.openFileForRead(MODULE, livePath_, in)) return false;
  for (const uint16_t o : out) {
    const bool read = in.seekSet(HEADER_BYTES + static_cast<size_t>(o) * RECORD_BYTES) &&
                      in.read(record_, RECORD_BYTES) == static_cast<int>(RECORD_BYTES) && decode(record_, item);
    if (read && (BookOrbitRank::containsFolded(item.title, search) ||
                            BookOrbitRank::containsFolded(item.authors, search) ||
                            BookOrbitRank::containsFolded(item.series, search))) {
      out[kept++] = o;
    }
  }
  out.truncate(kept);
  return true;
}

RefreshResult refresh(Store& store, ManifestSource& source, const std::string& deviceId, const uint32_t now,
                      const uint32_t maxPages) {
  using Client = BookOrbitCatalogClient;
  RefreshResult r;
  std::string cursor;
  uint32_t startedAt = 0;
  if (!store.resume(cursor, startedAt)) {
    if (!store.begin(now)) {
      r.error = Client::FILE_ERROR;
      return r;
    }
    cursor.clear();
  }
  const auto restart = [&]() {
    if (r.restarted || !store.begin(now)) return false;  // at most one restart per refresh
    cursor.clear();
    r.restarted = true;
    return true;
  };
  uint32_t requests = 0;
  for (;;) {
    if (source.shouldStop() || r.pages >= maxPages) {
      r.stopped = true;
      return r;
    }
    if (requests++ >= MAX_REFRESH_PAGES) {
      r.error = Client::SERVER_ERROR;  // a server that never ends the enumeration cannot hold us
      return r;
    }
    Client::ManifestQuery query;
    query.cursor = cursor;
    query.deviceId = deviceId;
    Client::ManifestPage page;
    const Client::Error error = source.fetch(query, page);
    // A 400 on a resumed cursor means it no longer matches this account/filter: start over.
    if (error == Client::BAD_REQUEST && !cursor.empty() && restart()) continue;
    if (error != Client::OK) {
      // Network: the part stays resumable. Auth/permission: reported as such, never as offline.
      r.error = error;
      return r;
    }
    if (page.restartRequired) {
      if (restart()) continue;
      r.error = Client::SERVER_ERROR;
      return r;
    }
    if (page.hasNext && page.nextCursor == cursor) {
      r.error = Client::SERVER_ERROR;  // the same page again: no progress is possible
      return r;
    }
    if (!store.appendPage(page)) {
      r.error = Client::FILE_ERROR;
      return r;
    }
    r.pages++;
    if (!page.hasNext) {
      if (!store.finish(now, true)) r.error = Client::FILE_ERROR;
      r.complete = r.error == Client::OK && store.status().complete;
      return r;
    }
    if (store.partCount() >= MAX_ITEMS) {
      if (!store.finish(now, false)) r.error = Client::FILE_ERROR;
      return r;  // usable, labeled truncated, never complete
    }
    cursor = page.nextCursor;
  }
}

}  // namespace BookOrbitCatalogSnapshot
