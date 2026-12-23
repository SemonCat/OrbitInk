// X3 EPUB sleep cover, part 2: the Contrast tone and ditherer (lib/GfxRenderer/BitmapHelpers.h), the
// 1-bit Contrast cover through the real PNG converter and Epub's atomic cover cache, and the X3
// sleep frame cache (src/util/SleepCoverFrame.cpp), all on the in-memory HalStorage. The JPEG
// converter is the recorder in SleepCoverPanelTest.cpp (JpegRecorder.h). SleepActivity's wiring,
// which needs the renderer and the panel, is checked against the source as the panel tests do.
#include <gtest/gtest.h>

#include <BitmapHelpers.h>
#include <Epub.h>
#include <HalStorage.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "JpegRecorder.h"
#include "util/SleepCoverFrame.h"

namespace {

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

// --- Contrast tone ---------------------------------------------------------------------------------

TEST(ContrastTone, MonotonicWithSolidEndpointsAndAGentleMiddle) {
  int previous = -1;
  for (int gray = 0; gray <= 255; ++gray) {
    const int level = CONTRAST_TONE.level[gray];
    EXPECT_EQ(level, contrastToneLevel(gray));
    EXPECT_GE(level, previous) << "monotonic at " << gray;
    previous = level;
    if (gray <= CONTRAST_BLACK_POINT) {
      EXPECT_EQ(level, 0) << gray;
    }
    if (gray >= CONTRAST_WHITE_POINT) {
      EXPECT_EQ(level, 255) << gray;
    }
    // Gentle: never more than 40 levels from the input, and every gray strictly between the
    // endpoints stays a gray (not clipped to black or white).
    EXPECT_LE(std::abs(level - gray), 40) << gray;
    if (gray > CONTRAST_BLACK_POINT + 4 && gray < CONTRAST_WHITE_POINT - 4) {
      EXPECT_GT(level, 0) << gray;
      EXPECT_LT(level, 255) << gray;
    }
  }
  EXPECT_EQ(CONTRAST_TONE.level[128], 128) << "the midpoint stays put";
  EXPECT_LT(CONTRAST_TONE.level[64], 64) << "shadows deepen";
  EXPECT_GT(CONTRAST_TONE.level[192], 192) << "highlights lift";
}

// Mean white fraction of a flat field through the Contrast ditherer.
double whiteFraction(const int gray, const int w = 64, const int h = 64) {
  ContrastDitherer d(w);
  EXPECT_TRUE(d.ok());
  std::vector<uint8_t> row((w + 7) / 8);
  long white = 0;
  for (int y = 0; y < h; ++y) {
    std::fill(row.begin(), row.end(), 0);
    for (int x = 0; x < w; ++x) d.setPixel(x, static_cast<uint8_t>(gray));
    d.finishRow(row.data());
    for (int x = 0; x < w; ++x) white += (row[x / 8] >> (7 - x % 8)) & 1;
  }
  return static_cast<double>(white) / (w * h);
}

TEST(ContrastDither, FlatFieldsKeepTheirToneAsDotDensityIncludingDeepShadows) {
  for (int gray = 0; gray <= 255; gray += 3) {
    const double expected = CONTRAST_TONE.level[gray] / 255.0;
    EXPECT_NEAR(whiteFraction(gray), expected, 0.02) << "gray " << gray;
  }
  EXPECT_EQ(whiteFraction(0), 0.0) << "black stays solid";
  EXPECT_EQ(whiteFraction(CONTRAST_BLACK_POINT), 0.0);
  EXPECT_EQ(whiteFraction(255), 1.0) << "white stays solid";
  EXPECT_EQ(whiteFraction(CONTRAST_WHITE_POINT), 1.0);
  EXPECT_GT(whiteFraction(48), 0.0) << "a dark gray keeps some white dots";
}

TEST(ContrastDither, SerpentineRowsAndPackedBitsStayInTheirColumns) {
  // A 9-pixel row (one bit past a byte): the bits beyond the width stay 0 and nothing is written
  // past (w + 7) / 8 bytes, on forward and reverse rows alike.
  ContrastDitherer d(9);
  ASSERT_TRUE(d.ok());
  for (int y = 0; y < 4; ++y) {
    uint8_t row[3] = {0, 0, 0xA5};
    for (int x = 0; x < 9; ++x) d.setPixel(x, 255);
    d.finishRow(row);
    EXPECT_EQ(row[0], 0xFF);
    EXPECT_EQ(row[1], 0x80) << "only column 8 in the second byte";
    EXPECT_EQ(row[2], 0xA5) << "untouched";
  }
  ContrastDitherer empty(0);
  uint8_t none = 0;
  empty.finishRow(&none);
  EXPECT_EQ(none, 0);
}

// The evidence for the reported "every gray turns black" Contrast cover: a dark synthetic ramp
// (0..120) and a full ramp, through the legacy path (2-bit Atkinson with the legacy cuts, drawn in
// BW where every level below white is black, GfxRenderer::drawBitmap) and the X3 Contrast path.
struct RampResult {
  std::vector<double> legacyBlack;  // per band
  std::vector<double> contrastBlack;
};
RampResult ramp(const int lo, const int hi, const int bands) {
  constexpr int W = 240, H = 96;
  AtkinsonDitherer legacy(W);
  ContrastDitherer contrast(W);
  std::vector<long> legacyBlack(bands), contrastBlack(bands), counts(bands);
  std::vector<uint8_t> row((W + 7) / 8);
  for (int y = 0; y < H; ++y) {
    std::fill(row.begin(), row.end(), 0);
    for (int x = 0; x < W; ++x) {
      const int gray = lo + (hi - lo) * x / (W - 1);
      const int band = x * bands / W;
      counts[band]++;
      legacyBlack[band] += legacy.processPixel(gray, x) < 3;
      contrast.setPixel(x, static_cast<uint8_t>(gray));
    }
    legacy.nextRow();
    contrast.finishRow(row.data());
    for (int x = 0; x < W; ++x) contrastBlack[x * bands / W] += ((row[x / 8] >> (7 - x % 8)) & 1) == 0;
  }
  RampResult r;
  for (int b = 0; b < bands; ++b) {
    r.legacyBlack.push_back(static_cast<double>(legacyBlack[b]) / counts[b]);
    r.contrastBlack.push_back(static_cast<double>(contrastBlack[b]) / counts[b]);
  }
  return r;
}

TEST(ContrastEvidence, ADarkRampKeepsItsStepsWhereTheLegacyFilterWasSolidBlack) {
  const RampResult dark = ramp(0, 120, 6);  // bands of 20 levels
  for (size_t b = 0; b < dark.legacyBlack.size(); ++b) {
    std::printf("dark ramp band %zu (%zu..%zu): legacy black %.3f, contrast black %.3f\n", b, b * 20, b * 20 + 20,
                dark.legacyBlack[b], dark.contrastBlack[b]);
    // Legacy: every level below white draws black in BW, and the cut to white is at 140, so the
    // whole dark ramp is solid black up to 100 and nearly so above it.
    if (b < 5) {
      EXPECT_EQ(dark.legacyBlack[b], 1.0) << "legacy band " << b;
    } else {
      EXPECT_GE(dark.legacyBlack[b], 0.8) << "legacy band " << b;
    }
    EXPECT_LE(dark.contrastBlack[b], dark.legacyBlack[b]) << "band " << b;
  }
  EXPECT_EQ(dark.contrastBlack[0], 1.0) << "the deepest band (0..20) stays black";
  for (size_t b = 2; b < dark.contrastBlack.size(); ++b) {
    EXPECT_LT(dark.contrastBlack[b], dark.contrastBlack[b - 1]) << "each darker step stays distinct, band " << b;
  }
  EXPECT_LT(dark.contrastBlack.back(), 0.85) << "100..120 shows as a dark gray, not black";

  const RampResult full = ramp(0, 255, 8);
  EXPECT_EQ(full.contrastBlack.front(), 1.0);
  EXPECT_EQ(full.contrastBlack.back(), 0.0) << "the white end stays white";
  for (size_t b = 1; b < full.contrastBlack.size(); ++b) {
    EXPECT_LE(full.contrastBlack[b], full.contrastBlack[b - 1]) << "monotonic, band " << b;
  }
  // Contrast, not the unfiltered look: the middle bands are pushed apart further than the input.
  EXPECT_GT(full.contrastBlack[2] - full.contrastBlack[5], (5.0 - 2.0) / 8.0);
}

// --- Contrast cover, end to end (PNG) ------------------------------------------------------------

class ContrastCover : public testing::Test {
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

TEST_F(ContrastCover, PathIsVersionedPerCropAndSizeBesideTheOtherCovers) {
  const Epub book("/books/a.epub", "/.crosspoint");
  const std::string dir = book.getCachePath();
  EXPECT_EQ(book.getContrastCoverBmpPath(true, 528, 792), dir + "/cover_c1_crop_528x792.bmp");
  EXPECT_EQ(book.getContrastCoverBmpPath(false, 528, 792), dir + "/cover_c1_fit_528x792.bmp");
  for (const std::string& other : {book.getCoverBmpPath(true), book.getCoverBmpPath(false),
                                   book.getPanelCoverBmpPath(true, 528, 792, EVEN)}) {
    EXPECT_NE(other, book.getContrastCoverBmpPath(true, 528, 792));
  }
}

TEST_F(ContrastCover, PngWritesAOneBitToneDitheredCoverAndLeavesTheOthersAlone) {
  // 16 x 4: a dark-to-light ramp, then solid black and solid white rows.
  std::vector<uint8_t> pixels;
  for (int x = 0; x < 16; ++x) pixels.push_back(static_cast<uint8_t>(x * 17));
  for (int x = 0; x < 16; ++x) pixels.push_back(static_cast<uint8_t>(x * 17));
  for (int x = 0; x < 16; ++x) pixels.push_back(0);
  for (int x = 0; x < 16; ++x) pixels.push_back(255);
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(16, 4, pixels)));
  const std::string legacy = book->getCoverBmpPath(true);
  HalStorage::registerTestFile(legacy, {'o', 'l', 'd'});

