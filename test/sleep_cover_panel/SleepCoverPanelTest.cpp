// Panel-aware unfiltered EPUB sleep covers: the midpoint quantizer and Atkinson ditherer
// (lib/GfxRenderer/BitmapHelpers.h), the real PNG converter, and Epub's versioned, atomically
// written cover cache, run against the in-memory HalStorage. The JPEG decoder (JPEGDEC) is not a
// host dependency, so its converter is replaced below by a recorder and its wiring is checked in
// the source, as test/cover_thumbs does for the SD wiring.
#include <gtest/gtest.h>

#include <BitmapHelpers.h>
#include <Epub.h>
#include <HalStorage.h>
#include <JpegToBmpConverter.h>
#include <PngToBmpConverter.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "JpegRecorder.h"

// --- JPEG converter recorder ----------------------------------------------------------------------
JpegCall jpeg;  // JpegRecorder.h, shared with SleepCoverFrameTest.cpp

bool JpegToBmpConverter::jpegFileToBmpStream(HalFile&, Print&, bool) { return false; }
bool JpegToBmpConverter::jpegFileToBmpStreamWithSize(HalFile&, Print&, int, int) { return false; }
bool JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(HalFile&, Print&, int, int, bool) { return false; }
bool JpegToBmpConverter::jpegFileToPanelBmpStream(HalFile&, Print& out, const int width, const int height,
                                                  const bool crop, const uint8_t levels[4]) {
  ++jpeg.calls;
  jpeg.width = width;
  jpeg.height = height;
  jpeg.crop = crop;
  std::memcpy(jpeg.levels, levels, 4);
  const uint8_t partial[16] = {'B', 'M'};
  out.write(partial, sizeof(partial));
  return jpeg.result;
}
bool JpegToBmpConverter::jpegFileToContrastBmpStream(HalFile&, Print& out, const int width, const int height,
                                                     const bool crop) {
  ++jpeg.contrastCalls;
  jpeg.width = width;
  jpeg.height = height;
  jpeg.crop = crop;
  const uint8_t partial[16] = {'B', 'M'};
  out.write(partial, sizeof(partial));
  return jpeg.result;
}

