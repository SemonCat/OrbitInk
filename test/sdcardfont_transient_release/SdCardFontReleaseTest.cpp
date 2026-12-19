// Regression coverage for SdCardFont::releaseTransientRenderCache(), the
// force-release API added to fix the X3 KOSync heap-fragmentation bug: a
// retained 1-bit 28pt page glyph mini-bitmap (~19.9KB) kept MaxAlloc below
// KOReaderSyncClient's MIN_BLOCK_FOR_TLS=20000 gate even though
// SdCardFont::resetStyleMiniData()'s normal retention floor (>=40KiB free
// heap) had plenty of margin -- FontCacheManager::clearCache() therefore did
// not guarantee release. This test exercises the REAL SdCardFont/
// FontCacheManager code (compiled directly, not reimplemented) against an
// in-memory .cpfont, proving:
//   1. releaseTransientRenderCache() frees mini glyph/bitmap data
//      UNCONDITIONALLY, even when the stubbed free-heap is high enough that
//      the existing clearCache()/resetStyleMiniData() retention bet would
//      keep it (this is the exact scenario the device hit: retention isn't
//      gated on low heap alone -- see MINI_RETAIN_MIN_FREE_HEAP).
//   2. Coverage/interval lookup, style metrics, and the persistent advance
//      table all survive the release and keep working afterward.
//   3. FontCacheManager::forceReleaseTransientCaches() correctly routes the
//      release across every SdCardFont it's given (the multi-font seam real
//      callers -- KOReaderAutoSync, KOReaderSyncActivity -- actually use).
//
// Before this fix, releaseTransientRenderCache()/forceReleaseTransientCaches()
// do not exist: this test does not compile against the pre-fix tree. That
// is this regression test's "red" state (see the diagnosing-bugs skill's
// Phase 5) -- there is no pre-fix runtime behavior to assert against, since
// the whole point of the fix is a NEW API. Reverting the fix and attempting
// to build this test reproduces that red state directly.

#include <FontCacheManager.h>
#include <GlyphArenaRetry.h>
#include <SdCardFont.h>
#include <Utf8.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <algorithm>
#include <map>
#include <new>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "../../lib/Epub/Epub/converters/PngMemory.h"

// Fail only the tiny fixture's bitmap sizes; all other real allocations run normally.
static size_t rejectBitmapAtLeast = 0;
static size_t largestNothrowArray = 0;
// Every nothrow array allocation request, counted to prove a shared lookup table is not copied.
static size_t nothrowArrayAllocations = 0;
// Fail every nothrow array allocation of exactly this size (0 = off).
static size_t rejectNothrowExactly = 0;

// Live nothrow array blocks, tracked only while trackNothrow is set, so a test can see what is
// still allocated when a given allocation is requested. liveBytesAtWatch records the tracked live
// bytes at the first request of watchNothrowSize.
static bool trackNothrow = false;
static size_t watchNothrowSize = 0;
static size_t liveBytesAtWatch = SIZE_MAX;
static size_t trackedLiveBytes = 0;
struct TrackedBlock {
  void* ptr;
  size_t size;
};
static TrackedBlock trackedBlocks[256];

static void untrackNothrow(void* ptr) {
  for (auto& block : trackedBlocks) {
    if (ptr != nullptr && block.ptr == ptr) {
      trackedLiveBytes -= block.size;
      block = {nullptr, 0};
      return;
    }
  }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  if (rejectBitmapAtLeast && size >= rejectBitmapAtLeast && size <= 4096 && size % 300 == 0) return nullptr;
  if (rejectNothrowExactly && size == rejectNothrowExactly) return nullptr;
  if (trackNothrow && size == watchNothrowSize && liveBytesAtWatch == SIZE_MAX) liveBytesAtWatch = trackedLiveBytes;
  largestNothrowArray = std::max(largestNothrowArray, size);
  nothrowArrayAllocations++;
  void* ptr = nullptr;
  try {
    ptr = ::operator new[](size);
  } catch (...) {
    return nullptr;
  }
  if (trackNothrow) {
    for (auto& block : trackedBlocks) {
      if (block.ptr == nullptr) {
        block = {ptr, size};
        trackedLiveBytes += size;
        break;
      }
    }
  }
  return ptr;
}
void operator delete[](void* ptr) noexcept {
  untrackNothrow(ptr);
  ::operator delete(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
  untrackNothrow(ptr);
  ::operator delete(ptr);
}

namespace {

constexpr char TEST_PATH[] = "/test.cpfont";

void appendU8(std::vector<uint8_t>& buf, uint8_t v) { buf.push_back(v); }
void appendU16(std::vector<uint8_t>& buf, uint16_t v) {
  buf.push_back(static_cast<uint8_t>(v & 0xFF));
  buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void appendI16(std::vector<uint8_t>& buf, int16_t v) { appendU16(buf, static_cast<uint16_t>(v)); }
void appendU32(std::vector<uint8_t>& buf, uint32_t v) {
  buf.push_back(static_cast<uint8_t>(v & 0xFF));
  buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

// Builds a minimal, valid, single-style (regular), no-kern/no-ligature v4
// .cpfont covering the supplied codepoints, each a trivial 4x2
// 2-bit glyph. Field layout matches lib/EpdFont/scripts/fontconvert_sdcard.py's
// GLYPH_STRUCT_FORMAT/STYLE_TOC_FORMAT exactly (independently re-verified
// against the real generator during the X3 KOSync review this fix followed
// up on) and the on-disk struct sizes SdCardFont.cpp's own static_asserts
// enforce (EpdGlyph=16B, EpdUnicodeInterval=12B).
// Real .cpfont glyphs carry exactly the packed size of width*height 2-bit pixels (SdCardFont
// rejects anything else as corrupt), so derive dimensions from each requested bitmap size.
// Height starts at 2 so the default 2-byte glyph stays the historical 4x2.
std::pair<uint8_t, uint8_t> dimsFor2Bit(uint32_t bytes) {
  for (uint32_t h = bytes ? 2 : 0; h <= 255; ++h) {
    for (uint32_t w = 1; w <= 255; ++w) {
      if ((w * h + 3) / 4 == bytes) return {static_cast<uint8_t>(w), static_cast<uint8_t>(h)};
    }
  }
  ADD_FAILURE() << "no 2-bit glyph dimensions pack to " << bytes << " bytes";
  return {0, 0};
}

std::vector<uint8_t> buildCpfont(const std::vector<uint32_t>& codepoints, uint16_t bitmapBytes = 2,
                                 const std::vector<uint16_t>* bitmapSizes = nullptr) {
  std::vector<uint32_t> allCodepoints = codepoints;
  if (std::find(allCodepoints.begin(), allCodepoints.end(), REPLACEMENT_GLYPH) == allCodepoints.end()) {
    allCodepoints.push_back(REPLACEMENT_GLYPH);
  }
  std::sort(allCodepoints.begin(), allCodepoints.end());
  const uint32_t NUM_GLYPHS = static_cast<uint32_t>(allCodepoints.size());

  // prewarm() always appends REPLACEMENT_GLYPH (Utf8.h, 0xFFFD) to the
  // requested codepoint set if it isn't already present, so it must be
  // covered too or every prewarm() call on this font reports a miss.
  std::vector<uint8_t> intervals;
  uint32_t intervalCount = 0;
  uint32_t rangeStart = 0;
  for (uint32_t i = 1; i <= NUM_GLYPHS; i++) {
    if (i == NUM_GLYPHS || allCodepoints[i] != allCodepoints[i - 1] + 1) {
      appendU32(intervals, allCodepoints[rangeStart]);
      appendU32(intervals, allCodepoints[i - 1]);
      appendU32(intervals, rangeStart);
      intervalCount++;
      rangeStart = i;
    }
  }

  std::vector<uint8_t> glyphs;
  for (uint32_t i = 0; i < NUM_GLYPHS; i++) {
    const uint32_t glyphBitmapBytes = bitmapSizes ? (*bitmapSizes)[i] : bitmapBytes;
    const auto dims = dimsFor2Bit(glyphBitmapBytes);
    appendU8(glyphs, dims.first);                                  // width
    appendU8(glyphs, dims.second);                                 // height
    appendU16(glyphs, 16);                                         // advanceX (12.4 fixed point == 1px)
    appendI16(glyphs, 0);                                          // left
    appendI16(glyphs, 2);                                          // top
    appendU16(glyphs, static_cast<uint16_t>(glyphBitmapBytes));  // dataLength
    appendU16(glyphs, 0);                                          // padding (2x in GLYPH_FORMAT)
    uint32_t bitmapOffset = 0;
    for (uint32_t prior = 0; prior < i; prior++) {
      bitmapOffset += bitmapSizes ? (*bitmapSizes)[prior] : bitmapBytes;
    }
    appendU32(glyphs, bitmapOffset);  // dataOffset within bitmap
  }

  std::vector<uint8_t> bitmap;
  for (uint32_t i = 0; i < NUM_GLYPHS; i++) {
    // Arbitrary non-zero 2-bit pixels so the glyph is visually "real" --
    // content doesn't matter for this test, only that it round-trips.
    const uint32_t glyphBitmapBytes = bitmapSizes ? (*bitmapSizes)[i] : bitmapBytes;
    for (uint32_t b = 0; b < glyphBitmapBytes; ++b) bitmap.push_back(b % 2 ? 0x55 : 0xAA);
  }

  const uint32_t glyphCount = NUM_GLYPHS;
  const uint32_t dataOffset = 32 /*header*/ + 32 /*one TOC entry*/;

  std::vector<uint8_t> file;
  // Header: magic(8) + version(2) + flags(2) + styleCount(1) + reserved(19) = 32
  const char magic[8] = {'C', 'P', 'F', 'O', 'N', 'T', '\0', '\0'};
  file.insert(file.end(), magic, magic + 8);
  appendU16(file, 4);  // CPFONT_VERSION
  appendU16(file, 1);  // flags: bit0=1 -> is2Bit
  appendU8(file, 1);   // styleCount
  file.insert(file.end(), 19, 0);
  EXPECT_EQ(file.size(), 32u);

  // Style TOC entry (32 bytes): styleId(1)+pad(3)+intervalCount(4)+glyphCount(4)+
  // advanceY(1)+ascender(2)+descender(2)+kernL(2)+kernR(2)+kernLCls(1)+kernRCls(1)+
  // ligCount(1)+dataOffset(4)+reserved(4)
  appendU8(file, 0);  // styleId = REGULAR
  file.insert(file.end(), 3, 0);
  appendU32(file, intervalCount);
  appendU32(file, glyphCount);
  appendU8(file, 16);   // advanceY
  appendI16(file, 14);  // ascender
  appendI16(file, -4);  // descender
  appendU16(file, 0);   // kernLeftEntryCount
  appendU16(file, 0);   // kernRightEntryCount
  appendU8(file, 0);    // kernLeftClassCount
  appendU8(file, 0);    // kernRightClassCount
  appendU8(file, 0);    // ligaturePairCount
  appendU32(file, dataOffset);
  file.insert(file.end(), 4, 0);
  EXPECT_EQ(file.size(), 64u);

  file.insert(file.end(), intervals.begin(), intervals.end());
  file.insert(file.end(), glyphs.begin(), glyphs.end());
  // No kern/ligature sections (all counts are 0 above).
  file.insert(file.end(), bitmap.begin(), bitmap.end());
  return file;
}

std::vector<uint8_t> buildMinimalTwoGlyphCpfont(uint16_t bitmapBytes = 2) {
  return buildCpfont({'A', 'B'}, bitmapBytes);
}

std::vector<uint8_t> buildFiveGlyphCpfont(uint16_t bitmapBytes = 2) {
  return buildCpfont({'A', 'B', 'C', 'D'}, bitmapBytes);
}

// A, B small; C..I near the largest real glyph (254x251 2-bit), seven of which exceed the
// 96 KiB union arena cap; then the replacement glyph.
std::vector<uint8_t> buildVariedLargeGlyphCpfont() {
  const std::vector<uint16_t> bitmapSizes = {2, 2, 15939, 15939, 15939, 15939, 15939, 15939, 15939, 2};
  return buildCpfont({'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I'}, 2, &bitmapSizes);
}

// Glyph record `index` of the single style written by buildCpfont().
size_t glyphRecordOffset(const std::vector<uint8_t>& file, uint32_t index) {
  uint32_t intervalCount = 0;
  std::memcpy(&intervalCount, file.data() + 32 + 4, sizeof(intervalCount));
  return 64 + intervalCount * 12 + index * sizeof(EpdGlyph);
}

EpdGlyph readGlyphRecord(const std::vector<uint8_t>& file, uint32_t index) {
  EpdGlyph glyph{};
  std::memcpy(&glyph, file.data() + glyphRecordOffset(file, index), sizeof(glyph));
  return glyph;
}

void writeGlyphRecord(std::vector<uint8_t>& file, uint32_t index, const EpdGlyph& glyph) {
  std::memcpy(file.data() + glyphRecordOffset(file, index), &glyph, sizeof(glyph));
}

}  // namespace

class SdCardFontReleaseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    rejectBitmapAtLeast = 0;
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, buildMinimalTwoGlyphCpfont());
    ASSERT_TRUE(font_.load(TEST_PATH));
    ESP.freeHeap = 0xFFFFFFFFu;  // plenty of "free heap" by default
    ESP.maxAllocHeap = 0xFFFFFFFFu;
  }

  static constexpr uint8_t STYLE_REGULAR = 0;
  SdCardFont font_;
};