  ASSERT_TRUE(book->generateContrastCoverBmp(true, 16, 4));
  const std::string path = book->getContrastCoverBmpPath(true, 16, 4);
  const auto bmp = readBmp(path);
  EXPECT_EQ(bmp.width, 16);
  EXPECT_EQ(bmp.height, -4) << "top-down";
  EXPECT_EQ(bmp.bpp, 1);
  EXPECT_EQ(bmp.dataOffset, 62u);
  EXPECT_EQ(bmp.fileSize, bmp.bytes.size());
  const uint8_t palette[8] = {0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0};
  EXPECT_EQ(0, std::memcmp(bmp.bytes.data() + 54, palette, 8)) << "index 0 black, 1 white";
  const auto rowAt = [&](const int y) { return std::vector<uint8_t>(bmp.bytes.begin() + 62 + 4 * y, bmp.bytes.begin() + 64 + 4 * y); };
  EXPECT_EQ(rowAt(2), (std::vector<uint8_t>{0x00, 0x00})) << "black stays solid";
  EXPECT_EQ(rowAt(3), (std::vector<uint8_t>{0xFF, 0xFF})) << "white stays solid";
  EXPECT_EQ(rowAt(0)[0] & 0x80, 0) << "the ramp starts black";
  EXPECT_EQ(rowAt(0)[1] & 0x01, 1) << "and ends white";

  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCachePath() + "/.cover.png"));
  EXPECT_EQ(HalStorage::readTestFile(legacy), (std::vector<uint8_t>{'o', 'l', 'd'})) << "legacy cover untouched";
  EXPECT_FALSE(HalStorage::hasTestFile(book->getPanelCoverBmpPath(true, 16, 4, EVEN)));

  const auto before = HalStorage::readTestFile(path);
  ASSERT_TRUE(book->generateContrastCoverBmp(true, 16, 4));
  EXPECT_EQ(HalStorage::writeOpenAttempts(path + ".tmp"), 1u) << "an existing cover is reused, no second decode";
  EXPECT_EQ(HalStorage::readTestFile(path), before);
}

TEST_F(ContrastCover, CropAndFitAreSizedLikeThePanelCover) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(4, 8, std::vector<uint8_t>(32, 128))));
  ASSERT_TRUE(book->generateContrastCoverBmp(false, 8, 8));
  ASSERT_TRUE(book->generateContrastCoverBmp(true, 8, 8));
  const auto fit = readBmp(book->getContrastCoverBmpPath(false, 8, 8));
  const auto crop = readBmp(book->getContrastCoverBmpPath(true, 8, 8));
  EXPECT_EQ(std::make_pair(fit.width, fit.height), std::make_pair(4, -8)) << "contained in the box";
  EXPECT_EQ(std::make_pair(crop.width, crop.height), std::make_pair(8, -16)) << "fills the box";
}

TEST_F(ContrastCover, FailuresLeaveNoPartialCover) {
  const auto truncated =
      open(epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 90), 0.5)));
  const std::string path = truncated->getContrastCoverBmpPath(true, 16, 16);
  EXPECT_FALSE(truncated->generateContrastCoverBmp(true, 16, 16));
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));

  SetUp();
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 90))));
  HalStorage::setWriteFailure(path + ".tmp", 40);
  EXPECT_FALSE(book->generateContrastCoverBmp(true, 16, 16));
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
  EXPECT_FALSE(HalStorage::hasTestFile(book->getCachePath() + "/.cover.png"));

  EXPECT_FALSE(book->generateContrastCoverBmp(true, 0, 16));
  const Epub unloaded("/book.epub", "/.crosspoint");
  EXPECT_FALSE(unloaded.generateContrastCoverBmp(true, 4, 4));
}

TEST_F(ContrastCover, JpegCoversUseTheContrastJpegConverter) {
  const auto book = open(epubWithCover("images/cover.jpg", "image/jpeg", "\xFF\xD8 not decoded on the host"));
  const std::string path = book->getContrastCoverBmpPath(true, 528, 792);
  jpeg.result = false;
  EXPECT_FALSE(book->generateContrastCoverBmp(true, 528, 792));
  EXPECT_EQ(jpeg.contrastCalls, 1);
  EXPECT_EQ(jpeg.calls, 0) << "not the panel converter";
  EXPECT_EQ(std::make_pair(jpeg.width, jpeg.height), std::make_pair(528, 792));
  EXPECT_TRUE(jpeg.crop);
  EXPECT_FALSE(HalStorage::hasTestFile(path));
  EXPECT_FALSE(HalStorage::hasTestFile(path + ".tmp"));
  jpeg.result = true;
  EXPECT_TRUE(book->generateContrastCoverBmp(true, 528, 792));
  EXPECT_TRUE(HalStorage::hasTestFile(path));
}

// --- the X3 sleep frame cache -------------------------------------------------------------------

using sleep_frame::Kind;
using sleep_frame::Spec;
using sleep_frame::State;

Spec x3Spec(const Kind kind, const bool crop, const uint32_t bookSize = 123456) {
  Spec s;
  s.kind = kind;
  s.crop = crop;
  s.planes = sleep_frame::planesFor(kind);
  s.planeBytes = 792 * 528 / 8;  // the X3 framebuffer
  s.panelWidth = 792;
  s.panelHeight = 528;
  s.bookSize = bookSize;
  s.bookDigest = 0x5EED1234;
  s.sourceTag = sleep_frame::sourceTag("/.crosspoint/epub_1/cover_c1_fit_528x792.bmp");
  return s;
}

std::vector<uint8_t> plane(const uint32_t bytes, const uint8_t seed) {
  std::vector<uint8_t> p(bytes);
  for (uint32_t i = 0; i < bytes; ++i) p[i] = static_cast<uint8_t>(i * 31 + seed);
  return p;
}

const std::string FRAME = "/.crosspoint/epub_1/sleep_frame_panel_crop.bin";

bool writeFrame(const std::string& path, const Spec& spec, std::vector<std::vector<uint8_t>>* out = nullptr) {
  sleep_frame::Writer w;
  if (!w.begin(path, spec)) return false;
  for (uint8_t i = 0; i < spec.planes; ++i) {
    const auto p = plane(spec.planeBytes, static_cast<uint8_t>(i * 50 + 1));
    if (out) out->push_back(p);
    w.addPlane(p.data(), true);
  }
  return w.commit();
}