namespace {

constexpr uint8_t X4C[4] = {0, 43, 125, 255};    // Uc8279X4Driver::imageGrayLevels
constexpr uint8_t X4PRO[4] = {0, 60, 179, 255};  // Uc8179Driver::imageGrayLevels
constexpr uint8_t EVEN[4] = {0, 85, 170, 255};

std::string source(const char* path) {
  std::ifstream in(std::string(REPO_ROOT) + path);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// --- byte builders --------------------------------------------------------------------------------
void be32(std::string& out, const uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<char>(v >> shift));
}
void le16(std::vector<uint8_t>& out, const uint16_t v) {
  out.push_back(v & 0xFF);
  out.push_back(v >> 8);
}
void le32(std::vector<uint8_t>& out, const uint32_t v) {
  le16(out, v & 0xFFFF);
  le16(out, v >> 16);
}
uint32_t crc32(const std::string& bytes) {
  uint32_t crc = UINT32_MAX;
  for (const uint8_t byte : bytes) {
    crc ^= byte;
    for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

void pngChunk(std::string& png, const char* type, const std::string& data) {
  be32(png, data.size());
  const std::string typed = std::string(type, 4) + data;
  png += typed;
  be32(png, crc32(typed));
}

// 8-bit grayscale PNG, one stored (uncompressed) deflate block. keepIdat < 1 truncates the image data.
std::string grayPng(const int w, const int h, const std::vector<uint8_t>& pixels, const double keepIdat = 1.0) {
  std::string raw;
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);  // filter: none
    raw.append(reinterpret_cast<const char*>(pixels.data()) + y * w, w);
  }
  uint32_t a = 1, b = 0;
  for (const uint8_t byte : raw) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  std::string zlib = {0x78, 0x01, 0x01};
  zlib.push_back(static_cast<char>(raw.size() & 0xFF));
  zlib.push_back(static_cast<char>(raw.size() >> 8));
  zlib.push_back(static_cast<char>(~raw.size() & 0xFF));
  zlib.push_back(static_cast<char>((~raw.size() >> 8) & 0xFF));
  zlib += raw;
  be32(zlib, (b << 16) | a);
  zlib.resize(static_cast<size_t>(zlib.size() * keepIdat));

  std::string png = "\x89PNG\r\n\x1a\n";
  std::string ihdr;
  be32(ihdr, w);
  be32(ihdr, h);
  ihdr += std::string("\x08\x00\x00\x00\x00", 5);  // depth 8, grayscale, deflate, no filter, no interlace
  pngChunk(png, "IHDR", ihdr);
  pngChunk(png, "IDAT", zlib);
  pngChunk(png, "IEND", "");
  return png;
}

// Stored-entry ZIP, as test/performance_repair builds its EPUBs.
std::vector<uint8_t> zip(const std::vector<std::pair<std::string, std::string>>& files) {
  std::vector<uint8_t> bytes, central;
  for (const auto& [name, text] : files) {
    std::vector<uint8_t> deflated;
    size_t offset = 0;
    do {
      const uint16_t count = std::min<size_t>(60000, text.size() - offset);
      deflated.push_back(offset + count == text.size() ? 1 : 0);
      le16(deflated, count);
      le16(deflated, ~count);
      deflated.insert(deflated.end(), text.begin() + offset, text.begin() + offset + count);
      offset += count;
    } while (offset < text.size());
    const uint32_t local = bytes.size();
    le32(bytes, 0x04034B50);
    le16(bytes, 20); le16(bytes, 0); le16(bytes, 8); le32(bytes, 0);
    le32(bytes, crc32(text)); le32(bytes, deflated.size()); le32(bytes, text.size());
    le16(bytes, name.size()); le16(bytes, 0);
    bytes.insert(bytes.end(), name.begin(), name.end());
    bytes.insert(bytes.end(), deflated.begin(), deflated.end());
    le32(central, 0x02014B50);
    le16(central, 20); le16(central, 20); le16(central, 0); le16(central, 8); le32(central, 0);
    le32(central, crc32(text)); le32(central, deflated.size()); le32(central, text.size());
    le16(central, name.size()); le16(central, 0); le16(central, 0); le16(central, 0);
    le16(central, 0); le32(central, 0); le32(central, local);
    central.insert(central.end(), name.begin(), name.end());
  }
  const uint32_t centralOffset = bytes.size();
  bytes.insert(bytes.end(), central.begin(), central.end());
  le32(bytes, 0x06054B50); le16(bytes, 0); le16(bytes, 0);
  le16(bytes, files.size()); le16(bytes, files.size());
  le32(bytes, central.size()); le32(bytes, centralOffset); le16(bytes, 0);
  return bytes;
}

std::vector<uint8_t> epubWithCover(const std::string& href, const std::string& mediaType, const std::string& image) {
  return zip({
      {"META-INF/container.xml", "<container><rootfiles><rootfile full-path=\"content.opf\" "
                                 "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
      {"content.opf",
       "<package xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><metadata><dc:title>Cover</dc:title>"
       "<meta name=\"cover\" content=\"img\"/></metadata><manifest>"
       "<item id=\"c\" href=\"chapter.xhtml\" media-type=\"application/xhtml+xml\"/>"
       "<item id=\"img\" href=\"" + href + "\" media-type=\"" + mediaType + "\"/></manifest>"
       "<spine><itemref idref=\"c\"/></spine></package>"},
      {"chapter.xhtml", "<html><body>hello</body></html>"},
      {href, image}});
}

struct BmpInfo {
  uint32_t fileSize = 0, dataOffset = 0;
  int32_t width = 0, height = 0;
  uint16_t bpp = 0;
  std::vector<uint8_t> bytes;
  uint32_t u32(size_t at) const {
    return bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16 | static_cast<uint32_t>(bytes[at + 3]) << 24;
  }
};
BmpInfo readBmp(const std::string& path) {
  BmpInfo info;
  info.bytes = HalStorage::readTestFile(path);
  if (info.bytes.size() < 70) return info;
  info.fileSize = info.u32(2);
  info.dataOffset = info.u32(10);
  info.width = static_cast<int32_t>(info.u32(18));
  info.height = static_cast<int32_t>(info.u32(22));
  info.bpp = info.bytes[28] | info.bytes[29] << 8;
  return info;
}

class PanelCover : public testing::Test {
 protected:
  void SetUp() override {
    HalStorage::resetTestFiles();
    jpeg = JpegCall{};
  }
  static std::unique_ptr<Epub> open(const std::vector<uint8_t>& epub) {
    HalStorage::registerTestFile("/book.epub", epub);
    auto book = std::make_unique<Epub>("/book.epub", "/.crosspoint");
    EXPECT_TRUE(book->loadMetadataOnly());
    book->setupCacheDir();
    return book;
  }
};

// --- quantizer ------------------------------------------------------------------------------------

TEST(PanelGrayLevels, OnlyStrictlyIncreasingLevelsAreUsedOtherwiseEvenSpacing) {
  EXPECT_TRUE(panelGrayLevelsValid(X4C));
  EXPECT_TRUE(panelGrayLevelsValid(EVEN));
  const uint8_t flat[4] = {0, 85, 85, 255}, reversed[4] = {255, 170, 85, 0}, zero[4] = {};
  for (const uint8_t* bad : {flat, reversed, zero, static_cast<const uint8_t*>(nullptr)}) {
    EXPECT_FALSE(panelGrayLevelsValid(bad));
    uint8_t out[4] = {9, 9, 9, 9};
    sanitizePanelGrayLevels(bad, out);
    EXPECT_EQ(0, std::memcmp(out, EVEN, 4));
  }
  uint8_t out[4];
  sanitizePanelGrayLevels(X4PRO, out);
  EXPECT_EQ(0, std::memcmp(out, X4PRO, 4));
}

TEST(PanelGrayLevels, QuantizesAtAdjacentMidpointsWithTiesToTheLighterLevel) {
  struct Case {
    const uint8_t* levels;
    int value;
    uint8_t level;
  };
  const Case cases[] = {
      // Even (X3 and simulator): midpoints 42.5, 127.5, 212.5.
      {EVEN, 0, 0}, {EVEN, 42, 0}, {EVEN, 43, 1}, {EVEN, 127, 1}, {EVEN, 128, 2}, {EVEN, 212, 2}, {EVEN, 213, 3},
      {EVEN, 255, 3},
      // X4C: midpoints 21.5, 84, 190 (84 and 190 are exact ties).
      {X4C, 21, 0}, {X4C, 22, 1}, {X4C, 83, 1}, {X4C, 84, 2}, {X4C, 189, 2}, {X4C, 190, 3}, {X4C, 255, 3},
      // A non-default panel: midpoints 30, 119.5, 217.
      {X4PRO, 29, 0}, {X4PRO, 30, 1}, {X4PRO, 119, 1}, {X4PRO, 120, 2}, {X4PRO, 216, 2}, {X4PRO, 217, 3},
  };
  for (const auto& c : cases) {
    int actual = -1;
    EXPECT_EQ(quantizeToPanelLevel(c.value, c.levels, actual), c.level) << "value " << c.value;
    EXPECT_EQ(actual, c.levels[c.level]) << "value " << c.value;
  }
}

// --- ditherer -------------------------------------------------------------------------------------

TEST(PanelAtkinson, ExactPanelLevelsCarryNoError) {
  AtkinsonDitherer d(16, X4C);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 16; ++x) EXPECT_EQ(d.processPixel(X4C[x % 4], x), x % 4) << x << "," << y;
    d.nextRow();
  }
}

