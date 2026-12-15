// Embedded zh-TW font ("OrbitInk Kai"): the asset format, codec, scaler and the renderer adapter.
// Synthetic assets are built with the real packer core (EmbeddedFontPacker.h). When
// ORBITINK_EMBEDDED_FONT_ASSET names the private generated asset (and optionally
// ORBITINK_EMBEDDED_FONT_CORPUS the .cpfont directory), the real font is checked glyph by glyph
// at every offered size; otherwise those tests skip, so the default suite stays hermetic.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "EmbeddedEpdFont.h"
#include "EmbeddedFontAsset.h"
#include "EmbeddedFontCodec.h"
#include "EmbeddedFontFormat.h"
#include "EmbeddedFontPacker.h"
#include "EmbeddedFontScaler.h"

using namespace embedded_font;

namespace {

std::vector<uint8_t> raster(int w, int h, const std::function<bool(int, int)>& f) {
  std::vector<uint8_t> bits(rowStride(static_cast<uint8_t>(w)) * h, 0);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      if (f(x, y)) bits[y * rowStride(static_cast<uint8_t>(w)) + (x >> 3)] |= 0x80 >> (x & 7);
  return bits;
}

RawGlyph glyph(uint32_t cp, int w, int h, int left, int top, uint16_t adv, const std::function<bool(int, int)>& f) {
  RawGlyph g;
  g.cp = cp;
  g.w = static_cast<uint8_t>(w);
  g.h = static_cast<uint8_t>(h);
  g.left = static_cast<int8_t>(left);
  g.top = static_cast<int8_t>(top);
  g.advance = adv;
  g.bits = raster(w, h, f);
  return g;
}

PackMeta meta() {
  PackMeta m;
  m.masterPpem = 44;
  m.upem = 1000;
  m.ascender = 880;
  m.descender = -120;
  m.lineHeight = 1000;
  std::snprintf(m.name, sizeof(m.name), "%s", FAMILY_NAME);
  return m;
}

// A small font: a solid square, a ring, a diagonal, a blank space, a wide bar, an SMP glyph.
std::vector<RawGlyph> sampleGlyphs() {
  std::vector<RawGlyph> g;
  g.push_back(glyph(0x20, 0, 0, 0, 0, 300, [](int, int) { return false; }));
  g.push_back(glyph(0x41, 20, 30, 2, 30, 560, [](int x, int y) { return (x + y) % 7 < 3; }));
  g.push_back(glyph(0x4E00, 40, 40, 2, 37, 1000, [](int, int) { return true; }));
  g.push_back(glyph(0x570B, 40, 40, 2, 37, 1000, [](int x, int y) {
    const int dx = x - 20, dy = y - 20;
    return dx * dx + dy * dy < 380 && dx * dx + dy * dy > 150;
  }));
  g.push_back(glyph(0x6587, 38, 38, 3, 36, 1000, [](int x, int y) { return std::abs(x - y) < 3; }));
  g.push_back(glyph(0x2E3B, 90, 90, 0, 70, 3000, [](int, int) { return true; }));  // larger than a cell: oversize
  g.push_back(glyph(0x20000, 30, 30, 4, 34, 1000, [](int x, int) { return x % 4 == 0; }));
  return g;
}

std::vector<uint8_t> packSample() {
  std::vector<uint8_t> out;
  const std::string error = packAsset(sampleGlyphs(), meta(), out);
  EXPECT_EQ(error, "");
  return out;
}

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

}  // namespace

// ---- Codec ----------------------------------------------------------------------------------