TEST(SleepFrame, Crc32IsZlibsCrc) {
  const char* check = "123456789";
  EXPECT_EQ(sleep_frame::crc32Update(0, reinterpret_cast<const uint8_t*>(check), 9), 0xCBF43926u);
  EXPECT_EQ(sleep_frame::crc32Update(sleep_frame::crc32Update(0, reinterpret_cast<const uint8_t*>(check), 4),
                                     reinterpret_cast<const uint8_t*>(check) + 4, 5),
            0xCBF43926u)
      << "incremental";
  EXPECT_EQ(sleep_frame::crc32Update(0, nullptr, 0), 0u);
}

TEST(SleepFrame, TrailerRoundTripsAndAnyDamagedByteIsRejected) {
  const Spec spec = x3Spec(Kind::Panel, true);
  const uint32_t crc[3] = {0x11111111, 0x22222222, 0x33333333};
  uint8_t raw[sleep_frame::TRAILER_BYTES];
  sleep_frame::encodeTrailer(spec, crc, raw);
  sleep_frame::Trailer t;
  ASSERT_TRUE(sleep_frame::decodeTrailer(raw, t));
  EXPECT_EQ(t.version, sleep_frame::VERSION);
  EXPECT_EQ(t.spec.kind, Kind::Panel);
  EXPECT_TRUE(t.spec.crop);
  EXPECT_EQ(t.spec.planes, 3);
  EXPECT_EQ(t.spec.planeBytes, 52272u);
  EXPECT_EQ(t.spec.panelWidth, 792);
  EXPECT_EQ(t.spec.panelHeight, 528);
  EXPECT_EQ(t.spec.bookSize, 123456u);
  EXPECT_EQ(t.spec.bookDigest, 0x5EED1234u);
  EXPECT_EQ(t.version, 2) << "the digest is a new trailer layout";
  EXPECT_EQ(t.planeCrc[2], 0x33333333u);
  EXPECT_EQ(t.spec.orientation, 0);
  Spec turned = spec;
  turned.orientation = 3;
  sleep_frame::encodeTrailer(turned, crc, raw);
  ASSERT_TRUE(sleep_frame::decodeTrailer(raw, t));
  EXPECT_EQ(t.spec.orientation, 3);
  sleep_frame::encodeTrailer(spec, crc, raw);
  for (size_t i = 0; i < sleep_frame::TRAILER_BYTES; ++i) {
    uint8_t damaged[sleep_frame::TRAILER_BYTES];
    std::memcpy(damaged, raw, sizeof(raw));
    damaged[i] ^= 0x01;
    EXPECT_FALSE(sleep_frame::decodeTrailer(damaged, t)) << "byte " << i;
  }
}

TEST(SleepFrame, OnlyTheExactLayoutAndBookAreValid) {
  const Spec expected = x3Spec(Kind::Contrast, false);
  const uint32_t crc[3] = {7, 0, 0};
  const auto trailerFor = [&](const Spec& s, const uint8_t version = sleep_frame::VERSION) {
    uint8_t raw[sleep_frame::TRAILER_BYTES];
    sleep_frame::encodeTrailer(s, crc, raw);
    sleep_frame::Trailer t;
    EXPECT_TRUE(sleep_frame::decodeTrailer(raw, t));
    t.version = version;
    return t;
  };
  const uint64_t size = sleep_frame::fileBytes(expected);
  EXPECT_EQ(size, 52272u + sleep_frame::TRAILER_BYTES);
  EXPECT_EQ(sleep_frame::sourceTag("/a/b/cover_c1_fit_528x792.bmp"), sleep_frame::sourceTag("cover_c1_fit_528x792.bmp"))
      << "the file name, not the directory";
  EXPECT_NE(sleep_frame::sourceTag("cover_c1_fit_528x792.bmp"), sleep_frame::sourceTag("cover_p1_fit_528x792_0055aaff.bmp"));
  EXPECT_EQ(sleep_frame::classify(false, 0, false, {}, expected), State::Absent);
  EXPECT_EQ(sleep_frame::classify(true, size, true, trailerFor(expected), expected), State::Valid);
  EXPECT_EQ(sleep_frame::classify(true, size - 1, true, trailerFor(expected), expected), State::Invalid) << "torn";
  EXPECT_EQ(sleep_frame::classify(true, size + 1, true, trailerFor(expected), expected), State::Invalid);
  EXPECT_EQ(sleep_frame::classify(true, 0, false, {}, expected), State::Invalid) << "empty or unreadable";
  EXPECT_EQ(sleep_frame::classify(true, size, false, {}, expected), State::Invalid) << "trailer damaged";
  EXPECT_EQ(sleep_frame::classify(true, size, true, trailerFor(expected, 1), expected), State::Invalid)
      << "another format version";
  const auto differs = [&](auto edit) {
    Spec s = expected;
    edit(s);
    return sleep_frame::classify(true, size, true, trailerFor(s), expected);
  };
  EXPECT_EQ(differs([](Spec& s) { s.kind = Kind::Panel; }), State::Invalid);
  EXPECT_EQ(differs([](Spec& s) { s.crop = true; }), State::Invalid);
  EXPECT_EQ(differs([](Spec& s) { s.planeBytes = 48000; }), State::Invalid) << "another panel buffer";
  EXPECT_EQ(differs([](Spec& s) { s.panelWidth = 800; }), State::Invalid);
  EXPECT_EQ(differs([](Spec& s) { s.panelHeight = 480; }), State::Invalid);
  EXPECT_EQ(differs([](Spec& s) { s.orientation = 1; }), State::Invalid) << "drawn in another orientation";
  EXPECT_EQ(differs([](Spec& s) { s.sourceTag = sleep_frame::sourceTag("/x/cover_c2_fit_528x792.bmp"); }),
            State::Invalid)
      << "drawn from another cover format";
  EXPECT_EQ(differs([](Spec& s) { s.bookSize = 654321; }), State::OtherBook) << "another book at this path";
  EXPECT_EQ(differs([](Spec& s) { s.bookDigest = 0x5EED1235; }), State::OtherBook)
      << "another book of the same size at this path";
  Spec broken = expected;
  broken.planes = 0;
  EXPECT_EQ(sleep_frame::classify(true, size, true, trailerFor(expected), broken), State::Invalid);
}

TEST(SleepFrame, PathsAreDistinctPerKindAndCrop) {
  const std::string dir = "/.crosspoint/epub_1";
  EXPECT_EQ(sleep_frame::path(dir, Kind::Panel, true), dir + "/sleep_frame_panel_crop.bin");
  EXPECT_EQ(sleep_frame::path(dir, Kind::Panel, false), dir + "/sleep_frame_panel_fit.bin");
  EXPECT_EQ(sleep_frame::path(dir, Kind::Contrast, true), dir + "/sleep_frame_contrast_crop.bin");
  EXPECT_EQ(sleep_frame::path(dir, Kind::Contrast, false), dir + "/sleep_frame_contrast_fit.bin");
  EXPECT_EQ(sleep_frame::planesFor(Kind::Panel), 3);
  EXPECT_EQ(sleep_frame::planesFor(Kind::Contrast), 1);
}

class SleepFrameIo : public testing::Test {
 protected:
  void SetUp() override { HalStorage::resetTestFiles(); }
};

TEST_F(SleepFrameIo, AWrittenFrameReadsBackPlaneByPlaneIntoOneBuffer) {
  const Spec spec = x3Spec(Kind::Panel, true);
  std::vector<std::vector<uint8_t>> planes;
  ASSERT_TRUE(writeFrame(FRAME, spec, &planes));
  EXPECT_FALSE(HalStorage::hasTestFile(FRAME + ".tmp"));
  EXPECT_EQ(HalStorage::readTestFile(FRAME).size(), sleep_frame::fileBytes(spec));

  sleep_frame::Reader reader;
  ASSERT_EQ(reader.open(FRAME, spec), State::Valid);
  std::vector<uint8_t> framebuffer(spec.planeBytes, 0xEE);
  ASSERT_TRUE(reader.verifyAll(framebuffer.data()));
  EXPECT_EQ(framebuffer, planes[0]) << "the BW plane is left in the buffer";
  ASSERT_TRUE(reader.readPlane(1, framebuffer.data()));
  EXPECT_EQ(framebuffer, planes[1]);
  ASSERT_TRUE(reader.readPlane(2, framebuffer.data()));
  EXPECT_EQ(framebuffer, planes[2]);
  EXPECT_FALSE(reader.readPlane(3, framebuffer.data()));
  reader.close();
  EXPECT_EQ(HalStorage::readOpenAttempts(FRAME), 1u) << "one open for the whole sleep";
  EXPECT_EQ(HalStorage::unopenedHandleCalls(), 0u);
}

