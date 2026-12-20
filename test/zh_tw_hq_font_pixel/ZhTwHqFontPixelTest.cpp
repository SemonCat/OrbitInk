// X4C KaiPixel HQ font package (lib/CustomZhTwProfile/ZhTwHqFont.h): the package contract, the
// once-only automatic run that also moves a managed KaiVector, activation, the boot fallback to
// the font it replaced, byte accounting for a package of several hundred MB, and the device wiring
// (source checks: the device code is not host-buildable). The legacy v1 packages are checked
// unchanged by test/zh_tw_custom_profile.
//
// Set ORBITINK_HQ_FONT_V2_MANIFEST=<manifest.tsv> ("basename size sha256" per line, tab or space
// separated) to compare the compiled-in KaiPixel values with the release manifest.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

#include "ZhTwHqFont.h"

using ZhTwHqFont::FileState;
using ZhTwHqFont::PixelRevert;
using ZhTwHqFont::Selection;

namespace {
std::string source(const char* path) {
  std::ifstream file(std::string(REPO_ROOT) + "/" + path);
  return {std::istreambuf_iterator<char>(file), {}};
}
std::string between(const std::string& text, const char* from, const char* to) {
  const auto a = text.find(from);
  if (a == std::string::npos) return {};
  const auto b = text.find(to, a);
  return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}
constexpr Selection kManaged{true, true, true};
constexpr Selection kKaiVector{true, false, false};  // profile applied, the selection is not embedded
const auto& kPixel = ZhTwHqFont::X4C_PIXEL_PACKAGE;

// Reader sizes the X4C vector path offers (src/ReaderFontSizes.h VECTOR_READER_POINT_SIZES).
constexpr int kVectorSizes[] = {10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 36};
}  // namespace

// ---- Package contract ----------------------------------------------------------------------------

TEST(ZhTwHqFontPixel, ItsOwnImmutableReleaseAndNeverTheX3s) {
  EXPECT_STREQ(ZhTwHqFont::PIXEL_BASE_URL,
               "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-v2/");
  EXPECT_STREQ(kPixel.baseUrl, ZhTwHqFont::PIXEL_BASE_URL);
  EXPECT_STREQ(ZhTwHqFont::BASE_URL, "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-v1/");
  EXPECT_STREQ(ZhTwHqFont::X3_PACKAGE.baseUrl, ZhTwHqFont::BASE_URL) << "the X3 keeps v1";
  EXPECT_STREQ(ZhTwHqFont::X4C_PACKAGE.baseUrl, ZhTwHqFont::BASE_URL) << "KaiVector keeps v1";
  EXPECT_STREQ(kPixel.family, "KaiPixel");
  for (size_t i = 0; i < kPixel.count; ++i) {
    EXPECT_LT(std::strlen(kPixel.baseUrl) + std::strlen(kPixel.files[i].name), ZhTwHqFont::URL_MAX);
  }
}

TEST(ZhTwHqFontPixel, EveryReaderSizeFileThenItsLicence) {
  ASSERT_LE(kPixel.count, ZhTwHqFont::MAX_FILES);
  ASSERT_GE(kPixel.count, 2u);
  std::set<int> sizes;
  std::set<std::string> names;
  for (size_t i = 0; i < kPixel.count; ++i) {
    const auto& f = kPixel.files[i];
    uint8_t sha[32];
    EXPECT_TRUE(ZhTwHqFont::parseSha256(f.sha256, sha)) << f.name;
    EXPECT_GT(f.size, 0u) << f.name;
    EXPECT_TRUE(names.insert(f.name).second) << "duplicate " << f.name;
    EXPECT_EQ(std::strpbrk(f.name, "/\\ %?#"), nullptr) << f.name;
    EXPECT_NE(f.name[0], '.') << f.name;
    EXPECT_LT(std::strlen(f.name), 64u);
    if (i + 1 == kPixel.count) continue;
    int size = 0;
    char tail[16] = {};
    ASSERT_EQ(std::sscanf(f.name, "KaiPixel_%d%15s", &size, tail), 2) << f.name;
    EXPECT_STREQ(tail, ".cpfont");
    EXPECT_TRUE(sizes.insert(size).second);
    EXPECT_NE(std::find(std::begin(kVectorSizes), std::end(kVectorSizes), size), std::end(kVectorSizes))
        << size << " is not one of the X4C reader sizes";
    EXPECT_GT(f.size, 1u << 20) << "a 22,551-glyph 2-bit file";
  }
  EXPECT_STREQ(kPixel.files[kPixel.count - 1].name, "KaiPixel-OFL.txt");
  EXPECT_TRUE(sizes.count(14)) << "the shared UI size";
  EXPECT_TRUE(sizes.count(20)) << "the X4C embedded profile's reader size";
  EXPECT_TRUE(sizes.count(10)) << "the smallest X4C reader size";
}

