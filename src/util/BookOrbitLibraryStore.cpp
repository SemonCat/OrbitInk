#include "BookOrbitLibraryStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include "AtomicFileReplace.h"
#include "BookOrbitRankSort.h"
#include "StringUtils.h"

namespace BookOrbitLibrary {

namespace {

constexpr char MODULE[] = "BOLib";
constexpr uint8_t MAGIC[4] = {'B', 'O', 'L', '2'};
constexpr uint8_t LEGACY_MAGIC[4] = {'B', 'O', 'L', 'I'};
constexpr uint8_t SIDECAR_MAGIC[4] = {'B', 'O', 'I', 'D'};
constexpr uint8_t KEYS_MAGIC[4] = {'B', 'O', 'L', 'K'};
constexpr uint8_t VIEW_MAGIC[4] = {'B', 'O', 'L', 'V'};
constexpr char ROOT_DIR[] = "/.crosspoint/bookorbit";
constexpr uint8_t FLAG_VALID = 0x01;
constexpr uint8_t FLAG_HASH_VERIFIED = 0x02;
constexpr uint8_t FLAG_SIZE_VERIFIED = 0x04;
constexpr size_t SIDECAR_HEADER_BYTES = 32;
constexpr size_t DERIVED_HEADER_BYTES = 16;
constexpr size_t KEY_ENTRY_BYTES = 8;

// Legacy (v1) offsets, byte-exact with the shipped 368-byte record.
constexpr size_t L_OFF_BOOK_ID = 0;
constexpr size_t L_OFF_FILE_ID = 24;
constexpr size_t L_OFF_FILE_HASH = 48;
constexpr size_t L_OFF_PATH = 81;
constexpr size_t L_OFF_TITLE = 209;
constexpr size_t L_OFF_AUTHORS = 305;
constexpr size_t L_OFF_SIZE = 353;
constexpr size_t L_OFF_DOWNLOADED_AT = 357;
constexpr size_t L_OFF_FLAGS = 361;
constexpr size_t L_OFF_CHECKSUM = 367;

uint8_t checksum(const uint8_t* data, const size_t len) {
  uint8_t sum = 0x3C;
  for (size_t i = 0; i < len; i++) sum = static_cast<uint8_t>((sum << 1 | sum >> 7) ^ data[i]);
  return sum;
}

void putU32(uint8_t* p, const uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}

uint32_t getU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}

// Identifier field: must fit with its NUL, or the whole encode fails. Never truncated.
bool putId(uint8_t* field, const size_t cap, const std::string& value) {
  if (value.size() >= cap || value.find('\0') != std::string::npos) return false;
  memcpy(field, value.data(), value.size());
  return true;
}

// Display field: truncated on a UTF-8 boundary to fit with its NUL.
void putText(uint8_t* field, const size_t cap, const std::string& value) {
  size_t n = value.size() < cap ? value.size() : cap - 1;
  if (n < value.size()) n = static_cast<size_t>(utf8SafeTruncateBuffer(value.data(), static_cast<int>(n)));
  memcpy(field, value.data(), n);
}

bool getString(const uint8_t* field, const size_t cap, std::string& out) {
  const void* nul = memchr(field, 0, cap);
  if (nul == nullptr) return false;  // every field must be NUL-terminated within its width
  out.assign(reinterpret_cast<const char*>(field), static_cast<const uint8_t*>(nul) - field);
  return true;
}

std::string hex(const uint8_t* bytes, const size_t n) {
  static constexpr char kHexDigits[] = "0123456789abcdef";
  std::string s(n * 2, '0');
  for (size_t i = 0; i < n; i++) {
    s[2 * i] = kHexDigits[bytes[i] >> 4];
    s[2 * i + 1] = kHexDigits[bytes[i] & 0x0F];
  }
  return s;
}

void appendFramed(std::string& out, const std::string& field) {
  const uint32_t len = static_cast<uint32_t>(field.size());
  for (int i = 0; i < 4; i++) out.push_back(static_cast<char>((len >> (8 * i)) & 0xFF));
  out += field;
}

bool isLowerHex32(const std::string& s) {
  if (s.size() != 32) return false;
  for (const char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

// contentVersion is an opaque server token (an ISO timestamp on BookOrbit 3.11.0): printable ASCII.
bool isPrintableToken(const std::string& s) {
  for (const char c : s) {
    if (c < 0x20 || c > 0x7E) return false;
  }
  return true;
}

bool fieldsValid(const Entry& e) {
  if (e.bookId.empty() || e.path.empty() || e.path[0] != '/') return false;
  if (!e.fileHash.empty() && !isLowerHex32(e.fileHash)) return false;
  return isPrintableToken(e.contentVersion);
}

void putHeaderTag(uint8_t* out, const uint8_t (&magic)[4], const uint8_t version) {
  memcpy(out, magic, 4);
  out[4] = version;
}

bool hasTag(const uint8_t* in, const uint8_t (&magic)[4], const uint8_t version) {
  return memcmp(in, magic, 4) == 0 && in[4] == version;
}

}  // namespace

bool encode(const Entry& e, uint8_t (&out)[RECORD_BYTES]) {
  memset(out, 0, RECORD_BYTES);
  if (!fieldsValid(e)) return false;
  if (!putId(out + OFF_BOOK_ID, BOOK_ID_BYTES, e.bookId) || !putId(out + OFF_FILE_ID, FILE_ID_BYTES, e.fileId) ||
      !putId(out + OFF_FILE_HASH, FILE_HASH_BYTES, e.fileHash) ||
      !putId(out + OFF_VERSION, VERSION_BYTES, e.contentVersion) || !putId(out + OFF_PATH, PATH_BYTES, e.path)) {
    memset(out, 0, RECORD_BYTES);
    return false;
  }
  putText(out + OFF_TITLE, TITLE_BYTES, e.title);
  putText(out + OFF_AUTHORS, AUTHORS_BYTES, e.authors);
  putText(out + OFF_SERIES, SERIES_BYTES, e.series);
  putText(out + OFF_SERIES_INDEX, SERIES_INDEX_BYTES, e.seriesIndex);
  putU32(out + OFF_SIZE, e.sizeBytes);
  putU32(out + OFF_DOWNLOADED_AT, e.downloadedAt);
  out[OFF_FLAGS] = static_cast<uint8_t>(FLAG_VALID | (e.hashVerified ? FLAG_HASH_VERIFIED : 0) |
                                        (e.sizeVerified ? FLAG_SIZE_VERIFIED : 0));
  out[OFF_CHECKSUM] = checksum(out, OFF_CHECKSUM);
  return true;
}

bool decode(const uint8_t (&in)[RECORD_BYTES], Entry& out) {
  if (checksum(in, OFF_CHECKSUM) != in[OFF_CHECKSUM] || (in[OFF_FLAGS] & FLAG_VALID) == 0) return false;
  Entry e;
  if (!getString(in + OFF_BOOK_ID, BOOK_ID_BYTES, e.bookId) || !getString(in + OFF_FILE_ID, FILE_ID_BYTES, e.fileId) ||
      !getString(in + OFF_FILE_HASH, FILE_HASH_BYTES, e.fileHash) ||
      !getString(in + OFF_VERSION, VERSION_BYTES, e.contentVersion) ||
      !getString(in + OFF_PATH, PATH_BYTES, e.path) || !getString(in + OFF_TITLE, TITLE_BYTES, e.title) ||
      !getString(in + OFF_AUTHORS, AUTHORS_BYTES, e.authors) || !getString(in + OFF_SERIES, SERIES_BYTES, e.series) ||
      !getString(in + OFF_SERIES_INDEX, SERIES_INDEX_BYTES, e.seriesIndex)) {
    return false;
  }
  if (!fieldsValid(e)) return false;
  e.sizeBytes = getU32(in + OFF_SIZE);
  e.downloadedAt = getU32(in + OFF_DOWNLOADED_AT);
  e.hashVerified = (in[OFF_FLAGS] & FLAG_HASH_VERIFIED) != 0;
  e.sizeVerified = (in[OFF_FLAGS] & FLAG_SIZE_VERIFIED) != 0;
  out = std::move(e);
  return true;
}

bool encodeLegacy(const Entry& e, uint8_t (&out)[legacy::RECORD_BYTES]) {
  memset(out, 0, legacy::RECORD_BYTES);
  if (!fieldsValid(e)) return false;
  if (!putId(out + L_OFF_BOOK_ID, BOOK_ID_BYTES, e.bookId) || !putId(out + L_OFF_FILE_ID, FILE_ID_BYTES, e.fileId) ||
      !putId(out + L_OFF_FILE_HASH, FILE_HASH_BYTES, e.fileHash) || !putId(out + L_OFF_PATH, PATH_BYTES, e.path)) {
    return false;
  }
  putText(out + L_OFF_TITLE, legacy::TITLE_BYTES, e.title);
  putText(out + L_OFF_AUTHORS, legacy::AUTHORS_BYTES, e.authors);
  putU32(out + L_OFF_SIZE, e.sizeBytes);
  putU32(out + L_OFF_DOWNLOADED_AT, e.downloadedAt);
  out[L_OFF_FLAGS] = FLAG_VALID;
  out[L_OFF_CHECKSUM] = checksum(out, L_OFF_CHECKSUM);
  return true;
}

bool decodeLegacy(const uint8_t (&in)[legacy::RECORD_BYTES], Entry& out) {
  if (checksum(in, L_OFF_CHECKSUM) != in[L_OFF_CHECKSUM] || (in[L_OFF_FLAGS] & FLAG_VALID) == 0) return false;
  Entry e;
  if (!getString(in + L_OFF_BOOK_ID, BOOK_ID_BYTES, e.bookId) ||
      !getString(in + L_OFF_FILE_ID, FILE_ID_BYTES, e.fileId) ||
      !getString(in + L_OFF_FILE_HASH, FILE_HASH_BYTES, e.fileHash) ||
      !getString(in + L_OFF_PATH, PATH_BYTES, e.path) || !getString(in + L_OFF_TITLE, legacy::TITLE_BYTES, e.title) ||
      !getString(in + L_OFF_AUTHORS, legacy::AUTHORS_BYTES, e.authors)) {
    return false;
  }
  if (!fieldsValid(e)) return false;
  e.sizeBytes = getU32(in + L_OFF_SIZE);
  e.downloadedAt = getU32(in + L_OFF_DOWNLOADED_AT);
  out = std::move(e);
  return true;
}

std::string ownerKey(const BookOrbitOwnerId& owner, const BookOrbitSha256Fn sha256) {
  static constexpr char TAG[] = "bo-lib-dir";
  uint8_t input[sizeof(TAG) + BookOrbitOwnerId::BYTES];
  memcpy(input, TAG, sizeof(TAG));  // includes the NUL separator
  memcpy(input + sizeof(TAG), owner.bytes, BookOrbitOwnerId::BYTES);
  uint8_t digest[32];
  sha256(input, sizeof(input), digest);
  return hex(digest, 8);
}

std::string ownerDirectory(const BookOrbitOwnerId& owner, const BookOrbitSha256Fn sha256) {
  return std::string(ROOT_DIR) + "/lib_" + ownerKey(owner, sha256);
}

std::string downloadPath(const BookOrbitOwnerId& owner, const std::string& bookId, const std::string& fileId,
                         const std::string& title, const BookOrbitSha256Fn sha256) {
  std::string input("bo-dl", 6);  // tag + NUL
  input.append(reinterpret_cast<const char*>(owner.bytes), BookOrbitOwnerId::BYTES);
  appendFramed(input, bookId);
  appendFramed(input, fileId);
  uint8_t digest[32];
  sha256(reinterpret_cast<const uint8_t*>(input.data()), input.size(), digest);
  std::string stem = StringUtils::sanitizeFilename(title, DOWNLOAD_TITLE_BYTES);
  if (stem.empty()) stem = "book";
  return std::string(DOWNLOAD_DIR) + "/" + stem + " [" + hex(digest, 8) + "].epub";
}

Store::Store(const BookOrbitOwnerId& owner, const BookOrbitSha256Fn sha256) : owner_(owner), sha256_(sha256) {
  if (owner_.isZero()) return;
  dir_ = ownerDirectory(owner_, sha256);
  indexPath_ = dir_ + "/index2.bin";
  legacyPath_ = dir_ + "/index.bin";
  idsDir_ = dir_ + "/ids";
  keysPath_ = dir_ + "/keys.bin";
}

std::string Store::sidecarPath(const std::string& bookId) const {
  std::string input("bo-id", 6);
  input.append(reinterpret_cast<const char*>(owner_.bytes), BookOrbitOwnerId::BYTES);
  appendFramed(input, bookId);
  uint8_t digest[32];
  sha256_(reinterpret_cast<const uint8_t*>(input.data()), input.size(), digest);
  return idsDir_ + "/" + hex(digest, 8) + ".id";
}

std::string Store::viewPath(const Sort sort) const {
  static constexpr const char* NAMES[SORT_COUNT] = {"recent", "title", "author", "series"};
  return dir_ + "/view_" + NAMES[static_cast<size_t>(sort) % SORT_COUNT] + ".bin";
}

void Store::encodeHeader(uint8_t* out, const uint32_t generation) const {
  memset(out, 0, HEADER_BYTES);
  putHeaderTag(out, MAGIC, INDEX_VERSION);
  memcpy(out + 5, owner_.bytes, BookOrbitOwnerId::BYTES);
  putU32(out + 5 + BookOrbitOwnerId::BYTES, generation);
  out[HEADER_BYTES - 1] = checksum(out, HEADER_BYTES - 1);
}

bool Store::readHeader(HalFile& f, uint32_t& generation, bool& owned) {
  generation = 0;
  owned = false;
  if (!f.seekSet(0) || f.read(scratch_, HEADER_BYTES) != static_cast<int>(HEADER_BYTES)) return false;
  if (!hasTag(scratch_, MAGIC, INDEX_VERSION) || checksum(scratch_, HEADER_BYTES - 1) != scratch_[HEADER_BYTES - 1]) {
    return false;
  }
  owned = memcmp(scratch_ + 5, owner_.bytes, BookOrbitOwnerId::BYTES) == 0;
  generation = getU32(scratch_ + 5 + BookOrbitOwnerId::BYTES);
  return true;
}

// Opens the live index for reading. Absent reads as zero records; a foreign or unreadable header
// also reads as zero records and is never deleted here (prepare() decides what to do with it).
bool Store::openIndex(HalFile& f, size_t& records) {
  records = 0;
  if (!enabled() || !Storage.exists(indexPath_.c_str())) return true;
  if (!Storage.openFileForRead(MODULE, indexPath_, f)) return false;
  uint32_t generation = 0;
  bool owned = false;
  if (!readHeader(f, generation, owned) || !owned) return true;
  generation_ = generation;
  const size_t size = f.fileSize();
  records = size > HEADER_BYTES ? (size - HEADER_BYTES) / RECORD_BYTES : 0;
  if (records > MAX_ENTRIES) records = MAX_ENTRIES;
  return true;
}

bool Store::readRecord(HalFile& f, const size_t index, Entry& out) {
  return readRecordStatus(f, index, out) == RecordRead::Ok;
}

Store::RecordRead Store::readRecordStatus(HalFile& f, const size_t index, Entry& out) {
  if (!f.seekSet(HEADER_BYTES + index * RECORD_BYTES)) return RecordRead::IoError;
  if (f.read(record_, RECORD_BYTES) != static_cast<int>(RECORD_BYTES)) return RecordRead::IoError;
  return decode(record_, out) ? RecordRead::Ok : RecordRead::Corrupt;
}

namespace {
uint32_t derivedGeneration(const std::string& path, const uint8_t (&magic)[4]) {
  HalFile f;
  uint8_t header[DERIVED_HEADER_BYTES];
  if (!Storage.exists(path.c_str()) || !Storage.openFileForRead(MODULE, path, f)) return 0;
  if (f.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) || !hasTag(header, magic, 1)) return 0;
  return getU32(header + 8);
}
}  // namespace

// Strictly above every generation any derived file or the index has carried, so a rebuilt index
// can never be mistaken for the one a stale keys/view file was built from.
uint32_t Store::nextGeneration() {
  uint32_t g = generation_;
  g = std::max(g, derivedGeneration(keysPath_, KEYS_MAGIC));
  for (size_t s = 0; s < SORT_COUNT; ++s) g = std::max(g, derivedGeneration(viewPath(static_cast<Sort>(s)), VIEW_MAGIC));
  return g + 1;
}

bool Store::prepareNeedsWork() {
  if (prepared_ || !enabled()) return false;
  const HalStorage::PathStatus status = Storage.probePath(indexPath_.c_str());
  if (status == HalStorage::PathStatus::Error) return false;  // prepare() fails fast
  if (status == HalStorage::PathStatus::Absent) {
    return Storage.probePath(legacyPath_.c_str()) != HalStorage::PathStatus::Absent ||
           Storage.probePath(idsDir_.c_str()) != HalStorage::PathStatus::Absent;
  }
  HalFile f;
  if (!Storage.openFileForRead(MODULE, indexPath_, f)) return false;
  uint32_t generation = 0;
  bool owned = false;
  if (!readHeader(f, generation, owned) || !owned) return true;
  const size_t size = f.fileSize();
  return size < HEADER_BYTES || (size - HEADER_BYTES) % RECORD_BYTES != 0;
}

bool Store::prepare() {
  if (prepared_) return prepareOk_;
  prepared_ = true;
  prepareOk_ = false;
  if (!enabled()) return false;
  if (!AtomicFileReplace::recover(MODULE, indexPath_)) return false;
  const HalStorage::PathStatus status = Storage.probePath(indexPath_.c_str());
  if (status == HalStorage::PathStatus::Error) return false;
  if (status == HalStorage::PathStatus::Absent) {
    const HalStorage::PathStatus legacyStatus = Storage.probePath(legacyPath_.c_str());
    const HalStorage::PathStatus idsStatus = Storage.probePath(idsDir_.c_str());
    if (legacyStatus == HalStorage::PathStatus::Error || idsStatus == HalStorage::PathStatus::Error) return false;
    if (!noRepair_ &&
        (legacyStatus == HalStorage::PathStatus::Present || idsStatus == HalStorage::PathStatus::Present)) {
      LOG_INF(MODULE, "Building the version 2 index from sidecars and the legacy index");
      prepareOk_ = rebuildImpl().ok;
      return prepareOk_;
    }
    generation_ = 0;
    prepareOk_ = true;
    return true;
  }
  size_t size = 0;
  bool valid = false;
  bool owned = false;
  uint32_t generation = 0;
  {
    HalFile f;
    if (!Storage.openFileForRead(MODULE, indexPath_, f)) return false;
    valid = readHeader(f, generation, owned);
    size = f.fileSize();
  }
  if ((!valid || !owned) && noRepair_) return false;
  if (!valid || !owned) {
    // Never trusted and never deleted: set aside, then rebuilt from this owner's sidecars.
    const std::string aside = dir_ + "/index2.unreadable";
    Storage.remove(aside.c_str());
    if (!Storage.rename(indexPath_.c_str(), aside.c_str())) return false;
    LOG_ERR(MODULE, "Index header unreadable or foreign; rebuilding from identity sidecars");
    prepareOk_ = rebuildImpl().ok;
    return prepareOk_;
  }
  generation_ = generation;
  if (!noRepair_ && (size < HEADER_BYTES || (size - HEADER_BYTES) % RECORD_BYTES != 0)) {
    LOG_INF(MODULE, "Compacting a torn index tail");
    prepareOk_ = writeFreshIndex(SIZE_MAX, false);
    return prepareOk_;
  }
  prepareOk_ = true;
  return true;
}

bool Store::writeSidecar(const std::string& bookId, const uint8_t (&record)[RECORD_BYTES]) {
  const std::string path = sidecarPath(bookId);
  Storage.ensureDirectoryExists(ROOT_DIR);
  Storage.ensureDirectoryExists(dir_.c_str());
  Storage.ensureDirectoryExists(idsDir_.c_str());
  if (!AtomicFileReplace::recover(MODULE, path)) return false;
  const std::string tmp = AtomicFileReplace::tmpPath(path);
  Storage.remove(tmp.c_str());
  uint8_t header[SIDECAR_HEADER_BYTES] = {};
  putHeaderTag(header, SIDECAR_MAGIC, 1);
  memcpy(header + 5, owner_.bytes, BookOrbitOwnerId::BYTES);
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return false;
    bool ok = out.write(header, sizeof(header)) == sizeof(header);
    ok = ok && out.write(record, RECORD_BYTES) == RECORD_BYTES;
    out.flush();
    if (!out.close() || !ok) {
      Storage.remove(tmp.c_str());
      return false;
    }
  }
  return AtomicFileReplace::verifyTmp(MODULE, path, SIDECAR_HEADER_BYTES + RECORD_BYTES) &&
         AtomicFileReplace::promote(MODULE, path);
}