TEST(PanelAtkinson, DiffusesTheErrorAgainstTheActualLevel) {
  // 100 -> light gray (125): error (100 - 125) >> 3 = -4 to the right. Against the even 170 it would
  // be -9, and against the legacy 80 it would be +2.
  AtkinsonDitherer tie(4, X4C);
  EXPECT_EQ(tie.processPixel(100, 0), 2);
  EXPECT_EQ(tie.processPixel(88, 1), 2) << "88 - 4 = 84, the 43/125 midpoint";
  AtkinsonDitherer below(4, X4C);
  EXPECT_EQ(below.processPixel(100, 0), 2);
  EXPECT_EQ(below.processPixel(87, 1), 1) << "87 - 4 = 83";
}

TEST(PanelAtkinson, FlatFieldsDitherOnlyBetweenTheTwoBracketingLevels) {
  // Diffusing against the actual level keeps every flat gray between its two neighbouring panel
  // levels (Atkinson's 75% diffusion may settle on one of them). Against another level set the
  // carried error would push pixels past the bracket.
  constexpr int W = 64, H = 64;
  for (const uint8_t* levels : {EVEN, X4C, X4PRO}) {
    for (int gray = 0; gray <= 255; ++gray) {
      int lo = 0;
      while (lo < 3 && levels[lo + 1] <= gray) ++lo;
      const int hi = levels[lo] == gray ? lo : lo + 1;
      AtkinsonDitherer d(W, levels);
      long sum = 0;
      int used = 0;
      for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
          const uint8_t level = d.processPixel(gray, x);
          used |= 1 << level;
          sum += levels[level];
        }
        d.nextRow();
      }
      EXPECT_EQ(used & ~((1 << lo) | (1 << hi)), 0) << "gray " << gray << " dark " << int(levels[1]);
      const double mean = static_cast<double>(sum) / (W * H);
      EXPECT_GE(mean, levels[lo]);
      EXPECT_LE(mean, levels[hi]);
      if (gray == levels[lo]) EXPECT_EQ(used, 1 << lo) << "an exact level stays solid";
    }
  }
}