TEST(EmbeddedFontCodec, RandomAndStructuredRastersRoundTripBitExactly) {
  std::mt19937 rng(1215);
  std::vector<uint16_t> probs(CONTEXTS);
  for (auto& p : probs) p = static_cast<uint16_t>(1 + rng() % (PROB_ONE - 1));
  std::vector<uint8_t> probsLe(CONTEXTS * 2);
  for (uint32_t i = 0; i < CONTEXTS; ++i) {
    probsLe[2 * i] = probs[i] & 0xFF;
    probsLe[2 * i + 1] = probs[i] >> 8;
  }
  for (int trial = 0; trial < 300; ++trial) {
    const int w = 1 + static_cast<int>(rng() % 70), h = 1 + static_cast<int>(rng() % 70);
    const int density = static_cast<int>(rng() % 100);
    auto bits = raster(w, h, [&](int, int) { return static_cast<int>(rng() % 100) < density; });
    const auto code = encodeGlyph(bits.data(), static_cast<uint8_t>(w), static_cast<uint8_t>(h), probs.data());
    std::vector<uint8_t> back(bits.size());
    ASSERT_TRUE(decodeGlyph(code.data(), code.size(), static_cast<uint8_t>(w), static_cast<uint8_t>(h),
                            probsLe.data(), back.data()));
    ASSERT_EQ(back, bits) << "trial " << trial << " " << w << "x" << h;
  }
  // Edge widths around the decoder's padding and the largest allowed master.
  for (int w : {1, 4, 5, 7, 8, 9, 159, 160}) {
    auto bits = raster(w, 3, [](int x, int y) { return (x ^ y) & 1; });
    const auto code = encodeGlyph(bits.data(), static_cast<uint8_t>(w), 3, probs.data());
    std::vector<uint8_t> back(bits.size());
    ASSERT_TRUE(decodeGlyph(code.data(), code.size(), static_cast<uint8_t>(w), 3, probsLe.data(), back.data()));
    EXPECT_EQ(back, bits) << w;
  }
  std::vector<uint8_t> tooBig(rowStride(161) * 2);
  EXPECT_FALSE(decodeGlyph(nullptr, 0, 161, 2, probsLe.data(), tooBig.data()));
}

// ---- Asset: lookup and validation -------------------------------------------------------------

TEST(EmbeddedFontAsset, LookupCoversBmpRankBlocksAndSupplementaryPlane) {
  const auto bytes = packSample();
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size()), Asset::Error::None);
  EXPECT_STREQ(a.name(), "OrbitInkKai");
  EXPECT_EQ(a.glyphCount(), 7u);
  const uint32_t present[] = {0x20, 0x41, 0x2E3B, 0x4E00, 0x570B, 0x6587, 0x20000};
  for (size_t i = 0; i < 7; ++i) EXPECT_EQ(a.glyphIndex(present[i]), static_cast<int32_t>(i)) << std::hex << present[i];
  for (uint32_t cp : {0x0u, 0x21u, 0x4E01u, 0xFFFFu, 0x1FFFFu, 0x20001u, 0x10FFFFu}) EXPECT_EQ(a.glyphIndex(cp), -1);
  GlyphRecord r;
  ASSERT_TRUE(a.record(static_cast<uint32_t>(a.glyphIndex(0x4E00)), r));
  EXPECT_EQ(r.width, 40);
  EXPECT_EQ(r.advanceUnits, 1000);
  EXPECT_FALSE(a.record(7, r));
}

TEST(EmbeddedFontAsset, MalformedAssetsAreRefusedWhole) {
  const auto good = packSample();
  Asset a;
  auto bad = good;
  bad[0] = 'X';
  EXPECT_EQ(a.parse(bad.data(), bad.size()), Asset::Error::Magic);
  EXPECT_EQ(a.parse(good.data(), 50), Asset::Error::TooSmall);
  EXPECT_EQ(a.parse(good.data(), good.size() - 4), Asset::Error::Bounds) << "truncated";
  bad = good;
  bad[4] = 2;
  EXPECT_EQ(a.parse(bad.data(), bad.size()), Asset::Error::Version);
  bad = good;
  bad[good.size() - 1] ^= 0x5A;  // stream byte
  EXPECT_EQ(a.parse(bad.data(), bad.size()), Asset::Error::Hash);
  EXPECT_EQ(a.parse(bad.data(), bad.size(), /*verifyHash=*/false), Asset::Error::None)
      << "the firmware relies on the image's own SHA-256 instead";
  bad = good;
  bad[56] = 0xFF;  // stream offset past the end
  bad[57] = 0xFF;
  EXPECT_EQ(a.parse(bad.data(), bad.size(), false), Asset::Error::Bounds);
  bad = good;
  const uint32_t rankOff = rd32(&good[36]);
  bad[rankOff + 2] ^= 1;  // rank of block 1 no longer the bitset population
  EXPECT_EQ(a.parse(bad.data(), bad.size(), false), Asset::Error::Rank);
  bad = good;
  const uint32_t probOff = rd32(&good[52]);
  bad[probOff] = 0;
  bad[probOff + 1] = 0;  // probability 0
  EXPECT_EQ(a.parse(bad.data(), bad.size(), false), Asset::Error::Counts);
  bad = good;
  bad[72] = '\0';  // no name
  EXPECT_EQ(a.parse(bad.data(), bad.size(), false), Asset::Error::Name);
  // A record pointing past the stream is refused at access, not trusted.
  bad = good;
  const uint32_t recOff = rd32(&good[44]);
  bad[recOff + 8 * 2 + 5] = 0xFF;
  bad[recOff + 8 * 2 + 6] = 0xFF;
  bad[recOff + 8 * 2 + 7] = 0xFF;
  ASSERT_EQ(a.parse(bad.data(), bad.size(), false), Asset::Error::None);
  GlyphRecord r;
  EXPECT_FALSE(a.record(2, r));
  EXPECT_FALSE(a.record(1, r)) << "the preceding record's end moves past the stream too";
}