bool Store::writeFreshIndex(const size_t skipOrdinal, const bool withPending) {
  Storage.ensureDirectoryExists(ROOT_DIR);
  Storage.ensureDirectoryExists(dir_.c_str());
  const uint32_t generation = nextGeneration();
  const std::string tmp = AtomicFileReplace::tmpPath(indexPath_);
  Storage.remove(tmp.c_str());
  size_t written = 0;
  {
    HalFile in;
    size_t records = 0;
    if (!openIndex(in, records)) return false;
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return false;
    encodeHeader(scratch_, generation);
    bool ok = out.write(scratch_, HEADER_BYTES) == HEADER_BYTES;
    written += HEADER_BYTES;
    Entry e;
    for (size_t i = 0; ok && i < records; i++) {
      if (i == skipOrdinal || !readRecord(in, i, e)) continue;  // replaced or corrupt: dropped
      ok = out.write(record_, RECORD_BYTES) == RECORD_BYTES;     // record_ holds this record's bytes
      written += RECORD_BYTES;
    }
    if (withPending) {
      ok = ok && out.write(pending_, RECORD_BYTES) == RECORD_BYTES;
      written += RECORD_BYTES;
    }
    out.flush();
    if (!out.close() || !ok) {
      LOG_ERR(MODULE, "Index rewrite failed");
      Storage.remove(tmp.c_str());
      return false;
    }
  }  // `in` closes here, before any rename touches the live index
  if (!AtomicFileReplace::verifyTmp(MODULE, indexPath_, written)) return false;
  if (!AtomicFileReplace::promote(MODULE, indexPath_)) return false;
  generation_ = generation;
  return true;
}

