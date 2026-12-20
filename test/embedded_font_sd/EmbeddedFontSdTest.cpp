// OrbitInk Kai read from the SD card (EmbeddedFontSdAsset.h, external Asset mode) and accelerated by
// a UI subset: the same records, codes, bitmaps and font ids as the in-memory full asset, bounded
// reads, and safe failure for missing, truncated, foreign and unreadable files. Synthetic assets
// come from the real packer core; the subset is cut out of the full asset byte for byte, as the
// Nightly subset is. With ORBITINK_EMBEDDED_FONT_ASSET naming the pinned full asset
// (OrbitInkKai-a6dffac61a87.oief), every one of its glyphs is compared at every offered size.
#include <gtest/gtest.h>

#include <HalStorage.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "EmbeddedEpdFont.h"
#include "EmbeddedFontAsset.h"
#include "EmbeddedFontCodec.h"
#include "EmbeddedFontFormat.h"
#include "EmbeddedFontPacker.h"
#include "EmbeddedFontSdAsset.h"

using namespace embedded_font;

namespace {

constexpr char SD_PATH[] = "/fonts/OrbitInkKai/OrbitInkKai-test.oief";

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

// A blank, Latin, a few Han glyphs of different shapes and an SMP glyph: 40 glyphs in all.
std::vector<uint8_t> packFull() {
  std::vector<RawGlyph> g;
  g.push_back(glyph(0x20, 0, 0, 0, 0, 300, [](int, int) { return false; }));
  for (uint32_t i = 0; i < 26; ++i) {
    g.push_back(glyph(0x41 + i, 18 + static_cast<int>(i % 5), 30, 2, 30, static_cast<uint16_t>(500 + 10 * (i % 4)),
                      [i](int x, int y) { return (x * (i + 1) + y) % 7 < 3; }));
  }
  for (uint32_t i = 0; i < 12; ++i) {
    g.push_back(glyph(0x4E00 + 7 * i, 40, 40 - static_cast<int>(i % 3), 2, 37, 1000, [i](int x, int y) {
      return ((x - 20) * (x - 20) + (y - 20) * (y - 20)) % (11 + i) < 5 || x == static_cast<int>(i) + 3;
    }));
  }
  g.push_back(glyph(0x20000, 30, 30, 4, 34, 1000, [](int x, int) { return x % 4 == 0; }));
  PackMeta m;
  m.masterPpem = 44;
  m.upem = 1000;
  m.ascender = 880;
  m.descender = -120;
  m.lineHeight = 1000;
  std::snprintf(m.name, sizeof(m.name), "%s", FAMILY_NAME);
  std::vector<uint8_t> out;
  EXPECT_EQ(packAsset(g, m, out), "");
  return out;
}

// A font just above the subset threshold (tiny glyphs): the size class of a legacy full image.
std::vector<uint8_t> packAboveSubsetThreshold() {
  std::vector<RawGlyph> g;
  for (uint32_t i = 0; i < UI_SUBSET_MAX_GLYPHS; ++i) {
    g.push_back(glyph(0x4E00 + i, 4, 4, 0, 4, 1000, [i](int x, int y) { return ((x + y + i) & 1) != 0; }));
  }
  PackMeta m;
  m.masterPpem = 44;
  m.upem = 1000;
  m.ascender = 880;
  m.descender = -120;
  m.lineHeight = 1000;
  std::snprintf(m.name, sizeof(m.name), "%s", FAMILY_NAME);
  std::vector<uint8_t> out;
  EXPECT_EQ(packAsset(g, m, out), "");
  return out;
}

void set16(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  v[at] = x & 0xFF;
  v[at + 1] = (x >> 8) & 0xFF;
}
void set32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  for (int i = 0; i < 4; ++i) v[at + i] = (x >> (8 * i)) & 0xFF;
}