TEST_F(SleepFrameIo, ACorruptPlaneIsCaughtBeforeAnythingIsShown) {
  const Spec spec = x3Spec(Kind::Panel, false);
  for (const uint8_t damagedPlane : {0, 1, 2}) {
    HalStorage::resetTestFiles();
    ASSERT_TRUE(writeFrame(FRAME, spec));
    auto bytes = HalStorage::readTestFile(FRAME);
    bytes[damagedPlane * spec.planeBytes + 777] ^= 0x10;
    HalStorage::registerTestFile(FRAME, bytes);
    sleep_frame::Reader reader;
    ASSERT_EQ(reader.open(FRAME, spec), State::Valid) << "size and trailer still match";
    std::vector<uint8_t> framebuffer(spec.planeBytes);
    EXPECT_FALSE(reader.verifyAll(framebuffer.data())) << "plane " << int(damagedPlane);
  }
}

TEST_F(SleepFrameIo, TruncatedUnreadableOrForeignFramesAreNotValid) {
  const Spec spec = x3Spec(Kind::Contrast, true);
  sleep_frame::Reader reader;
  EXPECT_EQ(reader.open(FRAME, spec), State::Absent);
  ASSERT_TRUE(writeFrame(FRAME, spec));
  auto bytes = HalStorage::readTestFile(FRAME);
  HalStorage::registerTestFile(FRAME, std::vector<uint8_t>(bytes.begin(), bytes.end() - 1));
  EXPECT_EQ(reader.open(FRAME, spec), State::Invalid) << "truncated";
  HalStorage::registerTestFile(FRAME, {});
  EXPECT_EQ(reader.open(FRAME, spec), State::Invalid) << "empty";
  HalStorage::registerTestFile(FRAME, bytes);
  HalStorage::setReadFailure(FRAME, bytes.size() - 5);
  EXPECT_EQ(reader.open(FRAME, spec), State::Invalid) << "trailer unreadable";
  HalStorage::registerTestFile(FRAME, bytes);
  EXPECT_EQ(reader.open(FRAME, x3Spec(Kind::Contrast, true, 999)), State::OtherBook);
  EXPECT_EQ(reader.open(FRAME, x3Spec(Kind::Contrast, false)), State::Invalid) << "the other crop mode";
  EXPECT_EQ(reader.open(FRAME, x3Spec(Kind::Panel, true)), State::Invalid) << "another kind";
  EXPECT_EQ(reader.open(FRAME, spec), State::Valid);
  reader.close();
  EXPECT_EQ(HalStorage::unopenedHandleCalls(), 0u);
}

TEST_F(SleepFrameIo, OnlyACompleteDrawIsSavedAndNothingPartialIsLeft) {
  const Spec spec = x3Spec(Kind::Panel, true);
  const auto p = plane(spec.planeBytes, 3);
  const auto noFiles = [&] {
    EXPECT_FALSE(HalStorage::hasTestFile(FRAME));
    EXPECT_FALSE(HalStorage::hasTestFile(FRAME + ".tmp"));
  };
  {  // a draw that stopped short (a row read failed)
    sleep_frame::Writer w;
    ASSERT_TRUE(w.begin(FRAME, spec));
    w.addPlane(p.data(), true);
    w.addPlane(p.data(), false);
    w.addPlane(p.data(), true);
    EXPECT_FALSE(w.commit());
    noFiles();
  }
  {  // a plane missing (a 1-bit BMP drew no gray planes)
    sleep_frame::Writer w;
    ASSERT_TRUE(w.begin(FRAME, spec));
    w.addPlane(p.data(), true);
    EXPECT_FALSE(w.commit());
    noFiles();
  }
  {  // a short write
    HalStorage::setWriteFailure(FRAME + ".tmp", spec.planeBytes + 100);
    sleep_frame::Writer w;
    ASSERT_TRUE(w.begin(FRAME, spec));
    for (int i = 0; i < 3; ++i) w.addPlane(p.data(), true);
    EXPECT_FALSE(w.commit());
    noFiles();
    HalStorage::resetTestFiles();
  }
  {  // a failed close
    HalStorage::setCloseFailure(FRAME + ".tmp", true);
    sleep_frame::Writer w;
    ASSERT_TRUE(w.begin(FRAME, spec));
    for (int i = 0; i < 3; ++i) w.addPlane(p.data(), true);
    EXPECT_FALSE(w.commit());
    noFiles();
    HalStorage::resetTestFiles();
  }
  {  // abandoned (the sleep went another way): the destructor removes the .tmp
    sleep_frame::Writer w;
    ASSERT_TRUE(w.begin(FRAME, spec));
    w.addPlane(p.data(), true);
  }
  noFiles();
  {  // cannot open the .tmp file: nothing to save, nothing left
    HalStorage::failWriteOpen(FRAME + ".tmp");
    sleep_frame::Writer w;
    EXPECT_FALSE(w.begin(FRAME, spec));
    EXPECT_FALSE(w.active());
    EXPECT_FALSE(w.commit());
    noFiles();
  }
  EXPECT_EQ(HalStorage::unopenedHandleCalls(), 0u);
}

TEST_F(SleepFrameIo, AStaleTempAndAnOldFrameAreReplaced) {
  const Spec spec = x3Spec(Kind::Contrast, false);
  HalStorage::registerTestFile(FRAME + ".tmp", std::vector<uint8_t>(10, 0xEE));
  HalStorage::registerTestFile(FRAME, std::vector<uint8_t>(10, 0xDD));
  ASSERT_TRUE(writeFrame(FRAME, spec));
  EXPECT_FALSE(HalStorage::hasTestFile(FRAME + ".tmp"));
  sleep_frame::Reader reader;
  EXPECT_EQ(reader.open(FRAME, spec), State::Valid);
}

TEST(SleepFrame, NoPlaneBuffersOfItsOwn) {
  // Planes are read into and written from the framebuffer: neither side holds a plane.
  EXPECT_LT(sizeof(sleep_frame::Reader), 256u);
  EXPECT_LT(sizeof(sleep_frame::Writer), 256u);
}

// --- book identity --------------------------------------------------------------------------------

sleep_frame::BookId idOf(const std::vector<uint8_t>& bytes) {
  HalStorage::registerTestFile("/books/b.epub", bytes);
  sleep_frame::BookId id;
  EXPECT_TRUE(sleep_frame::bookIdentity("/books/b.epub", id));
  return id;
}

class BookIdentity : public testing::Test {
 protected:
  void SetUp() override { HalStorage::resetTestFiles(); }
};

TEST_F(BookIdentity, AnEqualLengthBookWithOtherCoverBytesIsAnotherBook) {
  // The review case: same path, same length, only the cover image bytes (and so its CRC) differ.
  const auto a = epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 40)));
  const auto b = epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 200)));
  ASSERT_EQ(a.size(), b.size());
  ASSERT_NE(a, b);
  const auto idA = idOf(a), idB = idOf(b);
  EXPECT_EQ(idA.size, idB.size);
  EXPECT_NE(idA, idB);
  EXPECT_EQ(idOf(a), idA) << "deterministic";
}

TEST_F(BookIdentity, OtherSizesCommentsAndTailsAreAllDistinctAndBounded) {
  const auto a = epubWithCover("cover.png", "image/png", grayPng(8, 8, std::vector<uint8_t>(64, 40)));
  auto commented = a;
  commented[commented.size() - 2] = 5;  // EOCD comment length 5
  for (const char c : {'h', 'e', 'l', 'l', 'o'}) commented.push_back(static_cast<uint8_t>(c));
  auto notZip = std::vector<uint8_t>(5000, 0x41);
  const auto idA = idOf(a), idC = idOf(commented), idN = idOf(notZip);
  EXPECT_NE(idA, idC);
  EXPECT_NE(idA.size, idC.size);
  notZip[4999] = 0x42;  // a non-ZIP still has an identity from its tail
  EXPECT_NE(idOf(notZip), idN);
  sleep_frame::BookId none;
  EXPECT_FALSE(sleep_frame::bookIdentity("/books/missing.epub", none));
  HalStorage::registerTestFile("/books/empty.epub", {});
  EXPECT_FALSE(sleep_frame::bookIdentity("/books/empty.epub", none));
}