bool miniDataResident(SdCardFont& font, uint8_t style) {
  EpdFont* f = font.getEpdFont(style);
  return f != nullptr && f->data != nullptr && f->data->glyph != nullptr && f->data->intervalCount > 0;
}

TEST_F(SdCardFontReleaseTest, LoadExposesCoverageAndStyle) {
  EXPECT_TRUE(font_.hasStyle(STYLE_REGULAR));
  EXPECT_EQ(font_.styleCount(), 1);
  // No mini data yet -- nothing has been prewarmed.
  EXPECT_FALSE(miniDataResident(font_, STYLE_REGULAR));
}

TEST_F(SdCardFontReleaseTest, PrewarmPopulatesMiniDataAndAdvanceTable) {
  const int missed = font_.prewarm("AB", 0x01 /*regular*/, /*metadataOnly=*/false);
  EXPECT_EQ(missed, 0);
  EXPECT_TRUE(miniDataResident(font_, STYLE_REGULAR));

  ASSERT_EQ(font_.buildAdvanceTable("AB", 0x01), 0);
  EXPECT_TRUE(font_.hasAdvanceTable());
  EXPECT_EQ(font_.getAdvance('A', STYLE_REGULAR), 16);
  EXPECT_EQ(font_.getAdvance('B', STYLE_REGULAR), 16);
}

// This is the test that would have failed before this fix existed: the
// existing clearCache() path (via resetStyleMiniData()'s heap-floor bet)
// RETAINS mini data whenever free heap looks generous, exactly the device's
// actual state (Free 40,740 / MaxAlloc 19,444 -- plenty of "free heap" by the
// 40KiB floor's own measure, yet the retained ~19.9KB mini bitmap was still
// the thing keeping MaxAlloc under the TLS gate's MIN_BLOCK_FOR_TLS=20000).
TEST_F(SdCardFontReleaseTest, ClearCacheRetainsMiniDataWhenHeapLooksFree) {
  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);
  ASSERT_TRUE(miniDataResident(font_, STYLE_REGULAR));

  ESP.freeHeap = 74948;  // matches the device log's reported free heap
  font_.clearCache();

  EXPECT_TRUE(miniDataResident(font_, STYLE_REGULAR))
      << "clearCache() is expected to retain mini data above the heap floor -- "
         "this documents existing, intentional behavior, not a bug.";
}

TEST_F(SdCardFontReleaseTest, ReleaseTransientRenderCacheForcesReleaseRegardlessOfFreeHeap) {
  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);
  ASSERT_TRUE(miniDataResident(font_, STYLE_REGULAR));
  ASSERT_EQ(font_.buildAdvanceTable("AB", 0x01), 0);
  ASSERT_TRUE(font_.hasAdvanceTable());

  // Same generous "free heap" as the retention test above -- clearCache()
  // would keep the mini data here. releaseTransientRenderCache() must not.
  ESP.freeHeap = 74948;
  font_.releaseTransientRenderCache();

  EXPECT_FALSE(miniDataResident(font_, STYLE_REGULAR))
      << "releaseTransientRenderCache() must free mini data unconditionally, "
         "not subject to the resetStyleMiniData() heap-floor retention bet.";

  // Persistent structures must survive: style/coverage metadata and the
  // advance table were NOT touched by the release.
  EXPECT_TRUE(font_.hasStyle(STYLE_REGULAR));
  EXPECT_TRUE(font_.hasAdvanceTable());
  EXPECT_EQ(font_.getAdvance('A', STYLE_REGULAR), 16);
  EXPECT_EQ(font_.getAdvance('B', STYLE_REGULAR), 16);

  // Coverage/interval lookup must still work: re-prewarming the same text
  // must succeed with zero misses using only the still-resident coverage
  // index, without reloading the font file.
  EXPECT_EQ(font_.prewarm("AB", 0x01, false), 0);
  EXPECT_TRUE(miniDataResident(font_, STYLE_REGULAR));
}

TEST_F(SdCardFontReleaseTest, ReleaseIsSafeAndIdempotentWithNoPriorPrewarm) {
  // Calling release before anything was ever prewarmed (e.g. a KOSync call
  // that fires before the reader ever drew a page) must not crash and must
  // leave the font in a normal, usable state.
  EXPECT_FALSE(miniDataResident(font_, STYLE_REGULAR));
  font_.releaseTransientRenderCache();
  EXPECT_FALSE(miniDataResident(font_, STYLE_REGULAR));
  EXPECT_TRUE(font_.hasStyle(STYLE_REGULAR));
  EXPECT_EQ(font_.prewarm("A", 0x01, false), 0);
}

TEST_F(SdCardFontReleaseTest, RetainedUnionAvoidsRepeatedReadsAndKeepsRequestedGlyphs) {
  HalStorage::registerTestFile(TEST_PATH, buildFiveGlyphCpfont());
  ASSERT_TRUE(font_.load(TEST_PATH));

  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);
  HalStorage::resetReadCount();
  ASSERT_EQ(font_.prewarm("CD", 0x01, false), 0);
  const size_t unionReadCount = HalStorage::readCount();
  ASSERT_GT(unionReadCount, 0u);

  // The first request remains resident after the second prewarm, so returning
  // to it is a subset hit rather than another SD metadata/bitmap read.
  HalStorage::resetReadCount();
  EXPECT_EQ(font_.prewarm("AB", 0x01, false), 0);
  EXPECT_EQ(HalStorage::readCount(), 0u);

  // The newly requested glyphs are resident too; this also proves the union
  // did not silently retain only the old body glyphs.
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('C'), nullptr);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('D'), nullptr);
}

TEST_F(SdCardFontReleaseTest, RetainedUnionFallsBackUnderHeapPressure) {
  HalStorage::registerTestFile(TEST_PATH, buildFiveGlyphCpfont(300));
  ASSERT_TRUE(font_.load(TEST_PATH));
  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);

  ESP.freeHeap = 20 * 1024;
  ESP.maxAllocHeap = 20 * 1024;
  HalStorage::resetReadCount();
  EXPECT_EQ(font_.prewarm("CD", 0x01, false), 0);
  EXPECT_GT(HalStorage::readCount(), 0u);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('C'), nullptr);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('D'), nullptr);
}

TEST_F(SdCardFontReleaseTest, RetainedUnionDownstreamBitmapFailureRetriesRequestedPage) {
  HalStorage::registerTestFile(TEST_PATH, buildFiveGlyphCpfont(300));
  ASSERT_TRUE(font_.load(TEST_PATH));
  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);  // resident bitmap: 900 bytes

  // The five-glyph union needs 1500 bytes, but the requested CD page needs
  // only 900. Reject only the union-sized bitmap allocation to prove a failure
  // after union selection retries the original request instead of reporting
  // misses for the enlarged union.
  rejectBitmapAtLeast = 1500;
  HalStorage::resetReadCount();
  EXPECT_EQ(font_.prewarm("CD", 0x01, false), 0);
  EXPECT_GT(HalStorage::readCount(), 0u);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('C'), nullptr);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('D'), nullptr);

  // The oversized union must have dropped optional AB before bitmap growth.
  // Re-requesting AB therefore requires SD reads; an uncapped retained union
  // would incorrectly make this a zero-read subset hit.
  HalStorage::resetReadCount();
  EXPECT_EQ(font_.prewarm("AB", 0x01, false), 0);
  EXPECT_GT(HalStorage::readCount(), 0u);
}