// The glyphs of `cps` cut out of `full` with their records and codes byte for byte, the advance and
// probability tables unchanged (how the Nightly UI subset is derived from the pinned asset).
std::vector<uint8_t> cutSubset(const std::vector<uint8_t>& full, const std::set<uint32_t>& cps) {
  Asset a;
  EXPECT_EQ(a.parse(full.data(), full.size()), Asset::Error::None);
  Layout l;
  EXPECT_EQ(Asset::layout(full.data(), static_cast<uint32_t>(full.size()), l), Asset::Error::None);
  std::vector<uint8_t> cmap(CMAP_BYTES, 0), records, stream, smp;
  std::vector<uint32_t> bmpCps, smpCps;
  for (uint32_t cp : cps) (cp < 0x10000 ? bmpCps : smpCps).push_back(cp);
  uint8_t maxW = 0, maxH = 0;
  for (uint32_t cp : bmpCps) cmap[cp >> 3] |= 1u << (cp & 7);
  std::vector<uint32_t> ordered = bmpCps;
  ordered.insert(ordered.end(), smpCps.begin(), smpCps.end());
  for (uint32_t cp : ordered) {
    const int32_t idx = a.glyphIndex(cp);
    EXPECT_GE(idx, 0);
    GlyphRecord r;
    EXPECT_TRUE(a.record(static_cast<uint32_t>(idx), r));
    const uint8_t* raw = full.data() + l.recOff + static_cast<size_t>(idx) * RECORD_BYTES;
    const uint32_t begin = static_cast<uint32_t>(stream.size());
    records.insert(records.end(), raw, raw + 5);
    records.push_back(begin & 0xFF);
    records.push_back((begin >> 8) & 0xFF);
    records.push_back((begin >> 16) & 0xFF);
    stream.insert(stream.end(), a.stream() + r.streamBegin, a.stream() + r.streamEnd);
    maxW = std::max(maxW, r.width);
    maxH = std::max(maxH, r.height);
  }
  for (uint32_t cp : smpCps) {
    for (int i = 0; i < 4; ++i) smp.push_back((cp >> (8 * i)) & 0xFF);
  }
  std::vector<uint8_t> rank(RANK_BLOCKS * 2, 0);
  uint32_t running = 0;
  for (uint32_t b = 0; b < RANK_BLOCKS; ++b) {
    set16(rank, 2 * b, running);
    for (uint32_t i = 0; i < RANK_BLOCK_CPS / 8; ++i) running += __builtin_popcount(cmap[b * 64 + i]);
  }
  std::vector<uint8_t> out(full.begin(), full.begin() + HEADER_BYTES);
  const auto append = [&out](const std::vector<uint8_t>& v) {
    const uint32_t off = static_cast<uint32_t>(out.size());
    out.insert(out.end(), v.begin(), v.end());
    return off;
  };
  const uint32_t cmapOff = append(cmap), rankOff = append(rank), smpOff = append(smp), recOff = append(records);
  const uint32_t advOff = append(std::vector<uint8_t>(full.begin() + l.advOff, full.begin() + l.advOff + 2 * l.advanceCount));
  const uint32_t probOff = append(std::vector<uint8_t>(full.begin() + l.probOff, full.begin() + l.probOff + 2 * CONTEXTS));
  const uint32_t streamOff = append(stream);
  set32(out, 20, static_cast<uint32_t>(ordered.size()));
  set32(out, 24, static_cast<uint32_t>(bmpCps.size()));
  set32(out, 28, static_cast<uint32_t>(smpCps.size()));
  set32(out, 32, cmapOff);
  set32(out, 36, rankOff);
  set32(out, 40, smpOff);
  set32(out, 44, recOff);
  set32(out, 48, advOff);
  set32(out, 52, probOff);
  set32(out, 56, streamOff);
  set32(out, 60, static_cast<uint32_t>(stream.size()));
  set32(out, 64, static_cast<uint32_t>(out.size()));
  out[88] = maxW;
  out[89] = maxH;
  set32(out, 68, fnv1a(out.data() + HEADER_BYTES, out.size() - HEADER_BYTES));
  return out;
}

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

std::vector<uint32_t> codepoints(const Asset& a) {
  std::vector<uint32_t> cps;
  for (uint32_t cp = 0; cp < 0x10000; ++cp)
    if (a.glyphIndex(cp) >= 0) cps.push_back(cp);
  for (uint32_t cp = 0x20000; cp < 0x20010; ++cp)
    if (a.glyphIndex(cp) >= 0) cps.push_back(cp);
  return cps;
}