TEST(EmbeddedFontAsset, PackerRefusesBadInput) {
  std::vector<uint8_t> out;
  auto g = sampleGlyphs();
  g.push_back(g[1]);
  EXPECT_EQ(packAsset(g, meta(), out), "duplicate code point");
  EXPECT_TRUE(out.empty());
  g = sampleGlyphs();
  g[1].bits.pop_back();
  EXPECT_EQ(packAsset(g, meta(), out), "bad glyph size");
}

// ---- Scaler -----------------------------------------------------------------------------------

TEST(EmbeddedFontScaler, LineMetricsReproduceEveryCpfontHeader) {
  // advanceY / ascender / descender of GuanKiapTsingKhai_<pt>.cpfont (150 DPI FreeType).
  struct Row {
    uint8_t pt;
    int advY, asc, desc;
  };
  for (const Row r : {Row{14, 29, 26, -4}, Row{18, 38, 33, -5}, Row{20, 42, 37, -5}, Row{22, 46, 41, -6},
                      Row{24, 50, 44, -6}, Row{26, 54, 48, -7}, Row{28, 58, 52, -7}}) {
    const auto m = lineMetrics(makeScale(r.pt, 44), 1000, 880, -120, 1000);
    EXPECT_EQ(m.advanceY, r.advY) << int(r.pt);
    EXPECT_EQ(m.ascender, r.asc) << int(r.pt);
    EXPECT_EQ(m.descender, r.desc) << int(r.pt);
  }
}

namespace {
struct Rendered {
  TargetBox box;
  std::vector<uint8_t> bits;
  bool at(int x, int y) const {
    const size_t pos = static_cast<size_t>(y) * box.width + x;
    return (bits[pos >> 3] >> (7 - (pos & 7))) & 1;
  }
};
Rendered render(const RawGlyph& g, uint8_t pt) {
  GlyphRecord r;
  r.width = g.w;
  r.height = g.h;
  r.left = g.left;
  r.top = g.top;
  r.advanceUnits = g.advance;
  const Scale s = makeScale(pt, 44);
  Rendered out;
  out.box = targetBox(r, s, 1000);
  out.bits.assign(out.box.bytes(), 0xEE);
  std::vector<int32_t> tab(2 * 256);
  ScaleTables t{tab.data(), tab.data() + 256, 256};
  EXPECT_TRUE(scaleGlyph(g.bits.data(), r, s, out.box, t, out.bits.data()));
  return out;
}
}  // namespace

