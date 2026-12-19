// X4C builds compile the TTF path (TtfEpdFont.h -> the FreeInkFont SDK's <FontPsram.h>,
// freeink::font) and the SD path (SdCardFont.h -> SdFontPsram.h, font_psram) in the same
// translation units, with lib/EpdFont and the SDK include folder on the path in either order. A
// local header named FontPsram.h shadowed the SDK's and broke TtfEpdFont.h. This file is built
// twice, once per include order (CMakeLists.txt); it compiling is most of the test.
#include <FontPsram.h>
#include <SdCardFont.h>
#include <SdFontPsram.h>
#include <gtest/gtest.h>

#include <type_traits>

TEST(PsramHeaders, TheSdkAndTheSdHeadersCoexist) {
  using Vector = freeink::font::PsramVector<int>;  // the SDK's, as TtfEpdFont.h uses it
  static_assert(std::is_same_v<Vector::allocator_type, freeink::font::PsramAlloc<int>>);
  static_assert(font_psram::glyphCacheFits(1, 0, font_psram::GLYPH_CACHE_PSRAM_RESERVE_BYTES + 1));
  EXPECT_FALSE(font_psram::available()) << "nothing installs an allocator in this test";
  EXPECT_EQ(SdCardFont::MAX_INTERVALS, 4096u);
}