bool Store::appendPending(const size_t recordsBefore) {
  (void)recordsBefore;  // keys.bin catches up on its own: it appends any records it has not seen
  if (!Storage.exists(indexPath_.c_str())) return writeFreshIndex(SIZE_MAX, true);
  bool ok = false;
  {
    HalFile out = Storage.open(indexPath_.c_str(), O_WRONLY | O_CREAT | O_APPEND);
    if (!out) return false;
    ok = out.write(pending_, RECORD_BYTES) == RECORD_BYTES;
    out.flush();
    ok = out.close() && ok;
  }
  if (!ok) {
    LOG_ERR(MODULE, "Index append failed; the torn tail is compacted on the next open");
    prepared_ = false;
  }
  return ok;
}

namespace {
void keyBytes(const Entry& e, uint8_t* out) {
  putU32(out, BookOrbitRank::fnv32(e.bookId));
  putU32(out + 4, BookOrbitRank::fnv32(e.path));
}
}  // namespace

bool Store::ensureKeys(size_t& records) {
  size_t have = 0;
  bool inStep = false;
  if (Storage.exists(keysPath_.c_str())) {
    HalFile f;
    uint8_t header[DERIVED_HEADER_BYTES];
    if (Storage.openFileForRead(MODULE, keysPath_, f) &&
        f.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) && hasTag(header, KEYS_MAGIC, 1) &&
        getU32(header + 8) == generation_) {
      const size_t size = f.fileSize();
      if ((size - DERIVED_HEADER_BYTES) % KEY_ENTRY_BYTES == 0) {
        have = (size - DERIVED_HEADER_BYTES) / KEY_ENTRY_BYTES;
        inStep = have <= records;
      }
    }
  }
  if (inStep && have == records) return true;
  if (inStep) {  // appends since the keys were written: add only their keys
    HalFile in;
    size_t n = 0;
    bool ok = openIndex(in, n) && n == records;
    HalFile out = Storage.open(keysPath_.c_str(), O_WRONLY | O_CREAT | O_APPEND);
    ok = ok && static_cast<bool>(out);
    Entry e;
    for (size_t i = have; ok && i < records; ++i) {
      uint8_t k[KEY_ENTRY_BYTES] = {};
      if (readRecord(in, i, e)) keyBytes(e, k);
      ok = out.write(k, sizeof(k)) == sizeof(k);
    }
    if (out) ok = out.close() && ok;
    if (ok) return true;
  }
  // Full rebuild of the derived keys.
  const std::string tmp = AtomicFileReplace::tmpPath(keysPath_);
  Storage.remove(tmp.c_str());
  size_t written = 0;
  size_t corrupt = 0;
  {
    HalFile in;
    size_t n = 0;
    if (!openIndex(in, n)) return false;
    records = n;
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return false;
    uint8_t header[DERIVED_HEADER_BYTES] = {};
    putHeaderTag(header, KEYS_MAGIC, 1);
    putU32(header + 8, generation_);
    bool ok = out.write(header, sizeof(header)) == sizeof(header);
    written += sizeof(header);
    Entry e;
    for (size_t i = 0; ok && i < records; ++i) {
      uint8_t k[KEY_ENTRY_BYTES] = {};
      if (readRecord(in, i, e)) keyBytes(e, k);
      else corrupt++;
      ok = out.write(k, sizeof(k)) == sizeof(k);
      written += sizeof(k);
    }
    if (!out.close() || !ok) {
      Storage.remove(tmp.c_str());
      return false;
    }
  }
  if (!AtomicFileReplace::verifyTmp(MODULE, keysPath_, written) || !AtomicFileReplace::promote(MODULE, keysPath_)) {
    return false;
  }
  if (corrupt > 0 && !rebuilding_ && !noRepair_) {
    // A record that fails its checksum loses its book from the index; its sidecar brings it back.
    LOG_ERR(MODULE, "%u corrupt index records; rebuilding from identity sidecars", static_cast<unsigned>(corrupt));
    if (!rebuildImpl().ok) return false;
    HalFile f;
    if (!openIndex(f, records)) return false;
    f.close();
    return ensureKeys(records);
  }
  return true;
}