TEST(EmbeddedFontScaler, ASolidSquareFillsItsBoxAtEverySizeWithNothingChopped) {
  const auto g = sampleGlyphs()[2];  // 40 x 40 solid
  for (uint8_t pt : POINT_SIZES) {
    const auto r = render(g, pt);
    const double s = (pt * 150.0 / 72.0) / 44.0;
    EXPECT_NEAR(r.box.width, 40 * s, 1.6) << int(pt);
    EXPECT_NEAR(r.box.height, 40 * s, 1.6) << int(pt);
    int inkCount = 0;
    for (int y = 0; y < r.box.height; ++y)
      for (int x = 0; x < r.box.width; ++x) inkCount += r.at(x, y);
    // Interior fully inked; at most the outermost ring of the box may stay blank (partial edges).
    for (int y = 1; y + 1 < r.box.height; ++y)
      for (int x = 1; x + 1 < r.box.width; ++x) ASSERT_TRUE(r.at(x, y)) << int(pt) << " " << x << "," << y;
    // The ink reaches within one pixel of every box edge (a 25%-coverage edge may leave the
    // outermost row or column blank; more would be a chopped or inflated box).
    int minX = 255, maxX = -1, minY = 255, maxY = -1;
    for (int y = 0; y < r.box.height; ++y)
      for (int x = 0; x < r.box.width; ++x)
        if (r.at(x, y)) {
          minX = std::min(minX, x);
          maxX = std::max(maxX, x);
          minY = std::min(minY, y);
          maxY = std::max(maxY, y);
        }
    EXPECT_LE(minX, 1) << int(pt);
    EXPECT_LE(minY, 1) << int(pt);
    EXPECT_GE(maxX, r.box.width - 2) << int(pt);
    EXPECT_GE(maxY, r.box.height - 2) << int(pt);
    EXPECT_GT(inkCount, 0);
    EXPECT_EQ(r.box.advance12_4, static_cast<uint16_t>(std::lround(pt * 150.0 / 72.0 * 16)));
  }
}

TEST(EmbeddedFontScaler, StrokesKeepTheirWeightAndHolesStayOpen) {
  const auto ring = sampleGlyphs()[3];
  for (uint8_t pt : {uint8_t{14}, uint8_t{28}}) {
    const auto r = render(ring, pt);
    EXPECT_FALSE(r.at(r.box.width / 2, r.box.height / 2)) << "the ring's hole is open at " << int(pt);
    int inkCount = 0;
    for (int y = 0; y < r.box.height; ++y)
      for (int x = 0; x < r.box.width; ++x) inkCount += r.at(x, y);
    int masterInk = 0;
    for (int y = 0; y < 40; ++y)
      for (int x = 0; x < 40; ++x) masterInk += pixelAt(ring.bits.data(), 40, 40, x, y);
    const double s = (pt * 150.0 / 72.0) / 44.0;
    EXPECT_NEAR(inkCount / (masterInk * s * s), 1.0, 0.25) << "ink weight at " << int(pt);
  }
}

TEST(EmbeddedFontScaler, TooSmallTablesAreRefusedNotOverrun) {
  const auto g = sampleGlyphs()[2];
  GlyphRecord r;
  r.width = g.w;
  r.height = g.h;
  r.left = g.left;
  r.top = g.top;
  const Scale s = makeScale(28, 44);
  const auto box = targetBox(r, s, 1000);
  std::vector<uint8_t> out(box.bytes());
  std::vector<int32_t> tab(2 * 16);
  EXPECT_FALSE(scaleGlyph(g.bits.data(), r, s, box, ScaleTables{tab.data(), tab.data() + 16, 16}, out.data()));
}

// ---- Renderer adapter ---------------------------------------------------------------------------

