#pragma once

// OrbitInk embedded bitmap font asset ("OIEF" v1): one 1-bit master raster of every glyph, coded
// with a static context model (EmbeddedFontCodec.h), scaled per glyph at runtime
// (EmbeddedFontScaler.h). Built by scripts/embedded_font/build_embedded_font.py; the
// asset itself is generated privately and linked only into opt-in builds (EmbeddedFontAsset.h).
//
// Layout (little-endian, every offset from the start of the asset):
//   header       HEADER_BYTES, see the field offsets below
//   cmap bitset  8192 B: bit (cp & 7) of byte (cp >> 3) set when BMP code point cp has a glyph
//   rank table   RANK_BLOCKS x u16: glyphs before each 512-code-point block of the BMP
//   smp list     smpCount x u32, ascending: supplementary-plane code points, after every BMP glyph
//   records      glyphCount x RECORD_BYTES, in code-point order (BMP ascending, then the smp list):
//                  u8 width, u8 height        master ink box (0 x 0 for a blank glyph)
//                  i8 left, i8 top            pen-relative box corner in master pixels (top: up)
//                  u8 advance class           index into the advance table
//                  u24 stream offset          start of this glyph's bits; end = next record's start (8 bytes)
//   advances     advanceCount x u16: advance widths in font units
//   probs        CONTEXTS x u16: P(pixel is ink | context), 12-bit, 1..4095
//   stream       streamSize bytes of per-glyph arithmetic-coded bitmaps
//
// Pure and allocation-free: host tests and the firmware share it. An asset is either mapped in
// memory (flash, a test buffer) or external (an SD file through a Reader: the cmap, rank, smp and
// advance tables resident, records and glyph codes read per glyph), optionally accelerated by an
// in-memory subset of the same family (Asset::attachExternal).

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace embedded_font {

constexpr uint8_t MAGIC[4] = {'O', 'I', 'E', 'F'};
constexpr uint16_t VERSION = 1;
constexpr uint32_t HEADER_BYTES = 96;
constexpr uint32_t CMAP_BYTES = 8192;
constexpr uint32_t RANK_BLOCK_CPS = 512;
constexpr uint32_t RANK_BLOCKS = 0x10000 / RANK_BLOCK_CPS;
constexpr uint32_t RECORD_BYTES = 8;
constexpr uint32_t CONTEXT_BITS = 12;
constexpr uint32_t CONTEXTS = 1u << CONTEXT_BITS;
constexpr uint32_t PROB_BITS = 12;
constexpr uint32_t PROB_ONE = 1u << PROB_BITS;
// A master glyph larger than this is refused at decode (bounds the scratch buffers).
constexpr uint8_t MAX_MASTER_DIM = 160;
constexpr size_t NAME_BYTES = 16;

inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t rd24(const uint8_t* p) { return p[0] | (p[1] << 8) | (static_cast<uint32_t>(p[2]) << 16); }
inline uint32_t rd32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// FNV-1a 32 over the asset body (everything after the header): the asset's identity, which seeds
// the renderer font ids so section caches never outlive a changed font.
inline uint32_t fnv1a(const uint8_t* data, size_t len, uint32_t hash = 2166136261u) {
  for (size_t i = 0; i < len; ++i) {
    hash ^= data[i];
    hash *= 16777619u;
  }
  return hash;
}

struct GlyphRecord {
  uint8_t width = 0;
  uint8_t height = 0;
  int8_t left = 0;
  int8_t top = 0;
  uint16_t advanceUnits = 0;
  uint32_t streamBegin = 0;
  uint32_t streamEnd = 0;
};

// Random access to the bytes of an asset that is not mapped in memory (a file on the SD card).
// False on any short or failed read; the asset then reports the glyph as missing.
class Reader {
 public:
  virtual bool read(uint32_t offset, uint8_t* dst, uint32_t len) = 0;

 protected:
  ~Reader() = default;
};

// Where an asset's sections are, from its header alone (Asset::layout()).
struct Layout {
  uint32_t total = 0;
  uint32_t glyphCount = 0, smpCount = 0;
  uint16_t advanceCount = 0;
  uint32_t cmapOff = 0, rankOff = 0, smpOff = 0, recOff = 0, advOff = 0, probOff = 0, streamOff = 0, streamSize = 0;
  // RAM an external asset keeps resident: cmap, rank table, smp list, advances, and the probability
  // table unless it is shared with an accelerator (Asset::attachExternal).
  size_t residentBytes(const bool ownProbs) const {
    return CMAP_BYTES + RANK_BLOCKS * 2 + smpCount * 4ull + advanceCount * 2ull + (ownProbs ? CONTEXTS * 2 : 0);
  }
};

// A validated view over an asset in flash (or a test buffer), or over an asset on the SD card whose
// small tables are resident and whose records and glyph codes are read on demand (external mode).
// All accessors are bounds-checked against what was proved; a malformed asset is refused whole.
class Asset {
 public:
  enum class Error : uint8_t { None, TooSmall, Magic, Version, Bounds, Counts, Rank, Smp, Hash, Name, Accel, Io };

  // External assets allow at most this many supplementary-plane glyphs and advance classes (their
  // tables stay in RAM); the records reference an advance class with one byte anyway.
  static constexpr uint32_t MAX_EXTERNAL_SMP = 4096;
  static constexpr uint16_t MAX_EXTERNAL_ADVANCES = 256;

  // `verifyHash`: also check the body's FNV-1a against the header. Host tools and tests do; the
  // firmware skips it (about 1 MB of flash reads at boot) because the bootloader already verified
  // the whole image's SHA-256 before running it.
  Error parse(const uint8_t* data, size_t size, const bool verifyHash = true) {
    *this = Asset{};
    if (data == nullptr || size < HEADER_BYTES) return Error::TooSmall;
    Error e = readHeader(data, size);
    if (e != Error::None) return e;
    cmap_ = data + layout_.cmapOff;
    rank_ = data + layout_.rankOff;
    smp_ = data + layout_.smpOff;
    records_ = data + layout_.recOff;
    advances_ = data + layout_.advOff;
    probs_ = data + layout_.probOff;
    stream_ = data + layout_.streamOff;
    e = checkTables();
    if (e != Error::None) return e;
    if (verifyHash && fnv1a(data + HEADER_BYTES, layout_.total - HEADER_BYTES) != hash_) return Error::Hash;
    valid_ = true;
    return Error::None;
  }

  // The section layout a header describes for a file of `fileSize` bytes (header checks only).
  static Error layout(const uint8_t* header, const uint32_t fileSize, Layout& out) {
    Asset probe;
    const Error e = probe.readHeader(header, fileSize);
    if (e == Error::None) out = probe.layout_;
    return e;
  }

  // External mode. `header`: the file's first HEADER_BYTES; `resident`: layout().residentBytes()
  // bytes holding, in this order, the cmap, rank table, smp list, advances and (when `accel` is
  // nullptr) the probability table, read from the file at the layout's offsets. Both stay owned by
  // the caller and must outlive this asset, as must `reader`.
  //
  // `accel`: an in-memory asset of the same family whose glyphs are a subset of this one, with
  // byte-identical records and codes (the image's UI subset). Its glyphs are taken from it first
  // (no I/O), it supplies the probability table (checked against the file's, which must be equal),
  // and its metrics must equal these. Error::Accel when it does not match.
  Error attachExternal(Reader& reader, const uint8_t* header, const uint32_t fileSize, const uint8_t* resident,
                       const Asset* accel) {
    *this = Asset{};
    if (header == nullptr || resident == nullptr) return Error::TooSmall;
    Error e = readHeader(header, fileSize);
    if (e != Error::None) return e;
    if (layout_.smpCount > MAX_EXTERNAL_SMP || layout_.advanceCount > MAX_EXTERNAL_ADVANCES) return Error::Counts;
    const uint8_t* p = resident;
    cmap_ = p;
    p += CMAP_BYTES;
    rank_ = p;
    p += RANK_BLOCKS * 2;
    smp_ = p;
    p += layout_.smpCount * 4;
    advances_ = p;
    p += layout_.advanceCount * 2;
    if (accel != nullptr) {
      if (!accel->valid() || accel->external() || std::strcmp(accel->name(), nameBuf_) != 0 ||
          accel->masterPpem() != masterPpem_ || accel->upem() != upem_ || accel->ascenderUnits() != ascUnits_ ||
          accel->descenderUnits() != descUnits_ || accel->lineHeightUnits() != lineUnits_ ||
          accel->maxMasterWidth() > maxW_ || accel->maxMasterHeight() > maxH_ || accel->glyphCount() > glyphCount_) {
        *this = Asset{};
        return Error::Accel;
      }
      // The file's table must be the accelerator's, chunk by chunk (no 8 KB copy in RAM).
      uint8_t chunk[256];
      for (uint32_t off = 0; off < CONTEXTS * 2; off += sizeof(chunk)) {
        if (!reader.read(layout_.probOff + off, chunk, sizeof(chunk))) {
          *this = Asset{};
          return Error::Io;
        }
        if (std::memcmp(chunk, accel->probs() + off, sizeof(chunk)) != 0) {
          *this = Asset{};
          return Error::Accel;
        }
      }
      probs_ = accel->probs();
    } else {
      probs_ = p;
    }
    reader_ = &reader;
    accel_ = accel;
    e = checkTables();
    if (e != Error::None) {
      *this = Asset{};
      return e;
    }
    valid_ = true;
    return Error::None;
  }

  bool valid() const { return valid_; }
  bool external() const { return reader_ != nullptr; }
  const Asset* accelerator() const { return accel_; }
  uint16_t masterPpem() const { return masterPpem_; }
  uint16_t upem() const { return upem_; }
  int16_t ascenderUnits() const { return ascUnits_; }
  int16_t descenderUnits() const { return descUnits_; }
  uint16_t lineHeightUnits() const { return lineUnits_; }
  uint32_t glyphCount() const { return glyphCount_; }
  uint32_t totalSize() const { return layout_.total; }
  uint8_t maxMasterWidth() const { return maxW_; }
  uint8_t maxMasterHeight() const { return maxH_; }
  uint32_t contentHash() const { return hash_; }
  const char* name() const { return nameBuf_; }
  const uint8_t* probs() const { return probs_; }
  // The largest glyph code an external asset reads (a coded glyph is far below its raw bits; a
  // longer record is refused as damaged). The caller's code buffer for code().
  size_t maxCodeBytes() const { return 2 * rowStride8(maxW_) * maxH_ + 64; }

  // Glyph index of `cp` in this asset, or -1 when it has no glyph for it. No allocation, no I/O.
  int32_t glyphIndex(const uint32_t cp) const {
    if (!valid_) return -1;
    if (cp < 0x10000) {
      if ((cmap_[cp >> 3] & (1u << (cp & 7))) == 0) return -1;
      uint32_t index = rd16(rank_ + 2 * (cp / RANK_BLOCK_CPS));
      const uint32_t blockFirstByte = (cp / RANK_BLOCK_CPS) * (RANK_BLOCK_CPS / 8);
      for (uint32_t i = blockFirstByte; i < (cp >> 3); ++i) index += popcount8(cmap_[i]);
      index += popcount8(static_cast<uint8_t>(cmap_[cp >> 3] & ((1u << (cp & 7)) - 1)));
      return static_cast<int32_t>(index);
    }
    uint32_t lo = 0, hi = smpCount_;
    while (lo < hi) {
      const uint32_t mid = (lo + hi) / 2;
      const uint32_t v = rd32(smp_ + 4 * mid);
      if (v == cp) return static_cast<int32_t>(bmpCount_ + mid);
      if (v < cp) lo = mid + 1;
      else hi = mid;
    }
    return -1;
  }

  // This asset or its accelerator has a glyph for `cp`. No I/O.
  bool covers(const uint32_t cp) const {
    return glyphIndex(cp) >= 0 || (accel_ != nullptr && accel_->glyphIndex(cp) >= 0);
  }

  // False for an index out of range, a failed read, or a record that does not fit the stream
  // (never trusted). External mode reads the record (and the next one's start) from the reader.
  bool record(const uint32_t index, GlyphRecord& out) const {
    if (!valid_ || index >= glyphCount_) return false;
    uint8_t buf[2 * RECORD_BYTES];
    const uint8_t* r = nullptr;
    const bool last = index + 1 >= glyphCount_;
    if (reader_ != nullptr) {
      const uint32_t want = last ? RECORD_BYTES : 2 * RECORD_BYTES;
      if (!reader_->read(layout_.recOff + index * RECORD_BYTES, buf, want)) return false;
      r = buf;
    } else {
      r = records_ + static_cast<size_t>(index) * RECORD_BYTES;
    }
    out.width = r[0];
    out.height = r[1];
    out.left = static_cast<int8_t>(r[2]);
    out.top = static_cast<int8_t>(r[3]);
    if (r[4] >= advanceCount_) return false;
    out.advanceUnits = rd16(advances_ + 2 * r[4]);
    out.streamBegin = rd24(r + 5);
    out.streamEnd = last ? streamSize_ : rd24(r + RECORD_BYTES + 5);
    if (out.streamBegin > out.streamEnd || out.streamEnd > streamSize_) return false;
    if ((out.width == 0) != (out.height == 0) || out.width > maxW_ || out.height > maxH_) return false;
    if (reader_ != nullptr && out.streamEnd - out.streamBegin > maxCodeBytes()) return false;
    return true;
  }

  // The asset that holds `cp`'s glyph (the accelerator first, then this one) with its record, or
  // nullptr. Decode with the returned asset's code() and probs().
  const Asset* find(const uint32_t cp, GlyphRecord& out) const {
    if (accel_ != nullptr) {
      const int32_t i = accel_->glyphIndex(cp);
      if (i >= 0 && accel_->record(static_cast<uint32_t>(i), out)) return accel_;
    }
    const int32_t i = glyphIndex(cp);
    if (i < 0 || !record(static_cast<uint32_t>(i), out)) return nullptr;
    return this;
  }

  // The arithmetic code of `rec` (from record()/find() on this asset): a pointer into the mapped
  // stream, or for an external asset its bytes read into `buf` (`cap` >= maxCodeBytes()). nullptr
  // when the read fails or does not fit.
  const uint8_t* code(const GlyphRecord& rec, uint8_t* buf, const size_t cap) const {
    if (!valid_ || rec.streamBegin > rec.streamEnd || rec.streamEnd > streamSize_) return nullptr;
    if (reader_ == nullptr) return stream_ + rec.streamBegin;
    const uint32_t len = rec.streamEnd - rec.streamBegin;
    if (buf == nullptr || len > cap) return nullptr;
    if (len == 0) return buf;
    return reader_->read(layout_.streamOff + rec.streamBegin, buf, len) ? buf : nullptr;
  }

  // Memory mode only (nullptr for an external asset): the packer and tests read codes directly.
  const uint8_t* stream() const { return stream_; }

 private:
  static uint32_t popcount8(uint8_t v) {
    v = static_cast<uint8_t>(v - ((v >> 1) & 0x55));
    v = static_cast<uint8_t>((v & 0x33) + ((v >> 2) & 0x33));
    return (v + (v >> 4)) & 0x0F;
  }
  static size_t rowStride8(const uint8_t w) { return (static_cast<size_t>(w) + 7) / 8; }

  // Header fields and section bounds. `size`: the bytes available (memory mode) or the file size.
  // The header itself is always HEADER_BYTES readable bytes.
  Error readHeader(const uint8_t* data, const size_t size) {
    if (data == nullptr || size < HEADER_BYTES) return Error::TooSmall;
    if (std::memcmp(data, MAGIC, 4) != 0) return Error::Magic;
    if (rd16(data + 4) != VERSION || rd16(data + 6) != HEADER_BYTES) return Error::Version;
    const uint32_t total = rd32(data + 64);
    if (total != size) return Error::Bounds;
    masterPpem_ = rd16(data + 8);
    upem_ = rd16(data + 10);
    ascUnits_ = static_cast<int16_t>(rd16(data + 12));
    descUnits_ = static_cast<int16_t>(rd16(data + 14));
    lineUnits_ = rd16(data + 16);
    advanceCount_ = rd16(data + 18);
    glyphCount_ = rd32(data + 20);
    bmpCount_ = rd32(data + 24);
    smpCount_ = rd32(data + 28);
    Layout& l = layout_;
    l.total = total;
    l.glyphCount = glyphCount_;
    l.smpCount = smpCount_;
    l.advanceCount = advanceCount_;
    l.cmapOff = rd32(data + 32);
    l.rankOff = rd32(data + 36);
    l.smpOff = rd32(data + 40);
    l.recOff = rd32(data + 44);
    l.advOff = rd32(data + 48);
    l.probOff = rd32(data + 52);
    l.streamOff = rd32(data + 56);
    l.streamSize = rd32(data + 60);
    maxW_ = data[88];
    maxH_ = data[89];
    if (masterPpem_ == 0 || upem_ == 0 || lineUnits_ == 0 || advanceCount_ == 0 || glyphCount_ == 0 ||
        static_cast<uint64_t>(bmpCount_) + smpCount_ != glyphCount_ || glyphCount_ > 0x1000000u || maxW_ == 0 ||
        maxH_ == 0 || maxW_ > MAX_MASTER_DIM || maxH_ > MAX_MASTER_DIM) {
      return Error::Counts;
    }
    const auto within = [total](const uint64_t off, const uint64_t len) {
      return off >= HEADER_BYTES && off + len <= total;
    };
    if (!within(l.cmapOff, CMAP_BYTES) || !within(l.rankOff, RANK_BLOCKS * 2ull) ||
        !within(l.smpOff, smpCount_ * 4ull) || !within(l.recOff, static_cast<uint64_t>(glyphCount_) * RECORD_BYTES) ||
        !within(l.advOff, advanceCount_ * 2ull) || !within(l.probOff, CONTEXTS * 2ull) ||
        !within(l.streamOff, l.streamSize) || l.streamSize > 0xFFFFFFu) {
      return Error::Bounds;
    }
    if (data[72] == '\0' || data[72 + NAME_BYTES - 1] != '\0') return Error::Name;
    std::memcpy(nameBuf_, data + 72, NAME_BYTES);
    streamSize_ = l.streamSize;
    hash_ = rd32(data + 68);
    return Error::None;
  }

  // Rank table: non-decreasing, each block's count equal to its bitset population, total = BMP;
  // the smp list ascending; every probability in 1..4095.
  Error checkTables() const {
    uint32_t running = 0;
    for (uint32_t b = 0; b < RANK_BLOCKS; ++b) {
      if (rd16(rank_ + 2 * b) != running) return Error::Rank;
      for (uint32_t i = 0; i < RANK_BLOCK_CPS / 8; ++i) running += popcount8(cmap_[b * (RANK_BLOCK_CPS / 8) + i]);
    }
    if (running != bmpCount_) return Error::Rank;
    uint32_t prev = 0xFFFF;
    for (uint32_t i = 0; i < smpCount_; ++i) {
      const uint32_t cp = rd32(smp_ + 4 * i);
      if (cp <= prev || cp > 0x10FFFF) return Error::Smp;
      prev = cp;
    }
    for (uint32_t i = 0; i < CONTEXTS; ++i) {
      const uint16_t p = rd16(probs_ + 2 * i);
      if (p == 0 || p >= PROB_ONE) return Error::Counts;
    }
    return Error::None;
  }

  bool valid_ = false;
  uint16_t masterPpem_ = 0, upem_ = 0, lineUnits_ = 0, advanceCount_ = 0;
  int16_t ascUnits_ = 0, descUnits_ = 0;
  uint32_t glyphCount_ = 0, bmpCount_ = 0, smpCount_ = 0, streamSize_ = 0, hash_ = 0;
  uint8_t maxW_ = 0, maxH_ = 0;
  Layout layout_{};
  const uint8_t *cmap_ = nullptr, *rank_ = nullptr, *smp_ = nullptr, *records_ = nullptr, *advances_ = nullptr,
                *probs_ = nullptr, *stream_ = nullptr;
  Reader* reader_ = nullptr;
  const Asset* accel_ = nullptr;
  // A copy of the header's NUL-terminated name (an external asset keeps no header buffer).
  char nameBuf_[NAME_BYTES] = {};
};

}  // namespace embedded_font