// Finds the record whose bookId (or, when bookId is empty, path) equals the argument: one
// sequential keys.bin read, then a confirming record read per hash hit. Falls back to a record
// scan when the keys cannot be read.
// Finds the record whose bookId (or, when bookId is empty, path) equals the argument: one
// sequential keys.bin read, then a confirming record read per hash hit. A keys file that cannot be
// read to the end falls back to a full record scan, and a record that cannot be read makes the
// answer IoError, never "not found" -- an upsert must not append a second entry for a book whose
// first entry it merely failed to read (review: below-threshold item).
Lookup Store::findOrdinal(const std::string& bookId, const std::string& path, size_t& ordinal, Entry& out) {
  size_t records = 0;
  {
    HalFile f;
    if (!openIndex(f, records)) return Lookup::IoError;
  }
  if (records == 0) return Lookup::NotFound;
  const bool byId = !bookId.empty();
  const auto matches = [&](const Entry& e) { return byId ? e.bookId == bookId : e.path == path; };
  const bool keysOk = ensureKeys(records);
  HalFile in;
  size_t n = 0;
  if (!openIndex(in, n)) return Lookup::IoError;
  if (n == 0) return Lookup::NotFound;
  Entry e;
  bool scanned = false;
  {
    HalFile kf;
    if (keysOk && Storage.openFileForRead(MODULE, keysPath_, kf) && kf.seekSet(DERIVED_HEADER_BYTES)) {
      const uint32_t want = BookOrbitRank::fnv32(byId ? bookId : path);
      const size_t slot = byId ? 0 : 4;
      constexpr size_t PER_CHUNK = RECORD_BYTES / KEY_ENTRY_BYTES;
      scanned = true;
      for (size_t base = 0; base < n && scanned; base += PER_CHUNK) {
        const size_t take = std::min(PER_CHUNK, n - base);
        if (kf.read(scratch_, take * KEY_ENTRY_BYTES) != static_cast<int>(take * KEY_ENTRY_BYTES)) {
          scanned = false;  // short keys: decide from the records instead
          break;
        }
        for (size_t j = 0; j < take; ++j) {
          if (getU32(scratch_ + j * KEY_ENTRY_BYTES + slot) != want) continue;
          const RecordRead rr = readRecordStatus(in, base + j, e);
          if (rr == RecordRead::IoError) return Lookup::IoError;
          if (rr == RecordRead::Ok && matches(e)) {
            ordinal = base + j;
            out = std::move(e);
            return Lookup::Found;
          }
        }
      }
    }
  }
  if (scanned) return Lookup::NotFound;
  for (size_t i = 0; i < n; ++i) {
    const RecordRead rr = readRecordStatus(in, i, e);
    if (rr == RecordRead::IoError) return Lookup::IoError;
    if (rr == RecordRead::Ok && matches(e)) {
      ordinal = i;
      out = std::move(e);
      return Lookup::Found;
    }
  }
  return Lookup::NotFound;
}