TEST(EmbeddedEpdFont, MetricsNeedNoDecodeAndBitmapsAreDecodedOnceOnDraw) {
  const auto bytes = packSample();
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size()), Asset::Error::None);
  EmbeddedEpdFont f;
  ASSERT_TRUE(f.load(a, 28, EmbeddedEpdFont::READER_CACHE_BYTES));
  const EpdFontFamily fam = f.family();
  const EpdFontData* d = fam.getData();
  EXPECT_EQ(d->advanceY, 58);
  EXPECT_EQ(d->ascender, 52);
  EXPECT_FALSE(d->is2Bit);
  EXPECT_TRUE(fam.hasCodepoint(0x4E00));
  EXPECT_TRUE(fam.hasCodepoint(0x20000));
  EXPECT_FALSE(fam.hasCodepoint(0x4E01));
  EXPECT_EQ(fam.getGlyph(0x4E01), nullptr) << "no glyph and no replacement glyph";
  const EpdGlyph* g = fam.getGlyph(0x4E00);
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->advanceX, static_cast<uint16_t>(std::lround(58.333 * 16)));
  EXPECT_GT(g->width, 50);
  EXPECT_EQ(f.stats().decodes, 0u) << "layout measures without decoding";
  // Same glyph, bold/italic style: resolved to the one style.
  EXPECT_EQ(fam.getGlyph(0x4E00, EpdFontFamily::BOLD_ITALIC), g);
  const uint8_t* bm = d->vectorBitmapHandler(d->glyphMissCtx, g);
  ASSERT_NE(bm, nullptr);
  const size_t centre = static_cast<size_t>(g->height / 2) * g->width + g->width / 2;
  EXPECT_TRUE((bm[centre >> 3] >> (7 - (centre & 7))) & 1) << "the solid square is inked";
  EXPECT_EQ(d->vectorBitmapHandler(d->glyphMissCtx, g), bm);
  EXPECT_EQ(f.stats().decodes, 1u) << "cached";
  const EpdGlyph* space = fam.getGlyph(0x20);
  ASSERT_NE(space, nullptr);
  EXPECT_EQ(space->width, 0);
  EXPECT_EQ(d->vectorBitmapHandler(d->glyphMissCtx, space), nullptr);
  // Kerning: none, never a crash.
  EXPECT_EQ(fam.getKerning('A', 'A'), 0);
}

TEST(EmbeddedEpdFont, RecentGlyphsSurviveEvictionAndOversizeUsesItsOwnBuffer) {
  // Many distinct glyphs through a tiny cache: FIFO keeps every one of the last slots-1 pointers valid.
  std::vector<RawGlyph> many;
  for (uint32_t i = 0; i < 300; ++i) {
    many.push_back(glyph(0x4E00 + i, 30, 30, 2, 34, 1000, [i](int x, int y) { return (x * 7 + y * 3 + i) % 11 < 5; }));
  }
  std::vector<uint8_t> bytes;
  ASSERT_EQ(packAsset(many, meta(), bytes), "");
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size()), Asset::Error::None);
  EmbeddedEpdFont f;
  ASSERT_TRUE(f.load(a, 14, 2048));
  const uint16_t slots = f.slotCount();
  ASSERT_GE(slots, EmbeddedEpdFont::MIN_SLOTS);
  const EpdFontFamily fam = f.family();
  const EpdFontData* d = fam.getData();
  std::vector<std::pair<const EpdGlyph*, std::vector<uint8_t>>> recent;
  for (uint32_t i = 0; i < 300; ++i) {
    const EpdGlyph* g = fam.getGlyph(0x4E00 + i);
    ASSERT_NE(g, nullptr);
    const uint8_t* bm = d->vectorBitmapHandler(d->glyphMissCtx, g);
    ASSERT_NE(bm, nullptr);
    recent.emplace_back(g, std::vector<uint8_t>(bm, bm + g->dataLength));
    if (recent.size() >= slots) recent.erase(recent.begin());
    for (const auto& [pg, copy] : recent) {
      const uint8_t* again = d->vectorBitmapHandler(d->glyphMissCtx, pg);
      ASSERT_NE(again, nullptr);
      ASSERT_TRUE(std::equal(copy.begin(), copy.end(), again)) << "a recent glyph changed under its caller";
    }
  }
  // Release (e.g. before TLS) and redraw: identical pixels.
  const EpdGlyph* last = recent.back().first;
  EmbeddedEpdFont::releaseAllCaches();
  const uint8_t* redraw = d->vectorBitmapHandler(d->glyphMissCtx, last);
  ASSERT_NE(redraw, nullptr);
  EXPECT_TRUE(std::equal(recent.back().second.begin(), recent.back().second.end(), redraw));

  // Oversize glyph (three-em dash) in the sample font.
  const auto sample = packSample();
  Asset b;
  ASSERT_EQ(b.parse(sample.data(), sample.size()), Asset::Error::None);
  EmbeddedEpdFont big;
  ASSERT_TRUE(big.load(b, 28, EmbeddedEpdFont::READER_CACHE_BYTES));
  const EpdFontData* bd = big.family().getData();
  const EpdGlyph* dash = big.family().getGlyph(0x2E3B);
  ASSERT_NE(dash, nullptr);
  EXPECT_GT(dash->dataLength, big.slotBytes());
  const uint8_t* dashBits = bd->vectorBitmapHandler(bd->glyphMissCtx, dash);
  ASSERT_NE(dashBits, nullptr);
  const size_t mid = static_cast<size_t>(dash->height / 2) * dash->width + dash->width / 2;
  EXPECT_TRUE((dashBits[mid >> 3] >> (7 - (mid & 7))) & 1);
  EXPECT_EQ(big.stats().oversize, 1u);
}

