// X4C vector fonts: the pure pieces (TTC face view, zh-TW face preference, the PSRAM gate) and
// the REAL SdCardFontRegistry discovery, built twice: as the X3 (vector path compiled out) and as
// the X4C (compiled in).
#include <SdCardFontRegistry.h>
#include <TtcFaceView.h>
#include <VectorFontSupport.h>
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "HalStorage.h"

namespace {
std::vector<uint8_t> ttcHeader(const std::vector<uint32_t>& offsets) {
  std::vector<uint8_t> h = {'t', 't', 'c', 'f', 0, 1, 0, 0};
  auto be = [&h](uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) h.push_back(static_cast<uint8_t>(v >> s));
  };
  be(static_cast<uint32_t>(offsets.size()));
  for (uint32_t o : offsets) be(o);
  return h;
}
}  // namespace

TEST(TtcFaceView, PlainFontsAndFaceZeroPassThrough) {
  const uint8_t ttf[16] = {0, 1, 0, 0, 0, 0x10};
  EXPECT_EQ(ttc_face_view::faceCount(ttf, sizeof(ttf)), 0u);
  EXPECT_FALSE(ttc_face_view::select(ttf, sizeof(ttf), 1).active);
  const auto h = ttcHeader({0x40, 0x2000, 0x9000});
  EXPECT_EQ(ttc_face_view::faceCount(h.data(), h.size()), 3u);
  EXPECT_FALSE(ttc_face_view::select(h.data(), h.size(), 0).active);
  EXPECT_FALSE(ttc_face_view::select(h.data(), h.size(), 3).active);  // out of range
  EXPECT_EQ(ttc_face_view::faceCount(h.data(), 11), 0u);             // truncated
}

TEST(TtcFaceView, ChosenFaceBecomesFaceZeroOfAOneFaceCollection) {
  const auto h = ttcHeader({0x40, 0x2000, 0x9000});
  const auto view = ttc_face_view::select(h.data(), h.size(), 2);
  ASSERT_TRUE(view.active);
  auto bytes = h;
  view.patch(0, bytes.data(), static_cast<unsigned long>(bytes.size()));
  EXPECT_EQ(ttc_face_view::faceCount(bytes.data(), bytes.size()), 1u);
  EXPECT_EQ(ttc_face_view::readBe32(bytes.data() + 12), 0x9000u);
  EXPECT_EQ(std::memcmp(bytes.data(), h.data(), 8), 0);  // tag and version untouched
  EXPECT_EQ(std::memcmp(bytes.data() + 16, h.data() + 16, h.size() - 16), 0);
  // A read straddling the patched window (as FreeType issues them) is patched byte for byte.
  std::vector<uint8_t> part(h.begin() + 10, h.begin() + 14);
  view.patch(10, part.data(), 4);
  EXPECT_EQ(part[0], 0);
  EXPECT_EQ(part[1], 1);
  EXPECT_EQ(part[2], 0);
  EXPECT_EQ(part[3], 0);
  std::vector<uint8_t> after(h.begin() + 16, h.end());
  view.patch(16, after.data(), static_cast<unsigned long>(after.size()));
  EXPECT_EQ(std::memcmp(after.data(), h.data() + 16, after.size()), 0);
}

TEST(TtcFaceView, TraditionalChineseFacesWin) {
  EXPECT_GT(ttc_face_view::zhTwPreference("Noto Serif CJK TC"), ttc_face_view::zhTwPreference("Noto Serif CJK HK"));
  EXPECT_GT(ttc_face_view::zhTwPreference("Noto Serif CJK HK"), ttc_face_view::zhTwPreference("Noto Serif CJK SC"));
  EXPECT_GT(ttc_face_view::zhTwPreference("Noto Serif CJK JP"), ttc_face_view::zhTwPreference("DejaVu Sans"));
  EXPECT_EQ(ttc_face_view::zhTwPreference("Noto Sans TCX"), 0);  // token, not substring
  EXPECT_EQ(ttc_face_view::zhTwPreference(nullptr), 0);
}

TEST(VectorFontGate, NeedsRealPsramHeadroom) {
  EXPECT_FALSE(vector_fonts::psramSuffices(0, 0));  // no PSRAM: .cpfont only
  EXPECT_FALSE(vector_fonts::psramSuffices(8u << 20, 1u << 20));  // fragmented
  EXPECT_FALSE(vector_fonts::psramSuffices(1u << 20, 1u << 20));
  EXPECT_TRUE(vector_fonts::psramSuffices(8u << 20, 6u << 20));
}

TEST(VectorFontRegistry, FilenamesAndPreferredFile) {
  EXPECT_TRUE(SdCardFontRegistry::isVectorFontFilename("NotoSerifCJK-Regular.TTC"));
  EXPECT_TRUE(SdCardFontRegistry::isVectorFontFilename("a.otf"));
  EXPECT_FALSE(SdCardFontRegistry::isVectorFontFilename("._a.ttf"));
  EXPECT_FALSE(SdCardFontRegistry::isVectorFontFilename("a.ttf.tmp"));
  EXPECT_FALSE(SdCardFontRegistry::isVectorFontFilename("Font_14.cpfont"));
  EXPECT_TRUE(SdCardFontRegistry::preferVectorFile("Font-Regular.ttf", "Font-Bold.ttf"));
  EXPECT_FALSE(SdCardFontRegistry::preferVectorFile("Font-Italic.ttf", "Font-Regular.ttf"));
  EXPECT_TRUE(SdCardFontRegistry::preferVectorFile("A.ttf", "B.ttf"));
  EXPECT_TRUE(SdCardFontRegistry::preferVectorFile("A.ttf", nullptr));
}

