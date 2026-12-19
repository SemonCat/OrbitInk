// X4C PSRAM use by SD .cpfont fonts (SdFontPsram.h), on the REAL SdCardFont.cpp:
//  * the bounded interval allowance: more than SdCardFont::MAX_INTERVALS intervals load only with a
//    PSRAM allocator, from PSRAM only (no internal-RAM fallback), shared across styles and sizes;
//  * the cross-page glyph cache (SdGlyphCache.h): A -> B -> A with disjoint glyphs reads nothing
//    from SD the second time, serves exact bitmaps, keys on the style, and is released and rebuilt
//    with the font's lifecycle; without PSRAM, or when PSRAM is short, nothing changes.
// The storage stub counts every HalFile::read/seekSet, so SD work is measured, not inferred.
//
// Set ORBITINK_KAIPIXEL_DIR to a folder with KaiPixel_10.cpfont and KaiPixel_14.cpfont to run the
// same checks on the released files (22,551 glyphs, 6,125 non-BMP intervals per style).

#include <SdCardFont.h>
#include <SdGlyphCache.h>
#include <Utf8.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <new>
#include <string>
#include <vector>

#include "HalStorage.h"

// ---- Internal RAM: the largest nothrow array request (lookup tables are allocated this way) ----
static size_t largestNothrowArray = 0;
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  largestNothrowArray = std::max(largestNothrowArray, size);
  try {
    return ::operator new[](size);
  } catch (...) {
    return nullptr;
  }
}
void operator delete[](void* ptr) noexcept { ::operator delete(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { ::operator delete(ptr); }

namespace {

// ---- Fake PSRAM ------------------------------------------------------------------------------
struct FakePsram {
  std::map<void*, size_t> live;
  size_t allocations = 0;
  size_t frees = 0;
  size_t largestRequest = 0;
  size_t largestFree = 8u << 20;  // what largestFreeBlock() reports
  size_t failAtLeast = SIZE_MAX;  // requests of at least this size fail
  size_t liveBytes() const {
    size_t n = 0;
    for (const auto& [p, s] : live) n += s;
    return n;
  }
};
FakePsram psram;

void* fakeAlloc(const size_t bytes) {
  psram.largestRequest = std::max(psram.largestRequest, bytes);
  if (bytes >= psram.failAtLeast) return nullptr;
  void* p = std::malloc(bytes);
  if (p != nullptr) {
    psram.live[p] = bytes;
    ++psram.allocations;
  }
  return p;
}
void fakeFree(void* block) {
  if (psram.live.erase(block) == 1) ++psram.frees;
  std::free(block);
}
size_t fakeLargest() { return psram.largestFree; }
const font_psram::Allocator kFakePsram{&fakeAlloc, &fakeFree, &fakeLargest};

// ---- .cpfont builder (v4, several styles, distinct bitmap bytes per style and glyph) -----------
void appendU8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
void appendU16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
}
void appendU32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

std::pair<uint8_t, uint8_t> dimsFor2Bit(const uint32_t bytes) {
  for (uint32_t h = bytes ? 2 : 0; h <= 255; ++h) {
    for (uint32_t w = 1; w <= 255; ++w) {
      if ((w * h + 3) / 4 == bytes) return {static_cast<uint8_t>(w), static_cast<uint8_t>(h)};
    }
  }
  return {0, 0};
}

struct Font {
  std::vector<uint8_t> file;
  // (style, codepoint) -> exact bitmap bytes
  std::map<std::pair<uint8_t, uint32_t>, std::vector<uint8_t>> bitmaps;
};

Font buildFont(const std::vector<uint32_t>& codepoints, const uint8_t styles, const uint16_t glyphBytes,
               const uint8_t seed = 0) {
  std::vector<uint32_t> cps = codepoints;
  if (std::find(cps.begin(), cps.end(), REPLACEMENT_GLYPH) == cps.end()) cps.push_back(REPLACEMENT_GLYPH);
  std::sort(cps.begin(), cps.end());
  const auto dims = dimsFor2Bit(glyphBytes);
  Font out;
  std::vector<std::vector<uint8_t>> blocks(styles);
  std::vector<uint32_t> intervalCounts(styles);
  for (uint8_t st = 0; st < styles; ++st) {
    auto& block = blocks[st];
    uint32_t count = 0;
    uint32_t start = 0;
    for (uint32_t i = 1; i <= cps.size(); ++i) {
      if (i == cps.size() || cps[i] != cps[i - 1] + 1) {
        appendU32(block, cps[start]);
        appendU32(block, cps[i - 1]);
        appendU32(block, start);
        ++count;
        start = i;
      }
    }
    intervalCounts[st] = count;
    for (uint32_t i = 0; i < cps.size(); ++i) {
      appendU8(block, dims.first);
      appendU8(block, dims.second);
      appendU16(block, static_cast<uint16_t>(16 * (1 + st)));  // advance differs per style
      appendU16(block, 0);
      appendU16(block, 2);
      appendU16(block, glyphBytes);
      appendU16(block, 0);
      appendU32(block, i * glyphBytes);
    }
    for (uint32_t i = 0; i < cps.size(); ++i) {
      std::vector<uint8_t> bmp(glyphBytes);
      for (uint32_t b = 0; b < glyphBytes; ++b) {
        bmp[b] = static_cast<uint8_t>(seed * 101 + st * 53 + i * 31 + b * 7 + 1);
      }
      block.insert(block.end(), bmp.begin(), bmp.end());
      out.bitmaps[{st, cps[i]}] = std::move(bmp);
    }
  }
  auto& f = out.file;
  const char magic[8] = {'C', 'P', 'F', 'O', 'N', 'T', '\0', '\0'};
  f.insert(f.end(), magic, magic + 8);
  appendU16(f, 4);
  appendU16(f, 1);  // 2-bit
  appendU8(f, styles);
  f.insert(f.end(), 19, 0);
  uint32_t offset = 32 + 32u * styles;
  for (uint8_t st = 0; st < styles; ++st) {
    appendU8(f, st);
    f.insert(f.end(), 3, 0);
    appendU32(f, intervalCounts[st]);
    appendU32(f, static_cast<uint32_t>(cps.size()));
    appendU8(f, 16);
    appendU16(f, 14);
    appendU16(f, static_cast<uint16_t>(-4));
    appendU16(f, 0);
    appendU16(f, 0);
    appendU8(f, 0);
    appendU8(f, 0);
    appendU8(f, 0);
    appendU32(f, offset);
    f.insert(f.end(), 4, 0);
    offset += static_cast<uint32_t>(blocks[st].size());
  }
  for (const auto& block : blocks) f.insert(f.end(), block.begin(), block.end());
  return out;
}

std::vector<uint32_t> range(const uint32_t first, const uint32_t count, const uint32_t step = 1) {
  std::vector<uint32_t> out;
  for (uint32_t i = 0; i < count; ++i) out.push_back(first + i * step);
  return out;
}

std::string utf8Of(const std::vector<uint32_t>& cps) {
  std::string out;
  for (const uint32_t cp : cps) utf8AppendCodepoint(cp, out);
  return out;
}

const EpdGlyph* pageGlyph(SdCardFont& font, const uint8_t style, const uint32_t cp, const uint8_t** bitmap) {
  const EpdFontData* d = font.getEpdFont(style)->data;
  for (uint32_t i = 0; i < d->intervalCount; ++i) {
    if (cp >= d->intervals[i].first && cp <= d->intervals[i].last) {
      const EpdGlyph* g = &d->glyph[d->intervals[i].offset + cp - d->intervals[i].first];
      *bitmap = d->bitmap + g->dataOffset;
      return g;
    }
  }
  return nullptr;
}

void expectExact(SdCardFont& font, const Font& f, const uint8_t style, const std::vector<uint32_t>& page) {
  for (const uint32_t cp : page) {
    const uint8_t* bmp = nullptr;
    const EpdGlyph* g = pageGlyph(font, style, cp, &bmp);
    ASSERT_NE(g, nullptr) << std::hex << cp;
    const auto& want = f.bitmaps.at({style, cp});
    ASSERT_EQ(g->dataLength, want.size());
    ASSERT_EQ(g->advanceX, 16 * (1 + style)) << "the record of this style";
    ASSERT_EQ(0, std::memcmp(bmp, want.data(), want.size())) << "style " << int(style) << " cp " << std::hex << cp;
  }
}

constexpr char PATH_A[] = "/.fonts/KaiPixel/KaiPixel_20.cpfont";
constexpr char PATH_B[] = "/.fonts/KaiPixel/KaiPixel_14.cpfont";

class PsramFontTest : public ::testing::Test {
 protected:
  void SetUp() override {
    psram = FakePsram{};
    font_psram::install(nullptr);
    HalStorage::resetTestFiles();
    // Reading-time heap on a device (as SdCardFontReleaseTest's page-reuse tests): the page arena
    // is retained between pages but the optional union/resident paths are off.
    ESP.freeHeap = 47000;
    ESP.maxAllocHeap = 27600;
    largestNothrowArray = 0;
  }
  void TearDown() override {
    font_psram::install(nullptr);
    ESP.freeHeap = 0xFFFFFFFFu;
    ESP.maxAllocHeap = 0xFFFFFFFFu;
  }
  static size_t prewarmReads(SdCardFont& font, const std::vector<uint32_t>& page, uint8_t mask = 1) {
    font.clearCache();  // what every page's PrewarmScope does first
    font.resetStats();
    HalStorage::resetReadCount();
    EXPECT_EQ(font.prewarm(utf8Of(page).c_str(), mask, false), 0);
    return HalStorage::readCount();
  }
};

}  // namespace

// ---- Interval allowance ------------------------------------------------------------------------

TEST_F(PsramFontTest, AboveTheInternalLimitALoadNeedsPsram) {
  // 5,000 single-codepoint non-BMP intervals: the full 12-byte form, 60,000 bytes per table.
  const auto cps = range(0x20000, 4999, 2);
  HalStorage::registerTestFile(PATH_A, buildFont(cps, 1, 2).file);
  SdCardFont font;
  EXPECT_FALSE(font.load(PATH_A)) << "X3 / no PSRAM: the 4,096-interval limit is unchanged";

  font_psram::install(&kFakePsram);
  largestNothrowArray = 0;
  ASSERT_TRUE(font.load(PATH_A));
  EXPECT_EQ(psram.allocations, 1u);
  EXPECT_EQ(psram.liveBytes(), 5000u * sizeof(EpdUnicodeInterval));
  EXPECT_LT(largestNothrowArray, 5000u * sizeof(EpdUnicodeInterval)) << "never an internal copy of the table";
  // Lookups through the PSRAM table: first, middle and last interval, and a gap between them.
  for (const uint32_t cp : {0x20000u, 0x20000u + 2 * 2500, 0x20000u + 2 * 4998, uint32_t{REPLACEMENT_GLYPH}}) {
    EXPECT_NE(font.measureAdvance(cp, 0), 0) << std::hex << cp;
  }
  EXPECT_FALSE(font.getEpdFont(0)->data->coverageHandler(font.getEpdFont(0)->data->glyphMissCtx, 0x20001));
}

TEST_F(PsramFontTest, APsramTableThatCannotBeAllocatedNeverFallsBackToInternalRam) {
  HalStorage::registerTestFile(PATH_A, buildFont(range(0x20000, 4999, 2), 1, 2).file);
  font_psram::install(&kFakePsram);
  psram.failAtLeast = 1;
  SdCardFont font;
  EXPECT_FALSE(font.load(PATH_A));
  EXPECT_LT(largestNothrowArray, 5000u * sizeof(EpdUnicodeInterval));
  EXPECT_TRUE(psram.live.empty());
  EXPECT_FALSE(font.hasStyle(0));
}

TEST_F(PsramFontTest, TheAllowanceIsBounded) {
  font_psram::install(&kFakePsram);
  HalStorage::registerTestFile(PATH_A, buildFont(range(0x20000, SdCardFont::MAX_PSRAM_INTERVALS, 2), 1, 2).file);
  SdCardFont font;
  EXPECT_FALSE(font.load(PATH_A)) << "MAX_PSRAM_INTERVALS + 1 with the replacement glyph";
  EXPECT_EQ(psram.allocations, 0u) << "rejected from the header, before any allocation";
  HalStorage::registerTestFile(PATH_B, buildFont(range(0x20000, SdCardFont::MAX_PSRAM_INTERVALS - 1, 2), 1, 2).file);
  EXPECT_TRUE(font.load(PATH_B));
}

TEST_F(PsramFontTest, OnePsramTableServesEveryStyleAndSizeAndIsFreedWithTheLast) {
  font_psram::install(&kFakePsram);
  const auto cps = range(0x20000, 4999, 2);
  HalStorage::registerTestFile(PATH_A, buildFont(cps, 4, 2).file);
  HalStorage::registerTestFile(PATH_B, buildFont(cps, 4, 2, /*seed=*/3).file);
  {
    SdCardFont reader;
    ASSERT_TRUE(reader.load(PATH_A));
    SdCardFont ui;
    ASSERT_TRUE(ui.load(PATH_B));
    EXPECT_EQ(psram.allocations, 1u) << "4 styles x 2 sizes, one table";
    EXPECT_EQ(SdCardFont::sharedLookupTableReferences(), 8u);
    EXPECT_EQ(psram.frees, 0u);
  }
  EXPECT_EQ(psram.frees, 1u);
  EXPECT_TRUE(psram.live.empty());
  EXPECT_EQ(SdCardFont::sharedLookupTableCount(), 0u);
}

TEST_F(PsramFontTest, SmallTablesStayWhereTheyAlwaysWere) {
  font_psram::install(&kFakePsram);
  HalStorage::registerTestFile(PATH_A, buildFont(range(0x4E00, 300, 2), 2, 2).file);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  EXPECT_EQ(psram.allocations, 0u) << "only tables above MAX_INTERVALS move to PSRAM";
}

// ---- Cross-page glyph cache --------------------------------------------------------------------

namespace {
const auto kPageA = range(0x4E00, 60);
const auto kPageB = range(0x5000, 60);  // disjoint from A
Font cjkFont(const uint8_t styles = 1, const uint8_t seed = 0) {
  std::vector<uint32_t> cps = range(0x4E00, 200);
  const auto b = range(0x5000, 200);
  cps.insert(cps.end(), b.begin(), b.end());
  return buildFont(cps, styles, 300, seed);
}
}  // namespace

TEST_F(PsramFontTest, TurningBackToAPageReadsNothingFromSd) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);

  // Without PSRAM: the cache is off and A -> B -> A reads A again.
  SdCardFont plain;
  ASSERT_TRUE(plain.load(PATH_A));
  EXPECT_FALSE(plain.enableGlyphCache(true));
  EXPECT_EQ(plain.glyphCache(), nullptr);
  const size_t coldA = prewarmReads(plain, kPageA);
  prewarmReads(plain, kPageB);
  const size_t againA = prewarmReads(plain, kPageA);
  EXPECT_GE(againA, 2u * kPageA.size()) << "a record and a bitmap per glyph";
  EXPECT_EQ(againA, coldA - 2) << "only the replacement glyph is carried over from page B";
  expectExact(plain, f, 0, kPageA);

  // With PSRAM.
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  EXPECT_EQ(prewarmReads(font, kPageA), coldA) << "a cold cache reads what it always read";
  EXPECT_EQ(font.getStats().cachedGlyphs, 0u);
  ASSERT_TRUE(font.glyphCache()->resident());
  EXPECT_EQ(psram.liveBytes(), font.glyphCache()->blockBytes());
  EXPECT_EQ(font_psram::glyphCacheBytes(), font.glyphCache()->blockBytes());
  EXPECT_GT(prewarmReads(font, kPageB), 0u);
  expectExact(font, f, 0, kPageB);

  HalStorage::resetReadCount();
  EXPECT_EQ(prewarmReads(font, kPageA), 0u) << "back to A: every glyph from PSRAM";
  EXPECT_EQ(HalStorage::seekCount(), 0u);
  EXPECT_EQ(font.getStats().cachedGlyphs, kPageA.size());
  EXPECT_EQ(font.getStats().cachedBitmapBytes, kPageA.size() * 300u);
  expectExact(font, f, 0, kPageA);
  // And forward again to B.
  EXPECT_EQ(prewarmReads(font, kPageB), 0u);
  expectExact(font, f, 0, kPageB);
}