TEST_F(SdCardFontReleaseTest, ActualUnionBytesDropOptionalRetentionBeforeGrowth) {
  HalStorage::registerTestFile(TEST_PATH, buildVariedLargeGlyphCpfont());
  ASSERT_TRUE(font_.load(TEST_PATH));
  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);

  // The old resident average is tiny, so the admission estimate would pass;
  // the actual C..I metadata makes the union exceed 96 KiB. The
  // optional union must be dropped before allocating that oversized bitmap,
  // while the requested page remains eligible for the normal arena retry.
  HalStorage::resetReadCount();
  EXPECT_EQ(font_.prewarm("CDEFGHI", 0x01, false), 0);
  EXPECT_GT(HalStorage::readCount(), 0u);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('C'), nullptr);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('I'), nullptr);

  // The oversized union must have dropped optional AB before bitmap growth.
  // Re-requesting AB therefore requires SD reads; an uncapped retained union
  // would incorrectly make this a zero-read subset hit.
  HalStorage::resetReadCount();
  EXPECT_EQ(font_.prewarm("AB", 0x01, false), 0);
  EXPECT_GT(HalStorage::readCount(), 0u);
}

struct CancelAfterCalls {
  int calls = 0;
  int cancelAt = 0;
};

bool cancelAfterCalls(const void* context) {
  auto* state = static_cast<CancelAfterCalls*>(const_cast<void*>(context));
  return ++state->calls >= state->cancelAt;
}

TEST_F(SdCardFontReleaseTest, RetainedUnionCancellationLeavesPreviousCacheUsable) {
  HalStorage::registerTestFile(TEST_PATH, buildFiveGlyphCpfont());
  ASSERT_TRUE(font_.load(TEST_PATH));
  ASSERT_EQ(font_.prewarm("AB", 0x01, false), 0);
  CancelAfterCalls cancellation{.cancelAt = 3};  // top-level, subset check, then post-union mapping
  EXPECT_EQ(font_.prewarm("CD", 0x01, false, &cancelAfterCalls, &cancellation), SdCardFont::PREWARM_CANCELLED);
  EXPECT_EQ(font_.prewarm("CD", 0x01, false), 0);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('C'), nullptr);
}

TEST_F(SdCardFontReleaseTest, MetadataOnlyThenFullRequestRebuildsBitmapUnion) {
  HalStorage::registerTestFile(TEST_PATH, buildFiveGlyphCpfont());
  ASSERT_TRUE(font_.load(TEST_PATH));
  ASSERT_EQ(font_.prewarm("AB", 0x01, true), 0);
  ASSERT_EQ(font_.prewarm("CD", 0x01, false), 0);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('A'), nullptr);
  EXPECT_NE(font_.getEpdFont(0)->getGlyph('C'), nullptr);
}

// Test-only friend (declared as such in FontCacheManager.h) exposing the
// private scan-slot state needed to prove capacity is actually bounded and
// released, not just that fonts keep working afterward.
class FontCacheManagerTestAccess {
 public:
  static size_t scanSlotCapacity(const FontCacheManager& fcm, int index) {
    return fcm.scanSlots_[index].text.capacity();
  }
  static size_t scanSlotCapacityCap() { return FontCacheManager::kScanSlotCapacityCap; }
};

// --- FontCacheManager routing: does forceReleaseTransientCaches() actually
// reach every registered SdCardFont, the way the real multi-font call sites
// (reader font + shared UI-fallback font) need it to? ---

class FontCacheManagerReleaseRoutingTest : public ::testing::Test {
 protected:
  void SetUp() override {
    rejectBitmapAtLeast = 0;
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile("/font_a.cpfont", buildMinimalTwoGlyphCpfont());
    HalStorage::registerTestFile("/font_b.cpfont", buildMinimalTwoGlyphCpfont());
    ASSERT_TRUE(fontA_.load("/font_a.cpfont"));
    ASSERT_TRUE(fontB_.load("/font_b.cpfont"));
    sdCardFonts_[1] = &fontA_;
    sdCardFonts_[2] = &fontB_;
    ESP.freeHeap = 0xFFFFFFFFu;
    ESP.maxAllocHeap = 0xFFFFFFFFu;
  }

  std::map<int, EpdFontFamily> fontMap_;  // empty: this test only exercises the SD-font path
  std::map<int, SdCardFont*> sdCardFonts_;
  SdCardFont fontA_;
  SdCardFont fontB_;
};

TEST_F(FontCacheManagerReleaseRoutingTest, ReleasesEveryRegisteredSdCardFont) {
  FontCacheManager fcm(fontMap_, sdCardFonts_);

  ASSERT_EQ(fontA_.prewarm("AB", 0x01, false), 0);
  ASSERT_EQ(fontB_.prewarm("AB", 0x01, false), 0);
  ASSERT_TRUE(miniDataResident(fontA_, 0));
  ASSERT_TRUE(miniDataResident(fontB_, 0));

  ESP.freeHeap = 74948;  // generous by the retention floor's own measure
  fcm.forceReleaseTransientCaches();

  EXPECT_FALSE(miniDataResident(fontA_, 0)) << "font A (e.g. the reader font) must be released";
  EXPECT_FALSE(miniDataResident(fontB_, 0)) << "font B (e.g. the shared UI fallback font) must be released";

  // Both fonts stay independently usable afterward.
  EXPECT_EQ(fontA_.prewarm("AB", 0x01, false), 0);
  EXPECT_EQ(fontB_.prewarm("AB", 0x01, false), 0);
}

TEST(GlyphArenaRetry, CapacityHonorsHeadroomAndBounds) {
  EXPECT_EQ(glyphArena::retryCapacity(512, 100, 20000), 159u);
  EXPECT_EQ(glyphArena::retryCapacity(512, 100, 4096), 0u);
  EXPECT_EQ(glyphArena::retryCapacity(512, 100, 4095), 0u);
  EXPECT_EQ(glyphArena::retryCapacity(512, 100, 4195), 0u);
  EXPECT_EQ(glyphArena::retryCapacity(512, 100, 4196), 1u);
  EXPECT_EQ(glyphArena::retryCapacity(3, 0, UINT32_MAX), 2u);
  EXPECT_EQ(glyphArena::retryCapacity(1, 1, UINT32_MAX), 0u);
  EXPECT_EQ(glyphArena::retryCapacity(0, 1, UINT32_MAX), 0u);
}
TEST_F(SdCardFontReleaseTest, ArenaRetriesSmallerPrefix) {
  HalStorage::registerTestFile(TEST_PATH, buildMinimalTwoGlyphCpfont(300));
  ASSERT_TRUE(font_.load(TEST_PATH));
  rejectBitmapAtLeast = 900;
  EXPECT_EQ(font_.prewarm("AB", 1, false), 1);
  rejectBitmapAtLeast = 0;
  ASSERT_TRUE(miniDataResident(font_, 0));
  EXPECT_EQ(font_.getEpdFont(0)->data->intervals[0].last, static_cast<uint32_t>('B'));
}
TEST_F(SdCardFontReleaseTest, ArenaBacksOffAgainAfterEstimateFails) {
  HalStorage::registerTestFile(TEST_PATH, buildMinimalTwoGlyphCpfont(300));
  ASSERT_TRUE(font_.load(TEST_PATH));
  rejectBitmapAtLeast = 600;
  EXPECT_EQ(font_.prewarm("AB", 1, false), 2);
  rejectBitmapAtLeast = 0;
  ASSERT_TRUE(miniDataResident(font_, 0));
  EXPECT_EQ(font_.getEpdFont(0)->data->intervals[0].last, static_cast<uint32_t>('A'));
  // A glyph outside the reduced arena still renders through the existing SD overflow ring.
  const auto* glyph = font_.getEpdFont(0)->getGlyph('B');
  ASSERT_NE(glyph, nullptr);
  EXPECT_TRUE(font_.isOverflowGlyph(glyph));
  ASSERT_NE(font_.getOverflowBitmap(glyph), nullptr);
  EXPECT_EQ(font_.getOverflowBitmap(glyph)[0], 0xAA);
}
TEST_F(SdCardFontReleaseTest, ArenaCleanFailureKeepsCoverageAndCanRecover) {
  HalStorage::registerTestFile(TEST_PATH, buildMinimalTwoGlyphCpfont(300));
  ASSERT_TRUE(font_.load(TEST_PATH));
  rejectBitmapAtLeast = 300;
  EXPECT_EQ(font_.prewarm("AB", 1, false), 3);
  rejectBitmapAtLeast = 0;
  EXPECT_FALSE(miniDataResident(font_, 0));
  EXPECT_TRUE(font_.hasStyle(0));
  EXPECT_EQ(font_.prewarm("AB", 1, false), 0);
}
TEST_F(SdCardFontReleaseTest, ArenaDoesNotRetryBelowHeadroom) {
  HalStorage::registerTestFile(TEST_PATH, buildMinimalTwoGlyphCpfont(300));
  ASSERT_TRUE(font_.load(TEST_PATH));
  rejectBitmapAtLeast = 900;
  ESP.maxAllocHeap = glyphArena::RESERVE;
  EXPECT_EQ(font_.prewarm("AB", 1, false), 3);
  rejectBitmapAtLeast = 0;
  EXPECT_FALSE(miniDataResident(font_, 0));
}

TEST_F(FontCacheManagerReleaseRoutingTest, SleepOverlayReleaseDropsAdvancesAndKeepsFontsUsable) {
  FontCacheManager fcm(fontMap_, sdCardFonts_);
  const auto hash = fontA_.contentHash();
  auto* epd = fontA_.getEpdFont(0);
  for (auto* font : {&fontA_, &fontB_}) {
    ASSERT_EQ(font->prewarm("AB", 1, false), 0);
    ASSERT_EQ(font->buildAdvanceTable("AB", 1), 0);
  }
  fcm.forceReleaseTransientCaches();
  EXPECT_TRUE(fontA_.hasAdvanceTable());
  EXPECT_TRUE(fontB_.hasAdvanceTable());
  fcm.forceReleaseSleepOverlayCaches();
  fcm.forceReleaseSleepOverlayCaches();  // Safe on repeated candidates / empty caches.
  for (auto* font : {&fontA_, &fontB_}) {
    EXPECT_FALSE(font->hasAdvanceTable());
    EXPECT_EQ(font->getAdvance('A', 0), 0);
    EXPECT_FALSE(miniDataResident(*font, 0));
    // A retained EpdFont is safe immediately, including SD overflow glyph reads.
    ASSERT_NE(font->getEpdFont(0)->getGlyph('B'), nullptr);
    EXPECT_EQ(font->prewarm("AB", 1, false), 0);
    EXPECT_EQ(font->buildAdvanceTable("AB", 1), 0);
    EXPECT_EQ(font->getAdvance('A', 0), 16);
  }
  EXPECT_EQ(fontA_.getEpdFont(0), epd);
  EXPECT_EQ(fontA_.contentHash(), hash);
}