// Heap pressure (BookOrbit TLS, BLE): the cache shrinks instead of failing, down to one cell;
// text is still drawn and each returned bitmap stays valid until the next draw. With no room even
// for one cell nothing is drawn, no allocation is retried per glyph, and a release restores it.
TEST(EmbeddedEpdFont, CachePressureDegradesToOneCellAndStillDraws) {
  const auto bytes = packSample();
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size()), Asset::Error::None);
  const uint32_t cps[] = {0x41, 0x4E00, 0x570B, 0x6587, 0x20000};
  std::vector<std::vector<uint8_t>> reference;
  {
    EmbeddedEpdFont full;
    ASSERT_TRUE(full.load(a, 28, EmbeddedEpdFont::READER_CACHE_BYTES));
    const EpdFontData* d = full.family().getData();
    for (uint32_t cp : cps) {
      const EpdGlyph* g = full.family().getGlyph(cp);
      const uint8_t* bm = d->vectorBitmapHandler(d->glyphMissCtx, g);
      ASSERT_NE(bm, nullptr);
      reference.emplace_back(bm, bm + g->dataLength);
    }
    EXPECT_EQ(full.cellCount(), full.slotCount());
  }
  EmbeddedEpdFont f;
  ASSERT_TRUE(f.load(a, 28, EmbeddedEpdFont::READER_CACHE_BYTES));
  EmbeddedEpdFont::testArenaLimitBytes = f.slotBytes();  // room for exactly one cell
  const EpdFontData* d = f.family().getData();
  for (int round = 0; round < 2; ++round) {
    for (size_t i = 0; i < 5; ++i) {
      const EpdGlyph* g = f.family().getGlyph(cps[i]);
      const uint8_t* bm = d->vectorBitmapHandler(d->glyphMissCtx, g);
      ASSERT_NE(bm, nullptr) << "degraded cache still draws";
      EXPECT_TRUE(std::equal(reference[i].begin(), reference[i].end(), bm)) << "same pixels as the full cache";
    }
  }
  EXPECT_EQ(f.cellCount(), 1);
  EXPECT_EQ(f.stats().decodes, 10u) << "one cell: every draw of another glyph decodes again";

  EmbeddedEpdFont starved;
  ASSERT_TRUE(starved.load(a, 28, EmbeddedEpdFont::READER_CACHE_BYTES));
  EmbeddedEpdFont::testArenaLimitBytes = 1;  // not even one cell
  const EpdFontData* sd = starved.family().getData();
  for (uint32_t cp : cps) {
    const EpdGlyph* g = starved.family().getGlyph(cp);
    ASSERT_NE(g, nullptr) << "metrics never need the cache";
    EXPECT_EQ(sd->vectorBitmapHandler(sd->glyphMissCtx, g), nullptr);
  }
  EXPECT_EQ(starved.stats().allocFailures, 1u) << "blocked after one failed attempt, not retried per glyph";
  EmbeddedEpdFont::testArenaLimitBytes = 0;
  EmbeddedEpdFont::releaseAllCaches();  // e.g. TLS done: memory back
  const EpdGlyph* g = starved.family().getGlyph(0x4E00);
  const uint8_t* bm = sd->vectorBitmapHandler(sd->glyphMissCtx, g);
  ASSERT_NE(bm, nullptr);
  EXPECT_TRUE(std::equal(reference[1].begin(), reference[1].end(), bm));
  EXPECT_EQ(starved.cellCount(), starved.slotCount());
}