// Every glyph of `cps`: the same metrics and the same bitmap bytes from both fonts.
void expectSameGlyphs(EmbeddedEpdFont& want, EmbeddedEpdFont& got, const std::vector<uint32_t>& cps) {
  const EpdFontFamily wf = want.family(), gf = got.family();
  const EpdFontData* wd = wf.getData();
  const EpdFontData* gd = gf.getData();
  ASSERT_EQ(wd->advanceY, gd->advanceY);
  ASSERT_EQ(wd->ascender, gd->ascender);
  ASSERT_EQ(wd->descender, gd->descender);
  for (uint32_t cp : cps) {
    const EpdGlyph* a = wf.getGlyph(cp);
    const EpdGlyph* b = gf.getGlyph(cp);
    ASSERT_NE(a, nullptr) << std::hex << cp;
    ASSERT_NE(b, nullptr) << std::hex << cp;
    ASSERT_EQ(a->advanceX, b->advanceX) << std::hex << cp;
    ASSERT_EQ(a->width, b->width) << std::hex << cp;
    ASSERT_EQ(a->height, b->height) << std::hex << cp;
    ASSERT_EQ(a->left, b->left) << std::hex << cp;
    ASSERT_EQ(a->top, b->top) << std::hex << cp;
    ASSERT_EQ(a->dataLength, b->dataLength) << std::hex << cp;
    const uint8_t* abm = wd->vectorBitmapHandler(wd->glyphMissCtx, a);
    const uint8_t* bbm = gd->vectorBitmapHandler(gd->glyphMissCtx, b);
    ASSERT_EQ(abm == nullptr, bbm == nullptr) << std::hex << cp;
    if (abm != nullptr) {
      ASSERT_EQ(std::memcmp(abm, bbm, a->dataLength), 0) << std::hex << cp;
    }
  }
}

class EmbeddedFontSd : public ::testing::Test {
 protected:
  void SetUp() override { HalStorage::resetTestFiles(); }
  void TearDown() override {
    embedded_font::attachAsset(nullptr);
    embedded_font::test_hooks::overrideLinkedAsset(nullptr);
    HalStorage::resetTestFiles();
  }
};

}  // namespace

TEST_F(EmbeddedFontSd, ExternalAssetReadsTheSameRecordsAndCodesWithBoundedReads) {
  const auto full = packFull();
  Asset mem;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), nullptr), SdAsset::Status::Ok);
  const Asset& ext = sd.asset();
  EXPECT_TRUE(ext.external());
  EXPECT_EQ(ext.stream(), nullptr);
  EXPECT_EQ(ext.contentHash(), mem.contentHash());
  EXPECT_EQ(ext.glyphCount(), mem.glyphCount());
  std::vector<uint8_t> buf(ext.maxCodeBytes());
  for (uint32_t cp : codepoints(mem)) {
    ASSERT_EQ(ext.glyphIndex(cp), mem.glyphIndex(cp));
    GlyphRecord a, b;
    ASSERT_TRUE(mem.record(static_cast<uint32_t>(mem.glyphIndex(cp)), a));
    const uint32_t before = sd.reads();
    ASSERT_EQ(ext.find(cp, b), &ext);
    EXPECT_EQ(sd.reads(), before + 1) << "one read: the record and the next record's start";
    EXPECT_EQ(a.width, b.width);
    EXPECT_EQ(a.advanceUnits, b.advanceUnits);
    EXPECT_EQ(a.streamBegin, b.streamBegin);
    EXPECT_EQ(a.streamEnd, b.streamEnd);
    const uint8_t* code = ext.code(b, buf.data(), buf.size());
    ASSERT_NE(code, nullptr);
    EXPECT_EQ(std::memcmp(code, mem.stream() + a.streamBegin, a.streamEnd - a.streamBegin), 0);
  }
  EXPECT_EQ(sd.failedReads(), 0u);
  EXPECT_LT(full.size(), 64u * 1024u);  // the sample is small; the point is that nothing is read whole
}