// --- Scan-mode batching: recordText() must batch by RESOLVED font id, so
// body text and status-bar text landing on different fonts within the same
// PrewarmScope both get prewarmed (the original bug stored only the first
// scanFontId_ seen, silently dropping every other font's scanned text). ---

TEST_F(FontCacheManagerReleaseRoutingTest, ScanBatchesMultipleFontIdsInOneScope) {
  FontCacheManager fcm(fontMap_, sdCardFonts_);
  {
    auto scope = fcm.createPrewarmScope();
    EXPECT_TRUE(fcm.isScanning());
    fcm.recordText("AB", /*fontId=*/1, EpdFontFamily::REGULAR);
    fcm.recordText("AB", /*fontId=*/2, EpdFontFamily::REGULAR);
    ASSERT_TRUE(scope.endScanAndPrewarm());
  }
  EXPECT_FALSE(fcm.isScanning());
  EXPECT_TRUE(miniDataResident(fontA_, 0)) << "font id 1's scanned text must be prewarmed";
  EXPECT_TRUE(miniDataResident(fontB_, 0)) << "font id 2's scanned text must be prewarmed too, not dropped";
}

// --- Retained scan-buffer capacity: resetScanSlots() must not let a slot's
// std::string capacity grow unbounded across page turns, and
// forceReleaseTransientCaches()/forceReleaseSleepOverlayCaches() must be able
// to reclaim it on demand for TLS/sleep-overlay heap gates. These assert
// actual retained capacity via FontCacheManagerTestAccess (a test-only friend
// on FontCacheManager) rather than only checking font usability afterward --
// a still-usable font can't distinguish "capacity was capped/released" from
// "capacity was never touched and simply happens not to matter yet."

TEST_F(FontCacheManagerReleaseRoutingTest, ResetScanSlotsCapsCapacityAfterOversizedScan) {
  FontCacheManager fcm(fontMap_, sdCardFonts_);
  const size_t cap = FontCacheManagerTestAccess::scanSlotCapacityCap();
  const std::string oversized(cap * 4, 'A');  // far larger than the cap
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText(oversized.c_str(), /*fontId=*/1, EpdFontFamily::REGULAR);
    ASSERT_GT(FontCacheManagerTestAccess::scanSlotCapacity(fcm, 0), cap)
        << "sanity check: recording an oversized run must actually grow capacity past the cap "
           "before the reset -- otherwise this test can't tell capping from a no-op";
    ASSERT_TRUE(scope.endScanAndPrewarm());  // endScanAndPrewarm() calls resetScanSlots()
  }

  EXPECT_LE(FontCacheManagerTestAccess::scanSlotCapacity(fcm, 0), cap)
      << "resetScanSlots() must shrink a slot's capacity back down once it exceeds "
         "kScanSlotCapacityCap, not retain an oversized page's buffer indefinitely";

  // Scan slots must remain fully usable after being capped.
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText("A", /*fontId=*/1, EpdFontFamily::REGULAR);
    ASSERT_TRUE(scope.endScanAndPrewarm());
  }
  EXPECT_TRUE(miniDataResident(fontA_, 0));
}

TEST_F(FontCacheManagerReleaseRoutingTest, ForceReleaseTransientCachesReleasesRetainedCapacityBelowCap) {
  FontCacheManager fcm(fontMap_, sdCardFonts_);
  const size_t cap = FontCacheManagerTestAccess::scanSlotCapacityCap();
  // Half the cap: small enough that resetScanSlots()'s own cap-enforcement
  // branch is never taken (capacity <= cap throughout), so any capacity drop
  // observed after forceReleaseTransientCaches() must come from
  // releaseScanSlotCapacity() itself, not from the ordinary end-of-scan reset.
  const std::string withinCap(cap / 2, 'A');
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText(withinCap.c_str(), /*fontId=*/1, EpdFontFamily::REGULAR);
    ASSERT_TRUE(scope.endScanAndPrewarm());
  }

  const size_t retained = FontCacheManagerTestAccess::scanSlotCapacity(fcm, 0);
  ASSERT_GE(retained, withinCap.size())
      << "sanity check: an ordinary scan below the cap must retain its capacity across the "
         "reset (this is the existing, intentional baseline behavior) -- otherwise this test "
         "can't tell a real release apart from resetScanSlots() having already cleared it";
  ASSERT_LE(retained, cap);

  fcm.forceReleaseTransientCaches();

  EXPECT_LT(FontCacheManagerTestAccess::scanSlotCapacity(fcm, 0), withinCap.size())
      << "forceReleaseTransientCaches() must actually drop retained scan-slot capacity "
         "(via releaseScanSlotCapacity()), not merely leave the pre-existing cap in place -- "
         "otherwise a TLS-handshake heap gate relying on this call gets no benefit from it";

  // Must remain fully usable afterward.
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText("B", /*fontId=*/2, EpdFontFamily::REGULAR);
    ASSERT_TRUE(scope.endScanAndPrewarm());
  }
  EXPECT_TRUE(miniDataResident(fontB_, 0));
}

TEST_F(FontCacheManagerReleaseRoutingTest, ForceReleaseSleepOverlayCachesReleasesRetainedCapacityBelowCap) {
  FontCacheManager fcm(fontMap_, sdCardFonts_);
  const size_t cap = FontCacheManagerTestAccess::scanSlotCapacityCap();
  const std::string withinCap(cap / 2, 'A');
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText(withinCap.c_str(), /*fontId=*/1, EpdFontFamily::REGULAR);
    ASSERT_TRUE(scope.endScanAndPrewarm());
  }

  const size_t retained = FontCacheManagerTestAccess::scanSlotCapacity(fcm, 0);
  ASSERT_GE(retained, withinCap.size());

  fcm.forceReleaseSleepOverlayCaches();

  EXPECT_LT(FontCacheManagerTestAccess::scanSlotCapacity(fcm, 0), withinCap.size())
      << "forceReleaseSleepOverlayCaches() must also route through releaseScanSlotCapacity()";

  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText("A", /*fontId=*/1, EpdFontFamily::REGULAR);
    ASSERT_TRUE(scope.endScanAndPrewarm());
  }
  EXPECT_TRUE(miniDataResident(fontA_, 0));
}

TEST(SleepOverlayPngMemory, ReleaseDecisionChecksTotalAndContiguousHeap) {
  constexpr size_t decoderBytes = 58000;
  EXPECT_FALSE(pngMemory::hasDecoderHeadroom(61439, 61439, decoderBytes));
  EXPECT_FALSE(pngMemory::hasDecoderHeadroom(80000, decoderBytes - 1, decoderBytes));
  EXPECT_TRUE(pngMemory::hasDecoderHeadroom(61440, decoderBytes, decoderBytes));
  EXPECT_TRUE(pngMemory::hasDecoderHeadroom(80000, 70000, decoderBytes));
}

TEST(SdCardFontMeasurement, SaturationStillCachesLaterCjkParagraphs) {
  HalStorage::resetTestFiles();
  ESP.freeHeap = ESP.maxAllocHeap = 0xFFFFFFFFu;
  std::vector<uint32_t> cps;
  std::string first;
  std::string later;
  for (uint32_t cp = 0x4E00; cp < 0x4E00 + 1200; ++cp) {
    cps.push_back(cp);
    utf8AppendCodepoint(cp, cp < 0x4E00 + 800 ? first : later);
  }
  HalStorage::registerTestFile(TEST_PATH, buildCpfont(cps));
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.buildAdvanceTable(first.c_str(), 1), 0);
  ASSERT_EQ(font.buildAdvanceTable(later.c_str(), 1), 0);
  HalStorage::resetReadCount();
  for (uint32_t cp = 0x4E00 + 800; cp < 0x4E00 + 1200; ++cp) EXPECT_EQ(font.measureAdvance(cp, 0), 16);
  EXPECT_EQ(HalStorage::readCount(), 0u);
  EXPECT_EQ(font.getStats().overflowLoads, 0u);
  // An evicted early character needs one metadata record, never a bitmap/overflow arena.
  EXPECT_EQ(font.measureAdvance(0x4E00 + 700, 0), 16);
  EXPECT_LE(HalStorage::readCount(), 1u);
  EXPECT_EQ(font.getStats().overflowLoads, 0u);
}

TEST(SdCardFontMeasurement, SaturatedCacheKeepsCurrentHitsAlongsideNewGlyphs) {
  for (const uint32_t newCount : {1u, 384u}) {
    SCOPED_TRACE(newCount);
    HalStorage::resetTestFiles();
    ESP.freeHeap = ESP.maxAllocHeap = 0xFFFFFFFFu;
    std::vector<uint32_t> cps;
    std::string first;
    std::string mixed;
    for (uint32_t i = 0; i < 768 + newCount; ++i) {
      const uint32_t cp = 0x4E00 + i;
      cps.push_back(cp);
      if (i < 768) utf8AppendCodepoint(cp, first);
      if (i >= (newCount == 1 ? 767u : 384u)) utf8AppendCodepoint(cp, mixed);
    }
    HalStorage::registerTestFile(TEST_PATH, buildCpfont(cps));
    SdCardFont font;
    ASSERT_TRUE(font.load(TEST_PATH));
    ASSERT_EQ(font.buildAdvanceTable(first.c_str(), 1), 0);
    ASSERT_EQ(font.buildAdvanceTable(mixed.c_str(), 1), 0);
    HalStorage::resetReadCount();
    for (int repeat = 0; repeat < 3; ++repeat) {
      ASSERT_EQ(font.buildAdvanceTable(mixed.c_str(), 1), 0);
      for (uint32_t i = newCount == 1 ? 767u : 384u; i < cps.size(); ++i) {
        EXPECT_EQ(font.measureAdvance(cps[i], 0), 16);
      }
    }
    EXPECT_EQ(HalStorage::readCount(), 0u);
    EXPECT_EQ(font.getStats().overflowLoads, 0u);
  }
}

TEST(SdCardFontMeasurement, ColdMetricFallbackReadsNoBitmapAndRetainsNoMiniArena) {
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, buildMinimalTwoGlyphCpfont());
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  HalStorage::resetReadCount();
  EXPECT_EQ(font.measureAdvance('A', 0), 16);
  EXPECT_EQ(HalStorage::readCount(), 1u);
  EXPECT_FALSE(miniDataResident(font, 0));
  EXPECT_EQ(font.getStats().overflowLoads, 0u);
}