TEST(EmbeddedEpdFont, FontIdsChangeWithAssetFamilyAndSize) {
  const auto bytes = packSample();
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size()), Asset::Error::None);
  auto other = sampleGlyphs();
  other[1].bits[0] ^= 0x80;
  std::vector<uint8_t> otherBytes;
  ASSERT_EQ(packAsset(other, meta(), otherBytes), "");
  Asset b;
  ASSERT_EQ(b.parse(otherBytes.data(), otherBytes.size()), Asset::Error::None);
  const int id = EmbeddedEpdFont::fontId(a, FAMILY_NAME, 28);
  EXPECT_NE(id, 0);
  EXPECT_EQ(id, EmbeddedEpdFont::fontId(a, FAMILY_NAME, 28));
  EXPECT_NE(id, EmbeddedEpdFont::fontId(a, FAMILY_NAME, 26));
  EXPECT_NE(id, EmbeddedEpdFont::fontId(a, "GuanKiapTsingKhai", 28));
  EXPECT_NE(id, EmbeddedEpdFont::fontId(b, FAMILY_NAME, 28)) << "a new asset never reuses section caches";
}

TEST(EmbeddedFontAssetLink, NoAssetIsLinkedWithoutTheBuildToggle) {
#if !ORBITINK_EMBEDDED_ZH_TW_FONT
  EXPECT_EQ(linkedAsset(), nullptr);
#endif
}

// ---- The real private asset (skipped unless supplied) ------------------------------------------

namespace {
std::set<uint32_t> cpfontCorpus(const std::string& dir) {
  std::set<uint32_t> cps;
  for (int pt : {14, 18, 20, 22, 24, 26, 28}) {
    std::vector<uint8_t> b;
    if (!readFile(dir + "/GuanKiapTsingKhai_" + std::to_string(pt) + ".cpfont", b) || b.size() < 64) continue;
    const uint32_t n = rd32(&b[36]), off = rd32(&b[56]);
    for (uint32_t j = 0; j < n; ++j) {
      const uint32_t first = rd32(&b[off + 12 * j]), last = rd32(&b[off + 12 * j + 4]);
      for (uint32_t c = first; c <= last; ++c) cps.insert(c);
    }
  }
  return cps;
}
std::set<uint32_t> uiCodepoints() {
  std::ifstream f(std::string(REPO_ROOT) + "/lib/I18n/translations/chinese-traditional.yaml");
  std::stringstream ss;
  ss << f.rdbuf();
  std::set<uint32_t> cps;
  std::string line;
  const std::regex re(R"rx(^STR_[A-Z0-9_]+:\s*"(.*)"\s*$)rx");
  while (std::getline(ss, line)) {
    std::smatch m;
    if (!std::regex_match(line, m, re)) continue;
    const std::string s = m[1];
    for (size_t i = 0; i < s.size();) {
      const uint8_t c = static_cast<uint8_t>(s[i]);
      uint32_t cp;
      int n;
      if (c < 0x80) cp = c, n = 1;
      else if ((c >> 5) == 6) cp = c & 0x1F, n = 2;
      else if ((c >> 4) == 14) cp = c & 0x0F, n = 3;
      else cp = c & 0x07, n = 4;
      for (int k = 1; k < n && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<uint8_t>(s[i + k]) & 0x3F);
      i += n;
      if (cp == '\\') continue;  // escapes such as \n are not glyphs
      if (cp >= 0x20) cps.insert(cp);
    }
  }
  return cps;
}
}  // namespace

