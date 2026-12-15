#pragma once

// Host-only packer core for the embedded font asset (lib/EpdFont/EmbeddedFontFormat.h), shared by
// pack_embedded_font.cpp and the host tests so both build assets with the same code. Uses the
// firmware's own codec (EmbeddedFontCodec.h) and checks its output by parsing and decoding it.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "EmbeddedFontCodec.h"
#include "EmbeddedFontFormat.h"

namespace embedded_font {

struct RawGlyph {
  uint32_t cp = 0;
  uint16_t advance = 0;
  uint8_t w = 0, h = 0;
  int8_t left = 0, top = 0;
  std::vector<uint8_t> bits;  // rowStride(w) * h bytes
};

struct PackMeta {
  uint16_t masterPpem = 0, upem = 0, lineHeight = 0;
  int16_t ascender = 0, descender = 0;
  char name[NAME_BYTES] = {};
};

struct PackStats {
  size_t glyphs = 0, smp = 0, advances = 0, streamBytes = 0;
  uint32_t bmp = 0;
  uint8_t maxW = 0, maxH = 0;
};

namespace pack_detail {
inline void put16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back(x & 0xFF);
  v.push_back(x >> 8);
}
inline void put32(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; ++i) v.push_back((x >> (8 * i)) & 0xFF);
}
inline void set16(std::vector<uint8_t>& v, size_t at, uint16_t x) {
  v[at] = x & 0xFF;
  v[at + 1] = x >> 8;
}
inline void set32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  for (int i = 0; i < 4; ++i) v[at + i] = (x >> (8 * i)) & 0xFF;
}
}  // namespace pack_detail

