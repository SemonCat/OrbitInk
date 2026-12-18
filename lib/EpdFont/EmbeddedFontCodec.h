#pragma once

// Bit-exact coder for the embedded font's master glyphs (EmbeddedFontFormat.h).
//
// Each glyph is coded on its own (random access): its w x h 1-bit pixels in row-major order,
// every pixel by a binary arithmetic coder whose probability comes from a STATIC table indexed by
// 12 already-coded neighbours (the template below; pixels outside the glyph read as 0). The table
// is trained over the whole corpus by the packer and stored in the asset.
//
// The arithmetic coder is the classic 32-bit low/high coder with bit-level output and pending
// (underflow) bits; probabilities are 12-bit. Only 32-bit arithmetic: the split uses
// (range >> 12) * p, which is exact enough because the range never drops below 2^30 after
// renormalisation. Encoder and decoder share this header, so the packer (host) and the firmware
// can never disagree. The decoder reads past the end of a glyph's bytes as zero bits.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "EmbeddedFontFormat.h"

namespace embedded_font {

// (dx, dy) of each context bit, dy <= 0: bit k of the context is the pixel at (x + dx, y + dy).
constexpr int8_t TEMPLATE[CONTEXT_BITS][2] = {{-1, 0},  {-2, 0},  {-3, 0}, {-4, 0}, {-2, -1}, {-1, -1},
                                              {0, -1},  {1, -1},   {2, -1}, {-1, -2}, {0, -2}, {1, -2}};

// 1-bit raster helpers: rows packed MSB-first with a row stride of (w + 7) / 8 bytes.
inline size_t rowStride(const uint8_t w) { return (static_cast<size_t>(w) + 7) / 8; }
inline bool pixelAt(const uint8_t* bits, const int w, const int h, const int x, const int y) {
  if (x < 0 || y < 0 || x >= w || y >= h) return false;
  return (bits[static_cast<size_t>(y) * rowStride(static_cast<uint8_t>(w)) + (x >> 3)] >> (7 - (x & 7))) & 1;
}
inline uint32_t contextAt(const uint8_t* bits, const int w, const int h, const int x, const int y) {
  uint32_t ctx = 0;
  for (uint32_t k = 0; k < CONTEXT_BITS; ++k) {
    ctx |= static_cast<uint32_t>(pixelAt(bits, w, h, x + TEMPLATE[k][0], y + TEMPLATE[k][1])) << k;
  }
  return ctx;
}

class ArithmeticEncoder {
 public:
  void encode(const bool bit, const uint16_t p1) {
    const uint32_t range = high_ - low_;  // + 1 omitted: >= 2^30 here, matches the decoder
    const uint32_t split = low_ + (range >> PROB_BITS) * (PROB_ONE - p1) - 1;
    if (bit) low_ = split + 1;
    else high_ = split;
    for (;;) {
      if (high_ < 0x80000000u) {
        emit(false);
      } else if (low_ >= 0x80000000u) {
        emit(true);
        low_ -= 0x80000000u;
        high_ -= 0x80000000u;
      } else if (low_ >= 0x40000000u && high_ < 0xC0000000u) {
        ++pending_;
        low_ -= 0x40000000u;
        high_ -= 0x40000000u;
      } else {
        break;
      }
      low_ <<= 1;
      high_ = (high_ << 1) | 1;
    }
  }
  // Terminates the code; the output is padded with zero bits to a byte.
  std::vector<uint8_t> finish() {
    ++pending_;
    emit(low_ >= 0x40000000u);
    while (nbits_ != 0) put(false);
    return std::move(out_);
  }

