// The X4C reader size menu (REAL ReaderFontSizes.cpp + SdCardFontRegistry.cpp, X4C zh-TW build):
// KaiPixel offers exactly 10, 12, ... 28 pt, also when a vector file sits in its folder; stored
// 30/32/36 pt sizes snap to 28; a vector family picked by hand keeps the whole vector range.
#include <ReaderFontSizes.h>
#include <SdCardFontRegistry.h>
#include <gtest/gtest.h>

#include <iterator>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "ZhTwHqFont.h"

namespace {
const std::vector<uint8_t> kPixelSizes = {10, 12, 14, 16, 18, 20, 22, 24, 26, 28};
const std::vector<uint8_t> kVectorSizes(std::begin(VECTOR_READER_POINT_SIZES), std::end(VECTOR_READER_POINT_SIZES));

void card(const bool strayVectorInPixel) {
  hostTree.clear();
  hostTree.ensure("/.fonts");
  hostTree.addDir("/.fonts", "KaiPixel");
  const auto& p = ZhTwHqFont::X4C_PIXEL_PACKAGE;
  for (size_t i = 0; i < p.count; ++i) hostTree.addFile("/.fonts/KaiPixel", p.files[i].name);
  if (strayVectorInPixel) hostTree.addFile("/.fonts/KaiPixel", "GuanKiapTsingKhai.ttf");
  hostTree.addDir("/.fonts", "MyKai");
  hostTree.addFile("/.fonts/MyKai", "MyKai-Regular.otf");
}
}  // namespace

TEST(KaiPixelSizes, TheMenuIsTenToTwentyEightAndLargerStoredSizesSnapToTwentyEight) {
  for (const bool stray : {false, true}) {
    card(stray);
    SdCardFontRegistry registry;
    ASSERT_TRUE(registry.discover());
    EXPECT_EQ(readerFontPointSizes(&registry, ZhTwHqFont::KAI_PIXEL_FAMILY), kPixelSizes) << "stray vector " << stray;
    for (const uint8_t pt : {uint8_t{30}, uint8_t{32}, uint8_t{36}}) {
      EXPECT_EQ(snapReaderPointSize(&registry, ZhTwHqFont::KAI_PIXEL_FAMILY, pt), 28) << int(pt);
    }
    EXPECT_EQ(snapReaderPointSize(&registry, ZhTwHqFont::KAI_PIXEL_FAMILY, 10), 10);
    EXPECT_EQ(snapReaderPointSize(&registry, ZhTwHqFont::KAI_PIXEL_FAMILY, 12), 12);
    EXPECT_EQ(snapReaderPointSize(&registry, ZhTwHqFont::KAI_PIXEL_FAMILY, 11), 10) << "ties go to the smaller";
    // A vector family picked by hand keeps every vector size, 36 pt included.
    EXPECT_EQ(readerFontPointSizes(&registry, "MyKai"), kVectorSizes);
    EXPECT_EQ(snapReaderPointSize(&registry, "MyKai", 36), 36);
  }
}