TEST_F(EmbeddedFontSd, SubsetAcceleratorServesItsGlyphsWithoutIoAndSharesItsTables) {
  const auto full = packFull();
  const auto subsetBytes = cutSubset(full, {0x20, 0x41, 0x42, 0x4E00, 0x4E07});
  Asset mem, subset;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  ASSERT_EQ(subset.parse(subsetBytes.data(), subsetBytes.size()), Asset::Error::None);
  ASSERT_TRUE(isUiSubset(subset));
  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Ok);
  const Asset& ext = sd.asset();
  EXPECT_EQ(ext.accelerator(), &subset);
  EXPECT_EQ(ext.probs(), subset.probs()) << "the 8 KB table is the image's, not a RAM copy";
  GlyphRecord r;
  const uint32_t before = sd.reads();
  EXPECT_EQ(ext.find(0x4E00, r), &subset);
  EXPECT_EQ(ext.find(0x41, r), &subset);
  EXPECT_EQ(sd.reads(), before) << "subset glyphs need no SD read";
  EXPECT_EQ(ext.find(0x43, r), &ext);
  EXPECT_EQ(sd.reads(), before + 1);
  EXPECT_TRUE(ext.covers(0x20000));
  EXPECT_FALSE(subset.covers(0x20000));

  // Every glyph at every offered size, 1-bit and 2-bit: identical to the in-memory full font.
  const auto cps = codepoints(mem);
  for (const uint8_t pt : POINT_SIZES) {
    for (const bool twoBit : {false, true}) {
      EmbeddedEpdFont want, got;
      ASSERT_TRUE(want.load(mem, pt, EmbeddedEpdFont::READER_CACHE_BYTES, twoBit));
      ASSERT_TRUE(got.load(ext, pt, EmbeddedEpdFont::READER_CACHE_BYTES, twoBit));
      expectSameGlyphs(want, got, cps);
      EXPECT_EQ(EmbeddedEpdFont::fontId(mem, FAMILY_NAME, pt), EmbeddedEpdFont::fontId(ext, FAMILY_NAME, pt))
          << "section caches of the full embedded font stay valid";
    }
  }
  EXPECT_NE(EmbeddedEpdFont::fontId(subset, FAMILY_NAME, 20), EmbeddedEpdFont::fontId(ext, FAMILY_NAME, 20));
}

TEST_F(EmbeddedFontSd, AFailedReadLosesOnlyThatGlyphAndTheSubsetKeepsTheUiReadable) {
  const auto full = packFull();
  const auto subsetBytes = cutSubset(full, {0x41, 0x4E00});
  Asset mem, subset;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  ASSERT_EQ(subset.parse(subsetBytes.data(), subsetBytes.size()), Asset::Error::None);
  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Ok);
  EmbeddedEpdFont f;
  ASSERT_TRUE(f.load(sd.asset(), 20, EmbeddedEpdFont::UI_CACHE_BYTES));
  const EpdFontFamily fam = f.family();
  const EpdFontData* d = fam.getData();
  // The card goes away: every read fails from now on.
  HalStorage::resetTestFiles();
  sd.close();
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Missing);
  // Re-open over a file that fails its reads after the tables (a damaged sector).
  HalStorage::registerTestFile(SD_PATH, full);
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Ok);
  ASSERT_TRUE(f.load(sd.asset(), 20, EmbeddedEpdFont::UI_CACHE_BYTES));
  HalStorage::resetReadCount();
  HalStorage::failRead(1);
  EXPECT_EQ(fam.getGlyph(0x43), nullptr) << "unreadable record: missing, never garbage";
  EXPECT_GE(sd.failedReads(), 1u);
  const EpdGlyph* ui = fam.getGlyph(0x4E00);
  ASSERT_NE(ui, nullptr) << "a subset glyph never touches the card";
  EXPECT_NE(d->vectorBitmapHandler(d->glyphMissCtx, ui), nullptr);
  const EpdGlyph* later = fam.getGlyph(0x44);
  ASSERT_NE(later, nullptr) << "the next read works again";
  HalStorage::resetReadCount();
  HalStorage::failRead(1);
  EXPECT_EQ(d->vectorBitmapHandler(d->glyphMissCtx, later), nullptr) << "unreadable code: not drawn";
  EXPECT_NE(d->vectorBitmapHandler(d->glyphMissCtx, later), nullptr) << "drawn on the next try";
}