TEST_F(PsramFontTest, AMixedPageReadsOnlyItsNewGlyphs) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  prewarmReads(font, kPageA);
  prewarmReads(font, kPageB);
  // 20 glyphs of A, 20 of B, 20 never seen.
  auto mixed = range(0x4E00 + 40, 20);
  const auto fromB = range(0x5000 + 40, 20), fresh = range(0x4E00 + 100, 20);
  mixed.insert(mixed.end(), fromB.begin(), fromB.end());
  mixed.insert(mixed.end(), fresh.begin(), fresh.end());
  EXPECT_EQ(prewarmReads(font, mixed), 2u * fresh.size());
  expectExact(font, f, 0, mixed);
  EXPECT_EQ(font.getStats().reusedGlyphs + font.getStats().cachedGlyphs, 41u) << "20 + 20 + replacement";
}

TEST_F(PsramFontTest, StylesNeverShareCachedGlyphs) {
  const Font f = cjkFont(2);
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  prewarmReads(font, kPageA, 0x01);
  prewarmReads(font, kPageB, 0x01);
  EXPECT_GE(prewarmReads(font, kPageA, 0x02), 2u * kPageA.size()) << "bold was never read: from SD";
  expectExact(font, f, 1, kPageA);
  EXPECT_EQ(prewarmReads(font, kPageA, 0x03), 0u) << "both styles of A are cached now";
  expectExact(font, f, 0, kPageA);
  expectExact(font, f, 1, kPageA);
}