TEST_F(SdCardFontReleaseTest, ExtendingSmallResidentPageReadsOnlyNewGlyphs) {
  HalStorage::registerTestFile(TEST_PATH, buildCpfont({'A', 'B', 'C'}));
  ASSERT_TRUE(font_.load(TEST_PATH));
  ASSERT_EQ(font_.prewarm("AB", 1, false), 0);
  HalStorage::resetReadCount();
  ASSERT_EQ(font_.prewarm("ABC", 1, false), 0);
  EXPECT_EQ(HalStorage::readCount(), 2u);  // C's metadata and bitmap only
  EXPECT_TRUE(miniDataResident(font_, 0));
  EXPECT_EQ(font_.getEpdFont(0)->getGlyph('A')->advanceX, 16);
  font_.releaseTransientRenderCache();
  EXPECT_FALSE(miniDataResident(font_, 0));
}

// --- Corrupt .cpfont glyph entries (adapted from CrossPoint c1d99e5, #4091) ---
// Every SD glyph-record consumer must treat an entry the file cannot back as an empty glyph:
// no bitmap allocation sized from it, no read of its bytes as pixels, zero advance.

namespace {
const EpdGlyph* miniGlyph(SdCardFont& font, uint32_t cp) {
  const EpdFontData* data = font.getEpdFont(0)->data;
  for (uint32_t i = 0; i < data->intervalCount; ++i) {
    const auto& iv = data->intervals[i];
    if (cp >= iv.first && cp <= iv.last) return data->glyph + iv.offset + cp - iv.first;
  }
  return nullptr;
}

// 'A'..'D' are glyph indices 0..3; index 2 ('C') is corrupted by `corrupt`.
template <typename Corrupt>
std::vector<uint8_t> fontWithCorruptC(Corrupt corrupt) {
  auto file = buildCpfont({'A', 'B', 'C', 'D'}, 300);
  EpdGlyph glyph = readGlyphRecord(file, 2);
  corrupt(glyph, file);
  writeGlyphRecord(file, 2, glyph);
  return file;
}

std::vector<std::vector<uint8_t>> corruptFonts() {
  return {
      fontWithCorruptC([](EpdGlyph& g, auto&) { g.dataLength = 49335; }),      // upstream case: oversized
      fontWithCorruptC([](EpdGlyph& g, auto&) { g.dataLength = 299; }),        // short: renderer over-read
      fontWithCorruptC([](EpdGlyph& g, auto&) { g.width = 255; g.height = 255; }),  // dims disagree
      fontWithCorruptC([](EpdGlyph& g, auto&) { g.dataOffset = 0xFFFFFF00u; }),     // offset overflow
      fontWithCorruptC([](EpdGlyph& g, auto& file) { g.dataOffset = static_cast<uint32_t>(file.size()); }),
  };
}
}  // namespace

TEST(SdCardFontCorruptGlyph, PrewarmDrawsCorruptEntryAsMissingWithoutSizingTheArena) {
  for (const auto& bytes : corruptFonts()) {
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, bytes);
    SdCardFont font;
    ASSERT_TRUE(font.load(TEST_PATH));
    largestNothrowArray = 0;
    ASSERT_EQ(font.prewarm("ABCD", 1, false), 0);
    EXPECT_LT(largestNothrowArray, 4096u);  // never a 49335-byte (or wrapped) bitmap arena
    const EpdGlyph* c = miniGlyph(font, 'C');
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(c->dataLength, 0);
    EXPECT_EQ(c->width, 0);
    EXPECT_EQ(c->advanceX, 0);
    for (const uint32_t cp : {'A', 'B', 'D'}) {
      const EpdGlyph* ok = miniGlyph(font, cp);
      ASSERT_NE(ok, nullptr);
      EXPECT_EQ(ok->dataLength, 300);
      EXPECT_EQ(ok->advanceX, 16);
    }
  }
}

TEST(SdCardFontCorruptGlyph, AdvanceMeasurementAndBatchTableReportZeroForCorruptEntry) {
  for (const auto& bytes : corruptFonts()) {
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, bytes);
    SdCardFont cold;
    ASSERT_TRUE(cold.load(TEST_PATH));
    EXPECT_EQ(cold.measureAdvance('C', 0), 0);
    EXPECT_EQ(cold.measureAdvance('D', 0), 16);
    SdCardFont batch;
    ASSERT_TRUE(batch.load(TEST_PATH));
    ASSERT_EQ(batch.buildAdvanceTable("ABCD", 1), 0);
    EXPECT_EQ(batch.getAdvance('C', 0), 0);
    EXPECT_EQ(batch.getAdvance('B', 0), 16);
  }
}

TEST(SdCardFontCorruptGlyph, OverflowMissCachesAnEmptyGlyphWithoutAllocatingOrRereading) {
  for (const auto& bytes : corruptFonts()) {
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, bytes);
    SdCardFont font;
    ASSERT_TRUE(font.load(TEST_PATH));
    ASSERT_EQ(font.prewarm("A", 1, false), 0);
    largestNothrowArray = 0;
    HalStorage::resetReadCount();
    const EpdGlyph* c = font.getEpdFont(0)->getGlyph('C');
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(c->dataLength, 0);
    EXPECT_EQ(c->advanceX, 0);
    EXPECT_EQ(font.getOverflowBitmap(c), nullptr);
    EXPECT_EQ(largestNothrowArray, 0u);
    EXPECT_EQ(HalStorage::readCount(), 1u);  // metadata only; no bitmap read
    HalStorage::resetReadCount();
    EXPECT_EQ(font.getEpdFont(0)->getGlyph('C'), c);  // cached, not re-read
    EXPECT_EQ(HalStorage::readCount(), 0u);
    const EpdGlyph* d = font.getEpdFont(0)->getGlyph('D');
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(d->dataLength, 300);
    ASSERT_NE(font.getOverflowBitmap(d), nullptr);
  }
}

TEST(SdCardFontCorruptGlyph, TruncatedBitmapSectionLosesOnlyGlyphsPastTheEnd) {
  auto bytes = buildCpfont({'A', 'B', 'C', 'D'}, 300);
  bytes.resize(bytes.size() - 300 - 1);  // REPLACEMENT_GLYPH (last) is gone and D loses its final byte
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, bytes);
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm("ABCD", 1, false), 0);
  EXPECT_EQ(miniGlyph(font, 'C')->dataLength, 300);
  EXPECT_EQ(miniGlyph(font, 'D')->dataLength, 0);
  EXPECT_EQ(miniGlyph(font, REPLACEMENT_GLYPH)->dataLength, 0);
}

TEST(SdCardFontCorruptGlyph, ValidFontKeepsItsReadCountsAndBitmaps) {
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, buildCpfont({'A', 'B', 'C', 'D'}, 300));
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm("ABCD", 1, false), 0);
  // One contiguous metadata run + one contiguous bitmap run for the five sorted glyphs.
  EXPECT_EQ(HalStorage::readCount(), 10u);
  for (const uint32_t cp : {'A', 'B', 'C', 'D'}) EXPECT_EQ(miniGlyph(font, cp)->dataLength, 300);
}

// load() reads the interval table in bounded chunks. These fonts are sparse (every other
// codepoint), so each glyph is its own interval: 300 takes the compact BMP table, 1500 the packed
// BMP coverage index, and supplementary-plane codepoints the full 12-byte table. Each glyph carries
// a distinct advance so a lookup that lands on the wrong global glyph index is caught.
namespace {
std::vector<uint8_t> buildSparseCpfont(const uint32_t base, const uint32_t count, std::vector<uint32_t>& cps) {
  cps.clear();
  for (uint32_t i = 0; i < count; ++i) cps.push_back(base + 2 * i);
  auto bytes = buildCpfont(cps);
  std::vector<uint32_t> all = cps;
  all.push_back(REPLACEMENT_GLYPH);
  std::sort(all.begin(), all.end());
  for (uint32_t i = 0; i < all.size(); ++i) {
    EpdGlyph g = readGlyphRecord(bytes, i);
    g.advanceX = static_cast<uint16_t>(16 * (1 + i % 13));
    writeGlyphRecord(bytes, i, g);
  }
  return bytes;
}

uint16_t expectedSparseAdvance(const std::vector<uint32_t>& cps, const uint32_t cp) {
  std::vector<uint32_t> all = cps;
  all.push_back(REPLACEMENT_GLYPH);
  std::sort(all.begin(), all.end());
  const auto index = static_cast<uint32_t>(std::lower_bound(all.begin(), all.end(), cp) - all.begin());
  return static_cast<uint16_t>(16 * (1 + index % 13));
}
}  // namespace

TEST(SdCardFontLoad, IntervalTablesLoadInChunksWithIdenticalLookups) {
  struct Case {
    uint32_t base;
    uint32_t count;
  };
  for (const Case c : {Case{0x4E00, 300}, Case{0x4E00, 1500}, Case{0x20000, 300}}) {
    SCOPED_TRACE(testing::Message() << "base=0x" << std::hex << c.base << std::dec << " count=" << c.count);
    std::vector<uint32_t> cps;
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, buildSparseCpfont(c.base, c.count, cps));
    ESP.freeHeap = ESP.maxAllocHeap = 0xFFFFFFFFu;
    SdCardFont font;
    HalStorage::resetReadCount();
    ASSERT_TRUE(font.load(TEST_PATH));
    // Header + TOC, then two passes over count+1 intervals (the replacement glyph adds one).
    const size_t intervals = c.count + 1;
    const size_t chunkedPass = (intervals + 63) / 64;
    EXPECT_LE(HalStorage::readCount(), 2 + 2 * chunkedPass) << "one read per interval record is back";
    for (const uint32_t cp : cps) {
      ASSERT_EQ(font.measureAdvance(cp, 0), expectedSparseAdvance(cps, cp)) << "cp=0x" << std::hex << cp;
    }
    // Gaps between the sparse codepoints stay uncovered: measured as the replacement glyph.
    EXPECT_EQ(font.measureAdvance(cps.front() + 1, 0), expectedSparseAdvance(cps, REPLACEMENT_GLYPH));
    EXPECT_EQ(font.prewarm("\xEF\xBF\xBD", 1, false), 0);
  }
}