TEST_F(EmbeddedFontSd, MissingTruncatedForeignAndDamagedFilesAreRefusedWhole) {
  const auto full = packFull();
  Asset mem;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  const auto subsetBytes = cutSubset(full, {0x41});
  Asset subset;
  ASSERT_EQ(subset.parse(subsetBytes.data(), subsetBytes.size()), Asset::Error::None);
  const uint32_t size = static_cast<uint32_t>(full.size());
  SdAsset sd;
  EXPECT_EQ(sd.open(SD_PATH, size, mem.contentHash(), &subset), SdAsset::Status::Missing);

  auto truncated = full;
  truncated.resize(full.size() / 2);  // an interrupted copy
  HalStorage::registerTestFile(SD_PATH, truncated);
  EXPECT_EQ(sd.open(SD_PATH, size, mem.contentHash(), &subset), SdAsset::Status::Size);
  EXPECT_FALSE(sd.isOpen());

  HalStorage::registerTestFile(SD_PATH, full);
  EXPECT_EQ(sd.open(SD_PATH, size, mem.contentHash() ^ 1, &subset), SdAsset::Status::Header) << "another asset";

  auto badRank = full;
  Layout l;
  ASSERT_EQ(Asset::layout(full.data(), size, l), Asset::Error::None);
  badRank[l.rankOff + 2] ^= 0x01;
  HalStorage::registerTestFile(SD_PATH, badRank);
  EXPECT_EQ(sd.open(SD_PATH, size, mem.contentHash(), &subset), SdAsset::Status::Tables);

  auto otherProbs = full;
  otherProbs[l.probOff + 10] ^= 0x01;
  HalStorage::registerTestFile(SD_PATH, otherProbs);
  EXPECT_EQ(sd.open(SD_PATH, size, mem.contentHash(), &subset), SdAsset::Status::Incompatible)
      << "codes decode only with the table they were coded with";

  auto badRecord = full;
  badRecord[l.recOff + 5 * RECORD_BYTES + 0] = 0xFF;  // width beyond the header's maximum
  HalStorage::registerTestFile(SD_PATH, badRecord);
  ASSERT_EQ(sd.open(SD_PATH, size, mem.contentHash(), &subset), SdAsset::Status::Ok);
  GlyphRecord r;
  EXPECT_FALSE(sd.asset().record(5, r)) << "a damaged record is refused when read";
  HalStorage::resetReadCount();
  HalStorage::failRead(1);
  EXPECT_EQ(sd.open(SD_PATH, size, mem.contentHash(), &subset), SdAsset::Status::Io);
}

TEST_F(EmbeddedFontSd, BookTextNeedsTheFullFontAndTheUiPrefersTheSdCopy) {
  const auto full = packFull();
  const auto subsetBytes = cutSubset(full, {0x41, 0x4E00});
  Asset mem, subset;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  ASSERT_EQ(subset.parse(subsetBytes.data(), subsetBytes.size()), Asset::Error::None);

  EXPECT_EQ(linkedAsset(), nullptr);  // plain build: nothing changes
  EXPECT_FALSE(needsSdFont());
  EXPECT_EQ(readerAsset(), nullptr);
  EXPECT_EQ(uiAsset(), nullptr);

  // Legacy full embedded image: the linked font reads books, no SD copy is involved.
  const auto largeBytes = packAboveSubsetThreshold();
  Asset large;
  ASSERT_EQ(large.parse(largeBytes.data(), largeBytes.size()), Asset::Error::None);
  ASSERT_FALSE(isUiSubset(large));
  test_hooks::overrideLinkedAsset(&large);
  EXPECT_FALSE(needsSdFont());
  EXPECT_EQ(readerAsset(), &large);
  EXPECT_EQ(uiAsset(), &large);
  attachAsset(&mem);  // even a stray attach never replaces a full linked font
  EXPECT_EQ(readerAsset(), &large);
  EXPECT_EQ(uiAsset(), &large);
  attachAsset(nullptr);

  // Subset image without the SD copy: UI only.
  test_hooks::overrideLinkedAsset(&subset);
  EXPECT_TRUE(needsSdFont());
  EXPECT_EQ(readerAsset(), nullptr) << "a UI subset never pretends to be a book font";
  EXPECT_EQ(uiAsset(), &subset);

  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Ok);
  attachAsset(&sd.asset());
  EXPECT_EQ(readerAsset(), &sd.asset());
  EXPECT_EQ(uiAsset(), &sd.asset()) << "titles and authors get every glyph";
  attachAsset(nullptr);
  EXPECT_EQ(readerAsset(), nullptr);
}