TEST(PanelAtkinson, InvalidLevelsFallBackToEvenSpacing) {
  const uint8_t bad[4] = {0, 200, 100, 255};
  AtkinsonDitherer panel(4, bad), even(4, EVEN);
  for (int x = 0; x < 4; ++x) EXPECT_EQ(panel.processPixel(60 * x, x), even.processPixel(60 * x, x));
}

TEST(LegacyAtkinson, KeepsItsTunedThresholds) {
  // The cover filters, thumbnails (2-bit), reader BMPs and rollback keep these exact cuts.
  const std::pair<int, uint8_t> cases[] = {{29, 0}, {30, 1}, {49, 1}, {50, 2}, {139, 2}, {140, 3}};
  for (const auto& [gray, level] : cases) {
    AtkinsonDitherer legacy(4);
    EXPECT_EQ(legacy.processPixel(gray, 0), level) << gray;
  }
  AtkinsonDitherer legacy(4);
  EXPECT_EQ(legacy.processPixel(100, 0), 2);
  EXPECT_EQ(legacy.processPixel(48, 1), 2) << "error (100 - 80) >> 3 = +2 against the legacy value";
}

// --- cache names ----------------------------------------------------------------------------------

TEST(PanelCoverPath, VersionedPerCropSizeAndLevelsBesideTheLegacyCover) {
  const Epub book("/books/a.epub", "/.crosspoint");
  const std::string dir = book.getCachePath();
  EXPECT_EQ(book.getPanelCoverBmpPath(true, 480, 800, X4C), dir + "/cover_p1_crop_480x800_002b7dff.bmp");
  EXPECT_EQ(book.getPanelCoverBmpPath(false, 480, 800, X4C), dir + "/cover_p1_fit_480x800_002b7dff.bmp");
  EXPECT_EQ(book.getPanelCoverBmpPath(true, 480, 800, EVEN), dir + "/cover_p1_crop_480x800_0055aaff.bmp");
  EXPECT_EQ(book.getPanelCoverBmpPath(true, 528, 792, EVEN), dir + "/cover_p1_crop_528x792_0055aaff.bmp");
  EXPECT_EQ(book.getCoverBmpPath(false), dir + "/cover.bmp");
  EXPECT_EQ(book.getCoverBmpPath(true), dir + "/cover_crop.bmp");
}