TEST(SdCardFontLoad, TruncatedIntervalTableStillFailsToLoad) {
  std::vector<uint32_t> cps;
  const auto bytes = buildSparseCpfont(0x4E00, 300, cps);
  // Cut inside interval record 130 (third chunk), inside the very first record, and exactly at the
  // first and second 64-record chunk boundaries (the next chunk read returns no bytes at all).
  for (const size_t keep : {size_t{64 + 12 * 130 + 5}, size_t{64 + 7}, size_t{64 + 12 * 64}, size_t{64 + 12 * 128}}) {
    SCOPED_TRACE(keep);
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, std::vector<uint8_t>(bytes.begin(), bytes.begin() + keep));
    SdCardFont font;
    EXPECT_FALSE(font.load(TEST_PATH));
    EXPECT_FALSE(font.hasStyle(0));
  }
}

// Page-to-page glyph reuse at reading-time heap (device-like: the union and resident paths are
// off). Every glyph gets distinct bitmap bytes so a glyph served from the wrong arena slot fails.
namespace {
constexpr uint16_t REUSE_GLYPH_BYTES = 300;  // 28pt-class CJK glyph size; 40 glyphs > 8 KiB resident cap

std::vector<uint8_t> buildDistinctBitmapCpfont(const std::vector<uint32_t>& cps, std::vector<uint32_t>& sortedAll) {
  auto bytes = buildCpfont(cps, REUSE_GLYPH_BYTES);
  sortedAll = cps;
  sortedAll.push_back(REPLACEMENT_GLYPH);
  std::sort(sortedAll.begin(), sortedAll.end());
  const size_t bitmapStart = bytes.size() - sortedAll.size() * REUSE_GLYPH_BYTES;
  for (size_t i = 0; i < sortedAll.size(); ++i) {
    for (size_t b = 0; b < REUSE_GLYPH_BYTES; ++b) {
      bytes[bitmapStart + i * REUSE_GLYPH_BYTES + b] = static_cast<uint8_t>(i * 31 + b * 7 + 1);
    }
  }
  return bytes;
}

std::string utf8Of(const std::vector<uint32_t>& cps) {
  std::string out;
  for (const uint32_t cp : cps) utf8AppendCodepoint(cp, out);
  return out;
}

// Every page glyph is served with its own record fields and exactly its own bitmap bytes.
void expectBitmapsMatchFile(SdCardFont& font, const std::vector<uint8_t>& file, const std::vector<uint32_t>& sortedAll,
                            const std::vector<uint32_t>& page) {
  size_t bitmapBytes = 0;
  for (uint32_t i = 0; i < sortedAll.size(); ++i) bitmapBytes += readGlyphRecord(file, i).dataLength;
  const size_t bitmapStart = file.size() - bitmapBytes;
  const EpdFontData* data = font.getEpdFont(0)->data;
  for (const uint32_t cp : page) {
    const EpdGlyph* glyph = miniGlyph(font, cp);
    ASSERT_NE(glyph, nullptr) << std::hex << cp;
    const auto index = static_cast<uint32_t>(std::lower_bound(sortedAll.begin(), sortedAll.end(), cp) - sortedAll.begin());
    const EpdGlyph want = readGlyphRecord(file, index);
    ASSERT_EQ(glyph->dataLength, want.dataLength) << std::hex << cp;
    ASSERT_EQ(glyph->width, want.width) << std::hex << cp;
    ASSERT_EQ(glyph->height, want.height) << std::hex << cp;
    ASSERT_EQ(glyph->advanceX, want.advanceX) << std::hex << cp;
    if (want.dataLength == 0) continue;
    ASSERT_EQ(0, std::memcmp(data->bitmap + glyph->dataOffset, file.data() + bitmapStart + want.dataOffset,
                             want.dataLength))
        << "bitmap mismatch for cp 0x" << std::hex << cp;
  }
}

std::vector<uint32_t> cjkRange(const uint32_t first, const uint32_t count) {
  std::vector<uint32_t> out;
  for (uint32_t i = 0; i < count; ++i) out.push_back(0x4E00 + first + i);
  return out;
}
}  // namespace

TEST(SdCardFontPageReuse, NextPageReadsOnlyNewGlyphsAndServesExactBitmaps) {
  std::vector<uint32_t> sortedAll;
  const auto file = buildDistinctBitmapCpfont(cjkRange(0, 120), sortedAll);
  // Page A: glyphs 0..59; page B: 30..89; then back to A. The shared glyphs are one contiguous run
  // at the end of A's arena, so the pack moves a single run down (mixed layouts are tested below).
  const auto pageA = cjkRange(0, 60), pageB = cjkRange(30, 60);
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, file);
  ESP.freeHeap = 47000;  // retained between pages (>= 40 KiB floor), too small for the union arena
  ESP.maxAllocHeap = 27600;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(pageA).c_str(), 1, false), 0);
  expectBitmapsMatchFile(font, file, sortedAll, pageA);

  font.clearCache();  // what every page's PrewarmScope does first
  font.resetStats();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(pageB).c_str(), 1, false), 0);
  const size_t reuseReads = HalStorage::readCount();
  expectBitmapsMatchFile(font, file, sortedAll, pageB);
  // 30 shared glyphs plus the replacement glyph come from the arena.
  EXPECT_EQ(font.getStats().reusedGlyphs, 31u);
  EXPECT_EQ(font.getStats().reusedBitmapBytes, 31u * REUSE_GLYPH_BYTES);

  // Same page B on a cold font: what every page turn paid before.
  SdCardFont cold;
  ASSERT_TRUE(cold.load(TEST_PATH));
  HalStorage::resetReadCount();
  ASSERT_EQ(cold.prewarm(utf8Of(pageB).c_str(), 1, false), 0);
  const size_t coldReads = HalStorage::readCount();
  EXPECT_EQ(cold.getStats().reusedGlyphs, 0u);
  // One record read and one bitmap read saved per reused glyph.
  EXPECT_EQ(coldReads - reuseReads, 2u * 31u);

  // Going back reuses the other half and still serves A's exact bytes.
  font.clearCache();
  font.resetStats();
  ASSERT_EQ(font.prewarm(utf8Of(pageA).c_str(), 1, false), 0);
  expectBitmapsMatchFile(font, file, sortedAll, pageA);
  EXPECT_EQ(font.getStats().reusedGlyphs, 31u);

}

TEST(SdCardFontPageReuse, LargerNextPageFallsBackToFullLoadWithExactBitmaps) {
  std::vector<uint32_t> sortedAll;
  const auto file = buildDistinctBitmapCpfont(cjkRange(0, 160), sortedAll);
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, file);
  ESP.freeHeap = 47000;
  ESP.maxAllocHeap = 27600;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  const auto small = cjkRange(0, 30), large = cjkRange(10, 80);  // large outgrows small's arena
  ASSERT_EQ(font.prewarm(utf8Of(small).c_str(), 1, false), 0);
  font.clearCache();
  font.resetStats();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(large).c_str(), 1, false), 0);
  const size_t reads = HalStorage::readCount(), seeks = HalStorage::seekCount();
  expectBitmapsMatchFile(font, file, sortedAll, large);
  EXPECT_EQ(font.getStats().reusedGlyphs, 0u);
  EXPECT_EQ(font.getStats().seekCount, seeks);
  // Exactly the cold-load read count: one record and one bitmap read per glyph (+ replacement).
  EXPECT_EQ(reads, 2u * 81u);

  SdCardFont cold;
  ASSERT_TRUE(cold.load(TEST_PATH));
  HalStorage::resetReadCount();
  ASSERT_EQ(cold.prewarm(utf8Of(large).c_str(), 1, false), 0);
  // The re-read of the 21 reused records (10..29 and the replacement glyph) coalesces like the
  // metadata loop: it splits the cold load's single 10..89 record run in two, one extra seek
  // instead of one per reused record.
  EXPECT_EQ(seeks, HalStorage::seekCount() + 1);
}

TEST(SdCardFontPageReuse, TightHeapReleasesArenaAndReadsEverything) {
  std::vector<uint32_t> sortedAll;
  const auto file = buildDistinctBitmapCpfont(cjkRange(0, 120), sortedAll);
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, file);
  ESP.freeHeap = 30000;  // below the 40 KiB retention floor: clearCache() frees the arena
  ESP.maxAllocHeap = 27600;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(cjkRange(0, 60)).c_str(), 1, false), 0);
  font.clearCache();
  font.resetStats();
  ASSERT_EQ(font.prewarm(utf8Of(cjkRange(30, 60)).c_str(), 1, false), 0);
  EXPECT_EQ(font.getStats().reusedGlyphs, 0u);
  expectBitmapsMatchFile(font, file, sortedAll, cjkRange(30, 60));
}

namespace {
// Records the live nothrow array bytes at the first request of `size` during its lifetime.
struct NothrowWatch {
  explicit NothrowWatch(const size_t size) {
    for (auto& block : trackedBlocks) block = {nullptr, 0};
    trackedLiveBytes = 0;
    watchNothrowSize = size;
    liveBytesAtWatch = SIZE_MAX;
    trackNothrow = true;
  }
  ~NothrowWatch() {
    trackNothrow = false;
    watchNothrowSize = 0;
  }
  NothrowWatch(const NothrowWatch&) = delete;
  NothrowWatch& operator=(const NothrowWatch&) = delete;
};

bool cancelOnceReadsExceed(const void* context) {
  return HalStorage::readCount() > *static_cast<const size_t*>(context);
}

// 120 CJK glyphs plus the replacement glyph, sized by index from a cycle that includes zero-length
// glyphs and lengths both shorter and longer than their neighbours, each with distinct bytes.
constexpr uint16_t MIXED_SIZES[9] = {0, 1, 7, 300, 0, 0, 255, 2, 129};

std::vector<uint8_t> buildMixedSizeCpfont(std::vector<uint32_t>& sortedAll) {
  sortedAll = cjkRange(0, 120);
  sortedAll.push_back(REPLACEMENT_GLYPH);
  std::vector<uint16_t> sizes;
  for (uint32_t i = 0; i < sortedAll.size(); ++i) sizes.push_back(MIXED_SIZES[i % 9]);
  auto bytes = buildCpfont(cjkRange(0, 120), 2, &sizes);
  size_t total = 0;
  for (const uint16_t size : sizes) total += size;
  const size_t bitmapStart = bytes.size() - total;
  for (uint32_t i = 0; i < sortedAll.size(); ++i) {
    const EpdGlyph g = readGlyphRecord(bytes, i);
    for (uint32_t b = 0; b < g.dataLength; ++b) {
      bytes[bitmapStart + g.dataOffset + b] = static_cast<uint8_t>(i * 31 + b * 7 + 1);
    }
  }
  return bytes;
}

// Page A keeps glyph indices i%3 != 1 and page B keeps i%3 != 2 (i < 90), so in file order shared
// glyphs (i%3 == 0) alternate with unshared ones on both pages. In A's arena every shared glyph
// sits behind an unshared one, so packing moves each across a gap, mostly by less than its own
// length (overlapping memmove), and zero-length glyphs are shared and unshared on both pages.
std::vector<uint32_t> mixedPage(const uint32_t skipResidue) {
  std::vector<uint32_t> page;
  for (uint32_t i = 0; i < 90; ++i) {
    if (i % 3 != skipResidue) page.push_back(0x4E00 + i);
  }
  return page;
}

struct MixedPageFixture {
  std::vector<uint32_t> sortedAll;
  std::vector<uint8_t> file = buildMixedSizeCpfont(sortedAll);
  std::vector<uint32_t> pageA = mixedPage(1), pageB = mixedPage(2);
  // Page B's glyphs that page A's arena already holds: i%3 == 0, plus the replacement glyph.
  uint32_t sharedGlyphs = 0, sharedBytes = 0;
  // Reads B needs with reuse: one record per new glyph, one bitmap read per non-empty new glyph.
  size_t reuseReads = 0;