 private:
  void emit(const bool bit) {
    put(bit);
    for (; pending_ > 0; --pending_) put(!bit);
  }
  void put(const bool bit) {
    acc_ = static_cast<uint8_t>((acc_ << 1) | (bit ? 1 : 0));
    if (++nbits_ == 8) {
      out_.push_back(acc_);
      acc_ = 0;
      nbits_ = 0;
    }
  }
  uint32_t low_ = 0, high_ = 0xFFFFFFFFu, pending_ = 0;
  uint8_t acc_ = 0, nbits_ = 0;
  std::vector<uint8_t> out_;
};

class ArithmeticDecoder {
 public:
  ArithmeticDecoder(const uint8_t* data, const size_t len) : data_(data), len_(len) {
    for (int i = 0; i < 32; ++i) value_ = (value_ << 1) | next();
  }
  bool decode(const uint16_t p1) {
    const uint32_t range = high_ - low_;
    const uint32_t split = low_ + (range >> PROB_BITS) * (PROB_ONE - p1) - 1;
    const bool bit = value_ > split;
    if (bit) low_ = split + 1;
    else high_ = split;
    for (;;) {
      if (high_ < 0x80000000u) {
        // nothing to subtract
      } else if (low_ >= 0x80000000u) {
        low_ -= 0x80000000u;
        high_ -= 0x80000000u;
        value_ -= 0x80000000u;
      } else if (low_ >= 0x40000000u && high_ < 0xC0000000u) {
        low_ -= 0x40000000u;
        high_ -= 0x40000000u;
        value_ -= 0x40000000u;
      } else {
        break;
      }
      low_ <<= 1;
      high_ = (high_ << 1) | 1;
      value_ = (value_ << 1) | next();
    }
    return bit;
  }

 private:
  uint32_t next() {
    const size_t byte = pos_ >> 3;
    const uint32_t bit = byte < len_ ? (data_[byte] >> (7 - (pos_ & 7))) & 1 : 0;
    ++pos_;
    return bit;
  }
  const uint8_t* data_;
  size_t len_;
  size_t pos_ = 0;
  uint32_t low_ = 0, high_ = 0xFFFFFFFFu, value_ = 0;
};

// Codes a w x h raster (row stride rowStride(w)).
inline std::vector<uint8_t> encodeGlyph(const uint8_t* bits, const uint8_t w, const uint8_t h, const uint16_t* probs) {
  ArithmeticEncoder enc;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) enc.encode(pixelAt(bits, w, h, x, y), probs[contextAt(bits, w, h, x, y)]);
  }
  return enc.finish();
}

// Decodes into `out` (rowStride(w) * h bytes, zeroed here). `probs` is the asset's table: either a
// host array or the little-endian u16 table in flash (`probsLe`).
// The context is read from three rolling one-byte-per-pixel rows padded 4 left and 2 right, so
// no neighbour read needs a bounds check; it is the same TEMPLATE as contextAt().
inline bool decodeGlyph(const uint8_t* code, const size_t len, const uint8_t w, const uint8_t h,
                        const uint8_t* probsLe, uint8_t* out) {
  if (w > MAX_MASTER_DIM || h > MAX_MASTER_DIM) return false;
  const size_t stride = rowStride(w);
  for (size_t i = 0; i < stride * h; ++i) out[i] = 0;
  constexpr int PAD_L = 4, PAD_R = 2, ROW = MAX_MASTER_DIM + PAD_L + PAD_R;
  uint8_t rows[3][ROW] = {};
  uint8_t* r0 = rows[0];  // y - 2
  uint8_t* r1 = rows[1];  // y - 1
  uint8_t* r2 = rows[2];  // y
  ArithmeticDecoder dec(code, len);
  for (int y = 0; y < h; ++y) {
    uint8_t* row = out + static_cast<size_t>(y) * stride;
    for (int i = 0; i < w + PAD_L + PAD_R; ++i) r2[i] = 0;
    for (int x = 0; x < w; ++x) {
      const uint32_t ctx = r2[x + 3] | (r2[x + 2] << 1) | (r2[x + 1] << 2) | (r2[x] << 3) | (r1[x + 2] << 4) |
                           (r1[x + 3] << 5) | (r1[x + 4] << 6) | (r1[x + 5] << 7) | (r1[x + 6] << 8) |
                           (r0[x + 3] << 9) | (r0[x + 4] << 10) | (r0[x + 5] << 11);
      if (dec.decode(rd16(probsLe + 2 * ctx))) {
        r2[x + PAD_L] = 1;
        row[x >> 3] |= static_cast<uint8_t>(0x80 >> (x & 7));
      }
    }
    uint8_t* recycled = r0;
    r0 = r1;
    r1 = r2;
    r2 = recycled;
  }
  return true;
}

}  // namespace embedded_font
