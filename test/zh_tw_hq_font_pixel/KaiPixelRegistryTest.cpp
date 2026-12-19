// The REAL SdCardFontRegistry discovery and ReaderFontSizes on an X4C zh-TW build with the KaiPixel
// package's files on the card next to a legacy KaiVector folder: every package size is discovered
// and selectable (including 14, which only the X3 package keeps UI-only), sizes the package lacks
// snap to the nearest one, and KaiVector stays a separate vector family.
#include <ReaderFontSizes.h>
#include <SdCardFontRegistry.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "ZhTwHqFont.h"

// TtfEpdFont.cpp is device-only; the PSRAM gate is open as on a working X4C.
namespace vector_fonts {
bool vectorFontsUsable() { return true; }
uint32_t rasterizedGlyphs() { return 0; }
}  // namespace vector_fonts

namespace {
std::vector<uint8_t> packageSizes() {
  std::vector<uint8_t> out;
  const auto& p = ZhTwHqFont::X4C_PIXEL_PACKAGE;
  for (size_t i = 0; i + 1 < p.count; ++i) {
    int size = 0;
    if (std::sscanf(p.files[i].name, "KaiPixel_%d.cpfont", &size) == 1) out.push_back(static_cast<uint8_t>(size));
  }
  return out;
}

void installPackage() {
  hostTree.clear();
  hostTree.ensure("/.fonts");
  hostTree.addDir("/.fonts", "KaiPixel");
  const auto& p = ZhTwHqFont::X4C_PIXEL_PACKAGE;
  for (size_t i = 0; i < p.count; ++i) hostTree.addFile("/.fonts/KaiPixel", p.files[i].name);
  hostTree.addDir("/.fonts", "KaiVector");
  for (size_t i = 0; i < ZhTwHqFont::X4C_PACKAGE.count; ++i) {
    hostTree.addFile("/.fonts/KaiVector", ZhTwHqFont::X4C_PACKAGE.files[i].name);
  }
}
}  // namespace

TEST(KaiPixelRegistry, EveryPackageSizeIsDiscoveredAndSelectable) {
  installPackage();
  SdCardFontRegistry registry;
  ASSERT_TRUE(registry.discover());
  const auto* pixel = registry.findFamily("KaiPixel");
  ASSERT_NE(pixel, nullptr);
  EXPECT_FALSE(pixel->hasVector()) << "rendered from its .cpfont files";
  const auto sizes = packageSizes();
  EXPECT_EQ(pixel->availableSizes(), sizes);
  EXPECT_EQ(readerFontPointSizes(&registry, "KaiPixel"), sizes) << "no UI-only size is hidden";
  for (const uint8_t pt : sizes) EXPECT_EQ(snapReaderPointSize(&registry, "KaiPixel", pt), pt);
  EXPECT_EQ(snapReaderPointSize(&registry, "KaiPixel", 9), sizes.front());
  EXPECT_EQ(snapReaderPointSize(&registry, "KaiPixel", 36), sizes.back()) << "a KaiVector size beyond the package";
  ASSERT_NE(pixel->findFile(14), nullptr) << "the UI fallback size";

  const auto* vector = registry.findFamily("KaiVector");
  ASSERT_NE(vector, nullptr);
  EXPECT_TRUE(vector->hasVector());
  EXPECT_EQ(readerFontPointSizes(&registry, "KaiVector"),
            std::vector<uint8_t>(std::begin(VECTOR_READER_POINT_SIZES), std::end(VECTOR_READER_POINT_SIZES)));
}