TEST_F(PsramFontTest, ANewFileInTheSameFontNeverServesTheOldGlyphs) {
  const Font a = cjkFont(1, 0), b = cjkFont(1, 9);  // same codepoints, other bitmaps
  HalStorage::registerTestFile(PATH_A, a.file);
  HalStorage::registerTestFile(PATH_B, b.file);
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  prewarmReads(font, kPageA);
  ASSERT_TRUE(font.glyphCache()->resident());
  ASSERT_TRUE(font.load(PATH_B));
  EXPECT_FALSE(font.glyphCache()->resident()) << "load() drops the previous file's glyphs";
  EXPECT_EQ(font_psram::glyphCacheBytes(), 0u);
  EXPECT_GE(prewarmReads(font, kPageA), 2u * kPageA.size());
  expectExact(font, b, 0, kPageA);
}

TEST_F(PsramFontTest, ReleaseBeforeNetworkFreesThePsramAndTheNextPageRebuildsIt) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  {
    SdCardFont font;
    ASSERT_TRUE(font.load(PATH_A));
    ASSERT_TRUE(font.enableGlyphCache(true));
    prewarmReads(font, kPageA);
    const size_t tableBytes = psram.liveBytes() - font.glyphCache()->blockBytes();
    font.releaseTransientRenderCache();  // FontCacheManager::forceReleaseTransientCaches()
    EXPECT_FALSE(font.glyphCache()->resident());
    EXPECT_EQ(psram.liveBytes(), tableBytes);
    EXPECT_EQ(font_psram::glyphCacheBytes(), 0u);
    EXPECT_GE(prewarmReads(font, kPageA), 2u * kPageA.size()) << "cold again";
    expectExact(font, f, 0, kPageA);
    EXPECT_EQ(prewarmReads(font, kPageB), 2u * kPageB.size());
    EXPECT_EQ(prewarmReads(font, kPageA), 0u) << "rebuilt";
    font.clearCache();  // a page scope keeps it
    EXPECT_TRUE(font.glyphCache()->resident());
  }
  EXPECT_TRUE(psram.live.empty()) << "destruction frees the cache";
  EXPECT_EQ(font_psram::glyphCacheBytes(), 0u);
}