  MixedPageFixture() {
    for (uint32_t i = 0; i < 90; ++i) {
      const uint16_t size = MIXED_SIZES[i % 9];
      if (i % 3 == 0) {
        ++sharedGlyphs;
        sharedBytes += size;
      } else if (i % 3 == 1) {
        reuseReads += size > 0 ? 2 : 1;
      }
    }
    ++sharedGlyphs;
    sharedBytes += MIXED_SIZES[120 % 9];
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, file);
    // Reading-time heap: retained, no resident copy. These glyphs are smaller than real 28pt CJK
    // ones, so maxAlloc sits below the union's estimate (~27.5 KB here) but above reuse's 13.3 KB.
    ESP.freeHeap = 47000;
    ESP.maxAllocHeap = 20000;
  }

  size_t bitmapBytesOf(const std::vector<uint32_t>& page) const {
    size_t total = MIXED_SIZES[120 % 9];
    for (const uint32_t cp : page) total += MIXED_SIZES[(cp - 0x4E00) % 9];
    return total;
  }
};
}  // namespace

TEST(SdCardFontPageReuse, AlternatingMixedSizeGlyphsPackInPlaceWithExactBitmaps) {
  MixedPageFixture fx;
  ASSERT_LE(fx.bitmapBytesOf(fx.pageB), fx.bitmapBytesOf(fx.pageA)) << "B must fit A's arena to exercise the pack";
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageA);

  font.clearCache();
  font.resetStats();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false), 0);
  EXPECT_EQ(HalStorage::readCount(), fx.reuseReads);
  EXPECT_EQ(font.getStats().reusedGlyphs, fx.sharedGlyphs);
  EXPECT_EQ(font.getStats().reusedBitmapBytes, fx.sharedBytes);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageB);

  // Back to A (larger than B, but within the arena A allocated): packs again, still exact.
  font.clearCache();
  font.resetStats();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  EXPECT_EQ(font.getStats().reusedGlyphs, fx.sharedGlyphs);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageA);
}

TEST(SdCardFontPageReuse, CancellationAfterThePackLeavesNextPrewarmsExact) {
  MixedPageFixture fx;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  font.clearCache();
  HalStorage::resetReadCount();
  // B's metadata pass reads its 30 new records; cancel once a bitmap has been read, which is after
  // the in-place pack has rewritten the arena.
  const size_t metadataReads = 30;
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false, &cancelOnceReadsExceed, &metadataReads),
            SdCardFont::PREWARM_CANCELLED);
  EXPECT_GT(HalStorage::readCount(), metadataReads);
  EXPECT_LT(HalStorage::readCount(), fx.reuseReads) << "cancelled inside the bitmap loop";

  font.clearCache();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false), 0);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageB);
  font.clearCache();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageA);
}

TEST(SdCardFontPageReuse, SdReadErrorAfterThePackLeavesNextPrewarmsExact) {
  MixedPageFixture fx;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  font.clearCache();
  HalStorage::resetReadCount();
  HalStorage::failRead(32);  // 30 metadata reads, then the second bitmap read fails
  EXPECT_GT(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false), 0) << "the failed page reports its glyphs missing";
  EXPECT_EQ(HalStorage::readCount(), 32u);

  // The failure dropped the partly rebuilt arena: A reloads cold and exact, then B reuses from it.
  font.clearCache();
  font.resetStats();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  EXPECT_EQ(font.getStats().reusedGlyphs, 0u);
  EXPECT_GT(HalStorage::readCount(), fx.pageA.size()) << "cold load: every record and bitmap";
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageA);
  font.clearCache();
  font.resetStats();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false), 0);
  EXPECT_EQ(font.getStats().reusedGlyphs, fx.sharedGlyphs);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageB);
}

TEST(SdCardFontPageReuse, OutgrowingPageFreesReuseScratchBeforeTheLargerArena) {
  std::vector<uint32_t> sortedAll;
  const auto file = buildDistinctBitmapCpfont(cjkRange(0, 160), sortedAll);
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, file);
  ESP.freeHeap = 47000;
  const auto small = cjkRange(0, 30), large = cjkRange(10, 80);
  const size_t largeArena = 81u * REUSE_GLYPH_BYTES;

  // Live heap when the larger arena is requested, with reuse selected (maxAlloc 27600) and with it
  // ruled out by the contiguous-heap gate (13000 < 81 * 17 + 12 KiB). Same pages, same order.
  size_t live[2] = {SIZE_MAX, SIZE_MAX};
  for (const size_t maxAlloc : {size_t{27600}, size_t{13000}}) {
    ESP.maxAllocHeap = maxAlloc;
    SdCardFont font;
    ASSERT_TRUE(font.load(TEST_PATH));
    ASSERT_EQ(font.prewarm(utf8Of(small).c_str(), 1, false), 0);
    font.clearCache();
    font.resetStats();
    {
      NothrowWatch watch(largeArena);
      ASSERT_EQ(font.prewarm(utf8Of(large).c_str(), 1, false), 0);
      live[maxAlloc == 13000] = liveBytesAtWatch;
    }
    EXPECT_EQ(font.getStats().reusedGlyphs, 0u);
    expectBitmapsMatchFile(font, file, sortedAll, large);
  }
  ASSERT_NE(live[0], SIZE_MAX);
  ASSERT_NE(live[1], SIZE_MAX);
  EXPECT_EQ(live[0], live[1]) << "reuse scratch was still allocated when the larger arena was requested";
}

TEST(SdCardFontPageReuse, CancellationDuringOutgrowRereadStopsWithinSixteenRecords) {
  std::vector<uint32_t> sortedAll;
  const auto file = buildDistinctBitmapCpfont(cjkRange(0, 160), sortedAll);
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, file);
  ESP.freeHeap = 47000;
  ESP.maxAllocHeap = 27600;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  const auto small = cjkRange(0, 30), large = cjkRange(10, 80);
  ASSERT_EQ(font.prewarm(utf8Of(small).c_str(), 1, false), 0);
  font.clearCache();
  HalStorage::resetReadCount();
  // The metadata pass reads the 60 new records (30..89); the re-read of the 21 reused ones follows.
  const size_t metadataReads = 60;
  ASSERT_EQ(font.prewarm(utf8Of(large).c_str(), 1, false, &cancelOnceReadsExceed, &metadataReads),
            SdCardFont::PREWARM_CANCELLED);
  EXPECT_LE(HalStorage::readCount(), metadataReads + 16) << "re-read loop must poll every 16 records";

  font.clearCache();
  ASSERT_EQ(font.prewarm(utf8Of(large).c_str(), 1, false), 0);
  expectBitmapsMatchFile(font, file, sortedAll, large);
}

TEST(SdCardFontPageReuse, GenerousHeapUnionSkipsReuseAndServesExactBitmaps) {
  std::vector<uint32_t> sortedAll;
  const auto file = buildDistinctBitmapCpfont(cjkRange(0, 160), sortedAll);
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile(TEST_PATH, file);
  ESP.freeHeap = ESP.maxAllocHeap = 0xFFFFFFFFu;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  const auto pageA = cjkRange(0, 30), pageB = cjkRange(20, 30);
  ASSERT_EQ(font.prewarm(utf8Of(pageA).c_str(), 1, false), 0);
  font.clearCache();
  font.resetStats();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(pageB).c_str(), 1, false), 0);
  // The union (0..49 plus the replacement glyph) loads as before reuse existed: every record and
  // bitmap once.
  EXPECT_EQ(font.getStats().reusedGlyphs, 0u);
  EXPECT_EQ(HalStorage::readCount(), 2u * 51u);
  // One seek each to the record run 0..49, the replacement record, bitmap run 0..49 and its bitmap.
  EXPECT_EQ(HalStorage::seekCount(), 4u);
  expectBitmapsMatchFile(font, file, sortedAll, cjkRange(0, 50));

  font.clearCache();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(pageA).c_str(), 1, false), 0);
  EXPECT_EQ(HalStorage::readCount(), 0u) << "page A is still held by the union";
  expectBitmapsMatchFile(font, file, sortedAll, pageA);
}

TEST(SdCardFontLoad, IntervalChunkAllocationFailureFallsBackToRecordReads) {
  struct Case {
    uint32_t base;
    uint32_t count;
    bool fullTable;  // the second pass then reads the table into RAM in one call
  };
  for (const Case c : {Case{0x4E00, 300, false}, Case{0x4E00, 1500, false}, Case{0x20000, 300, true}}) {
    SCOPED_TRACE(testing::Message() << "base=0x" << std::hex << c.base << std::dec << " count=" << c.count);
    std::vector<uint32_t> cps;
    HalStorage::resetTestFiles();
    HalStorage::registerTestFile(TEST_PATH, buildSparseCpfont(c.base, c.count, cps));
    ESP.freeHeap = ESP.maxAllocHeap = 0xFFFFFFFFu;
    SdCardFont font;
    HalStorage::resetReadCount();
    rejectNothrowExactly = 64 * sizeof(EpdUnicodeInterval);  // the chunk buffer
    const bool loaded = font.load(TEST_PATH);
    rejectNothrowExactly = 0;
    ASSERT_TRUE(loaded);
    const size_t intervals = c.count + 1;
    EXPECT_EQ(HalStorage::readCount(), 2 + intervals + (c.fullTable ? 1 : intervals));
    for (const uint32_t cp : cps) {
      ASSERT_EQ(font.measureAdvance(cp, 0), expectedSparseAdvance(cps, cp)) << "cp=0x" << std::hex << cp;
    }
  }
}