// --- PNG end to end -------------------------------------------------------------------------------

TEST_F(PanelCover, PngExactLevelsWriteTheirIndicesUnderTheNativePalette) {
  std::vector<uint8_t> pixels;
  for (int i = 0; i < 16; ++i) pixels.push_back(X4C[i % 4]);
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(8, 2, pixels)));
  const std::string legacy = book->getCoverBmpPath(false);
  HalStorage::registerTestFile(legacy, {'o', 'l', 'd'});

  ASSERT_TRUE(book->generatePanelCoverBmp(false, 8, 2, X4C));
  const std::string path = book->getPanelCoverBmpPath(false, 8, 2, X4C);
  const auto bmp = readBmp(path);
  EXPECT_EQ(bmp.width, 8);
  EXPECT_EQ(bmp.height, -2) << "top-down";
  EXPECT_EQ(bmp.bpp, 2);
  EXPECT_EQ(bmp.dataOffset, 70u);
  EXPECT_EQ(bmp.fileSize, bmp.bytes.size());
  const uint8_t palette[16] = {0, 0, 0, 0, 0x55, 0x55, 0x55, 0, 0xAA, 0xAA, 0xAA, 0, 0xFF, 0xFF, 0xFF, 0};
  EXPECT_EQ(0, std::memcmp(bmp.bytes.data() + 54, palette, 16)) << "native palette, not the panel levels";
  const std::vector<uint8_t> rows = {0x1B, 0x1B, 0, 0, 0x1B, 0x1B, 0, 0};
  EXPECT_EQ(std::vector<uint8_t>(bmp.bytes.begin() + 70, bmp.bytes.end()), rows);

  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCachePath() + "/.cover.png"));
  EXPECT_EQ(HalStorage::readTestFile(legacy), (std::vector<uint8_t>{'o', 'l', 'd'})) << "legacy cover untouched";
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCoverBmpPath(true)));
}

TEST_F(PanelCover, CropAndFitAreSizedAndCachedSeparately) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(4, 8, std::vector<uint8_t>(32, 255))));
  ASSERT_TRUE(book->generatePanelCoverBmp(false, 8, 8, X4C));
  ASSERT_TRUE(book->generatePanelCoverBmp(true, 8, 8, X4C));
  const auto fit = readBmp(book->getPanelCoverBmpPath(false, 8, 8, X4C));
  const auto crop = readBmp(book->getPanelCoverBmpPath(true, 8, 8, X4C));
  EXPECT_EQ(std::make_pair(fit.width, fit.height), std::make_pair(4, -8)) << "contained in the box";
  EXPECT_EQ(std::make_pair(crop.width, crop.height), std::make_pair(8, -16)) << "fills the box";
}

TEST_F(PanelCover, EachPanelKeepsItsOwnCoverAndAnExistingOneIsReused) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(4, 4, std::vector<uint8_t>(16, 100))));
  ASSERT_TRUE(book->generatePanelCoverBmp(true, 4, 4, X4C));
  ASSERT_TRUE(book->generatePanelCoverBmp(true, 4, 4, EVEN));
  const std::string x4c = book->getPanelCoverBmpPath(true, 4, 4, X4C);
  const std::string even = book->getPanelCoverBmpPath(true, 4, 4, EVEN);
  ASSERT_NE(x4c, even);
  EXPECT_NE(readBmp(x4c).bytes, readBmp(even).bytes) << "100 is light gray on X4C, mostly dark gray on even";

  const auto before = HalStorage::readTestFile(x4c);
  ASSERT_TRUE(book->generatePanelCoverBmp(true, 4, 4, X4C));
  EXPECT_EQ(HalStorage::writeOpenAttempts(x4c + ".tmp"), 1u) << "no second decode";
  EXPECT_EQ(HalStorage::readTestFile(x4c), before);
}

