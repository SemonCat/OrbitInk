#include "SleepCoverFrame.h"

#include <Logging.h>

#include <cstdint>

namespace sleep_frame {
namespace {
constexpr uint8_t MAGIC[4] = {'O', 'I', 'S', 'F'};
constexpr size_t SIGNED_BYTES = TRAILER_BYTES - 4;  // the trailer CRC covers everything before it

void put16(uint8_t* at, const uint16_t v) {
  at[0] = static_cast<uint8_t>(v);
  at[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* at, const uint32_t v) {
  put16(at, static_cast<uint16_t>(v));
  put16(at + 2, static_cast<uint16_t>(v >> 16));
}
uint16_t get16(const uint8_t* at) { return static_cast<uint16_t>(at[0] | at[1] << 8); }
uint32_t get32(const uint8_t* at) { return get16(at) | static_cast<uint32_t>(get16(at + 2)) << 16; }

bool sameLayout(const Spec& a, const Spec& b) {
  return a.kind == b.kind && a.crop == b.crop && a.planes == b.planes && a.planeBytes == b.planeBytes &&
         a.panelWidth == b.panelWidth && a.panelHeight == b.panelHeight && a.orientation == b.orientation &&
         a.sourceTag == b.sourceTag;
}
}  // namespace

void encodeTrailer(const Spec& spec, const uint32_t planeCrc[MAX_PLANES], uint8_t out[TRAILER_BYTES]) {
  for (size_t i = 0; i < TRAILER_BYTES; ++i) out[i] = 0;
  for (int i = 0; i < 4; ++i) out[i] = MAGIC[i];
  out[4] = VERSION;
  out[5] = static_cast<uint8_t>(spec.kind);
  out[6] = spec.crop ? 1 : 0;
  out[7] = spec.planes;
  put32(out + 8, spec.planeBytes);
  put16(out + 12, spec.panelWidth);
  put16(out + 14, spec.panelHeight);
  put32(out + 16, spec.bookSize);
  for (uint8_t i = 0; i < MAX_PLANES; ++i) put32(out + 20 + 4 * i, i < spec.planes ? planeCrc[i] : 0);
  out[32] = spec.orientation;  // out[33..35] reserved (0)
  put32(out + 36, spec.sourceTag);
  put32(out + 40, spec.bookDigest);
  put32(out + SIGNED_BYTES, crc32Update(0, out, SIGNED_BYTES));
}

bool decodeTrailer(const uint8_t in[TRAILER_BYTES], Trailer& out) {
  for (int i = 0; i < 4; ++i) {
    if (in[i] != MAGIC[i]) return false;
  }
  if (get32(in + SIGNED_BYTES) != crc32Update(0, in, SIGNED_BYTES)) return false;
  out = {};
  out.version = in[4];
  if (in[5] != static_cast<uint8_t>(Kind::Panel) && in[5] != static_cast<uint8_t>(Kind::Contrast)) return false;
  if (in[6] > 1 || in[7] == 0 || in[7] > MAX_PLANES) return false;
  out.spec.kind = static_cast<Kind>(in[5]);
  out.spec.crop = in[6] == 1;
  out.spec.planes = in[7];
  out.spec.planeBytes = get32(in + 8);
  out.spec.panelWidth = get16(in + 12);
  out.spec.panelHeight = get16(in + 14);
  out.spec.bookSize = get32(in + 16);
  for (uint8_t i = 0; i < MAX_PLANES; ++i) out.planeCrc[i] = get32(in + 20 + 4 * i);
  out.spec.orientation = in[32];
  out.spec.sourceTag = get32(in + 36);
  out.spec.bookDigest = get32(in + 40);
  return in[33] == 0 && in[34] == 0 && in[35] == 0;
}

State classify(const bool exists, const uint64_t fileSize, const bool trailerDecoded, const Trailer& trailer,
               const Spec& expected) {
  if (!exists) return State::Absent;
  if (expected.planes == 0 || expected.planes > MAX_PLANES || expected.planeBytes == 0) return State::Invalid;
  if (fileSize != fileBytes(expected) || !trailerDecoded) return State::Invalid;
  if (trailer.version != VERSION || !sameLayout(trailer.spec, expected)) return State::Invalid;
  return trailer.spec.bookSize == expected.bookSize && trailer.spec.bookDigest == expected.bookDigest
             ? State::Valid
             : State::OtherBook;
}

std::string path(const std::string& cacheDir, const Kind kind, const bool crop) {
  return cacheDir + "/sleep_frame_" + (kind == Kind::Panel ? "panel" : "contrast") + (crop ? "_crop" : "_fit") +
         ".bin";
}

std::string coverBookPath(const std::string& cacheDir) { return cacheDir + "/sleep_cover_book.bin"; }

// --- book identity ---------------------------------------------------------------------------------
namespace {
constexpr uint32_t EOCD_SIGNATURE = 0x06054B50;
constexpr size_t EOCD_BYTES = 22;
constexpr size_t CHUNK = 1024;

// CRC of [from, from + bytes) of the file, read CHUNK bytes at a time into a stack buffer.
bool hashRange(HalFile& file, const uint64_t from, uint64_t bytes, uint32_t& crc) {
  uint8_t buffer[CHUNK];
  if (!file.seek(static_cast<size_t>(from))) return false;
  while (bytes > 0) {
    const size_t n = bytes < CHUNK ? static_cast<size_t>(bytes) : CHUNK;
    if (file.read(buffer, n) != static_cast<int>(n)) return false;
    crc = crc32Update(crc, buffer, n);
    bytes -= n;
  }
  return true;
}

// The end record's offset: the last signature with room for the record, searched in the last
// `window` bytes, read backwards CHUNK bytes at a time (overlapping by the record size).
bool findEndRecord(HalFile& file, const uint64_t size, const size_t window, uint64_t& at) {
  if (size < EOCD_BYTES) return false;
  const uint64_t lowest = size > window ? size - window : 0;
  uint8_t buffer[CHUNK + EOCD_BYTES];
  uint64_t end = size;  // search [start, end) for a record start with EOCD_BYTES after it
  while (end > lowest) {
    const uint64_t start = end - lowest > CHUNK ? end - CHUNK : lowest;
    const uint64_t readEnd = end + EOCD_BYTES < size ? end + EOCD_BYTES : size;
    const size_t n = static_cast<size_t>(readEnd - start);
    if (!file.seek(static_cast<size_t>(start)) || file.read(buffer, n) != static_cast<int>(n)) return false;
    for (size_t i = static_cast<size_t>(end - start); i-- > 0;) {
      if (start + i + EOCD_BYTES > size) continue;
      if (get32(buffer + i) == EOCD_SIGNATURE) {
        at = start + i;
        return true;
      }
    }
    end = start;
  }
  return false;
}
}  // namespace

bool bookIdentity(HalFile& file, BookId& out) {
  out = {};
  if (!file) return false;
  const uint64_t size = file.fileSize();
  if (size == 0 || size > UINT32_MAX) return false;
  uint8_t sizeBytes[4];
  put32(sizeBytes, static_cast<uint32_t>(size));
  uint32_t crc = crc32Update(0, sizeBytes, 4);
  uint64_t eocd = 0;
  const bool found = findEndRecord(file, size, TAIL_PROBE, eocd) ||
                     (size > TAIL_PROBE && findEndRecord(file, size, EOCD_MAX_SEARCH, eocd));
  if (!found) {
    // Not a readable ZIP end: the last TAIL_PROBE bytes stand in for it.
    const uint64_t n = size < TAIL_PROBE ? size : TAIL_PROBE;
    if (!hashRange(file, size - n, n, crc)) return false;
  } else {
    uint8_t record[EOCD_BYTES];
    if (!file.seek(static_cast<size_t>(eocd)) || file.read(record, EOCD_BYTES) != static_cast<int>(EOCD_BYTES)) {
      return false;
    }
    crc = crc32Update(crc, record, EOCD_BYTES);
    const uint64_t cdSize = get32(record + 12);
    const uint64_t cdOffset = get32(record + 16);
    // A directory that fits before the end record (ZIP64 markers and damaged values do not): hashed
    // whole or by its two ends. Otherwise the end record alone, plus the bytes just before it.
    if (cdOffset + cdSize <= eocd) {
      if (cdSize <= CD_HASH_LIMIT) {
        if (!hashRange(file, cdOffset, cdSize, crc)) return false;
      } else {
        const uint64_t half = CD_HASH_LIMIT / 2;
        if (!hashRange(file, cdOffset, half, crc) || !hashRange(file, cdOffset + cdSize - half, half, crc)) {
          return false;
        }
      }
    } else {
      const uint64_t n = eocd < CD_HASH_LIMIT ? eocd : CD_HASH_LIMIT;
      if (!hashRange(file, eocd - n, n, crc)) return false;
    }
  }
  out.size = static_cast<uint32_t>(size);
  out.digest = crc;
  return true;
}

bool bookIdentity(const std::string& epubPath, BookId& out) {
  out = {};
  HalFile file;
  if (!Storage.openFileForRead("SLP", epubPath, file)) return false;
  const bool ok = bookIdentity(file, out);
  file.close();
  return ok;
}

namespace {
constexpr uint8_t BOOK_MAGIC[4] = {'O', 'I', 'S', 'B'};
constexpr size_t BOOK_RECORD_BYTES = 16;  // magic, size, digest, CRC of the first 12
}  // namespace

bool loadCoverBook(const std::string& cacheDir, BookId& out) {
  out = {};
  HalFile file;
  const std::string p = coverBookPath(cacheDir);
  if (!Storage.exists(p.c_str()) || !Storage.openFileForRead("SLP", p, file)) return false;
  uint8_t raw[BOOK_RECORD_BYTES];
  const bool read = file.fileSize() == BOOK_RECORD_BYTES &&
                    file.read(raw, BOOK_RECORD_BYTES) == static_cast<int>(BOOK_RECORD_BYTES);
  file.close();
  if (!read) return false;
  for (int i = 0; i < 4; ++i) {
    if (raw[i] != BOOK_MAGIC[i]) return false;
  }
  if (get32(raw + 12) != crc32Update(0, raw, 12)) return false;
  out.size = get32(raw + 4);
  out.digest = get32(raw + 8);
  return true;
}

bool saveCoverBook(const std::string& cacheDir, const BookId& id) {
  uint8_t raw[BOOK_RECORD_BYTES];
  for (int i = 0; i < 4; ++i) raw[i] = BOOK_MAGIC[i];
  put32(raw + 4, id.size);
  put32(raw + 8, id.digest);
  put32(raw + 12, crc32Update(0, raw, 12));
  const std::string p = coverBookPath(cacheDir);
  const std::string temp = p + ".tmp";
  HalFile file;
  Storage.remove(temp.c_str());
  if (!Storage.openFileForWrite("SLP", temp, file)) return false;
  const bool written = file.write(raw, BOOK_RECORD_BYTES) == BOOK_RECORD_BYTES;
  const bool closed = file.close();
  if (!written || !closed) {
    Storage.remove(temp.c_str());
    return false;
  }
  Storage.remove(p.c_str());
  if (!Storage.rename(temp.c_str(), p.c_str())) {
    Storage.remove(temp.c_str());
    return false;
  }
  return true;
}

// --- cover misses ----------------------------------------------------------------------------------
namespace {
constexpr uint8_t MISS_MAGIC[4] = {'O', 'I', 'S', 'M'};
constexpr size_t MISS_BYTES = 20;  // magic, size, digest, reason, failures, skipped, pad, CRC
}  // namespace

std::string missPath(const std::string& coverPath) { return coverPath + ".miss"; }

bool loadMiss(const std::string& coverPath, CoverMiss& out) {
  out = {};
  const std::string p = missPath(coverPath);
  HalFile file;
  if (!Storage.exists(p.c_str()) || !Storage.openFileForRead("SLP", p, file)) return false;
  uint8_t raw[MISS_BYTES];
  const bool read = file.fileSize() == MISS_BYTES && file.read(raw, MISS_BYTES) == static_cast<int>(MISS_BYTES);
  file.close();
  if (!read) return false;
  for (int i = 0; i < 4; ++i) {
    if (raw[i] != MISS_MAGIC[i]) return false;
  }
  if (get32(raw + 16) != crc32Update(0, raw, 16)) return false;
  if (raw[12] != static_cast<uint8_t>(MissReason::NoSource) && raw[12] != static_cast<uint8_t>(MissReason::Decode) &&
      raw[12] != static_cast<uint8_t>(MissReason::Oversize)) {
    return false;
  }
  out.book.size = get32(raw + 4);
  out.book.digest = get32(raw + 8);
  out.reason = static_cast<MissReason>(raw[12]);
  out.failures = raw[13];
  out.skipped = raw[14];
  return true;
}

bool saveMiss(const std::string& coverPath, const CoverMiss& miss) {
  uint8_t raw[MISS_BYTES] = {};
  for (int i = 0; i < 4; ++i) raw[i] = MISS_MAGIC[i];
  put32(raw + 4, miss.book.size);
  put32(raw + 8, miss.book.digest);
  raw[12] = static_cast<uint8_t>(miss.reason);
  raw[13] = miss.failures;
  raw[14] = miss.skipped;
  put32(raw + 16, crc32Update(0, raw, 16));
  const std::string p = missPath(coverPath);
  const std::string temp = p + ".tmp";
  HalFile file;
  Storage.remove(temp.c_str());
  if (!Storage.openFileForWrite("SLP", temp, file)) return false;
  const bool written = file.write(raw, MISS_BYTES) == MISS_BYTES;
  const bool closed = file.close();
  if (!written || !closed) {
    Storage.remove(temp.c_str());
    return false;
  }
  Storage.remove(p.c_str());
  if (!Storage.rename(temp.c_str(), p.c_str())) {
    Storage.remove(temp.c_str());
    return false;
  }
  return true;
}

MissStep missStep(const bool present, const CoverMiss& miss, const BookId& book, CoverMiss& next) {
  next = miss;
  if (!present || miss.book != book) return MissStep::Build;
  if (miss.reason == MissReason::NoSource || miss.reason == MissReason::Oversize) return MissStep::Skip;
  if (miss.failures < DECODE_FAILURES_TRUSTED) return MissStep::Build;
  if (miss.skipped + 1 >= DECODE_RETRY_EVERY) return MissStep::Build;  // the bounded retry
  next.skipped = static_cast<uint8_t>(miss.skipped + 1);
  return MissStep::Skip;
}

bool completeOversize(const std::string& coverPath, const cover_thumb::Box& box) {
  HalFile file;
  if (!Storage.exists(coverPath.c_str()) || !Storage.openFileForRead("SLP", coverPath, file)) return false;
  uint8_t header[54];
  const uint64_t size = file.fileSize();
  const bool read = size >= sizeof(header) && file.read(header, sizeof(header)) == static_cast<int>(sizeof(header));
  file.close();
  if (!read || header[0] != 'B' || header[1] != 'M') return false;
  const uint32_t declared = get32(header + 2);
  const uint32_t offset = get32(header + 10);
  const int32_t width = static_cast<int32_t>(get32(header + 18));
  const int32_t rawHeight = static_cast<int32_t>(get32(header + 22));
  const uint16_t bpp = get16(header + 28);
  if (width <= 0 || rawHeight == 0 || rawHeight == INT32_MIN || (bpp != 1 && bpp != 2)) return false;
  const int64_t height = rawHeight < 0 ? -static_cast<int64_t>(rawHeight) : rawHeight;
  const uint64_t rowBytes = (static_cast<uint64_t>(width) * bpp + 31) / 32 * 4;
  const uint64_t needed = static_cast<uint64_t>(offset) + rowBytes * static_cast<uint64_t>(height);
  if (declared != size || needed != size) return false;  // torn, padded or not what the converter writes
  const bool fits = width <= BMP_MAX_WIDTH && height <= BMP_MAX_HEIGHT &&
                    cover_thumb::fitsBox(width, static_cast<int>(height), box);
  return !fits;
}

CoverMiss afterFailure(const bool present, const CoverMiss& previous, const BookId& book, const MissReason reason) {
  CoverMiss next;
  next.book = book;
  next.reason = reason;
  next.failures = 1;
  next.skipped = 0;
  if (reason == MissReason::Decode && present && previous.book == book && previous.reason == MissReason::Decode) {
    next.failures = previous.failures < UINT8_MAX ? static_cast<uint8_t>(previous.failures + 1) : UINT8_MAX;
  }
  return next;
}

// --- Reader ----------------------------------------------------------------------------------------

State Reader::open(const std::string& framePath, const Spec& expected) {
  close();
  trailer = {};
  if (!Storage.exists(framePath.c_str())) return State::Absent;
  if (!Storage.openFileForRead("SLP", framePath, file) || !file) return classify(true, 0, false, trailer, expected);
  const uint64_t size = file.fileSize();
  uint8_t raw[TRAILER_BYTES];
  bool decoded = false;
  if (size == fileBytes(expected) && file.seek(static_cast<size_t>(size - TRAILER_BYTES)) &&
      file.read(raw, TRAILER_BYTES) == static_cast<int>(TRAILER_BYTES)) {
    decoded = decodeTrailer(raw, trailer);
  }
  const State state = classify(true, size, decoded, trailer, expected);
  if (state != State::Valid) close();
  return state;
}

bool Reader::readAt(const uint8_t plane, uint8_t* buffer) {
  const uint32_t bytes = trailer.spec.planeBytes;
  if (!file || !buffer || plane >= trailer.spec.planes) return false;
  if (!file.seek(static_cast<size_t>(plane) * bytes)) return false;
  if (file.read(buffer, bytes) != static_cast<int>(bytes)) return false;
  return crc32Update(0, buffer, bytes) == trailer.planeCrc[plane];
}

bool Reader::verifyAll(uint8_t* buffer) {
  for (int plane = trailer.spec.planes - 1; plane >= 0; --plane) {
    if (!readAt(static_cast<uint8_t>(plane), buffer)) {
      LOG_ERR("SLP", "Sleep frame plane %d unreadable or corrupt", plane);
      return false;
    }
  }
  return true;
}

bool Reader::readPlane(const uint8_t plane, uint8_t* buffer) { return readAt(plane, buffer); }

void Reader::close() {
  if (file) file.close();
}

// --- Writer ----------------------------------------------------------------------------------------

Writer::~Writer() {
  if (open) abort();
}

bool Writer::begin(const std::string& framePath, const Spec& frameSpec) {
  if (open) abort();
  finalPath = framePath;
  spec = frameSpec;
  added = 0;
  failed = false;
  for (auto& crc : planeCrc) crc = 0;
  if (spec.planes == 0 || spec.planes > MAX_PLANES || spec.planeBytes == 0) return false;
  const std::string temp = finalPath + ".tmp";
  Storage.remove(temp.c_str());  // a stale one from an interrupted sleep
  if (!Storage.openFileForWrite("SLP", temp, file)) return false;
  open = true;
  return true;
}

void Writer::addPlane(const uint8_t* data, const bool drawComplete) {
  if (!open || failed) return;
  if (!data || !drawComplete || added >= spec.planes) {
    failed = true;
    return;
  }
  if (file.write(data, spec.planeBytes) != spec.planeBytes) {
    failed = true;
    return;
  }
  planeCrc[added++] = crc32Update(0, data, spec.planeBytes);
}

bool Writer::commit() {
  if (!open) return false;
  const std::string temp = finalPath + ".tmp";
  bool ok = !failed && added == spec.planes;
  if (ok) {
    uint8_t raw[TRAILER_BYTES];
    encodeTrailer(spec, planeCrc, raw);
    ok = file.write(raw, TRAILER_BYTES) == TRAILER_BYTES;
  }
  const bool closed = file.close();
  open = false;
  ok = ok && closed;
  if (ok) {
    Storage.remove(finalPath.c_str());
    ok = Storage.rename(temp.c_str(), finalPath.c_str());
  }
  if (!ok) {
    Storage.remove(temp.c_str());
    LOG_ERR("SLP", "Sleep frame not saved (planes %u/%u)", static_cast<unsigned>(added),
            static_cast<unsigned>(spec.planes));
  }
  return ok;
}

void Writer::abort() {
  if (!open) return;
  file.close();
  open = false;
  Storage.remove((finalPath + ".tmp").c_str());
}

}  // namespace sleep_frame