// Repeated characters of an SD-backed chapter are measured from RAM: the reader size keeps more
// metric slots than bitmap cells, found through a chained index. Every glyph still matches the
// in-memory font, also after the table wraps many times; in-memory fonts keep their slot count.
TEST_F(EmbeddedFontSd, RepeatedTextReadsEachGlyphRecordOnceAtReaderSizes) {
  std::vector<RawGlyph> g;
  for (uint32_t i = 0; i < 600; ++i) {
    g.push_back(glyph(0x4E00 + i, 30 + static_cast<int>(i % 9), 34, 2, 34, static_cast<uint16_t>(i % 50 == 0 ? 500 : 1000),
                      [i](int x, int y) { return ((x * 3 + y * (i % 7 + 1)) % 5) < 2; }));
  }
  PackMeta m;
  m.masterPpem = 44;
  m.upem = 1000;
  m.ascender = 880;
  m.descender = -120;
  m.lineHeight = 1000;
  std::snprintf(m.name, sizeof(m.name), "%s", FAMILY_NAME);
  std::vector<uint8_t> full;
  ASSERT_EQ(packAsset(g, m, full), "");
  Asset mem;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), nullptr), SdAsset::Status::Ok);
  struct Case {
    uint8_t pt;
    size_t cache;
    bool twoBit;
  };
  for (const Case c : {Case{28, EmbeddedEpdFont::READER_CACHE_BYTES, false},
                       Case{20, EmbeddedEpdFont::READER_CACHE_BYTES_2BIT, true}}) {
    EmbeddedEpdFont ext, inMem;
    ASSERT_TRUE(ext.load(sd.asset(), c.pt, c.cache, c.twoBit));
    ASSERT_TRUE(inMem.load(mem, c.pt, c.cache, c.twoBit));
    EXPECT_EQ(inMem.slotCount(), inMem.arenaSlotCount()) << "flash-backed fonts: unchanged";
    EXPECT_GE(ext.slotCount(), EmbeddedEpdFont::EXTERNAL_READER_METRIC_SLOTS - ext.arenaSlotCount());
    EXPECT_LE(ext.slotCount(), EmbeddedEpdFont::MAX_SLOTS);
    EXPECT_EQ(ext.slotCount() % ext.arenaSlotCount(), 0) << "slot s keeps cell s % cells";
    EXPECT_LT(ext.arenaSlotCount(), 144) << "the case below is beyond the bitmap cells";
    // 144 different characters, 30 times over (the parent's measurement shape).
    std::vector<uint32_t> text;
    for (int round = 0; round < 30; ++round)
      for (uint32_t i = 0; i < 144; ++i) text.push_back(0x4E00 + (i * 7) % 600);
    const uint32_t before = sd.reads();
    const EpdFontFamily ef = ext.family();
    for (const uint32_t cp : text) ASSERT_NE(ef.getGlyph(cp), nullptr);
    EXPECT_EQ(sd.reads() - before, 144u) << "one record read per distinct character";
    // Wrapping the table many times (600 distinct, then repeats): every metric and bitmap is right.
    std::vector<uint32_t> wide;
    for (int round = 0; round < 3; ++round)
      for (uint32_t i = 0; i < 600; ++i) wide.push_back(0x4E00 + (i * 13 + round) % 600);
    expectSameGlyphs(inMem, ext, wide);
  }
  // A UI budget keeps its old size: the UI's fixed strings come from the subset.
  EmbeddedEpdFont ui;
  ASSERT_TRUE(ui.load(sd.asset(), 14, EmbeddedEpdFont::UI_CACHE_BYTES));
  EXPECT_EQ(ui.slotCount(), ui.arenaSlotCount());
}