TEST_F(PsramFontTest, ShortPsramMeansNoCacheAndTheUsualReads) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  psram.largestFree = font_psram::GLYPH_CACHE_PSRAM_RESERVE_BYTES + 1000;  // the reserve stays free
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  const size_t cold = prewarmReads(font, kPageA);
  EXPECT_FALSE(font.glyphCache()->resident());
  EXPECT_EQ(font.glyphCache()->allocationFailures(), 1u);
  prewarmReads(font, kPageB);
  EXPECT_EQ(prewarmReads(font, kPageA), cold - 2);
  EXPECT_EQ(font.glyphCache()->allocationFailures(), 1u) << "not retried on every page";
  expectExact(font, f, 0, kPageA);

  psram.largestFree = 8u << 20;
  psram.failAtLeast = 1;  // the allocator itself fails (OOM)
  font.releaseTransientRenderCache();
  prewarmReads(font, kPageA);
  EXPECT_EQ(font.glyphCache()->allocationFailures(), 2u);
  EXPECT_TRUE(psram.live.empty());
  expectExact(font, f, 0, kPageA);
}

TEST_F(PsramFontTest, TheTotalBudgetLimitsHowManyFontsCache) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  HalStorage::registerTestFile(PATH_B, f.file);
  font_psram::install(&kFakePsram);
  SdCardFont reader, ui, third;
  ASSERT_TRUE(reader.load(PATH_A));
  ASSERT_TRUE(ui.load(PATH_B));
  ASSERT_TRUE(third.load(PATH_B));
  reader.enableGlyphCache(true);
  ui.enableGlyphCache(false);
  third.enableGlyphCache(true);
  prewarmReads(reader, kPageA);
  prewarmReads(ui, kPageA);
  prewarmReads(third, kPageA);
  EXPECT_TRUE(reader.glyphCache()->resident());
  EXPECT_TRUE(ui.glyphCache()->resident()) << "reader + UI budgets fit together";
  EXPECT_FALSE(third.glyphCache()->resident()) << "a third reader-size cache exceeds the total";
  EXPECT_LE(font_psram::glyphCacheBytes(), font_psram::GLYPH_CACHE_TOTAL_MAX_BYTES);
  expectExact(third, f, 0, kPageA);
}