size_t Store::count() {
  if (!prepare()) return 0;
  HalFile f;
  size_t records = 0;
  return openIndex(f, records) ? records : 0;
}

Lookup Store::lookup(const std::string& bookId, Entry& out) {
  if (bookId.empty()) return Lookup::NotFound;
  if (!prepare()) return Lookup::IoError;
  size_t ordinal = 0;
  return findOrdinal(bookId, "", ordinal, out);
}

bool Store::find(const std::string& bookId, Entry& out) { return lookup(bookId, out) == Lookup::Found; }

bool Store::findByPath(const std::string& path, Entry& out) {
  size_t ordinal = 0;
  return !path.empty() && prepare() && findOrdinal("", path, ordinal, out) == Lookup::Found;
}

bool Store::readAt(const uint16_t ordinal, Entry& out) {
  if (!prepare()) return false;
  HalFile f;
  size_t records = 0;
  return openIndex(f, records) && ordinal < records && readRecord(f, ordinal, out);
}

Upsert Store::upsert(const Entry& entry) {
  if (!enabled()) return Upsert::Disabled;
  if (!encode(entry, pending_)) {
    LOG_ERR(MODULE, "Refusing to index an entry whose identifiers do not fit");
    return Upsert::Invalid;
  }
  if (!prepare()) return Upsert::IoError;
  size_t ordinal = SIZE_MAX;
  Entry existing;
  const Lookup lookup = findOrdinal(entry.bookId, "", ordinal, existing);
  if (lookup == Lookup::IoError) return Upsert::IoError;
  const bool found = lookup == Lookup::Found;
  size_t records = 0;
  {
    HalFile f;
    if (!openIndex(f, records)) return Upsert::IoError;
  }
  if (!found && records >= MAX_ENTRIES) {
    LOG_ERR(MODULE, "Index is full (%u books); refusing a new entry", static_cast<unsigned>(records));
    return Upsert::Full;
  }
  encode(entry, pending_);  // a rebuild during the lookup may have reused the buffer
  // Identity first: if the index write below is lost, a rebuild still finds this book.
  if (!writeSidecar(entry.bookId, pending_)) return Upsert::IoError;
  if (found) return writeFreshIndex(ordinal, true) ? Upsert::Ok : Upsert::IoError;
  return appendPending(records) ? Upsert::Ok : Upsert::IoError;
}