// The pinned asset itself (ORBITINK_EMBEDDED_FONT_ASSET): a 2,900-glyph subset cut from it
// accelerates the file; every glyph at every size matches the in-memory asset bit for bit.
TEST_F(EmbeddedFontSd, PinnedAssetMatchesGlyphForGlyphAtEverySize) {
  const char* path = std::getenv("ORBITINK_EMBEDDED_FONT_ASSET");
  if (path == nullptr || *path == '\0') GTEST_SKIP() << "set ORBITINK_EMBEDDED_FONT_ASSET to the pinned .oief";
  std::vector<uint8_t> full;
  ASSERT_TRUE(readFile(path, full));
  Asset mem;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  const auto cps = codepoints(mem);
  std::set<uint32_t> pick;
  for (size_t i = 0; i < cps.size() && pick.size() < 2900; i += 5) pick.insert(cps[i]);
  for (uint32_t cp = 0x20; cp < 0x7F; ++cp)
    if (mem.glyphIndex(cp) >= 0) pick.insert(cp);
  const auto subsetBytes = cutSubset(full, pick);
  Asset subset;
  ASSERT_EQ(subset.parse(subsetBytes.data(), subsetBytes.size()), Asset::Error::None);
  ASSERT_TRUE(isUiSubset(subset));
  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Ok);
  const Asset& ext = sd.asset();
  Layout l;
  ASSERT_EQ(Asset::layout(full.data(), static_cast<uint32_t>(full.size()), l), Asset::Error::None);
  EXPECT_LE(l.residentBytes(false), 9u * 1024u) << "X3: well under 10 KB resident";
  for (const uint8_t pt : POINT_SIZES) {
    EmbeddedEpdFont want, got;
    ASSERT_TRUE(want.load(mem, pt, EmbeddedEpdFont::READER_CACHE_BYTES, pt == 20));
    ASSERT_TRUE(got.load(ext, pt, EmbeddedEpdFont::READER_CACHE_BYTES, pt == 20));
    expectSameGlyphs(want, got, cps);
    EXPECT_EQ(EmbeddedEpdFont::fontId(mem, FAMILY_NAME, pt), EmbeddedEpdFont::fontId(ext, FAMILY_NAME, pt));
  }
  EXPECT_EQ(sd.failedReads(), 0u);
}

// The pinned Nightly UI subset (ORBITINK_EMBEDDED_FONT_SUBSET) with the pinned full asset: the subset
// is recognised as one, accelerates the SD copy (same name, metrics and probability table), and each
// of its glyphs draws exactly as the full font draws it.
TEST_F(EmbeddedFontSd, PinnedUiSubsetAcceleratesThePinnedFullAsset) {
  const char* fullPath = std::getenv("ORBITINK_EMBEDDED_FONT_ASSET");
  const char* subsetPath = std::getenv("ORBITINK_EMBEDDED_FONT_SUBSET");
  if (fullPath == nullptr || *fullPath == '\0' || subsetPath == nullptr || *subsetPath == '\0') {
    GTEST_SKIP() << "set ORBITINK_EMBEDDED_FONT_ASSET and ORBITINK_EMBEDDED_FONT_SUBSET";
  }
  std::vector<uint8_t> full, subsetBytes;
  ASSERT_TRUE(readFile(fullPath, full));
  ASSERT_TRUE(readFile(subsetPath, subsetBytes));
  Asset mem, subset;
  ASSERT_EQ(mem.parse(full.data(), full.size()), Asset::Error::None);
  ASSERT_EQ(subset.parse(subsetBytes.data(), subsetBytes.size()), Asset::Error::None);
  ASSERT_TRUE(isUiSubset(subset));
  ASSERT_FALSE(isUiSubset(mem));
  HalStorage::registerTestFile(SD_PATH, full);
  SdAsset sd;
  ASSERT_EQ(sd.open(SD_PATH, static_cast<uint32_t>(full.size()), mem.contentHash(), &subset), SdAsset::Status::Ok);
  EXPECT_EQ(sd.asset().probs(), subset.probs());
  const auto cps = codepoints(subset);
  const uint32_t reads = sd.reads();
  for (const uint8_t pt : POINT_SIZES) {
    EmbeddedEpdFont want, got;
    ASSERT_TRUE(want.load(mem, pt, EmbeddedEpdFont::UI_CACHE_BYTES));
    ASSERT_TRUE(got.load(sd.asset(), pt, EmbeddedEpdFont::UI_CACHE_BYTES));
    expectSameGlyphs(want, got, cps);
  }
  EXPECT_EQ(sd.reads(), reads) << "every UI glyph comes from the image, none from the card";
}