TEST_F(BookIdentity, ALargeDirectoryIsReadInBoundedPiecesAndItsEndsCount) {
  // 1200 entries: a central directory of about 70 KB, more than CD_HASH_LIMIT.
  std::vector<std::pair<std::string, std::string>> files;
  for (int i = 0; i < 1200; ++i) files.push_back({"OEBPS/chapter" + std::to_string(i) + ".xhtml", "x" + std::to_string(i)});
  const auto big = zip(files);
  HalStorage::registerTestFile("/books/b.epub", big);
  sleep_frame::BookId id;
  ASSERT_TRUE(sleep_frame::bookIdentity("/books/b.epub", id));
  const size_t read = HalStorage::bytesRead("/books/b.epub");
  EXPECT_LE(read, sleep_frame::CD_HASH_LIMIT + 2 * sleep_frame::TAIL_PROBE + 256) << "bounded";
  // The first and the last entries are in the digest.
  auto firstChanged = files;
  firstChanged.front().second = "y0";
  auto lastChanged = files;
  lastChanged.back().second = "y1199";
  EXPECT_NE(idOf(zip(firstChanged)), id);
  EXPECT_NE(idOf(zip(lastChanged)), id);
}

TEST_F(BookIdentity, AnOrdinaryBookIsReadInAFewSmallPieces) {
  const auto a = epubWithCover("cover.png", "image/png", grayPng(64, 64, std::vector<uint8_t>(4096, 40)));
  HalStorage::registerTestFile("/books/b.epub", a);
  sleep_frame::BookId id;
  ASSERT_TRUE(sleep_frame::bookIdentity("/books/b.epub", id));
  EXPECT_LE(HalStorage::bytesRead("/books/b.epub"), sleep_frame::TAIL_PROBE + 1024u)
      << "the end record and a few hundred bytes of directory, no entry data";
}

TEST_F(BookIdentity, TheDirectoryRecordOfTheBookRoundTripsAndRejectsDamage) {
  const std::string dir = "/.crosspoint/epub_1";
  sleep_frame::BookId out;
  EXPECT_FALSE(sleep_frame::loadCoverBook(dir, out)) << "none recorded yet";
  const sleep_frame::BookId id{37882, 0xABCDEF01};
  ASSERT_TRUE(sleep_frame::saveCoverBook(dir, id));
  ASSERT_TRUE(sleep_frame::loadCoverBook(dir, out));
  EXPECT_EQ(out, id);
  EXPECT_FALSE(HalStorage::hasTestFile(sleep_frame::coverBookPath(dir) + ".tmp"));
  auto bytes = HalStorage::readTestFile(sleep_frame::coverBookPath(dir));
  for (size_t i = 0; i < bytes.size(); ++i) {
    auto damaged = bytes;
    damaged[i] ^= 0x01;
    HalStorage::registerTestFile(sleep_frame::coverBookPath(dir), damaged);
    EXPECT_FALSE(sleep_frame::loadCoverBook(dir, out)) << "byte " << i;
  }
  HalStorage::registerTestFile(sleep_frame::coverBookPath(dir), std::vector<uint8_t>(bytes.begin(), bytes.end() - 1));
  EXPECT_FALSE(sleep_frame::loadCoverBook(dir, out)) << "truncated";
  HalStorage::setWriteFailure(sleep_frame::coverBookPath(dir) + ".tmp", 4);
  EXPECT_FALSE(sleep_frame::saveCoverBook(dir, id)) << "a short write records nothing";
  EXPECT_FALSE(HalStorage::hasTestFile(sleep_frame::coverBookPath(dir) + ".tmp"));
}

TEST_F(SleepFrameIo, AFrameOfAnEqualLengthReplacementIsNotShown) {
  const auto a = epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 40)));
  const auto b = epubWithCover("cover.png", "image/png", grayPng(16, 16, std::vector<uint8_t>(256, 200)));
  Spec spec = x3Spec(Kind::Contrast, true);
  const auto idA = idOf(a);
  spec.bookSize = idA.size;
  spec.bookDigest = idA.digest;
  ASSERT_TRUE(writeFrame(FRAME, spec));
  const auto idB = idOf(b);
  Spec now = spec;
  now.bookSize = idB.size;
  now.bookDigest = idB.digest;
  sleep_frame::Reader reader;
  EXPECT_EQ(reader.open(FRAME, now), State::OtherBook);
  EXPECT_EQ(reader.open(FRAME, spec), State::Valid) << "the book it was drawn for still matches";
}

std::string body(const std::string& text, const char* signature) {
  const auto start = text.find(signature);
  if (start == std::string::npos) return {};
  return text.substr(start, text.find("\n}\n", start) - start);
}

// --- why a cover was not built (Epub::CoverBuildFailure) ----------------------------------------