TEST_F(PsramFontTest, AnOnDemandMissIsServedFromTheCache) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  prewarmReads(font, kPageA);
  prewarmReads(font, kPageB);
  const EpdFontData* d = font.getEpdFont(0)->data;
  HalStorage::resetReadCount();
  const EpdGlyph* g = d->glyphMissHandler(d->glyphMissCtx, kPageA[7]);
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(HalStorage::readCount(), 0u);
  EXPECT_EQ(font.getStats().overflowCacheHits, 1u);
  const auto& want = f.bitmaps.at({0, kPageA[7]});
  ASSERT_TRUE(font.isOverflowGlyph(g));
  EXPECT_EQ(0, std::memcmp(font.getOverflowBitmap(g), want.data(), want.size()));
  // A miss the cache does not hold is read from SD and kept.
  const uint32_t unseen = 0x4E00 + 150;
  ASSERT_NE(d->glyphMissHandler(d->glyphMissCtx, unseen), nullptr);
  EXPECT_EQ(HalStorage::readCount(), 2u);
  EXPECT_NE(font.glyphCache()->find(0, unseen), SdGlyphCache::NO_SLOT);
  EXPECT_EQ(font.measureAdvance(unseen, 0), 16);
  EXPECT_EQ(HalStorage::readCount(), 2u) << "measuring it reads nothing more";
}