TEST(ZhTwHqFontPixel, ByteAccountingHoldsForHundredsOfMegabytes) {
  const uint64_t total = ZhTwHqFont::totalBytes(kPixel);
  uint64_t sum = 0;
  for (size_t i = 0; i < kPixel.count; ++i) sum += kPixel.files[i].size;
  EXPECT_EQ(total, sum);
  EXPECT_GT(total, uint64_t{UINT32_MAX} / 16) << "far beyond the v1 packages";
  EXPECT_TRUE(ZhTwHqFont::autoRunAsksFirst(total));
  EXPECT_FALSE(ZhTwHqFont::autoRunAsksFirst(ZhTwHqFont::totalBytes(ZhTwHqFont::X4C_PACKAGE)))
      << "KaiVector downloaded on its own and still would";
  EXPECT_FALSE(ZhTwHqFont::autoRunAsksFirst(ZhTwHqFont::totalBytes(ZhTwHqFont::X3_PACKAGE))) << "X3 unchanged";
  // Resume credit on the largest file, and the free-space rule with the reserve.
  const auto& largest = kPixel.files[kPixel.count - 2];
  const uint32_t part = largest.size - 1;
  EXPECT_EQ(ZhTwHqFont::bytesStillNeeded(largest.size, FileState::Partial, part), 1u);
  const uint64_t rest = total - part;
  constexpr uint64_t kCard = 64ull << 30;
  EXPECT_EQ(ZhTwHqFont::checkSpace(true, kCard, rest + ZhTwHqFont::SPACE_RESERVE, rest), ZhTwHqFont::Space::Enough);
  EXPECT_EQ(ZhTwHqFont::checkSpace(true, kCard, total, total), ZhTwHqFont::Space::Low);
  EXPECT_EQ(ZhTwHqFont::checkSpace(true, 4ull << 30, total + ZhTwHqFont::SPACE_RESERVE, total),
            ZhTwHqFont::Space::Enough);
}

TEST(ZhTwHqFontPixel, MatchesTheReleaseManifestWhenGiven) {
  const char* path = std::getenv("ORBITINK_HQ_FONT_V2_MANIFEST");
  if (path == nullptr) GTEST_SKIP() << "set ORBITINK_HQ_FONT_V2_MANIFEST to compare with the v2 release manifest";
  std::ifstream in(path);
  ASSERT_TRUE(in) << path;
  std::set<std::string> listed;
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream row(line);
    std::string name, sha;
    uint64_t size = 0;
    if (!(row >> name >> size >> sha)) continue;
    listed.insert(name);
    bool found = false;
    for (size_t i = 0; i < kPixel.count; ++i) {
      if (name != kPixel.files[i].name) continue;
      found = true;
      EXPECT_EQ(size, kPixel.files[i].size) << name;
      EXPECT_EQ(sha, kPixel.files[i].sha256) << name;
    }
    EXPECT_TRUE(found) << name << " is published but not in the firmware";
  }
  for (size_t i = 0; i < kPixel.count; ++i) EXPECT_TRUE(listed.count(kPixel.files[i].name)) << kPixel.files[i].name;
}

// ---- Who gets it automatically -------------------------------------------------------------------