size_t Store::findMany(const std::string* bookIds, const size_t count, Entry* out, uint8_t* found) {
  if (found == nullptr || out == nullptr) return 0;
  for (size_t i = 0; i < count; i++) found[i] = 0;
  if (bookIds == nullptr || count == 0 || !prepare()) return 0;
  size_t records = 0;
  {
    HalFile f;
    if (!openIndex(f, records)) return 0;
  }
  if (records == 0) return 0;
  const bool keysOk = ensureKeys(records);
  HalFile in;
  size_t n = 0;
  if (!openIndex(in, n)) return 0;
  std::vector<uint32_t> wants(count);
  for (size_t i = 0; i < count; i++) wants[i] = BookOrbitRank::fnv32(bookIds[i]);
  size_t hits = 0;
  Entry e;
  const auto consider = [&](const size_t ordinal, const uint32_t hash, const bool hashKnown) {
    bool candidate = !hashKnown;
    for (size_t i = 0; !candidate && i < count; i++) candidate = wants[i] == hash;
    if (!candidate || !readRecord(in, ordinal, e)) return;
    for (size_t i = 0; i < count; i++) {
      if (!found[i] && bookIds[i] == e.bookId) {  // one entry per book (upsert invariant)
        out[i] = e;
        found[i] = 1;
        hits++;
      }
    }
  };
  HalFile kf;
  if (keysOk && Storage.openFileForRead(MODULE, keysPath_, kf) && kf.seekSet(DERIVED_HEADER_BYTES)) {
    constexpr size_t PER_CHUNK = RECORD_BYTES / KEY_ENTRY_BYTES;
    for (size_t base = 0; base < n && hits < count; base += PER_CHUNK) {
      const size_t take = std::min(PER_CHUNK, n - base);
      if (kf.read(scratch_, take * KEY_ENTRY_BYTES) != static_cast<int>(take * KEY_ENTRY_BYTES)) break;
      for (size_t j = 0; j < take; ++j) consider(base + j, getU32(scratch_ + j * KEY_ENTRY_BYTES), true);
    }
  } else {
    for (size_t r = 0; r < n && hits < count; r++) consider(r, 0, false);
  }
  return hits;
}

void Store::markDownloaded(const std::string* bookIds, const size_t count, uint8_t* flags) {
  if (flags == nullptr) return;
  for (size_t i = 0; i < count; i++) flags[i] = 0;
  if (bookIds == nullptr || count == 0) return;
  std::vector<Entry> entries(count);
  std::vector<uint8_t> found(count, 0);
  findMany(bookIds, count, entries.data(), found.data());
  for (size_t i = 0; i < count; i++) {
    flags[i] = found[i] && Storage.exists(entries[i].path.c_str()) ? 1 : 0;
  }
}

bool Store::loadView(const Sort sort, const size_t records, BookOrbitBounded::OrdinalList& out, bool& degraded) {
  out.release();
  degraded = false;
  const std::string path = viewPath(sort);
  {
    HalFile f;
    uint8_t header[DERIVED_HEADER_BYTES];
    if (Storage.exists(path.c_str()) && Storage.openFileForRead(MODULE, path, f) &&
        f.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) && hasTag(header, VIEW_MAGIC, 1) &&
        header[5] == static_cast<uint8_t>(sort) && getU32(header + 8) == generation_ &&
        getU32(header + 12) == records) {
      const size_t size = f.fileSize();
      const size_t n = (size - DERIVED_HEADER_BYTES) / 2;
      if ((size - DERIVED_HEADER_BYTES) % 2 == 0 && n <= records) {
        if (!out.assign(n, 0)) return false;  // no 2-byte-per-book list: say so, never abort
        bool ok = true;
        for (size_t at = 0; ok && at < n;) {
          const size_t take = std::min(n - at, RECORD_BYTES / 2);
          ok = f.read(scratch_, take * 2) == static_cast<int>(take * 2);
          for (size_t j = 0; ok && j < take; ++j) {
            out[at + j] = static_cast<uint16_t>(scratch_[2 * j] | scratch_[2 * j + 1] << 8);
            ok = out[at + j] < records;
          }
          at += take;
        }
        if (ok) return true;
        out.release();
      }
    }
  }
  if (records == 0) return true;
  std::unique_ptr<BookOrbitRank::SortKey[]> keys(new (std::nothrow) BookOrbitRank::SortKey[records]);
  if (!keys) {
    // Like CrossPoint's index: no sort memory means record order, never a failed library.
    LOG_ERR(MODULE, "No memory to sort %u books; showing them in index order", static_cast<unsigned>(records));
    degraded = true;
    if (!out.assign(records, 0)) return false;
    for (size_t i = 0; i < records; ++i) out[i] = static_cast<uint16_t>(sort == Sort::Recent ? records - 1 - i : i);
    return true;
  }
  size_t n = 0;
  {
    HalFile in;
    size_t r = 0;
    if (!openIndex(in, r) || r != records) return false;
    Entry e;
    for (size_t i = 0; i < records; ++i) {
      if (!readRecord(in, i, e)) continue;  // corrupt: not browsable
      BookOrbitRank::SortKey& k = keys[n++];
      k.ordinal = static_cast<uint16_t>(i);
      switch (sort) {
        case Sort::Recent:
          BookOrbitRank::newestFirstKey(e.downloadedAt, k);
          k.key[4] = static_cast<uint8_t>(~i >> 8);  // ties: the later upsert first
          k.key[5] = static_cast<uint8_t>(~i);
          break;
        case Sort::Title: BookOrbitRank::textKey(e.title, k); break;
        case Sort::Author: BookOrbitRank::textKey(e.authors, k); break;
        case Sort::Series: BookOrbitRank::seriesKey(e.series, e.seriesIndex, k); break;
      }
    }
  }
  BookOrbitRank::sortKeys(keys.get(), n);
  // The sort keys are freed before the 2-byte list is allocated, so peak use stays at the keys.
  std::unique_ptr<uint16_t[]> sorted(new (std::nothrow) uint16_t[n ? n : 1]);
  if (!sorted) return false;
  for (size_t i = 0; i < n; ++i) sorted[i] = keys[i].ordinal;
  keys.reset();
  if (!out.assign(n, 0)) return false;
  for (size_t i = 0; i < n; ++i) out[i] = sorted[i];
  sorted.reset();
  // Persist (best effort): a failure only means sorting again next time.
  const std::string tmp = AtomicFileReplace::tmpPath(path);
  Storage.remove(tmp.c_str());
  bool ok = false;
  {
    HalFile f;
    if (Storage.openFileForWrite(MODULE, tmp, f)) {
      uint8_t header[DERIVED_HEADER_BYTES] = {};
      putHeaderTag(header, VIEW_MAGIC, 1);
      header[5] = static_cast<uint8_t>(sort);
      putU32(header + 8, generation_);
      putU32(header + 12, static_cast<uint32_t>(records));
      ok = f.write(header, sizeof(header)) == sizeof(header);
      for (size_t at = 0; ok && at < n;) {
        const size_t take = std::min(n - at, RECORD_BYTES / 2);
        for (size_t j = 0; j < take; ++j) {
          scratch_[2 * j] = static_cast<uint8_t>(out[at + j]);
          scratch_[2 * j + 1] = static_cast<uint8_t>(out[at + j] >> 8);
        }
        ok = f.write(scratch_, take * 2) == take * 2;
        at += take;
      }
      ok = f.close() && ok;
    }
  }
  if (!ok || !AtomicFileReplace::verifyTmp(MODULE, path, DERIVED_HEADER_BYTES + 2 * n) ||
      !AtomicFileReplace::promote(MODULE, path)) {
    Storage.remove(tmp.c_str());
  }
  return true;
}