TEST_F(PanelCover, AStaleTempFileFromAnInterruptedRunIsReplaced) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(4, 4, std::vector<uint8_t>(16, 0))));
  const std::string path = book->getPanelCoverBmpPath(true, 4, 4, X4C);
  HalStorage::registerTestFile(path + ".tmp", std::vector<uint8_t>(500, 0xEE));
  ASSERT_TRUE(book->generatePanelCoverBmp(true, 4, 4, X4C));
  EXPECT_EQ(readBmp(path).fileSize, readBmp(path).bytes.size());
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
}

TEST_F(PanelCover, ShortWriteLeavesNoPartialCover) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 90))));
  const std::string path = book->getPanelCoverBmpPath(true, 16, 16, X4C);
  HalStorage::setWriteFailure(path + ".tmp", 80);
  EXPECT_FALSE(book->generatePanelCoverBmp(true, 16, 16, X4C));
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCachePath() + "/.cover.png"));
}

TEST_F(PanelCover, FailedCloseLeavesNoPartialCover) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(4, 4, std::vector<uint8_t>(16, 90))));
  const std::string path = book->getPanelCoverBmpPath(true, 4, 4, X4C);
  HalStorage::setCloseFailure(path + ".tmp", true);
  EXPECT_FALSE(book->generatePanelCoverBmp(true, 4, 4, X4C));
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
}

TEST_F(PanelCover, TruncatedPngLeavesNoPartialCover) {
  const auto book =
      open(epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 90), 0.5)));
  const std::string path = book->getPanelCoverBmpPath(true, 16, 16, X4C);
  EXPECT_FALSE(book->generatePanelCoverBmp(true, 16, 16, X4C));
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
}

TEST_F(PanelCover, BadTargetsAndMissingCoversWriteNothing) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(4, 4, std::vector<uint8_t>(16, 90))));
  EXPECT_FALSE(book->generatePanelCoverBmp(true, 0, 800, X4C));
  EXPECT_FALSE(book->generatePanelCoverBmp(true, 480, -1, X4C));
  const auto gif = open(epubWithCover("cover.gif", "image/gif", "GIF89a"));
  EXPECT_FALSE(gif->generatePanelCoverBmp(true, 4, 4, X4C));
  EXPECT_FALSE(HalStorage::hasTestFile(gif->getPanelCoverBmpPath(true, 4, 4, X4C)));
  const Epub unloaded("/book.epub", "/.crosspoint");
  EXPECT_FALSE(unloaded.generatePanelCoverBmp(true, 4, 4, X4C));
}

// --- JPEG -----------------------------------------------------------------------------------------

TEST_F(PanelCover, JpegCoversUseThePanelJpegConverterAndFailuresLeaveNothing) {
  const auto book = open(epubWithCover("images/cover.jpeg", "image/jpeg", "\xFF\xD8 not decoded on the host"));
  const std::string path = book->getPanelCoverBmpPath(false, 480, 800, X4PRO);
  jpeg.result = false;
  EXPECT_FALSE(book->generatePanelCoverBmp(false, 480, 800, X4PRO));
  EXPECT_EQ(jpeg.calls, 1);
  EXPECT_EQ(std::make_pair(jpeg.width, jpeg.height), std::make_pair(480, 800));
  EXPECT_FALSE(jpeg.crop);
  EXPECT_EQ(0, std::memcmp(jpeg.levels, X4PRO, 4));
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCachePath() + "/.cover.jpg"));

  jpeg.result = true;
  EXPECT_TRUE(book->generatePanelCoverBmp(false, 480, 800, X4PRO));
  EXPECT_TRUE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCoverBmpPath(false)));
}