TEST(ZhTwHqFontPixel, AutoRunReachesNewDevicesAndTheManagedKaiVectorOnce) {
  using ZhTwHqFont::shouldAutoStartPixel;
  // New device: embedded default, no run yet.
  EXPECT_TRUE(shouldAutoStartPixel(true, true, false, false, true, kManaged, false, false));
  // KaiVector the v1 run applied (autoDone is already 1 there).
  EXPECT_TRUE(shouldAutoStartPixel(true, true, false, true, true, kKaiVector, true, true));
  // Once only.
  EXPECT_FALSE(shouldAutoStartPixel(true, true, true, false, true, kManaged, false, false));
  EXPECT_FALSE(shouldAutoStartPixel(true, true, true, true, true, kKaiVector, true, true));
  // Same gates as v1: package (PSRAM this boot), a normal cold boot to Home, the battery.
  EXPECT_FALSE(shouldAutoStartPixel(false, true, false, false, true, kManaged, false, false));
  EXPECT_FALSE(shouldAutoStartPixel(true, false, false, false, true, kManaged, false, false))
      << "reader wake, silent restart, safe Home, crash";
  EXPECT_FALSE(shouldAutoStartPixel(true, true, false, false, false, kManaged, false, false));
  // User choices stay: a KaiVector picked by hand, any other family, OrbitInk Kai picked again.
  EXPECT_FALSE(shouldAutoStartPixel(true, true, false, true, true, kKaiVector, false, true));
  EXPECT_FALSE(shouldAutoStartPixel(true, true, false, false, true, kKaiVector, false, false));
  EXPECT_FALSE(shouldAutoStartPixel(true, true, false, false, true, {true, false, true}, false, false));
  // hqAuto with another family name (cannot happen through the UI) does not count as KaiVector.
  EXPECT_FALSE(shouldAutoStartPixel(true, true, false, true, true, kKaiVector, true, false));
  // The embedded default whose v1 offer was skipped or failed keeps it; Settings installs.
  EXPECT_FALSE(shouldAutoStartPixel(true, true, false, true, true, kManaged, false, false));
}

TEST(ZhTwHqFontPixel, ActivationMovesOnlyManagedSelectionsAndKeepsTheKaiVectorUsersAa) {
  const auto embedded = ZhTwHqFont::pixelActivation(kManaged, false, false);
  EXPECT_TRUE(embedded.apply);
  EXPECT_TRUE(embedded.enableTextAa);
  EXPECT_FALSE(embedded.replacesLegacyHq);
  const auto vector = ZhTwHqFont::pixelActivation(kKaiVector, true, true);
  EXPECT_TRUE(vector.apply);
  EXPECT_FALSE(vector.enableTextAa) << "text AA stays as the user left it";
  EXPECT_TRUE(vector.replacesLegacyHq);
  for (const auto& user : {ZhTwHqFont::pixelActivation(kKaiVector, false, true),
                           ZhTwHqFont::pixelActivation({true, false, true}, false, false),
                           ZhTwHqFont::pixelActivation(kKaiVector, false, false)}) {
    EXPECT_FALSE(user.apply);
    EXPECT_FALSE(user.enableTextAa);
    EXPECT_FALSE(user.replacesLegacyHq);
  }
}

TEST(ZhTwHqFontPixel, AFailingKaiPixelGivesBackTheFontItReplaced) {
  using ZhTwHqFont::pixelRevert;
  EXPECT_EQ(pixelRevert(true, true, false, true, true, true), PixelRevert::ToLegacyHq);
  EXPECT_EQ(pixelRevert(true, true, false, true, false, true), PixelRevert::ToEmbedded) << "KaiVector gone too";
  EXPECT_EQ(pixelRevert(true, true, false, false, true, true), PixelRevert::ToEmbedded)
      << "came from the embedded font: a KaiVector folder is not the user's choice";
  EXPECT_EQ(pixelRevert(true, true, false, false, false, false), PixelRevert::None) << "no embedded font";
  EXPECT_EQ(pixelRevert(true, true, true, true, true, true), PixelRevert::None) << "it loads";
  EXPECT_EQ(pixelRevert(false, true, false, true, true, true), PixelRevert::None) << "picked by the user";
  EXPECT_EQ(pixelRevert(true, false, false, true, true, true), PixelRevert::None) << "another selection";
}

// ---- Device wiring -------------------------------------------------------------------------------

TEST(ZhTwHqFontPixel, TheX4cInstallsKaiPixelFromItsOwnUrlAndTheX3IsUnchanged) {
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto board = between(installer, "const ZhTwHqFont::Package* boardPackage()", "\n}\n");
  ASSERT_FALSE(board.empty());
  EXPECT_NE(board.find("SdCardFont::psramAvailable() ? &ZhTwHqFont::X4C_PIXEL_PACKAGE : nullptr"), std::string::npos);
  EXPECT_NE(board.find("return &ZhTwHqFont::X3_PACKAGE;"), std::string::npos);
  const auto one = between(installer, "Result Installer::downloadOne(", "\n}\n");
  EXPECT_NE(one.find("package_.baseUrl"), std::string::npos);
  EXPECT_EQ(one.find("ZhTwHqFont::BASE_URL"), std::string::npos) << "never a fixed v1 URL";
  // A foreign TTF in KaiPixel/ would take the family over on the X4C: it stops the run.
  const auto inspect = between(installer, "Result Installer::inspect(", "\n}\n");
  // (Only packages of files the registry reads: the basic font's .oief competes with nothing.)
  EXPECT_NE(inspect.find("if (packageHasRegistryFont && (packageHasVector || CROSSPOINT_VECTOR_FONTS))"),
            std::string::npos);
  EXPECT_EQ(installer.find("Storage.remove(finalP"), std::string::npos) << "KaiVector is never deleted";
}