bool Store::ordered(const Sort sort, const std::string& search, BookOrbitBounded::OrdinalList& out, bool* degraded) {
  out.release();
  if (degraded) *degraded = false;
  if (!prepare()) return false;
  size_t records = 0;
  {
    HalFile f;
    if (!openIndex(f, records)) return false;
  }
  bool wasDegraded = false;
  if (!loadView(sort, records, out, wasDegraded)) return false;
  if (degraded) *degraded = wasDegraded;
  if (search.empty()) return true;
  HalFile in;
  size_t n = 0;
  if (!openIndex(in, n)) return false;
  Entry e;
  size_t kept = 0;
  for (const uint16_t ordinal : out) {
    if (!readRecord(in, ordinal, e)) continue;
    if (BookOrbitRank::containsFolded(e.title, search) || BookOrbitRank::containsFolded(e.authors, search) ||
        BookOrbitRank::containsFolded(e.series, search)) {
      out[kept++] = ordinal;
    }
  }
  out.truncate(kept);
  return true;
}

size_t Store::page(const size_t skip, Entry* out, const size_t max) {
  if (out == nullptr || max == 0) return 0;
  BookOrbitBounded::OrdinalList order;
  if (!ordered(Sort::Recent, "", order)) return 0;
  size_t filled = 0;
  for (size_t i = skip; i < order.size() && filled < max; ++i) {
    if (readAt(order[i], out[filled])) filled++;
  }
  return filled;
}

RebuildStats Store::rebuild() {
  RebuildStats stats;
  if (!enabled() || !AtomicFileReplace::recover(MODULE, indexPath_)) return stats;
  stats = rebuildImpl();
  prepared_ = true;
  prepareOk_ = stats.ok;
  return stats;
}

namespace {
constexpr size_t NAME_BUFFER_SIZE = 4 * 255 + 1;  // FAT/exFAT long-name bound, as BookOrbitMigration

bool endsWith(const std::string& s, const char* suffix) {
  const size_t n = strlen(suffix);
  return s.size() > n && s.compare(s.size() - n, n, suffix) == 0;
}

}  // namespace

// Duplicates across identity sources are found on the card, not in a RAM set that would grow to
// 32 KiB at 4,096 books (review finding #2): once a book is emitted it has a valid sidecar (it was
// read from one, or one was just written), so a later source naming the same book is skipped by
// probing that sidecar. The few books whose sidecar could not be written are remembered in a fixed
// 32-entry list; more failures than that abandon the rebuild and keep the previous index.
bool Store::sidecarNames(const std::string& bookId) {
  HalFile f;
  uint8_t header[SIDECAR_HEADER_BYTES];
  Entry e;
  const std::string path = sidecarPath(bookId);
  if (!Storage.exists(path.c_str()) || !Storage.openFileForRead(MODULE, path, f) ||
      f.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) || !hasTag(header, SIDECAR_MAGIC, 1) ||
      memcmp(header + 5, owner_.bytes, BookOrbitOwnerId::BYTES) != 0 ||
      f.read(scratch_, RECORD_BYTES) != static_cast<int>(RECORD_BYTES)) {
    return false;
  }
  return decode(scratch_, e) && e.bookId == bookId;
}