TEST_F(PsramFontTest, ACancelledPageLeavesTheCacheExact) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  prewarmReads(font, kPageA);
  const uint32_t afterA = font.glyphCache()->size();
  ASSERT_EQ(afterA, kPageA.size() + 1) << "A and the replacement glyph";
  // Page B, cancelled by input partway through its SD bitmap reads: the render path drops the
  // arena; the glyphs already read stay cached.
  const auto cancelMidway = [](const void* ctx) {
    return static_cast<const SdCardFont*>(ctx)->glyphCache()->size() > 61 + 5;
  };
  font.clearCache();
  EXPECT_EQ(font.prewarm(utf8Of(kPageB).c_str(), 1, false, cancelMidway, &font), SdCardFont::PREWARM_CANCELLED);
  const uint32_t partial = font.glyphCache()->size() - afterA;
  EXPECT_GT(partial, 5u);
  EXPECT_LT(partial, kPageB.size());
  // The next render reads only the rest, and every page is exact.
  EXPECT_EQ(prewarmReads(font, kPageB), 2u * (kPageB.size() - partial));
  expectExact(font, f, 0, kPageB);
  EXPECT_EQ(prewarmReads(font, kPageA), 0u);
  expectExact(font, f, 0, kPageA);
  EXPECT_EQ(prewarmReads(font, kPageB), 0u);
  expectExact(font, f, 0, kPageB);
}

TEST_F(PsramFontTest, MetadataOnlyLayoutUsesCachedRecordsAndNeverDowngradesThePage) {
  const Font f = cjkFont();
  HalStorage::registerTestFile(PATH_A, f.file);
  font_psram::install(&kFakePsram);
  SdCardFont font;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(font.enableGlyphCache(true));
  prewarmReads(font, kPageA);
  prewarmReads(font, kPageB);
  font.clearCache();
  HalStorage::resetReadCount();
  EXPECT_EQ(font.prewarm(utf8Of(kPageA).c_str(), 1, /*metadataOnly=*/true), 0);
  EXPECT_EQ(HalStorage::readCount(), 0u);
  EXPECT_EQ(prewarmReads(font, kPageA), 0u) << "the full page then copies the cached bitmaps";
  expectExact(font, f, 0, kPageA);
}