TEST(PanelCoverWiring, JpegConverterDithersToThePanelLevelsOnlyWhenAsked) {
  const std::string jpg = source("/lib/JpegToBmpConverter/JpegToBmpConverter.cpp");
  EXPECT_NE(jpg.find("makeUniqueNoThrow<AtkinsonDitherer>(outWidth, panelLevels)"), std::string::npos);
  EXPECT_NE(jpg.find("jpegFileToBmpStreamInternal(jpegFile, bmpOut, targetWidth, targetHeight, false, crop, "
                     "panelLevels)"),
            std::string::npos);
  EXPECT_NE(jpg.find("return jpegFileToBmpStreamInternal(jpegFile, bmpOut, targetWidth, targetHeight, false, crop);"),
            std::string::npos)
      << "the legacy full-screen cover keeps its tuning";
  const std::string png = source("/lib/PngToBmpConverter/PngToBmpConverter.cpp");
  EXPECT_NE(png.find("return pngFileToBmpStreamInternal(pngFile, bmpOut, targetWidth, targetHeight, false, crop);"),
            std::string::npos);
}

TEST(PanelCoverWiring, OnlyUnfilteredEpubSleepCoversOptInAndX4cLevelsComeFromTheDriver) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const auto gate = sleep.find(
      "SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER &&\n"
      "        renderPanelCoverSleepScreen(lastEpub, cropped)");
  ASSERT_NE(gate, std::string::npos);
  EXPECT_LT(sleep.find("lastEpub.load(true, true)"), gate);
  EXPECT_LT(gate, sleep.find("lastEpub.generateCoverBmp(cropped)")) << "legacy fallback follows";
  EXPECT_NE(sleep.find("lastXtc.generateCoverBmp()"), std::string::npos);
  EXPECT_NE(sleep.find("lastTxt.generateCoverBmp()"), std::string::npos);
  const auto levels = sleep.find("void sleepCoverPanelLevels(");
  ASSERT_NE(levels, std::string::npos);
  const auto body = sleep.substr(levels, sleep.find("}  // namespace", levels) - levels);
  EXPECT_NE(body.find("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C\n  display.imageGrayLevels(reported);"),
            std::string::npos);
  EXPECT_NE(body.find("sanitizePanelGrayLevels(reported, levels)"), std::string::npos);

  const std::string hal = source("/lib/hal/HalDisplay.cpp");
  EXPECT_NE(hal.find("void HalDisplay::imageGrayLevels(uint8_t levels[4]) const { "
                     "einkDisplay.imageGrayLevels(levels); }"),
            std::string::npos);
}

TEST(PanelCoverWiring, ThePanelCoverLogsTheCommonCoverDiagnosticOnlyOnceItCanRender) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const auto start = sleep.find("bool SleepActivity::renderPanelCoverSleepScreen(");
  ASSERT_NE(start, std::string::npos);
  const auto panel = sleep.substr(start, sleep.find("\n}\n", start) - start);
  const auto open = panel.find("if (!Storage.openFileForRead(\"SLP\", path, file)) return false;");
  const auto parse = panel.find("if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;");
  const auto common = panel.find("LOG_DBG(\"SLP\", \"Rendering sleep cover: %s\", path.c_str());");
  const auto specific = panel.find("LOG_DBG(\"SLP\", \"Rendering panel sleep cover: %s\", path.c_str());");
  const auto render = panel.find("renderBitmapSleepScreen(bitmap);");
  ASSERT_NE(open, std::string::npos);
  ASSERT_NE(parse, std::string::npos);
  ASSERT_NE(common, std::string::npos) << "the shared cover diagnostic the sleep smoke relies on";
  ASSERT_NE(specific, std::string::npos);
  EXPECT_LT(open, parse);
  EXPECT_LT(parse, common);
  EXPECT_LT(common, render);
  EXPECT_LT(specific, render);
  // The legacy cover path keeps its own copy.
  EXPECT_NE(sleep.find("LOG_DBG(\"SLP\", \"Rendering sleep cover: %s\", coverBmpPath.c_str());"), std::string::npos);
}

}  // namespace
