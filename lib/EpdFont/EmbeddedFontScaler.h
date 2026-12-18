#pragma once

// Per-glyph scaling of the embedded font's 1-bit master (EmbeddedFontFormat.h) to a point size.
//
// Target size: ppem = pointSize * 150 / 72 (the .cpfont converter's 150 DPI), kept as the exact
// ratio target/master = (pointSize * 150) / (masterPpem * 72) -- no rounding anywhere. Line metrics follow the source font's units exactly as FreeType reports
// them for the .cpfont files: ascender = ceil, descender = floor, line height = round-half-up.
//
// Ink weight matches the SD fonts: the .cpfont converter inks a pixel the outline covers by at
// least 25%.
//   * Smaller than the master: exact area coverage of the master pixels, ink at >= 25%.
//   * Larger than the master: one sample at the pixel centre, the bilinear interpolation of the
//     master there, ink at >= 0.30. Measured against FreeType at 45.8/50/58.3 px over 400 corpus
//     glyphs: within 0.2-0.7 points of pixel disagreement of a 4 x 4 supersample (14.5-15.7%
//     either way, mostly hinting-free edge placement), with ink weight 0.98-1.005 of FreeType's
//     (4 x 4: 1.04-1.06), at a sixteenth of the reads. It rounds the master's pixel steps into
//     smooth edges instead of enlarging them into stairs.
// Per glyph, one division per output row and column edge fills two small tables (ScaleTables);
// the per-pixel work is integer multiply/compare only.
// Integer arithmetic only (the X3 has no FPU). Output: one continuous MSB-first bit stream, pixel
// (x, y) at bit y * width + x -- the layout GfxRenderer's 1-bit glyph path reads.
//
// Two bits per pixel (X4C reader, EmbeddedEpdFont::READER_TWO_BIT): the same coverage, kept as the
// .cpfont converter's four levels instead of one threshold -- pixel (x, y) at 2-bit index
// y * width + x, MSB first, 0 = white .. 3 = black, the layout of GfxRenderer's 2-bit glyph path.
//   * Area: level 1 at >= 25% (exactly the 1-bit ink test), 2 at >= 50%, 3 at >= 75%.
//   * Centre sample: level 1 at >= 0.30 (exactly the 1-bit ink test), 2 at >= 0.55, 3 at >= 0.80.
// So "level >= 1" is bit-for-bit the 1-bit glyph: the B/W pass (and text AA off) draws exactly what
// the 1-bit font drew, and the gray passes add the partial coverage along every stroke edge.

#include <cstddef>
#include <cstdint>

#include "EmbeddedFontCodec.h"