// Returns an empty string on success, else what went wrong (nothing is written to `out` then).
inline std::string packAsset(std::vector<RawGlyph> glyphs, const PackMeta& meta, std::vector<uint8_t>& out,
                             PackStats* statsOut = nullptr) {
  using namespace pack_detail;
  out.clear();
  for (const auto& g : glyphs) {
    if ((g.w == 0) != (g.h == 0) || g.w > MAX_MASTER_DIM || g.h > MAX_MASTER_DIM ||
        g.bits.size() != rowStride(g.w) * g.h) {
      return "bad glyph size";
    }
  }
  std::sort(glyphs.begin(), glyphs.end(), [](const RawGlyph& a, const RawGlyph& b) { return a.cp < b.cp; });
  for (size_t i = 1; i < glyphs.size(); ++i) {
    if (glyphs[i].cp == glyphs[i - 1].cp) return std::string("duplicate code point");
  }
  if (glyphs.empty() || glyphs.back().cp > 0x10FFFF) return std::string("no glyphs or code point out of range");

  // Advance classes.
  std::map<uint16_t, uint8_t> advanceIndex;
  for (const auto& g : glyphs) advanceIndex[g.advance] = 0;
  if (advanceIndex.size() > 256) return std::string("more than 256 distinct advances");
  std::vector<uint16_t> advances;
  for (auto& kv : advanceIndex) {
    kv.second = static_cast<uint8_t>(advances.size());
    advances.push_back(kv.first);
  }

  // Static context model.
  std::vector<uint64_t> n0(CONTEXTS, 0), n1(CONTEXTS, 0);
  uint8_t maxW = 1, maxH = 1;
  for (const auto& g : glyphs) {
    maxW = std::max(maxW, g.w);
    maxH = std::max(maxH, g.h);
    for (int y = 0; y < g.h; ++y) {
      for (int x = 0; x < g.w; ++x) {
        const uint32_t ctx = contextAt(g.bits.data(), g.w, g.h, x, y);
        (pixelAt(g.bits.data(), g.w, g.h, x, y) ? n1 : n0)[ctx]++;
      }
    }
  }
  std::vector<uint16_t> probs(CONTEXTS);
  for (uint32_t c = 0; c < CONTEXTS; ++c) {
    const double p1 = (n1[c] + 0.4) / (n0[c] + n1[c] + 0.8);
    long q = std::lround(p1 * PROB_ONE);
    probs[c] = static_cast<uint16_t>(std::clamp<long>(q, 1, PROB_ONE - 1));
  }

  // Streams.
  std::vector<uint8_t> stream;
  std::vector<uint32_t> offsets;
  for (const auto& g : glyphs) {
    offsets.push_back(static_cast<uint32_t>(stream.size()));
    if (g.w == 0) continue;
    const auto code = encodeGlyph(g.bits.data(), g.w, g.h, probs.data());
    stream.insert(stream.end(), code.begin(), code.end());
  }
  if (stream.size() > 0xFFFFFF) return std::string("stream exceeds 16 MiB");

  // Code-point map.
  std::vector<uint8_t> cmap(CMAP_BYTES, 0);
  std::vector<uint32_t> smp;
  uint32_t bmpCount = 0;
  for (const auto& g : glyphs) {
    if (g.cp < 0x10000) {
      cmap[g.cp >> 3] |= static_cast<uint8_t>(1u << (g.cp & 7));
      ++bmpCount;
    } else {
      smp.push_back(g.cp);
    }
  }
  std::vector<uint16_t> rank(RANK_BLOCKS);
  {
    uint32_t running = 0;
    size_t gi = 0;
    for (uint32_t b = 0; b < RANK_BLOCKS; ++b) {
      rank[b] = static_cast<uint16_t>(running);
      while (gi < glyphs.size() && glyphs[gi].cp < (b + 1) * RANK_BLOCK_CPS) {
        ++running;
        ++gi;
      }
    }
    if (running > 0xFFFF) return std::string("more than 65535 BMP glyphs");
  }

  out.assign(HEADER_BYTES, 0);
  const auto align4 = [&out] {
    while (out.size() % 4) out.push_back(0);
  };
  const uint32_t cmapOff = static_cast<uint32_t>(out.size());
  out.insert(out.end(), cmap.begin(), cmap.end());
  const uint32_t rankOff = static_cast<uint32_t>(out.size());
  for (uint16_t r : rank) put16(out, r);
  align4();
  const uint32_t smpOff = static_cast<uint32_t>(out.size());
  for (uint32_t cp : smp) put32(out, cp);
  const uint32_t recOff = static_cast<uint32_t>(out.size());
  for (size_t i = 0; i < glyphs.size(); ++i) {
    const auto& g = glyphs[i];
    out.push_back(g.w);
    out.push_back(g.h);
    out.push_back(static_cast<uint8_t>(g.left));
    out.push_back(static_cast<uint8_t>(g.top));
    out.push_back(advanceIndex[g.advance]);
    out.push_back(offsets[i] & 0xFF);
    out.push_back((offsets[i] >> 8) & 0xFF);
    out.push_back((offsets[i] >> 16) & 0xFF);
  }
  align4();
  const uint32_t advOff = static_cast<uint32_t>(out.size());
  for (uint16_t a : advances) put16(out, a);
  align4();
  const uint32_t probOff = static_cast<uint32_t>(out.size());
  for (uint16_t q : probs) put16(out, q);
  const uint32_t streamOff = static_cast<uint32_t>(out.size());
  out.insert(out.end(), stream.begin(), stream.end());
  align4();

  std::memcpy(out.data(), MAGIC, 4);
  set16(out, 4, VERSION);
  set16(out, 6, HEADER_BYTES);
  set16(out, 8, meta.masterPpem);
  set16(out, 10, meta.upem);
  set16(out, 12, static_cast<uint16_t>(meta.ascender));
  set16(out, 14, static_cast<uint16_t>(meta.descender));
  set16(out, 16, meta.lineHeight);
  set16(out, 18, static_cast<uint16_t>(advances.size()));
  set32(out, 20, static_cast<uint32_t>(glyphs.size()));
  set32(out, 24, bmpCount);
  set32(out, 28, static_cast<uint32_t>(smp.size()));
  set32(out, 32, cmapOff);
  set32(out, 36, rankOff);
  set32(out, 40, smpOff);
  set32(out, 44, recOff);
  set32(out, 48, advOff);
  set32(out, 52, probOff);
  set32(out, 56, streamOff);
  set32(out, 60, static_cast<uint32_t>(stream.size()));
  set32(out, 64, static_cast<uint32_t>(out.size()));
  std::memcpy(&out[72], meta.name, NAME_BYTES - 1);
  out[88] = maxW;
  out[89] = maxH;
  set32(out, 68, fnv1a(out.data() + HEADER_BYTES, out.size() - HEADER_BYTES));

  // Round-trip every glyph through the parser and decoder before writing anything.
  Asset asset;
  if (asset.parse(out.data(), out.size()) != Asset::Error::None) {
    out.clear();
    return "own output does not parse";
  }
  std::vector<uint8_t> scratch(rowStride(maxW) * maxH);
  for (const auto& g : glyphs) {
    const int32_t index = asset.glyphIndex(g.cp);
    GlyphRecord rec;
    if (index < 0 || !asset.record(static_cast<uint32_t>(index), rec)) return std::string("lookup round trip failed");
    if (rec.width != g.w || rec.height != g.h || rec.left != g.left || rec.top != g.top || rec.advanceUnits != g.advance) {
      return std::string("record round trip failed");
    }
    if (g.w == 0) continue;
    decodeGlyph(asset.stream() + rec.streamBegin, rec.streamEnd - rec.streamBegin, rec.width, rec.height,
                asset.probs(), scratch.data());
    if (std::memcmp(scratch.data(), g.bits.data(), g.bits.size()) != 0) {
      out.clear();
      return "decode round trip failed";
    }
  }

  if (statsOut) {
    statsOut->glyphs = glyphs.size();
    statsOut->bmp = bmpCount;
    statsOut->smp = smp.size();
    statsOut->advances = advances.size();
    statsOut->maxW = maxW;
    statsOut->maxH = maxH;
    statsOut->streamBytes = stream.size();
  }
  return {};
}

}  // namespace embedded_font