std::vector<uint8_t> epubWithoutCover() {
  return zip({{"META-INF/container.xml", "<container><rootfiles><rootfile full-path=\"content.opf\" "
                                         "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
              {"content.opf",
               "<package xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><metadata><dc:title>No cover</dc:title>"
               "</metadata><manifest><item id=\"c\" href=\"chapter.xhtml\" media-type=\"application/xhtml+xml\"/>"
               "</manifest><spine><itemref idref=\"c\"/></spine></package>"},
              {"chapter.xhtml", "<html><body>hello</body></html>"}});
}

TEST_F(ContrastCover, ACorruptAnAbsentAndAnUnsupportedCoverAreTellApartFromCardTrouble) {
  using F = Epub::CoverBuildFailure;
  F why = F::None;
  // The review's 20-byte PNG.
  const std::string png = grayPng(16, 16, std::vector<uint8_t>(256, 90));
  auto corrupt = open(epubWithCover("cover.png", "image/png", png.substr(0, 20)));
  EXPECT_FALSE(corrupt->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::Decode);
  EXPECT_FALSE(corrupt->generatePanelCoverBmp(true, 16, 16, EVEN, &why));
  EXPECT_EQ(why, F::Decode);

  SetUp();
  auto none = open(epubWithoutCover());
  EXPECT_FALSE(none->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::NoSource);
  SetUp();
  auto gif = open(epubWithCover("cover.gif", "image/gif", "GIF89a"));
  EXPECT_FALSE(gif->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::NoSource) << "an unsupported format is no usable image";

  // Card trouble around a healthy image is never a property of the book.
  SetUp();
  auto healthy = open(epubWithCover("cover.png", "image/png", png));
  const std::string out = healthy->getContrastCoverBmpPath(true, 16, 16);
  HalStorage::setWriteFailure(out + ".tmp", 40);
  EXPECT_FALSE(healthy->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::Transient) << "short write";
  SetUp();
  healthy = open(epubWithCover("cover.png", "image/png", png));
  HalStorage::setCloseFailure(out + ".tmp", true);
  EXPECT_FALSE(healthy->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::Transient) << "failed close";
  SetUp();
  healthy = open(epubWithCover("cover.png", "image/png", png));
  HalStorage::failWriteOpen(healthy->getCachePath() + "/.cover.png");
  EXPECT_FALSE(healthy->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::Transient) << "the extraction file cannot be opened";
  SetUp();
  healthy = open(epubWithCover("cover.png", "image/png", png));
  HalStorage::setWriteFailure(healthy->getCachePath() + "/.cover.png", 10);
  EXPECT_FALSE(healthy->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::Transient) << "the extraction write fell short";
  const Epub unloaded("/book.epub", "/.crosspoint");
  EXPECT_FALSE(unloaded.generateContrastCoverBmp(true, 4, 4, &why));
  EXPECT_EQ(why, F::Transient) << "metadata not loaded";

  // And a healthy build reports None (an existing cover too).
  SetUp();
  healthy = open(epubWithCover("cover.png", "image/png", png));
  EXPECT_TRUE(healthy->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::None);
  EXPECT_TRUE(healthy->generateContrastCoverBmp(true, 16, 16, &why));
  EXPECT_EQ(why, F::None);
}

// --- cover misses (SleepCoverFrame.h CoverMiss) ----------------------------------------------------

using sleep_frame::CoverMiss;
using sleep_frame::MissReason;
using sleep_frame::MissStep;

TEST(CoverMissPolicy, NoImageIsSkippedAtOnceForThatBookOnly) {
  const sleep_frame::BookId book{37882, 1}, other{37882, 2};
  const CoverMiss none = sleep_frame::afterFailure(false, {}, book, MissReason::NoSource);
  CoverMiss next;
  EXPECT_EQ(sleep_frame::missStep(true, none, book, next), MissStep::Skip);
  for (int i = 0; i < 50; ++i) EXPECT_EQ(sleep_frame::missStep(true, next, book, next), MissStep::Skip);
  EXPECT_EQ(sleep_frame::missStep(true, none, other, next), MissStep::Build) << "another book at this path";
  EXPECT_EQ(sleep_frame::missStep(false, none, book, next), MissStep::Build) << "no record";
}

TEST(CoverMissPolicy, AnOversizeResultIsSkippedAtOnceForThatBookOnly) {
  const sleep_frame::BookId book{37882, 1}, other{37882, 2};
  const CoverMiss tall = sleep_frame::afterFailure(false, {}, book, MissReason::Oversize);
  EXPECT_EQ(tall.reason, MissReason::Oversize);
  CoverMiss next;
  for (int i = 0; i < 20; ++i) EXPECT_EQ(sleep_frame::missStep(true, tall, book, next), MissStep::Skip);
  EXPECT_EQ(next.skipped, tall.skipped) << "nothing to count: definitive";
  EXPECT_EQ(sleep_frame::missStep(true, tall, other, next), MissStep::Build) << "another book at this path";
}

TEST(CoverMissPolicy, DecodeFailuresAreTrustedOnlyAfterRepeatsAndAlwaysRetried) {
  const sleep_frame::BookId book{37882, 1};
  CoverMiss miss = sleep_frame::afterFailure(false, {}, book, MissReason::Decode);
  EXPECT_EQ(miss.failures, 1);
  CoverMiss next;
  EXPECT_EQ(sleep_frame::missStep(true, miss, book, next), MissStep::Build) << "one failure is not trusted";
  miss = sleep_frame::afterFailure(true, miss, book, MissReason::Decode);
  EXPECT_EQ(miss.failures, sleep_frame::DECODE_FAILURES_TRUSTED);
  // Then: skipped DECODE_RETRY_EVERY - 1 sleeps, retried on the next, and so on.
  int builds = 0, skips = 0;
  for (int sleep = 0; sleep < 4 * sleep_frame::DECODE_RETRY_EVERY; ++sleep) {
    if (sleep_frame::missStep(true, miss, book, next) == MissStep::Skip) {
      ++skips;
      miss = next;
    } else {
      ++builds;
      miss = sleep_frame::afterFailure(true, miss, book, MissReason::Decode);  // still fails
    }
  }
  EXPECT_EQ(builds, 4) << "one retry every " << int(sleep_frame::DECODE_RETRY_EVERY) << " sleeps";
  EXPECT_EQ(skips, 4 * (sleep_frame::DECODE_RETRY_EVERY - 1));
  // A different reason or book starts over.
  const auto restarted = sleep_frame::afterFailure(true, miss, {1, 2}, MissReason::Decode);
  EXPECT_EQ(restarted.failures, 1);
}

class CoverMissIo : public testing::Test {
 protected:
  void SetUp() override { HalStorage::resetTestFiles(); }
};

TEST_F(CoverMissIo, TheRecordRoundTripsAndAnyDamageMeansNoRecord) {
  const std::string cover = "/.crosspoint/epub_1/cover_c1_crop_528x792.bmp";
  CoverMiss out;
  EXPECT_FALSE(sleep_frame::loadMiss(cover, out));
  CoverMiss miss;
  miss.book = {37882, 0xABCD};
  miss.reason = MissReason::Decode;
  miss.failures = 3;
  miss.skipped = 5;
  ASSERT_TRUE(sleep_frame::saveMiss(cover, miss));
  EXPECT_EQ(sleep_frame::missPath(cover), cover + ".miss");
  ASSERT_TRUE(sleep_frame::loadMiss(cover, out));
  EXPECT_EQ(out.book, miss.book);
  EXPECT_EQ(out.reason, MissReason::Decode);
  EXPECT_EQ(out.failures, 3);
  EXPECT_EQ(out.skipped, 5);
  EXPECT_FALSE(HalStorage::hasTestFile(cover + ".miss.tmp"));
  const auto bytes = HalStorage::readTestFile(cover + ".miss");
  for (size_t i = 0; i < bytes.size(); ++i) {
    auto damaged = bytes;
    damaged[i] ^= 0x04;
    HalStorage::registerTestFile(cover + ".miss", damaged);
    EXPECT_FALSE(sleep_frame::loadMiss(cover, out)) << "byte " << i;
  }
  miss.reason = MissReason::Oversize;
  ASSERT_TRUE(sleep_frame::saveMiss(cover, miss));
  ASSERT_TRUE(sleep_frame::loadMiss(cover, out));
  EXPECT_EQ(out.reason, MissReason::Oversize);
  HalStorage::setWriteFailure(cover + ".miss.tmp", 6);
  EXPECT_FALSE(sleep_frame::saveMiss(cover, miss)) << "a short write records nothing";
  EXPECT_FALSE(HalStorage::hasTestFile(cover + ".miss.tmp"));
}

// Review P2 (tall.py): a very tall PNG under Crop + Contrast (80 x 1200 there; 20 x 300 here, the same
// 1:15 shape within one stored deflate block) converts to 528 x 7920, a complete BMP the cover box (8x
// overflow) and Bitmap's 3072 limit both reject. Only that proven result counts.
TEST_F(ContrastCover, AVeryTallCoverConvertsToACompleteBmpThatIsProvenOversize) {
  const auto book = open(epubWithCover("cover.png", "image/png", grayPng(20, 300, std::vector<uint8_t>(6000, 128))));
  Epub::CoverBuildFailure why = Epub::CoverBuildFailure::Transient;
  ASSERT_TRUE(book->generateContrastCoverBmp(true, 528, 792, &why));
  EXPECT_EQ(why, Epub::CoverBuildFailure::None) << "the converter succeeded";
  const std::string path = book->getContrastCoverBmpPath(true, 528, 792);
  const auto bmp = readBmp(path);
  EXPECT_EQ(std::make_pair(bmp.width, bmp.height), std::make_pair(528, -7920));
  const cover_thumb::Box box{528, 792, true};
  EXPECT_FALSE(cover_thumb::fitsBox(528, 7920, box));
  EXPECT_TRUE(sleep_frame::completeOversize(path, box));

  // Not proven: torn, missing, another file, or a BMP that fits.
  auto bytes = HalStorage::readTestFile(path);
  HalStorage::registerTestFile(path, std::vector<uint8_t>(bytes.begin(), bytes.end() - 1));
  EXPECT_FALSE(sleep_frame::completeOversize(path, box)) << "torn";
  HalStorage::registerTestFile(path, std::vector<uint8_t>(bytes.begin(), bytes.begin() + 40));
  EXPECT_FALSE(sleep_frame::completeOversize(path, box)) << "header cut";
  auto padded = bytes;
  padded.push_back(0);
  HalStorage::registerTestFile(path, padded);
  EXPECT_FALSE(sleep_frame::completeOversize(path, box)) << "not what the converter writes";
  auto notBmp = bytes;
  notBmp[0] = 'X';
  HalStorage::registerTestFile(path, notBmp);
  EXPECT_FALSE(sleep_frame::completeOversize(path, box)) << "not a BMP";
  EXPECT_FALSE(sleep_frame::completeOversize("/nope.bmp", box)) << "missing";
  HalStorage::registerTestFile(path, bytes);
  HalStorage::setReadFailure(path, 10);
  EXPECT_FALSE(sleep_frame::completeOversize(path, box)) << "unreadable";

  // An ordinary cover fits and is never oversize.
  SetUp();
  const auto normal = open(epubWithCover("cover.png", "image/png", grayPng(40, 60, std::vector<uint8_t>(2400, 128))));
  ASSERT_TRUE(normal->generateContrastCoverBmp(true, 528, 792));
  EXPECT_FALSE(sleep_frame::completeOversize(normal->getContrastCoverBmpPath(true, 528, 792), box));
  // Past Bitmap's width limit inside a box that would admit it: still oversize (Bitmap rejects it).
  const int wide = sleep_frame::BMP_MAX_WIDTH + 1, rows = 2;
  const uint32_t rowBytes = (wide + 31) / 32 * 4, size = 62 + rowBytes * rows;
  std::vector<uint8_t> header(size, 0);
  header[0] = 'B';
  header[1] = 'M';
  for (int i = 0; i < 4; ++i) {
    header[2 + i] = static_cast<uint8_t>(size >> (8 * i));
    header[10 + i] = static_cast<uint8_t>(62u >> (8 * i));
    header[18 + i] = static_cast<uint8_t>(static_cast<uint32_t>(wide) >> (8 * i));
    header[22 + i] = static_cast<uint8_t>(static_cast<uint32_t>(-rows) >> (8 * i));
  }
  header[28] = 1;
  HalStorage::registerTestFile("/wide.bmp", header);
  EXPECT_TRUE(sleep_frame::completeOversize("/wide.bmp", cover_thumb::Box{4000, 4000, false}));
  header[28] = 2;  // the same header claiming 2 bpp no longer matches its length
  HalStorage::registerTestFile("/wide.bmp", header);
  EXPECT_FALSE(sleep_frame::completeOversize("/wide.bmp", cover_thumb::Box{4000, 4000, false}));
}

TEST(X3SleepCoverWiring, AProvenOversizeCoverIsRecordedAndGoesToTheLegacyCoverWithoutRebuilds) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const std::string x3 = body(sleep, "SleepActivity::X3Cover SleepActivity::renderX3EpubCover(");
  ASSERT_FALSE(x3.empty());
  // Recorded only from this conversion's own, successful, complete output.
  const auto fresh = x3.find("const bool freshBuild = !Storage.exists(coverPath.c_str());");
  const auto built = x3.find("const bool built = contrast ? epub.generateContrastCoverBmp(cropped, width, height, &why)");
  const auto proven = x3.find("const bool oversize = freshBuild && built && why == Epub::CoverBuildFailure::None &&\n"
                              "                            coverState == cover_thumb::State::Invalid && "
                              "completeOversize(coverPath, box);");
  const auto record = x3.find("saveMiss(coverPath, afterFailure(missPresent, miss, book, MissReason::Oversize));");
  for (const auto at : {fresh, built, proven, record}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(fresh, built);
  EXPECT_LT(built, proven);
  EXPECT_LT(proven, record);
  EXPECT_NE(x3.find("return X3Cover::Fallback;", record), std::string::npos);
  EXPECT_LT(x3.find("return X3Cover::Fallback;", record), x3.find("why == Epub::CoverBuildFailure::NoSource", record))
      << "the legacy cover path, never the no-cover screen";
  // A recorded oversize skips the OPF and the rebuild and goes to the legacy cover path.
  const auto skip = x3.find("if (missStep(missPresent, miss, book, next) == MissStep::Skip) {");
  const auto oversizeSkip = x3.find("if (miss.reason == MissReason::Oversize) {", skip);
  const auto opf = x3.find("if (!epub.loadMetadataOnly()) {");
  ASSERT_NE(oversizeSkip, std::string::npos);
  EXPECT_LT(oversizeSkip, opf);
  EXPECT_LT(x3.find("return X3Cover::Fallback;", oversizeSkip), x3.find("return X3Cover::NoCover;", oversizeSkip));
  // The legacy path reuses its cached cover without the OPF (X3: this book's by then).
  EXPECT_NE(sleep.find("const bool legacyCached = x3Cover && Storage.exists(lastEpub.getCoverBmpPath(cropped).c_str());\n"
                       "    if (!legacyCached && !(x3Cover ? lastEpub.loadMetadataOnly() : lastEpub.load(true, true))) {"),
            std::string::npos);
  const std::string epub = source("/lib/Epub/Epub.cpp");
  const auto legacy = epub.find("bool Epub::generateCoverBmp(bool cropped) const {");
  ASSERT_NE(legacy, std::string::npos);
  EXPECT_LT(epub.find("if (Storage.exists(getCoverBmpPath(cropped).c_str())) {", legacy),
            epub.find("if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {", legacy))
      << "an existing legacy cover needs no metadata";
}

TEST(X3SleepCoverWiring, AKnownMissSkipsTheOpfTheDecodeAndTheLegacyCover) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const std::string x3 = body(sleep, "SleepActivity::X3Cover SleepActivity::renderX3EpubCover(");
  ASSERT_FALSE(x3.empty());
  const auto coverProbe = x3.find("auto coverState = cover_thumb::probe(coverPath, box);");
  const auto missRead = x3.find("const bool missPresent = loadMiss(coverPath, miss);");
  const auto skip = x3.find("if (missStep(missPresent, miss, book, next) == MissStep::Skip) {");
  const auto opf = x3.find("if (!epub.loadMetadataOnly()) {");
  const auto build = x3.find("epub.generateContrastCoverBmp(cropped, width, height, &why)");
  for (const auto at : {coverProbe, missRead, skip, opf, build}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(coverProbe, missRead) << "a valid cover never reads the record";
  EXPECT_LT(skip, opf) << "a recorded miss parses no OPF";
  EXPECT_LT(opf, build);
  const std::string skipped = x3.substr(skip, opf - skip);
  EXPECT_NE(skipped.find("return X3Cover::NoCover;"), std::string::npos) << "the configured no-cover screen";
  // After the build: no image or no decode goes to NoCover (no legacy decode), recorded; card trouble
  // keeps the legacy fallback and records nothing.
  const std::string after = x3.substr(build);
  const auto definitive = after.find("if (why == Epub::CoverBuildFailure::NoSource || why == Epub::CoverBuildFailure::Decode) {");
  ASSERT_NE(definitive, std::string::npos);
  const auto record = after.find("saveMiss(coverPath, afterFailure(missPresent, miss, book, reason));", definitive);
  const auto noCover = after.find("return X3Cover::NoCover;", definitive);
  const auto fallback = after.find("return X3Cover::Fallback;", definitive);
  ASSERT_NE(record, std::string::npos);
  ASSERT_NE(noCover, std::string::npos);
  ASSERT_NE(fallback, std::string::npos);
  EXPECT_LT(record, noCover);
  EXPECT_LT(noCover, fallback);
  EXPECT_NE(after.find("if (missPresent) Storage.remove(missPath(coverPath).c_str());"), std::string::npos)
      << "a cover that builds clears the record";
  // The book reset removes the X3 records with the covers.
  for (const char* gone : {"missPath(epub.getContrastCoverBmpPath(true, width, height))",
                           "missPath(epub.getContrastCoverBmpPath(false, width, height))",
                           "missPath(epub.getPanelCoverBmpPath(true, width, height, levels))",
                           "missPath(epub.getPanelCoverBmpPath(false, width, height, levels))"}) {
    EXPECT_NE(x3.find(gone), std::string::npos) << gone;
  }
  // The caller sends NoCover to the configured no-cover screen (Custom for Cover + Custom).
  EXPECT_NE(sleep.find("if (x3 == X3Cover::NoCover) return (this->*renderNoCoverSleepScreen)();"), std::string::npos);
  EXPECT_NE(sleep.find("case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):\n"
                       "      renderNoCoverSleepScreen = &SleepActivity::renderCustomSleepScreen;"),
            std::string::npos);
}

// --- SleepActivity wiring (needs the renderer and the panel; checked against the source) ----------


TEST(X3SleepCoverWiring, OnlyTheX3TakesTheFrameCacheAndTheLegacyCoverStaysTheFallback) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const auto x3 = sleep.find("const bool x3Cover = gpio.deviceIsX3();");
  const auto tried = sleep.find("const X3Cover x3 = renderX3EpubCover(lastEpub, cropped);");
  // The X3 now skips the OPF when its legacy cover is already cached (superseded line).
  const auto load = sleep.find("if (!legacyCached && !(x3Cover ? lastEpub.loadMetadataOnly() : lastEpub.load(true, true))) {");
  const auto panel = sleep.find("if (!x3Cover && SETTINGS.sleepScreenCoverFilter == "
                                "CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER &&");
  const auto legacy = sleep.find("lastEpub.generateCoverBmp(cropped)");
  for (const auto at : {x3, tried, load, panel, legacy}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(x3, tried);
  EXPECT_LT(tried, load) << "a frame hit never loads the book's metadata";
  EXPECT_LT(load, panel);
  EXPECT_LT(panel, legacy) << "the legacy cover is still the fallback";
  // An unconfirmed book gets no cached cover; the X3 fallback reads the book's own OPF, not book.bin.
  EXPECT_NE(sleep.find("if (x3 == X3Cover::NoCover) return (this->*renderNoCoverSleepScreen)();", tried),
            std::string::npos);
  // The X4C build has no X3 at all; the combined C3 build decides from the fingerprinted board.
  const std::string hal = source("/lib/hal/HalGPIO.h");
  EXPECT_NE(hal.find("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C\n  static constexpr bool deviceIsX3() { "
                     "return false; }"),
            std::string::npos);
}

TEST(X3SleepCoverWiring, AFrameIsProbedFirstAndAMissNeverBuildsTheBookIndex) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const std::string x3 = body(sleep, "SleepActivity::X3Cover SleepActivity::renderX3EpubCover(");
  ASSERT_FALSE(x3.empty());
  const auto probe = x3.find("const State state = reader.open(framePath, spec);");
  const auto shown = x3.find("renderSleepFrame(reader, spec, framePath, shown)");
  const auto identity = x3.find("!bookIdentity(epub.getPath(), book)");
  const auto opfOnly = x3.find("epub.loadMetadataOnly()");
  const auto metadata = opfOnly;
  const auto capture = x3.find("renderBitmapSleepScreen(bitmap, false, writer.active() ? &writer : nullptr);");
  const auto commit = x3.find("writer.commit()");
  for (const auto at : {identity, probe, shown, metadata, opfOnly, capture, commit}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(identity, probe) << "the book identity keys the frame";
  EXPECT_LT(probe, shown);
  EXPECT_LT(shown, metadata);
  EXPECT_LT(metadata, capture);
  EXPECT_LT(capture, commit);
  EXPECT_EQ(x3.find("load(true"), std::string::npos) << "never a full book.bin build for a cover";
  EXPECT_EQ(x3.find("epub.load("), std::string::npos) << "never book.bin: it may describe a replaced book";
  EXPECT_NE(x3.find("if (state != State::Absent) Storage.remove(framePath.c_str());"), std::string::npos);
  // Identity: size and the bounded ZIP digest, read for every X3 cover, in the frame trailer.
  EXPECT_NE(x3.find("spec.bookSize = book.size;"), std::string::npos);
  EXPECT_NE(x3.find("spec.bookDigest = book.digest;"), std::string::npos);
  // The cover BMPs are trusted only after the directory records this book; otherwise every sleep
  // cover there is removed first (and nothing else).
  const auto check = x3.find("if (!loadCoverBook(dir, recorded) || recorded != book) {");
  const auto record = x3.find("!saveCoverBook(dir, book)");
  const auto coverProbe = x3.find("auto coverState = cover_thumb::probe(coverPath, box);");
  ASSERT_NE(check, std::string::npos);
  ASSERT_NE(record, std::string::npos);
  ASSERT_NE(coverProbe, std::string::npos);
  EXPECT_LT(probe, check) << "a frame of this book needs no cover check";
  EXPECT_LT(check, record);
  EXPECT_LT(record, coverProbe) << "no cover BMP is probed before the book is confirmed";
  const std::string reset = x3.substr(check, record - check);
  for (const char* gone : {"path(dir, Kind::Panel, true)", "path(dir, Kind::Panel, false)",
                           "path(dir, Kind::Contrast, true)", "path(dir, Kind::Contrast, false)",
                           "epub.getContrastCoverBmpPath(true, width, height)",
                           "epub.getContrastCoverBmpPath(false, width, height)",
                           "epub.getPanelCoverBmpPath(true, width, height, levels)",
                           "epub.getPanelCoverBmpPath(false, width, height, levels)", "epub.getCoverBmpPath(true)",
                           "epub.getCoverBmpPath(false)"}) {
    EXPECT_NE(reset.find(gone), std::string::npos) << gone;
  }
  for (const char* kept : {"progress", "section", "book.bin", "removeDir", "clearCache"}) {
    EXPECT_EQ(reset.find(kept), std::string::npos) << kept << " is never removed here";
  }
  EXPECT_NE(x3.find("return X3Cover::NoCover;", check), std::string::npos) << "an uncleared directory trusts nothing";
  EXPECT_NE(x3.find("spec.planeBytes = static_cast<uint32_t>(renderer.getBufferSize());"), std::string::npos);
  EXPECT_NE(x3.find("spec.orientation = static_cast<uint8_t>(renderer.getOrientation());"), std::string::npos);
  EXPECT_NE(x3.find("spec.sourceTag = sourceTag(coverPath);"), std::string::npos);
  EXPECT_LT(x3.find("spec.sourceTag = sourceTag(coverPath);"), probe) << "the frame is keyed on its source cover";
}

TEST(X3SleepCoverWiring, PlanesAreCapturedAsDrawnAndShownInTheSameRefreshOrder) {
  const std::string sleep = source("/src/activities/boot_sleep/SleepActivity.cpp");
  const std::string draw = body(sleep, "void SleepActivity::renderBitmapSleepScreen(");
  // Superseded order (the card write no longer delays the first visible refresh): each plane is
  // saved after its own refresh or copy, from its own draw's completeness, and the BW plane without
  // the inverted filter (undone around the write, redone after).
  const auto bwDraw = draw.find("const bool bwComplete = renderer.lastBitmapDrawComplete();");
  const auto invert = draw.find("renderer.invertScreen();");
  const auto base = draw.find("renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);");
  const auto bwOnly = draw.find("renderer.displayBuffer(HalDisplay::HALF_REFRESH);");
  const auto bw = draw.find("  if (capture) {\n    if (inverted) renderer.invertScreen();\n"
                            "    capture->addPlane(renderer.getFrameBuffer(), bwComplete);\n"
                            "    if (inverted) renderer.invertScreen();\n  }");
  const auto lsbCopy = draw.find("renderer.copyGrayscaleLsbBuffers();");
  const auto lsb = draw.find("if (capture) capture->addPlane(renderer.getFrameBuffer(), lsbComplete);");
  const auto msbDraw = draw.find("const bool msbComplete = renderer.lastBitmapDrawComplete();");
  const auto gray = draw.find("renderer.displayGrayBuffer();");
  const auto msb = draw.find("if (capture) capture->addPlane(renderer.getFrameBuffer(), msbComplete);");
  for (const auto at : {bwDraw, invert, base, bwOnly, bw, lsbCopy, lsb, msbDraw, gray, msb}) {
    ASSERT_NE(at, std::string::npos);
  }
  EXPECT_LT(bwDraw, invert) << "completeness is read right after the BW draw";
  EXPECT_LT(base, bw) << "saved after the first visible refresh";
  EXPECT_LT(bwOnly, bw);
  EXPECT_LT(lsbCopy, lsb);
  EXPECT_LT(lsb, msbDraw) << "the LSB plane is saved before the MSB draw replaces it";
  EXPECT_LT(gray, msb) << "the MSB plane after the gray refresh";
  size_t adds = 0;
  for (auto at = draw.find("capture->addPlane("); at != std::string::npos; at = draw.find("capture->addPlane(", at + 1)) ++adds;
  EXPECT_EQ(adds, 3u) << "BW, LSB and MSB";

  const std::string frame = body(sleep, "bool SleepActivity::renderSleepFrame(");
  ASSERT_FALSE(frame.empty());
  const char* order[] = {"reader.verifyAll(frame)",
                         "LOG_DBG(\"SLP\", \"Rendering sleep cover: %s\", framePath.c_str());",
                         "renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);",
                         "reader.readPlane(1, frame)",
                         "renderer.copyGrayscaleLsbBuffers();",
                         "reader.readPlane(2, frame)",
                         "renderer.copyGrayscaleMsbBuffers();",
                         "renderer.displayGrayBuffer();"};
  size_t last = 0;
  for (const char* step : order) {
    const auto at = frame.find(step, last);
    ASSERT_NE(at, std::string::npos) << step;
    last = at;
  }
  const auto oneBit = frame.find("renderer.displayBuffer(HalDisplay::HALF_REFRESH);");
  ASSERT_NE(oneBit, std::string::npos);
  EXPECT_LT(frame.find("renderer.invertScreen();"), oneBit) << "the inverted filter, then the one refresh";

  // Only a complete draw is saved: the renderer reports it.
  const std::string gfx = source("/lib/GfxRenderer/GfxRenderer.cpp");
  EXPECT_NE(gfx.find("bitmapDrawComplete_ = false;  // set once every row was read"), std::string::npos);
}

}  // namespace