namespace embedded_font {

inline int64_t floorDiv(const int64_t a, const int64_t b) {
  const int64_t q = a / b;
  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}
inline int64_t ceilDiv(const int64_t a, const int64_t b) { return -floorDiv(-a, b); }
inline int64_t roundDiv(const int64_t a, const int64_t b) { return floorDiv(2 * a + b, 2 * b); }

struct Scale {
  uint32_t tq = 0;  // target ppem x 72 (= pointSize x 150)
  uint32_t mq = 0;  // master ppem x 72
  bool upscale() const { return tq >= mq; }
};

inline Scale makeScale(const uint8_t pointSize, const uint16_t masterPpem) {
  Scale s;
  s.tq = static_cast<uint32_t>(pointSize) * 150u;
  s.mq = static_cast<uint32_t>(masterPpem) * 72u;
  return s;
}

struct LineMetrics {
  uint8_t advanceY = 0;
  int ascender = 0;
  int descender = 0;  // negative, as in .cpfont headers
};

inline LineMetrics lineMetrics(const Scale& s, const uint16_t upem, const int16_t ascUnits, const int16_t descUnits,
                               const uint16_t lineUnits) {
  const int64_t den = static_cast<int64_t>(upem) * 72;  // units * ppem / upem, ppem = tq / 72
  LineMetrics m;
  const int64_t line = roundDiv(static_cast<int64_t>(lineUnits) * s.tq, den);
  m.advanceY = static_cast<uint8_t>(line < 0 ? 0 : line > 255 ? 255 : line);
  m.ascender = static_cast<int>(ceilDiv(static_cast<int64_t>(ascUnits) * s.tq, den));
  m.descender = static_cast<int>(floorDiv(static_cast<int64_t>(descUnits) * s.tq, den));
  return m;
}

struct TargetBox {
  int16_t left = 0;  // pen-relative, pixels
  int16_t top = 0;   // above the baseline, pixels
  uint8_t width = 0;
  uint8_t height = 0;
  uint16_t advance12_4 = 0;
  bool fits = true;  // false: the scaled box exceeds 255 x 255 (never drawn)
  size_t bytes() const { return bytes(1); }
  size_t bytes(const uint8_t bitsPerPixel) const {
    return (static_cast<size_t>(width) * height * bitsPerPixel + 7) / 8;
  }
};

// Box and advance of a glyph at this scale; no decoding needed.
inline TargetBox targetBox(const GlyphRecord& r, const Scale& s, const uint16_t upem) {
  TargetBox b;
  const int64_t adv = roundDiv(static_cast<int64_t>(r.advanceUnits) * s.tq * 16, static_cast<int64_t>(upem) * 72);
  b.advance12_4 = static_cast<uint16_t>(adv < 0 ? 0 : adv > 0xFFFF ? 0xFFFF : adv);
  if (r.width == 0 || r.height == 0) return b;
  const int64_t l = floorDiv(static_cast<int64_t>(r.left) * s.tq, s.mq);
  const int64_t rr = ceilDiv((static_cast<int64_t>(r.left) + r.width) * s.tq, s.mq);
  const int64_t t = ceilDiv(static_cast<int64_t>(r.top) * s.tq, s.mq);
  const int64_t bt = floorDiv((static_cast<int64_t>(r.top) - r.height) * s.tq, s.mq);
  const int64_t w = rr - l, h = t - bt;
  if (w <= 0 || h <= 0 || w > 255 || h > 255) {
    b.fits = false;
    return b;
  }
  b.left = static_cast<int16_t>(l);
  b.top = static_cast<int16_t>(t);
  b.width = static_cast<uint8_t>(w);
  b.height = static_cast<uint8_t>(h);
  return b;
}

// Caller-owned scratch for scaleGlyph(): two int32 tables of at least width + 1 and height + 1
// entries (tablesFor() gives the counts). Bounded by the 255 x 255 box limit.
struct ScaleTables {
  int32_t* cols = nullptr;
  int32_t* rows = nullptr;
  size_t capacity = 0;  // entries in each table
};
inline size_t tableEntriesFor(const uint8_t maxBoxDim) { return static_cast<size_t>(maxBoxDim) + 1; }

namespace detail {
// floor(v / 256) and the remainder, for signed 24.8 values (no reliance on >> of negatives).
inline int32_t floor8(const int32_t v) { return v >= 0 ? v / 256 : -((-v + 255) / 256); }
inline void setBit(uint8_t* out, const size_t pos) { out[pos >> 3] |= static_cast<uint8_t>(0x80 >> (pos & 7)); }
inline void setLevel(uint8_t* out, const size_t pos, const uint8_t level) {
  out[pos >> 2] |= static_cast<uint8_t>(level << ((3 - (pos & 3)) * 2));
}
}  // namespace detail

// Thresholds: area coverage >= 1/4; centre sample >= 0.30 (of 65536).
constexpr uint32_t CENTRE_THRESHOLD = 19661;
// Two-bit levels 2 and 3 (level 1 is the threshold above).
constexpr uint32_t CENTRE_LEVEL2 = 36045;  // 0.55
constexpr uint32_t CENTRE_LEVEL3 = 52429;  // 0.80

// Coverage -> 2-bit level. Area: `covered` of `area` (same units). Level 1 is the 1-bit ink test.
inline uint8_t areaLevel(const uint32_t covered, const uint32_t area) {
  if (covered == 0 || covered * 4 < area) return 0;
  return covered * 4 >= 3 * area ? 3 : covered * 4 >= 2 * area ? 2 : 1;
}
inline uint8_t centreLevel(const uint32_t v) {
  return v >= CENTRE_LEVEL3 ? 3 : v >= CENTRE_LEVEL2 ? 2 : v >= CENTRE_THRESHOLD ? 1 : 0;
}

// `master`: the decoded w x h raster (rowStride(w) bytes per row). `out`: box.bytes(bitsPerPixel)
// bytes. `bitsPerPixel`: 1 or 2. Returns false (and leaves `out` blank) when the tables are too small
// for the box.
inline bool scaleGlyph(const uint8_t* master, const GlyphRecord& r, const Scale& s, const TargetBox& box,
                       const ScaleTables& tables, uint8_t* out, const uint8_t bitsPerPixel = 1) {
  const bool twoBit = bitsPerPixel == 2;
  const size_t bytes = box.bytes(twoBit ? 2 : 1);
  for (size_t i = 0; i < bytes; ++i) out[i] = 0;
  if (!box.fits || box.width == 0 || r.width == 0) return true;
  if (tables.cols == nullptr || tables.rows == nullptr || tables.capacity < static_cast<size_t>(box.width) + 1 ||
      tables.capacity < static_cast<size_t>(box.height) + 1) {
    return false;
  }
  const int w = r.width, h = r.height;
  const size_t stride = rowStride(r.width);
  const auto ink = [&](const int x, const int y) -> uint32_t {
    if (static_cast<unsigned>(x) >= static_cast<unsigned>(w) || static_cast<unsigned>(y) >= static_cast<unsigned>(h)) {
      return 0;
    }
    return (master[static_cast<size_t>(y) * stride + (x >> 3)] >> (7 - (x & 7))) & 1;
  };
  // Master position (24.8, from the master box's left / top edge, rows counted downward) of a
  // target position given as num / den pixels right of the pen (x) or above the baseline (y).
  const auto mx = [&](const int64_t num, const int64_t den) {
    return static_cast<int32_t>(floorDiv(num * s.mq * 256, den * s.tq) - static_cast<int64_t>(r.left) * 256);
  };
  const auto md = [&](const int64_t num, const int64_t den) {
    return static_cast<int32_t>(static_cast<int64_t>(r.top) * 256 - floorDiv(num * s.mq * 256, den * s.tq));
  };

  if (!s.upscale()) {
    // Area: column tx spans master [cols[tx], cols[tx + 1]); row ty spans [rows[ty], rows[ty + 1]).
    for (int tx = 0; tx <= box.width; ++tx) tables.cols[tx] = mx(box.left + tx, 1);
    for (int ty = 0; ty <= box.height; ++ty) tables.rows[ty] = md(box.top - ty, 1);
    for (int ty = 0; ty < box.height; ++ty) {
      const int32_t d0 = tables.rows[ty], d1 = tables.rows[ty + 1];
      int myFirst = detail::floor8(d0), myLast = detail::floor8(d1 - 1);
      if (myFirst < 0) myFirst = 0;
      if (myLast >= h) myLast = h - 1;
      const uint32_t rowSpan = static_cast<uint32_t>(d1 - d0);
      for (int tx = 0; tx < box.width; ++tx) {
        const int32_t x0 = tables.cols[tx], x1 = tables.cols[tx + 1];
        int mxFirst = detail::floor8(x0), mxLast = detail::floor8(x1 - 1);
        if (mxFirst < 0) mxFirst = 0;
        if (mxLast >= w) mxLast = w - 1;
        uint32_t covered = 0;
        for (int my = myFirst; my <= myLast; ++my) {
          const int32_t top = my * 256, bottom = top + 256;
          const uint32_t oy = static_cast<uint32_t>((d1 < bottom ? d1 : bottom) - (d0 > top ? d0 : top));
          uint32_t across = 0;
          for (int c = mxFirst; c <= mxLast; ++c) {
            if (!ink(c, my)) continue;
            const int32_t left = c * 256, right = left + 256;
            across += static_cast<uint32_t>((x1 < right ? x1 : right) - (x0 > left ? x0 : left));
          }
          covered += across * oy;
        }
        const uint8_t level = areaLevel(covered, static_cast<uint32_t>(x1 - x0) * rowSpan);
        const size_t pos = static_cast<size_t>(ty) * box.width + tx;
        if (twoBit) {
          if (level != 0) detail::setLevel(out, pos, level);
        } else if (level != 0) {
          detail::setBit(out, pos);
        }
      }
    }
    return true;
  }

  // Upscale: the centre of each target pixel, relative to master pixel centres (hence - 128).
  for (int tx = 0; tx < box.width; ++tx) tables.cols[tx] = mx(2 * (box.left + tx) + 1, 2) - 128;
  for (int ty = 0; ty < box.height; ++ty) tables.rows[ty] = md(2 * (box.top - ty) - 1, 2) - 128;
  for (int ty = 0; ty < box.height; ++ty) {
    const int32_t v = tables.rows[ty];
    const int y0 = detail::floor8(v);
    const uint32_t fy = static_cast<uint32_t>(v - y0 * 256);
    for (int tx = 0; tx < box.width; ++tx) {
      const int32_t u = tables.cols[tx];
      const int x0 = detail::floor8(u);
      const uint32_t fx = static_cast<uint32_t>(u - x0 * 256);
      const uint32_t upper = ink(x0, y0) * (256 - fx) + ink(x0 + 1, y0) * fx;
      const uint32_t lower = ink(x0, y0 + 1) * (256 - fx) + ink(x0 + 1, y0 + 1) * fx;
      const uint8_t level = centreLevel(upper * (256 - fy) + lower * fy);
      const size_t pos = static_cast<size_t>(ty) * box.width + tx;
      if (twoBit) {
        if (level != 0) detail::setLevel(out, pos, level);
      } else if (level != 0) {
        detail::setBit(out, pos);
      }
    }
  }
  return true;
}

}  // namespace embedded_font