TEST(ZhTwHqFontPixel, TheAutoRunRecordsItsOwnMarkerBeforeAnyNetwork) {
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto run = between(installer, "bool beginAutoRun()", "\n}\n");
  ASSERT_FALSE(run.empty());
  const auto marker = run.find("SETTINGS.zhTwHqFontPixelAutoDone = 1;");
  ASSERT_NE(marker, std::string::npos);
  EXPECT_LT(marker, run.find("SETTINGS.saveToFile();"));
  EXPECT_LT(run.find("SETTINGS.saveToFile();"), run.find("return true;"));
  EXPECT_NE(run.find("ZhTwHqFont::shouldAutoStartPixel("), std::string::npos);
  EXPECT_LT(run.find("takeFirstHome()"), marker) << "only on the armed cold boot";
  const auto activate = between(installer, "bool activateIfManaged(", "\n}\n");
  EXPECT_NE(activate.find("ZhTwHqFont::pixelActivation("), std::string::npos);
  EXPECT_NE(activate.find("SETTINGS.zhTwHqFontReplacedLegacy = step.replacesLegacyHq ? 1 : 0;"), std::string::npos);
  const auto settings = source("src/CrossPointSettings.cpp");
  for (const char* key : {"zhTwHqFontPixelAutoDone", "zhTwHqFontReplacedLegacy"}) {
    EXPECT_NE(settings.find(std::string("doc[\"") + key + "\"] = " + key + ";"), std::string::npos) << key;
    EXPECT_NE(settings.find(std::string(key) + " = doc[\"" + key + "\"] | static_cast<uint8_t>(0);"),
              std::string::npos)
        << key;
  }
}

TEST(ZhTwHqFontPixel, TheLargePackageIsOfferedBeforeTheAutomaticRunConnects) {
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  const auto check = between(activity, "void ZhTwHqFontActivity::runCheck()", "\n}\n");
  ASSERT_FALSE(check.empty());
  const auto ask = check.find("ZhTwHqFont::autoRunAsksFirst(installer_.bytesToDownload())");
  ASSERT_NE(ask, std::string::npos);
  EXPECT_LT(check.find("installer_.checkSpace()"), ask) << "a card without room is never offered the download";
  EXPECT_LT(ask, check.find("State::Offer"));
  EXPECT_LT(ask, check.find("startNetwork();"));
}

TEST(ZhTwHqFontPixel, BootFallsBackToTheReplacedFontAndInstallsPsramFirst) {
  const auto fs = source("src/SdCardFontSystem.cpp");
  const auto revert = between(fs, "bool revertHqFont(const SdCardFontRegistry& registry)", "\n}\n");
  ASSERT_FALSE(revert.empty());
  EXPECT_NE(revert.find("zh_tw_hq_font::appliedPackage(SETTINGS.sdFontFamilyName)"), std::string::npos)
      << "KaiVector stays recognised although the board package is KaiPixel now";
  EXPECT_NE(revert.find("ZhTwHqFont::pixelRevert("), std::string::npos);
  const auto begin = between(fs, "void SdCardFontSystem::begin(GfxRenderer& renderer) {", "\n}\n");
  const auto install = begin.find("font_psram::install(&kFontPsram);");
  ASSERT_NE(install, std::string::npos);
  EXPECT_LT(install, begin.find("registry_.discover();")) << "before the first font load";
  EXPECT_NE(begin.find("psramFound()"), std::string::npos);
  EXPECT_NE(fs.find("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C && CROSSPOINT_VECTOR_FONTS\n  // Before"),
            std::string::npos)
      << "X4C only: the X3 never installs a PSRAM allocator";
  const auto manager = source("lib/EpdFont/SdCardFontManager.cpp");
  EXPECT_NE(between(manager, "int SdCardFontManager::loadFile(", "\n}\n").find("font->enableGlyphCache(reader);"),
            std::string::npos);
}