RebuildStats Store::rebuildImpl() {
  RebuildStats stats;
  noSidecarCount_ = 0;
  struct Flag {
    bool& f;
    explicit Flag(bool& b) : f(b) { f = true; }
    ~Flag() { f = false; }
  } flag(rebuilding_);
  Storage.ensureDirectoryExists(ROOT_DIR);
  Storage.ensureDirectoryExists(dir_.c_str());
  const uint32_t generation = nextGeneration();
  const std::string tmp = AtomicFileReplace::tmpPath(indexPath_);
  Storage.remove(tmp.c_str());
  size_t written = 0;
  bool ok = true;
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return stats;
    encodeHeader(scratch_, generation);
    ok = out.write(scratch_, HEADER_BYTES) == HEADER_BYTES;
    written += HEADER_BYTES;
    const auto emit = [&](const uint8_t* record) {
      ok = ok && out.write(record, RECORD_BYTES) == RECORD_BYTES;
      written += RECORD_BYTES;
      stats.total++;
      if (progress_ && stats.total % 32 == 0) progress_(progressContext_, stats.total);
    };
    // A book from the old index or the legacy index that is already emitted (see sidecarNames).
    const auto alreadyEmitted = [&](const std::string& bookId) {
      const uint64_t h = BookOrbitRank::fnv64(bookId);
      for (size_t k = 0; k < noSidecarCount_; ++k) {
        if (noSidecar_[k] == h) return true;
      }
      return sidecarNames(bookId);
    };
    // Adopts a record that had no sidecar: writes one, or remembers the book when it cannot.
    const auto adopt = [&](const std::string& bookId, const uint8_t (&record)[RECORD_BYTES]) {
      if (!writeSidecar(bookId, record)) {
        if (noSidecarCount_ >= NO_SIDECAR_SLOTS) {
          LOG_ERR(MODULE, "Too many sidecar write failures; keeping the previous index");
          ok = false;
          return false;
        }
        noSidecar_[noSidecarCount_++] = BookOrbitRank::fnv64(bookId);
      }
      return true;
    };
    const auto room = [&] { return stats.total < MAX_ENTRIES; };
    // 1. Identity sidecars: authoritative, one per book.
    const auto adoptSidecar = [&](const std::string& path) {
      HalFile f;
      uint8_t header[SIDECAR_HEADER_BYTES];
      Entry e;
      if (!Storage.openFileForRead(MODULE, path, f) ||
          f.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) || !hasTag(header, SIDECAR_MAGIC, 1) ||
          memcmp(header + 5, owner_.bytes, BookOrbitOwnerId::BYTES) != 0 ||
          f.read(record_, RECORD_BYTES) != static_cast<int>(RECORD_BYTES) || !decode(record_, e) ||
          sidecarPath(e.bookId) != path) {
        stats.foreignOrCorrupt++;
        return;
      }
      if (!room()) return;
      stats.sidecars++;
      emit(record_);
    };
    std::vector<std::string> interrupted;
    {
      auto dir = Storage.open(idsDir_.c_str());
      if (dir && dir.isDirectory()) {
        std::unique_ptr<char[]> name(new (std::nothrow) char[NAME_BUFFER_SIZE]);
        if (!name) ok = false;
        dir.rewindDirectory();
        for (auto file = dir.openNextFile(); ok && file; file = dir.openNextFile()) {
          if (file.isDirectory()) continue;
          if (file.getName(name.get(), NAME_BUFFER_SIZE) == 0) continue;
          const std::string entryName = name.get();
          file.close();
          if (endsWith(entryName, ".id.bak") && interrupted.size() < 16) {
            interrupted.push_back(idsDir_ + "/" + entryName.substr(0, entryName.size() - 4));
          } else if (endsWith(entryName, ".id")) {
            adoptSidecar(idsDir_ + "/" + entryName);
          }
        }
        // A scan cut short must not publish an index that silently lacks the rest.
        if (dir.getError() != 0) ok = false;
      }
    }
    for (const auto& path : interrupted) {
      if (ok && AtomicFileReplace::recover(MODULE, path) && Storage.exists(path.c_str())) adoptSidecar(path);
    }
    // 2. The previous index's still-valid records (only when its header is ours).
    if (ok) {
      HalFile in;
      size_t records = 0;
      if (openIndex(in, records)) {
        Entry e;
        for (size_t i = 0; ok && i < records && room(); ++i) {
          if (!readRecord(in, i, e) || alreadyEmitted(e.bookId)) continue;
          memcpy(pending_, record_, RECORD_BYTES);  // the probe above may reuse record_ in a later read
          if (!adopt(e.bookId, pending_)) break;
          stats.fromIndex++;
          emit(pending_);
        }
      }
    }
    // 3. The legacy (version 1, <= 512 books) index, read in place and never modified.
    if (ok && Storage.exists(legacyPath_.c_str())) {
      HalFile in;
      std::unique_ptr<uint8_t[]> raw(new (std::nothrow) uint8_t[legacy::RECORD_BYTES]);
      uint8_t header[legacy::HEADER_BYTES];
      if (raw && Storage.openFileForRead(MODULE, legacyPath_, in) &&
          in.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) &&
          memcmp(header, LEGACY_MAGIC, 4) == 0 && header[4] == legacy::INDEX_VERSION &&
          memcmp(header + 5, owner_.bytes, BookOrbitOwnerId::BYTES) == 0) {
        const size_t size = in.fileSize();
        size_t records = size > legacy::HEADER_BYTES ? (size - legacy::HEADER_BYTES) / legacy::RECORD_BYTES : 0;
        records = std::min(records, legacy::MAX_ENTRIES);
        auto& buffer = *reinterpret_cast<uint8_t(*)[legacy::RECORD_BYTES]>(raw.get());
        Entry e;
        // Newest last in v1, so walk backwards: the newest entry per book wins.
        for (size_t i = records; ok && i-- > 0 && room();) {
          if (!in.seekSet(legacy::HEADER_BYTES + i * legacy::RECORD_BYTES) ||
              in.read(buffer, legacy::RECORD_BYTES) != static_cast<int>(legacy::RECORD_BYTES) ||
              !decodeLegacy(buffer, e) || alreadyEmitted(e.bookId) || !encode(e, pending_)) {
            continue;
          }
          if (!adopt(e.bookId, pending_)) break;
          stats.fromLegacy++;
          emit(pending_);
        }
      }
    }
    out.flush();
    if (!out.close() || !ok) {
      LOG_ERR(MODULE, "Index rebuild failed; the previous index stays live");
      Storage.remove(tmp.c_str());
      return stats;
    }
  }
  if (!AtomicFileReplace::verifyTmp(MODULE, indexPath_, written) || !AtomicFileReplace::promote(MODULE, indexPath_)) {
    stats.total = 0;
    return stats;
  }
  generation_ = generation;
  stats.ok = true;
  LOG_INF(MODULE, "Index rebuilt: %u books (%u sidecars, %u index, %u legacy)", static_cast<unsigned>(stats.total),
          static_cast<unsigned>(stats.sidecars), static_cast<unsigned>(stats.fromIndex),
          static_cast<unsigned>(stats.fromLegacy));
  return stats;
}

}  // namespace BookOrbitLibrary