// --- Shared lookup tables (CrossPoint #4145 adapted to the three resident forms) ---------------

namespace {
std::vector<uint32_t> sparseCjk(const uint32_t first, const uint32_t count) {
  // Every other codepoint: one interval each, so the compact table (6 B each) passes the 4 KiB
  // limit and the font takes the BMP coverage index form, as the packaged zh-TW fonts do.
  std::vector<uint32_t> cps;
  for (uint32_t i = 0; i < count; ++i) cps.push_back(first + i * 2);
  return cps;
}
size_t allocationsForLoad(SdCardFont& font, const char* path) {
  const size_t before = nothrowArrayAllocations;
  EXPECT_TRUE(font.load(path));
  return nothrowArrayAllocations - before;
}
}  // namespace

TEST(SdCardFontSharedTables, IdenticalCoverageSharesOneCompactTableAcrossFonts) {
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile("/a.cpfont", buildCpfont({0x4E00, 0x4E01, 0x4E03, 0x4E05}));
  HalStorage::registerTestFile("/b.cpfont", buildCpfont({0x4E00, 0x4E01, 0x4E03, 0x4E05}));
  const uint8_t tablesBefore = SdCardFont::sharedLookupTableCount();
  auto first = std::make_unique<SdCardFont>();
  const size_t firstLoad = allocationsForLoad(*first, "/a.cpfont");
  SdCardFont second;
  const size_t secondLoad = allocationsForLoad(second, "/b.cpfont");
  // Neither the table nor the chunk buffer of the pass that would read it again is allocated.
  EXPECT_EQ(firstLoad - 2, secondLoad);
  EXPECT_EQ(SdCardFont::sharedLookupTableCount(), tablesBefore + 1);

  // The table outlives the font that read it while another font still uses it.
  first.reset();
  EXPECT_EQ(SdCardFont::sharedLookupTableCount(), tablesBefore + 1);
  EXPECT_TRUE(second.getEpdFont()->hasCodepoint(0x4E03));
  EXPECT_TRUE(second.getEpdFont()->hasCodepoint(0xFFFD));
  EXPECT_FALSE(second.getEpdFont()->hasCodepoint(0x4E02));
}

TEST(SdCardFontSharedTables, CoverageIndexFormIsSharedAndFreedWithTheLastFont) {
  HalStorage::resetTestFiles();
  HalStorage::registerTestFile("/r.cpfont", buildCpfont(sparseCjk(0x4E00, 800)));
  HalStorage::registerTestFile("/u.cpfont", buildCpfont(sparseCjk(0x4E00, 800)));
  const uint8_t tablesBefore = SdCardFont::sharedLookupTableCount();
  const uint16_t refsBefore = SdCardFont::sharedLookupTableReferences();
  {
    SdCardFont reader;
    SdCardFont ui;
    const size_t readerLoad = allocationsForLoad(reader, "/r.cpfont");
    const size_t uiLoad = allocationsForLoad(ui, "/u.cpfont");
    EXPECT_EQ(readerLoad - 2, uiLoad);  // the coverage index and its build pass's chunk buffer
    EXPECT_EQ(SdCardFont::sharedLookupTableCount(), tablesBefore + 1);
    EXPECT_EQ(SdCardFont::sharedLookupTableReferences(), refsBefore + 2);
    for (uint32_t i = 0; i < 800; i += 97) {
      EXPECT_TRUE(ui.getEpdFont()->hasCodepoint(0x4E00 + i * 2));
      EXPECT_FALSE(ui.getEpdFont()->hasCodepoint(0x4E01 + i * 2));
    }
  }
  EXPECT_EQ(SdCardFont::sharedLookupTableCount(), tablesBefore);
  EXPECT_EQ(SdCardFont::sharedLookupTableReferences(), refsBefore);
}

TEST(SdCardFontSharedTables, DifferentCoverageIsNeverAliased) {
  HalStorage::resetTestFiles();
  // Same interval and glyph counts, one codepoint moved: only the digest tells them apart.
  HalStorage::registerTestFile("/x.cpfont", buildCpfont({0x4E00, 0x4E02, 0x4E04}));
  HalStorage::registerTestFile("/y.cpfont", buildCpfont({0x4E00, 0x4E02, 0x4E06}));
  SdCardFont x;
  SdCardFont y;
  const size_t xLoad = allocationsForLoad(x, "/x.cpfont");
  const size_t yLoad = allocationsForLoad(y, "/y.cpfont");
  EXPECT_EQ(xLoad, yLoad);
  EXPECT_TRUE(x.getEpdFont()->hasCodepoint(0x4E04));
  EXPECT_FALSE(x.getEpdFont()->hasCodepoint(0x4E06));
  EXPECT_TRUE(y.getEpdFont()->hasCodepoint(0x4E06));
  EXPECT_FALSE(y.getEpdFont()->hasCodepoint(0x4E04));
}

TEST(SdCardFontSharedTables, AFullRegistryKeepsNewTablesPrivateAndCorrect) {
  HalStorage::resetTestFiles();
  std::vector<std::unique_ptr<SdCardFont>> fonts;
  for (uint32_t i = 0; i < 20; ++i) {
    const std::string path = "/f" + std::to_string(i) + ".cpfont";
    HalStorage::registerTestFile(path, buildCpfont({0x5000 + i * 4, 0x5001 + i * 4}));
    fonts.push_back(std::make_unique<SdCardFont>());
    ASSERT_TRUE(fonts.back()->load(path.c_str()));
  }
  EXPECT_LE(SdCardFont::sharedLookupTableCount(), 8);
  for (uint32_t i = 0; i < 20; ++i) {
    EXPECT_TRUE(fonts[i]->getEpdFont()->hasCodepoint(0x5001 + i * 4));
    EXPECT_FALSE(fonts[i]->getEpdFont()->hasCodepoint(0x5002 + i * 4));
  }
  fonts.clear();
}

// --- Idle preload cancellation (finishStartedStyle): input must never throw the reusable arena
// away. A style whose in-place rebuild has begun finishes; cancellation is honoured before it. ---

TEST(SdCardFontIdleCancel, AStartedStyleFinishesAndKeepsPageReuse) {
  MixedPageFixture fx;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  font.clearCache();
  font.resetStats();
  HalStorage::resetReadCount();
  // The same cancel point as CancellationAfterThePackLeavesNextPrewarmsExact: inside the bitmap
  // loop, after the pack. Here the style completes (every read B needs, and only those); the
  // cancel is then reported at the next style boundary.
  const size_t metadataReads = 30;
  EXPECT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false, &cancelOnceReadsExceed, &metadataReads,
                         /*finishStartedStyle=*/true),
            SdCardFont::PREWARM_CANCELLED);
  EXPECT_EQ(HalStorage::readCount(), fx.reuseReads);
  EXPECT_EQ(font.getStats().reusedGlyphs, fx.sharedGlyphs) << "the previous page's glyphs were reused";
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageB);

  // The turn to B is then served from the arena with no SD reads...
  font.clearCache();
  font.resetStats();
  HalStorage::resetReadCount();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false), 0);
  EXPECT_EQ(HalStorage::readCount(), 0u);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageB);
  // ...and going back still reuses the shared glyphs.
  font.clearCache();
  font.resetStats();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  EXPECT_EQ(font.getStats().reusedGlyphs, fx.sharedGlyphs);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageA);
}

TEST(SdCardFontIdleCancel, ThePageRenderStillCancelsImmediatelyAndLosesTheArena) {
  // Contrast, default mode (unchanged): the same cancel drops the half-rebuilt arena, so the next
  // page cannot reuse anything.
  MixedPageFixture fx;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  font.clearCache();
  HalStorage::resetReadCount();
  const size_t metadataReads = 30;
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false, &cancelOnceReadsExceed, &metadataReads),
            SdCardFont::PREWARM_CANCELLED);
  EXPECT_LT(HalStorage::readCount(), fx.reuseReads);
  font.clearCache();
  font.resetStats();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  EXPECT_EQ(font.getStats().reusedGlyphs, 0u);
}

TEST(SdCardFontIdleCancel, InputBeforeTheRebuildStopsWithoutTouchingTheArena) {
  MixedPageFixture fx;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  font.clearCache();
  HalStorage::resetReadCount();
  // Cancel from the first poll: nothing read, nothing rebuilt.
  const size_t noReads = 0;
  const auto always = [](const void*) { return true; };
  EXPECT_EQ(font.prewarm(utf8Of(fx.pageB).c_str(), 1, false, always, &noReads, /*finishStartedStyle=*/true),
            SdCardFont::PREWARM_CANCELLED);
  EXPECT_EQ(HalStorage::readCount(), 0u);
  // Page A (still on screen) is intact: a re-render reads nothing.
  font.clearCache();
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);
  EXPECT_EQ(HalStorage::readCount(), 0u);
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageA);
}

TEST(SdCardFontIdleCancel, TheIdleScopeCancelKeepsTheFinishedStyleForTheNextRender) {
  // renderIdle()'s sequence through the real FontCacheManager: scan, prewarm with
  // finishStartedStyle, input arrives, scope.cancel(); then the page turn's own scope.
  MixedPageFixture fx;
  SdCardFont font;
  ASSERT_TRUE(font.load(TEST_PATH));
  std::map<int, EpdFontFamily> fontMap;
  std::map<int, SdCardFont*> sdFonts{{7, &font}};
  FontCacheManager fcm(fontMap, sdFonts);
  ASSERT_EQ(font.prewarm(utf8Of(fx.pageA).c_str(), 1, false), 0);  // page A shown
  const size_t metadataReads = 30;
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText(utf8Of(fx.pageB).c_str(), 7, EpdFontFamily::REGULAR);
    HalStorage::resetReadCount();
    const bool completed = scope.endScanAndPrewarm(&cancelOnceReadsExceed, &metadataReads, true) &&
                           !cancelOnceReadsExceed(&metadataReads);
    EXPECT_FALSE(completed) << "input arrived during the step";
    EXPECT_EQ(HalStorage::readCount(), fx.reuseReads) << "the started style still finished";
    scope.cancel();
  }
  {
    auto scope = fcm.createPrewarmScope();
    fcm.recordText(utf8Of(fx.pageB).c_str(), 7, EpdFontFamily::REGULAR);
    HalStorage::resetReadCount();
    ASSERT_TRUE(scope.endScanAndPrewarm());
    EXPECT_EQ(HalStorage::readCount(), 0u) << "the turn to B reads nothing";
  }
  expectBitmapsMatchFile(font, fx.file, fx.sortedAll, fx.pageB);
}