// ---- SdGlyphCache itself -----------------------------------------------------------------------

TEST(SdGlyphCacheRing, EvictsOldestFirstWrapsAndNeverOverlapsLiveBitmaps) {
  psram = FakePsram{};
  font_psram::install(&kFakePsram);
  {
    SdGlyphCache cache;
    cache.configure(/*bitmapBytes=*/1000, /*maxEntries=*/64);
    std::vector<uint8_t> bytes(400);
    EpdGlyph g{};
    std::map<uint32_t, uint8_t> fill;
    // Sizes chosen so the ring wraps with gaps of every kind.
    const uint16_t sizes[] = {300, 300, 300, 250, 120, 0, 380, 1, 299, 400, 400, 17, 333, 0, 250, 251};
    uint32_t cp = 0x4E00;
    for (const uint16_t len : sizes) {
      g.dataLength = len;
      g.advanceX = static_cast<uint16_t>(cp & 0xFFF);
      std::fill(bytes.begin(), bytes.end(), static_cast<uint8_t>(cp));
      ASSERT_TRUE(cache.insert(0, cp, g, len ? bytes.data() : nullptr)) << std::hex << cp;
      fill[cp] = static_cast<uint8_t>(cp);
      // Every resident entry still has exactly its own bytes: nothing was overwritten.
      uint32_t resident = 0, liveBytes = 0;
      for (const auto& [c, value] : fill) {
        const uint32_t slot = cache.find(0, c);
        if (slot == SdGlyphCache::NO_SLOT) continue;
        ++resident;
        liveBytes += cache.glyph(slot).dataLength;
        for (uint16_t b = 0; b < cache.glyph(slot).dataLength; ++b) ASSERT_EQ(cache.bitmap(slot)[b], value);
      }
      EXPECT_EQ(resident, cache.size());
      EXPECT_LE(liveBytes, 1000u);
      ++cp;
    }
    // FIFO: the newest is always resident, the oldest went first.
    EXPECT_NE(cache.find(0, cp - 1), SdGlyphCache::NO_SLOT);
    EXPECT_EQ(cache.find(0, 0x4E00), SdGlyphCache::NO_SLOT);
    EXPECT_GT(cache.evictions(), 0u);
    g.dataLength = 1001;
    EXPECT_FALSE(cache.insert(0, 0x9999, g, bytes.data())) << "larger than the ring";
    g.dataLength = 1;
    EXPECT_FALSE(cache.insert(0, cp - 1, g, bytes.data())) << "already cached";
    EXPECT_FALSE(cache.insert(0, 0x200000, g, bytes.data())) << "not a codepoint";
  }
  EXPECT_TRUE(psram.live.empty());
  font_psram::install(nullptr);
}

TEST(SdGlyphCacheRing, TheEntryTableBoundsTheCountToo) {
  psram = FakePsram{};
  font_psram::install(&kFakePsram);
  SdGlyphCache cache;
  cache.configure(4096, 8);
  EpdGlyph g{};
  g.dataLength = 1;
  const uint8_t b = 7;
  for (uint32_t cp = 0; cp < 100; ++cp) ASSERT_TRUE(cache.insert(cp % 4, 0x100 + cp, g, &b));
  EXPECT_EQ(cache.size(), 8u);
  for (uint32_t cp = 92; cp < 100; ++cp) EXPECT_NE(cache.find(cp % 4, 0x100 + cp), SdGlyphCache::NO_SLOT);
  EXPECT_EQ(cache.find(1, 0x100 + 92), SdGlyphCache::NO_SLOT) << "keyed on the style";
  cache.release();
  EXPECT_TRUE(psram.live.empty());
  font_psram::install(nullptr);
}

