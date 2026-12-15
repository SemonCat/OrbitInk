#pragma once

// OrbitInk embedded bitmap font asset ("OIEF" v1): one 1-bit master raster of every glyph, coded
// with a static context model (EmbeddedFontCodec.h), scaled per glyph at runtime
// (EmbeddedFontScaler.h). Built by lib/EpdFont/scripts/embedded_font/build_embedded_font.py; the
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
// Pure and allocation-free: host tests and the firmware share it.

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

// A validated view over an asset in flash (or a test buffer). All accessors are bounds-checked
// against what parse() proved; a malformed asset is refused as a whole.
class Asset {
 public:
  enum class Error : uint8_t { None, TooSmall, Magic, Version, Bounds, Counts, Rank, Smp, Hash, Name };

  // `verifyHash`: also check the body's FNV-1a against the header. Host tools and tests do; the
  // firmware skips it (about 1 MB of flash reads at boot) because the bootloader already verified
  // the whole image's SHA-256 before running it.
  Error parse(const uint8_t* data, size_t size, const bool verifyHash = true) {
    *this = Asset{};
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
    const uint32_t cmapOff = rd32(data + 32), rankOff = rd32(data + 36), smpOff = rd32(data + 40);
    const uint32_t recOff = rd32(data + 44), advOff = rd32(data + 48), probOff = rd32(data + 52);
    const uint32_t streamOff = rd32(data + 56), streamSize = rd32(data + 60);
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
    if (!within(cmapOff, CMAP_BYTES) || !within(rankOff, RANK_BLOCKS * 2ull) || !within(smpOff, smpCount_ * 4ull) ||
        !within(recOff, static_cast<uint64_t>(glyphCount_) * RECORD_BYTES) || !within(advOff, advanceCount_ * 2ull) ||
        !within(probOff, CONTEXTS * 2ull) || !within(streamOff, streamSize) || streamSize > 0xFFFFFFu) {
      return Error::Bounds;
    }
    if (data[72] == '\0' || data[72 + NAME_BYTES - 1] != '\0') return Error::Name;
    cmap_ = data + cmapOff;
    rank_ = data + rankOff;
    smp_ = data + smpOff;
    records_ = data + recOff;
    advances_ = data + advOff;
    probs_ = data + probOff;
    stream_ = data + streamOff;
    streamSize_ = streamSize;
    name_ = reinterpret_cast<const char*>(data + 72);
    // Rank table: non-decreasing, each block's count equal to its bitset population, total = BMP.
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
    hash_ = rd32(data + 68);
    if (verifyHash && fnv1a(data + HEADER_BYTES, total - HEADER_BYTES) != hash_) return Error::Hash;
    valid_ = true;
    return Error::None;
  }

  bool valid() const { return valid_; }
  uint16_t masterPpem() const { return masterPpem_; }
  uint16_t upem() const { return upem_; }
  int16_t ascenderUnits() const { return ascUnits_; }
  int16_t descenderUnits() const { return descUnits_; }
  uint16_t lineHeightUnits() const { return lineUnits_; }
  uint32_t glyphCount() const { return glyphCount_; }
  uint8_t maxMasterWidth() const { return maxW_; }
  uint8_t maxMasterHeight() const { return maxH_; }
  uint32_t contentHash() const { return hash_; }
  const char* name() const { return name_; }
  const uint8_t* probs() const { return probs_; }

  // Glyph index of `cp`, or -1 when the font has no glyph for it. No allocation, no I/O.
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

  // False for an index out of range or a record that does not fit the stream (never trusted).
  bool record(const uint32_t index, GlyphRecord& out) const {
    if (!valid_ || index >= glyphCount_) return false;
    const uint8_t* r = records_ + static_cast<size_t>(index) * RECORD_BYTES;
    out.width = r[0];
    out.height = r[1];
    out.left = static_cast<int8_t>(r[2]);
    out.top = static_cast<int8_t>(r[3]);
    if (r[4] >= advanceCount_) return false;
    out.advanceUnits = rd16(advances_ + 2 * r[4]);
    out.streamBegin = rd24(r + 5);
    out.streamEnd = index + 1 < glyphCount_ ? rd24(r + RECORD_BYTES + 5) : streamSize_;
    if (out.streamBegin > out.streamEnd || out.streamEnd > streamSize_) return false;
    if ((out.width == 0) != (out.height == 0) || out.width > maxW_ || out.height > maxH_) return false;
    return true;
  }

  const uint8_t* stream() const { return stream_; }

 private:
  static uint32_t popcount8(uint8_t v) {
    v = static_cast<uint8_t>(v - ((v >> 1) & 0x55));
    v = static_cast<uint8_t>((v & 0x33) + ((v >> 2) & 0x33));
    return (v + (v >> 4)) & 0x0F;
  }

  bool valid_ = false;
  uint16_t masterPpem_ = 0, upem_ = 0, lineUnits_ = 0, advanceCount_ = 0;
  int16_t ascUnits_ = 0, descUnits_ = 0;
  uint32_t glyphCount_ = 0, bmpCount_ = 0, smpCount_ = 0, streamSize_ = 0, hash_ = 0;
  uint8_t maxW_ = 0, maxH_ = 0;
  const uint8_t *cmap_ = nullptr, *rank_ = nullptr, *smp_ = nullptr, *records_ = nullptr, *advances_ = nullptr,
                *probs_ = nullptr, *stream_ = nullptr;
  const char* name_ = "";
};

}  // namespace embedded_font