TEST(VectorFontRegistry, DiscoveryMatchesTheBuild) {
  hostTree.clear();
  hostTree.ensure("/.fonts");
  hostTree.addDir("/.fonts", "Mixed");
  hostTree.addFile("/.fonts/Mixed", "Mixed_14.cpfont");
  hostTree.addFile("/.fonts/Mixed", "Mixed-Bold.ttf");
  hostTree.addFile("/.fonts/Mixed", "Mixed-Regular.ttf");
  hostTree.addDir("/.fonts", "VectorOnly");
  hostTree.addFile("/.fonts/VectorOnly", "NotoSerifCJK.ttc");
  SdCardFontRegistry registry;
  registry.discover();
  const auto* mixed = registry.findFamily("Mixed");
  ASSERT_NE(mixed, nullptr);
  ASSERT_EQ(mixed->files.size(), 1u);  // the .cpfont fallback is always listed
  const auto* vectorOnly = registry.findFamily("VectorOnly");
#if CROSSPOINT_VECTOR_FONTS
  EXPECT_EQ(mixed->vectorPath, "/.fonts/Mixed/Mixed-Regular.ttf");
  ASSERT_NE(vectorOnly, nullptr);
  EXPECT_TRUE(vectorOnly->files.empty());
  EXPECT_TRUE(vectorOnly->hasVector());
#else
  // X3: vector files are invisible; a folder holding only one is not a family at all.
  EXPECT_FALSE(mixed->hasVector());
  EXPECT_EQ(vectorOnly, nullptr);
  EXPECT_FALSE(vector_fonts::vectorFontsUsable());
#endif
}

// Embedded zh-TW font images: the registry's embedded entries (SdCardFontRegistry::
// addEmbeddedFamilies). Real files always win; the embedded family is offered under its own name.
TEST(EmbeddedFontRegistry, RealFilesWinAndTheEmbeddedFamilyIsAlwaysOffered) {
  std::vector<SdCardFontFamilyInfo> families(2);
  families[0].name = "GuanKiapTsingKhai";
  families[0].files.push_back({"/fonts/GuanKiapTsingKhai/GuanKiapTsingKhai_28.cpfont", 28, 0});
  families[0].files.push_back({"/fonts/GuanKiapTsingKhai/GuanKiapTsingKhai_14.cpfont", 14, 0});
  families[1].name = "Bookerly";
  families[1].files.push_back({"/fonts/Bookerly/Bookerly_12.cpfont", 12, 0});
  SdCardFontRegistry::addEmbeddedFamilies(families);
  ASSERT_EQ(families.size(), 3u);
  EXPECT_EQ(families[0].name, "Bookerly");
  EXPECT_EQ(families[0].files.size(), 1u) << "other families are untouched";
  EXPECT_EQ(families[1].name, "GuanKiapTsingKhai");
  EXPECT_EQ(families[1].files.size(), 7u) << "the partial package is topped up";
  EXPECT_FALSE(families[1].findFile(28)->embedded);
  EXPECT_FALSE(families[1].findFile(14)->embedded);
  EXPECT_TRUE(families[1].findFile(22)->embedded);
  EXPECT_EQ(families[1].realSizeMask(), (1u << 14) | (1u << 28)) << "only real files count as the package";
  EXPECT_EQ(families[1].label(), "GuanKiapTsingKhai");
  EXPECT_EQ(families[2].name, "OrbitInkKai");
  EXPECT_EQ(families[2].label(), "OrbitInk Kai");
  EXPECT_EQ(families[2].availableSizes(), (std::vector<uint8_t>{14, 18, 20, 22, 24, 26, 28}));
  EXPECT_FALSE(families[2].hasRealFiles()) << "nothing to list or delete on the web font page";
  EXPECT_EQ(families[2].realSizeMask(), 0u);
  EXPECT_TRUE(families[1].hasRealFiles());

  // A full registry keeps its cap; the embedded family is still offered.
  std::vector<SdCardFontFamilyInfo> full(SdCardFontRegistry::MAX_SD_FAMILIES);
  for (int i = 0; i < SdCardFontRegistry::MAX_SD_FAMILIES; ++i) full[i].name = "F" + std::to_string(1000 + i);
  SdCardFontRegistry::addEmbeddedFamilies(full);
  EXPECT_EQ(full.size(), static_cast<size_t>(SdCardFontRegistry::MAX_SD_FAMILIES));
  bool found = false;
  for (const auto& f : full) found = found || f.name == "OrbitInkKai";
  EXPECT_TRUE(found);
}

TEST(EmbeddedFontRegistry, WithoutALinkedAssetDiscoveryIsUnchanged) {
  hostTree.clear();
  SdCardFontRegistry registry;
  registry.discover();
  EXPECT_EQ(registry.getFamilyCount(), 0) << "the default build never invents a family";
  EXPECT_EQ(registry.findFamilyOrEmbedded("GuanKiapTsingKhai"), nullptr);
}