TEST(SdGlyphCacheBudget, ReserveAndTotalAreHonouredWithoutOverflow) {
  using font_psram::glyphCacheFits;
  constexpr size_t kReserve = font_psram::GLYPH_CACHE_PSRAM_RESERVE_BYTES;
  constexpr size_t kTotal = font_psram::GLYPH_CACHE_TOTAL_MAX_BYTES;
  EXPECT_TRUE(glyphCacheFits(1u << 20, 0, kReserve + (1u << 20)));
  EXPECT_FALSE(glyphCacheFits(1u << 20, 0, kReserve + (1u << 20) - 1));
  EXPECT_FALSE(glyphCacheFits(1u << 20, 0, 0));
  EXPECT_FALSE(glyphCacheFits(kTotal + 1, 0, SIZE_MAX));
  EXPECT_TRUE(glyphCacheFits(kTotal - 100, 100, SIZE_MAX));
  EXPECT_FALSE(glyphCacheFits(kTotal - 100, 101, SIZE_MAX));
  EXPECT_FALSE(glyphCacheFits(0, 0, SIZE_MAX));
  EXPECT_FALSE(glyphCacheFits(1, SIZE_MAX, SIZE_MAX));
  // The two budgets the font manager uses fit together; a third reader cache does not.
  const size_t reader = SdCardFont::READER_GLYPH_CACHE_BYTES + SdCardFont::READER_GLYPH_CACHE_ENTRIES * 40u;
  const size_t ui = SdCardFont::UI_GLYPH_CACHE_BYTES + SdCardFont::UI_GLYPH_CACHE_ENTRIES * 40u;
  EXPECT_LT(reader + 3 * ui, kTotal) << "the UI caches never crowd out the reader's";
  EXPECT_GT(2 * reader, kTotal);
}

// ---- The released KaiPixel files ---------------------------------------------------------------

namespace {
bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), {});
  return !out.empty();
}
}  // namespace

TEST_F(PsramFontTest, RealKaiPixelLoadsOnlyWithPsramSharesOneTableAndCachesPages) {
  const char* dir = std::getenv("ORBITINK_KAIPIXEL_DIR");
  if (dir == nullptr) GTEST_SKIP() << "set ORBITINK_KAIPIXEL_DIR to the folder with KaiPixel_10/14.cpfont";
  std::vector<uint8_t> reader, ui;
  ASSERT_TRUE(readFile(std::string(dir) + "/KaiPixel_10.cpfont", reader));
  ASSERT_TRUE(readFile(std::string(dir) + "/KaiPixel_14.cpfont", ui));
  HalStorage::registerTestFile(PATH_A, std::move(reader));
  HalStorage::registerTestFile(PATH_B, std::move(ui));
  {
    SdCardFont x3;
    EXPECT_FALSE(x3.load(PATH_A)) << "6,125 intervals: never without PSRAM";
  }
  font_psram::install(&kFakePsram);
  largestNothrowArray = 0;
  SdCardFont font, uiFont;
  ASSERT_TRUE(font.load(PATH_A));
  ASSERT_TRUE(uiFont.load(PATH_B));
  EXPECT_EQ(font.styleCount(), 4u);
  EXPECT_EQ(psram.allocations, 1u) << "one shared table for 4 styles x 2 sizes";
  EXPECT_EQ(psram.liveBytes(), 6125u * sizeof(EpdUnicodeInterval));
  EXPECT_LT(largestNothrowArray, 6125u * sizeof(EpdUnicodeInterval)) << "no internal 73.5 KB table";
  for (const uint32_t cp : {0x4E00u, 0x5929u, 0x3000u, 0x11FB0u}) {
    EXPECT_GT(font.measureAdvance(cp, 0), 0) << std::hex << cp;
  }
  // The released files carry no U+FFFD: prewarm reports exactly that one glyph as missing.
  EXPECT_EQ(font.measureAdvance(0xFFFD, 0), 0);
  ASSERT_TRUE(font.enableGlyphCache(true));
  // Keep the optional union of two small 10 pt pages off (it needs its estimate + 12 KiB contiguous).
  ESP.maxAllocHeap = 13000;
  const std::vector<uint32_t> a = {0x5929, 0x5730, 0x7384, 0x9EC3, 0x5B87, 0x5B99, 0x6D2A, 0x8352},
                              b = {0x65E5, 0x6708, 0x76C8, 0x6603, 0x8FB0, 0x5BBF, 0x5217, 0x5F35};
  const auto pageReads = [&font](const std::vector<uint32_t>& page) {
    font.clearCache();
    font.resetStats();
    HalStorage::resetReadCount();
    EXPECT_EQ(font.prewarm(utf8Of(page).c_str(), 1, false), 1) << "U+FFFD only";
    return HalStorage::readCount();
  };
  EXPECT_GT(pageReads(a), 0u);
  EXPECT_GT(pageReads(b), 0u);
  EXPECT_EQ(pageReads(a), 0u);
  EXPECT_EQ(font.getStats().cachedGlyphs, a.size());
}