TEST(EmbeddedFontRealAsset, EveryCorpusAndUiGlyphDecodesAtEverySizeWithInkInsideItsBox) {
  const char* path = std::getenv("ORBITINK_EMBEDDED_FONT_ASSET");
  if (!path) GTEST_SKIP() << "ORBITINK_EMBEDDED_FONT_ASSET not set";
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(readFile(path, bytes));
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size(), /*verifyHash=*/true), Asset::Error::None);
  EXPECT_STREQ(a.name(), "OrbitInkKai");
  std::set<uint32_t> wanted = uiCodepoints();
  if (const char* corpus = std::getenv("ORBITINK_EMBEDDED_FONT_CORPUS")) {
    const auto c = cpfontCorpus(corpus);
    EXPECT_EQ(c.size(), 16313u);
    wanted.insert(c.begin(), c.end());
  }
  size_t missing = 0;
  for (uint32_t cp : wanted) {
    if (a.glyphIndex(cp) < 0) {
      ++missing;
      ADD_FAILURE() << "missing U+" << std::hex << cp;
      if (missing > 10) break;
    }
  }
  EXPECT_EQ(missing, 0u);

  // Every glyph, every offered size: decodes, fits its box, keeps ink (nothing vanishes), and the
  // ink reaches within one pixel of every box edge (nothing chopped, no inflated boxes).
  std::vector<uint8_t> master(rowStride(a.maxMasterWidth()) * a.maxMasterHeight());
  std::vector<int32_t> tab(2 * 256);
  const ScaleTables tables{tab.data(), tab.data() + 256, 256};
  std::vector<uint8_t> out(255 * 255 / 8 + 1);
  size_t checked = 0, vanished = 0, chopped = 0;
  for (uint32_t i = 0; i < a.glyphCount(); ++i) {
    GlyphRecord r;
    ASSERT_TRUE(a.record(i, r));
    if (r.width == 0) continue;
    ASSERT_TRUE(decodeGlyph(a.stream() + r.streamBegin, r.streamEnd - r.streamBegin, r.width, r.height, a.probs(),
                            master.data()));
    for (uint8_t pt : POINT_SIZES) {
      const Scale s = makeScale(pt, a.masterPpem());
      const TargetBox box = targetBox(r, s, a.upem());
      ASSERT_TRUE(box.fits);
      ASSERT_TRUE(scaleGlyph(master.data(), r, s, box, tables, out.data()));
      int minX = 255, maxX = -1, minY = 255, maxY = -1;
      for (int y = 0; y < box.height; ++y)
        for (int x = 0; x < box.width; ++x) {
          const size_t pos = static_cast<size_t>(y) * box.width + x;
          if ((out[pos >> 3] >> (7 - (pos & 7))) & 1) {
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
          }
        }
      ++checked;
      if (maxX < 0) {
        ++vanished;
        continue;
      }
      if (minX > 1 || minY > 1 || maxX < box.width - 2 || maxY < box.height - 2) ++chopped;
    }
  }
  EXPECT_EQ(vanished, 0u) << "glyph/size pairs with no ink at all";
  EXPECT_EQ(chopped, 0u) << "of " << checked << " glyph/size pairs, ink did not reach the box edges";
  std::printf("[real asset] %zu glyph/size pairs checked, %zu glyphs\n", checked, static_cast<size_t>(a.glyphCount()));
}

TEST(EmbeddedFontRealAsset, HostBenchmarkOfDecodeAndScale) {
  const char* path = std::getenv("ORBITINK_EMBEDDED_FONT_ASSET");
  if (!path) GTEST_SKIP() << "ORBITINK_EMBEDDED_FONT_ASSET not set";
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(readFile(path, bytes));
  Asset a;
  ASSERT_EQ(a.parse(bytes.data(), bytes.size(), false), Asset::Error::None);
  std::vector<uint32_t> han;
  for (uint32_t cp = 0x4E00; cp < 0x9FFF && han.size() < 2000; ++cp)
    if (a.glyphIndex(cp) >= 0) han.push_back(cp);
  for (uint8_t pt : {uint8_t{14}, uint8_t{20}, uint8_t{28}}) {
    EmbeddedEpdFont f;
    ASSERT_TRUE(f.load(a, pt, pt == 14 ? EmbeddedEpdFont::UI_CACHE_BYTES : EmbeddedEpdFont::READER_CACHE_BYTES));
    const EpdFontFamily fam = f.family();
    const EpdFontData* d = fam.getData();
    const auto t0 = std::chrono::steady_clock::now();
    for (uint32_t cp : han) {
      const EpdGlyph* g = fam.getGlyph(cp);
      ASSERT_NE(d->vectorBitmapHandler(d->glyphMissCtx, g), nullptr);
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[bench] %u pt: %.2f us per distinct Han glyph (decode + scale, host), %u slots x %zu B\n",
                static_cast<unsigned>(pt), us / han.size(), static_cast<unsigned>(f.slotCount()), f.slotBytes());
    EXPECT_EQ(f.stats().decodes, han.size());
  }
}
