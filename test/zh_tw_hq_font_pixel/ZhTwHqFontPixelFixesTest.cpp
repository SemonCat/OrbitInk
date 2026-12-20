// Follow-up regressions for the X4C KaiPixel package (review of 1b5c273):
//  * the automatic run's large-package offer starts by itself after a short announced window with a
//    saved network (Back wins, no network never scans, Settings never counts down);
//  * KaiPixel and KaiVector are recognised by family name, so neither board carries the other
//    board's (or the obsolete v1 X4C) download descriptors;
//  * KaiPixel's sizes end at 28 pt for good, and a stored larger size is only snapped on a load
//    that succeeds;
//  * a KaiPixel the user picked survives a load failure this boot (stand-in, selection kept);
//  * the SD PSRAM header no longer shadows the FreeInkFont SDK's FontPsram.h.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "ZhTwHqFont.h"

using ZhTwHqFont::OfferStep;

namespace {
std::string source(const char* path) {
  std::ifstream file(std::string(REPO_ROOT) + "/" + path);
  return {std::istreambuf_iterator<char>(file), {}};
}
bool exists(const char* path) { return std::ifstream(std::string(REPO_ROOT) + "/" + path).good(); }
std::string between(const std::string& text, const char* from, const char* to) {
  const auto a = text.find(from);
  if (a == std::string::npos) return {};
  const auto b = text.find(to, a);
  return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}
// The text between `#if <cond>` (first occurrence after `from`) and its `#else`/`#endif`.
std::string branch(const std::string& text, const char* from, const char* cond) {
  const auto start = text.find(from);
  if (start == std::string::npos) return {};
  const auto a = text.find(cond, start);
  if (a == std::string::npos) return {};
  const auto e1 = text.find("#else", a), e2 = text.find("#endif", a);
  return text.substr(a, std::min(e1, e2) - a);
}
}  // namespace

// ---- Timed automatic start -----------------------------------------------------------------------

TEST(ZhTwHqFontPixelOffer, ASavedNetworkStartsByItselfAfterTheAnnouncedWindow) {
  constexpr uint32_t kDelay = ZhTwHqFont::AUTO_START_DELAY_MS;
  EXPECT_EQ(kDelay, 10000u);
  EXPECT_TRUE(ZhTwHqFont::offerStartsByItself(true, true, true));
  EXPECT_EQ(ZhTwHqFont::offerStep(true, 0, false, false), OfferStep::Wait);
  EXPECT_EQ(ZhTwHqFont::offerStep(true, kDelay - 1, false, false), OfferStep::Wait);
  EXPECT_EQ(ZhTwHqFont::offerStep(true, kDelay, false, false), OfferStep::Connect);
  EXPECT_EQ(ZhTwHqFont::offerStep(true, UINT32_MAX, false, false), OfferStep::Connect);
  EXPECT_EQ(ZhTwHqFont::offerStep(true, 0, false, true), OfferStep::Connect) << "Confirm starts at once";
  // millis() wraps between showing the offer and the next pass: unsigned elapsed time.
  const uint32_t shownAt = UINT32_MAX - 2000;
  EXPECT_EQ(ZhTwHqFont::offerStep(true, static_cast<uint32_t>(shownAt + 3000) - shownAt, false, false),
            OfferStep::Wait);
  EXPECT_EQ(ZhTwHqFont::offerStep(true, static_cast<uint32_t>(shownAt + kDelay) - shownAt, false, false),
            OfferStep::Connect);
}

TEST(ZhTwHqFontPixelOffer, BackAlwaysWins) {
  constexpr uint32_t kDelay = ZhTwHqFont::AUTO_START_DELAY_MS;
  for (const uint32_t t : {0u, kDelay - 1, kDelay, kDelay * 10}) {
    EXPECT_EQ(ZhTwHqFont::offerStep(true, t, true, false), OfferStep::Skip) << t;
    EXPECT_EQ(ZhTwHqFont::offerStep(true, t, true, true), OfferStep::Skip) << "over Confirm too";
    EXPECT_EQ(ZhTwHqFont::offerStep(false, t, true, false), OfferStep::Skip);
  }
}

TEST(ZhTwHqFontPixelOffer, NoSavedNetworkOrLowBatteryWaitsForConfirm) {
  EXPECT_FALSE(ZhTwHqFont::offerStartsByItself(true, false, true)) << "never scans uninvited";
  EXPECT_FALSE(ZhTwHqFont::offerStartsByItself(true, true, false)) << "battery";
  EXPECT_FALSE(ZhTwHqFont::offerStartsByItself(false, true, true)) << "the Settings run";
  for (const uint32_t t : {0u, ZhTwHqFont::AUTO_START_DELAY_MS, UINT32_MAX}) {
    EXPECT_EQ(ZhTwHqFont::offerStep(false, t, false, false), OfferStep::Wait) << t;
  }
  EXPECT_EQ(ZhTwHqFont::offerStep(false, 0, false, true), OfferStep::Connect);
}

TEST(ZhTwHqFontPixelOffer, TheActivityAnnouncesOnceAndConnectsOnlyFromTheLoop) {
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  const auto check = between(activity, "void ZhTwHqFontActivity::runCheck()", "\n}\n");
  ASSERT_FALSE(check.empty());
  const auto starts = check.find("offerStartsByItself_ = ZhTwHqFont::offerStartsByItself(");
  ASSERT_NE(starts, std::string::npos);
  const auto offer = check.find("setState(State::Offer);");
  EXPECT_LT(starts, offer);
  EXPECT_LT(check.find("offerShownAt_ = millis();"), offer);
  const auto ifBlock = between(check, "offerStartsByItself_ = ZhTwHqFont::offerStartsByItself(", "startNetwork();");
  EXPECT_NE(ifBlock.find("return;"), std::string::npos) << "the offer never connects from runCheck";
  const auto network = check.find("const bool savedNetwork = WIFI_STORE.getCredentialCount() > 0;");
  ASSERT_NE(network, std::string::npos);
  EXPECT_LT(network, starts);
  // Only the automatic HQ run counts down (the reader's prompt and the basic font's offer reach this
  // offer too and never do).
  EXPECT_NE(ifBlock.find("offerStartsByItself(\n        mode_ == Mode::Auto && kind_ == Kind::Hq, savedNetwork,"),
            std::string::npos);
  EXPECT_NE(ifBlock.find("LowBatteryGuard::unattendedAllowed() && !LowBatteryGuard::warning()"), std::string::npos);

  const auto loop = between(activity, "void ZhTwHqFontActivity::loop()", "\n}\n");
  const auto offerCase = between(loop, "case State::Offer: {", "case State::Done:");
  ASSERT_FALSE(offerCase.empty());
  EXPECT_NE(offerCase.find("mappedInput.isPressed(MappedInputManager::Button::Back)"), std::string::npos)
      << "a held Back also skips";
  EXPECT_NE(offerCase.find("ZhTwHqFont::offerStep(offerStartsByItself_, millis() - offerShownAt_, backNow, confirm)"),
            std::string::npos);
  EXPECT_LT(offerCase.find("case ZhTwHqFont::OfferStep::Skip:"), offerCase.find("finish();"));
  EXPECT_NE(between(offerCase, "case ZhTwHqFont::OfferStep::Connect:", "break;").find("startNetwork();"),
            std::string::npos);

  const auto render = between(activity, "case State::Offer: {\n      renderer.drawCenteredText", "break;");
  ASSERT_FALSE(render.empty());
  EXPECT_NE(render.find("if (offerStartsByItself_)"), std::string::npos);
  EXPECT_LT(render.find("if (offerStartsByItself_)"), render.find("tr(STR_HQ_FONT_AUTO_START)"));
  EXPECT_NE(render.find("megabytes(installer_.bytesToDownload())"), std::string::npos) << "the size stays";
  EXPECT_NE(render.find("tr(STR_HQ_FONT_SKIP), tr(STR_CONNECT)"), std::string::npos);
}

TEST(ZhTwHqFontPixelOffer, TheAnnouncementIsTranslatedWithOneSecondsField) {
  for (const char* path : {"lib/I18n/translations/english.yaml", "lib/I18n/translations/chinese-traditional.yaml"}) {
    const auto yaml = source(path);
    const auto key = yaml.find("\nSTR_HQ_FONT_AUTO_START: \"");
    ASSERT_NE(key, std::string::npos) << path;
    const auto line = yaml.substr(key + 1, yaml.find('\n', key + 1) - key - 1);
    const auto first = line.find("%u");
    ASSERT_NE(first, std::string::npos) << path;
    EXPECT_EQ(line.find('%', first + 1), std::string::npos) << path << ": exactly one format field";
  }
}

// ---- Board separation by family name -------------------------------------------------------------

TEST(ZhTwHqFontPixelNames, FamiliesAreIdentifiedByNameOnly) {
  EXPECT_STREQ(ZhTwHqFont::KAI_VECTOR_FAMILY, ZhTwHqFont::X4C_PACKAGE.family);
  EXPECT_STREQ(ZhTwHqFont::KAI_PIXEL_FAMILY, ZhTwHqFont::X4C_PIXEL_PACKAGE.family);
  static_assert(ZhTwHqFont::sameName("KaiPixel", ZhTwHqFont::KAI_PIXEL_FAMILY));
  static_assert(!ZhTwHqFont::sameName("KaiPixe", ZhTwHqFont::KAI_PIXEL_FAMILY));
  static_assert(!ZhTwHqFont::sameName("KaiPixel2", ZhTwHqFont::KAI_PIXEL_FAMILY));

  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto header = source("src/util/ZhTwHqFontInstaller.h");
  EXPECT_NE(header.find("enum class AppliedHq : uint8_t { None, X3Hd, KaiPixel, KaiVector };"), std::string::npos);
  EXPECT_NE(header.find("AppliedHq appliedPackage(const char* family);"), std::string::npos);
  // No package object is used to identify a family, and no address comparison picks the board.
  EXPECT_EQ(installer.find("&ZhTwHqFont::X4C_PACKAGE"), std::string::npos) << "obsolete v1 X4C descriptors";
  EXPECT_EQ(installer.find("ZhTwHqFont::X4C_PACKAGE."), std::string::npos);
  EXPECT_EQ(installer.find("== &ZhTwHqFont::"), std::string::npos);
  EXPECT_EQ(installer.find("ZhTwHqFont::BASE_URL"), std::string::npos) << "the URL comes from the package";
  // The X3 branch names only the X3 package; the X4C branch only KaiPixel.
  const auto x4c = branch(installer, "const ZhTwHqFont::Package* boardPackage()",
                          "#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C");
  EXPECT_NE(x4c.find("X4C_PIXEL_PACKAGE"), std::string::npos);
  EXPECT_EQ(x4c.find("X3_PACKAGE"), std::string::npos);
  const auto applied = between(installer, "AppliedHq appliedPackage(const char* family) {", "\n}\n");
  const auto appliedX4c = branch(applied, "{", "#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C");
  EXPECT_NE(appliedX4c.find("ZhTwHqFont::KAI_PIXEL_FAMILY"), std::string::npos);
  EXPECT_NE(appliedX4c.find("ZhTwHqFont::KAI_VECTOR_FAMILY"), std::string::npos);
  EXPECT_EQ(appliedX4c.find("PACKAGE"), std::string::npos);
  for (const char* outside : {"src/SdCardFontSystem.cpp", "src/ReaderFontSizes.cpp"}) {
    const auto text = source(outside);
    for (const char* package : {"X4C_PACKAGE", "X3_PACKAGE", "X4C_PIXEL_PACKAGE", "BASE_URL"}) {
      EXPECT_EQ(text.find(std::string("ZhTwHqFont::") + package), std::string::npos) << outside << " " << package;
    }
  }
  const auto fs = source("src/SdCardFontSystem.cpp");
  const auto revert = between(fs, "bool revertHqFont(const SdCardFontRegistry& registry)", "\n}\n");
  EXPECT_NE(revert.find("applied == zh_tw_hq_font::AppliedHq::KaiPixel"), std::string::npos);
  EXPECT_NE(revert.find("zh_tw_hq_font::legacyFamily()"), std::string::npos);
}

// ---- Sizes ---------------------------------------------------------------------------------------

TEST(ZhTwHqFontPixelSizes, ExactlyTheTenEvenSizesTenToTwentyEightAndTheLicence) {
  const auto& p = ZhTwHqFont::X4C_PIXEL_PACKAGE;
  ASSERT_EQ(p.count, 11u);
  for (size_t i = 0; i < 10; ++i) {
    char want[32];
    std::snprintf(want, sizeof(want), "KaiPixel_%u.cpfont", static_cast<unsigned>(10 + 2 * i));
    EXPECT_STREQ(p.files[i].name, want);
  }
  EXPECT_STREQ(p.files[10].name, "KaiPixel-OFL.txt");
  EXPECT_EQ(ZhTwHqFont::KAI_PIXEL_MAX_POINT_SIZE, 28);
}

TEST(ZhTwHqFontPixelSizes, AStoredLargerSizeIsSnappedOnlyByASuccessfulLoad) {
  // Activation never writes the size (v1 and KaiPixel alike).
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto activate = between(installer, "bool activateIfManaged(", "\n}\n");
  ASSERT_FALSE(activate.empty());
  EXPECT_EQ(activate.find("fontPointSize ="), std::string::npos);
  // Boot: the size is persisted only inside the branch where the reader family loaded, and not for
  // the stand-in of a KaiPixel that did not load.
  const auto fs = source("src/SdCardFontSystem.cpp");
  const auto load = between(fs, "if (loadReaderFamily(*family, renderer, readerPointSize)) {", "} else {");
  ASSERT_FALSE(load.empty());
  EXPECT_NE(load.find("if (standInFor_.empty()) snapFontPointSizeTo(manager_.currentPointSize());"),
            std::string::npos);
  const auto before = between(fs, "const uint8_t readerPointSize =", "if (loadReaderFamily(*family, renderer, readerPointSize))");
  EXPECT_EQ(before.find("snapFontPointSizeTo"), std::string::npos) << "never before the load";
  const auto ensure = between(fs, "void SdCardFontSystem::ensureLoadedImpl(GfxRenderer& renderer) {", "\n}\n");
  ASSERT_FALSE(ensure.empty());
  size_t loads = 0;
  for (auto at = ensure.find("if (loadReaderFamily("); at != std::string::npos;
       at = ensure.find("if (loadReaderFamily(", at + 1)) {
    const auto body = ensure.substr(at, ensure.find('}', at) - at);
    EXPECT_NE(body.find("if (standInFor_.empty()) snapFontPointSizeTo(manager_.currentPointSize());"),
              std::string::npos)
        << body;
    ++loads;
  }
  EXPECT_EQ(loads, 2u) << "the size-swap retry and the full load";
}

// ---- A hand-picked KaiPixel survives a failed load -----------------------------------------------

TEST(ZhTwHqFontPixelKeep, OnlyTheUsersOwnKaiPixelIsKeptOnFailure) {
  EXPECT_TRUE(ZhTwHqFont::pixelFailureKeepsSelection(true, false));
  EXPECT_FALSE(ZhTwHqFont::pixelFailureKeepsSelection(true, true)) << "managed: pixelRevert() decides";
  EXPECT_FALSE(ZhTwHqFont::pixelFailureKeepsSelection(false, false)) << "every other family as before";
  EXPECT_FALSE(ZhTwHqFont::pixelFailureKeepsSelection(false, true));
}

TEST(ZhTwHqFontPixelKeep, AFailedLoadStandsInAndNeverClearsTheSelection) {
  const auto fs = source("src/SdCardFontSystem.cpp");
  const auto keep = between(fs, "bool SdCardFontSystem::keepsSelectionOnFailure(const std::string& family) {", "\n}\n");
  ASSERT_FALSE(keep.empty());
  EXPECT_NE(keep.find("ZhTwHqFont::pixelFailureKeepsSelection("), std::string::npos);
  EXPECT_NE(keep.find("SETTINGS.zhTwHqFontAuto != 0"), std::string::npos);
  EXPECT_NE(keep.find("#if CROSSFADE_CUSTOM_ZH_TW && defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C"),
            std::string::npos)
      << "X4C only";

  const auto reader = between(fs, "bool SdCardFontSystem::loadReaderFamily(", "\n}\n");
  ASSERT_FALSE(reader.empty());
  EXPECT_LT(reader.find("standInFor_.clear();"), reader.find("manager_.loadFamily(family, renderer, pointSize)"));
  EXPECT_NE(reader.find("const bool keptPixel = keepsSelectionOnFailure(family.name);"), std::string::npos);
  EXPECT_NE(reader.find("standInFor_ = family.name;"), std::string::npos);
  EXPECT_EQ(reader.find("SETTINGS."), std::string::npos) << "the stand-in writes no setting";

  // Every place a failed reader load used to clear the selection asks first.
  size_t clears = 0;
  for (const char* from : {"Failed to load SD font family: %s (clearing)\", SETTINGS.sdFontFamilyName",
                           "Failed to swap reader size for %s (clearing)",
                           "Failed to load SD font family: %s (clearing)\", wantedFamily"}) {
    const auto at = fs.find(from);
    ASSERT_NE(at, std::string::npos) << from;
    const auto window = fs.substr(at > 400 ? at - 400 : 0, 400);
    EXPECT_NE(window.find("keepsSelectionOnFailure("), std::string::npos) << from;
    ++clears;
  }
  EXPECT_EQ(clears, 3u);

  // The selection resolves to the stand-in, and repeated calls do not retry the same failed load.
  const auto resolve = between(fs, "int SdCardFontSystem::resolveFontId(", "\n}\n");
  EXPECT_NE(resolve.find("standInFor_ == familyName && loaded == embedded_font::FAMILY_NAME"), std::string::npos);
  const auto ensure = between(fs, "void SdCardFontSystem::ensureLoadedImpl(GfxRenderer& renderer) {", "\n}\n");
  EXPECT_NE(ensure.find("standInFor_ == wantedName"), std::string::npos);
  EXPECT_NE(ensure.find("!registryWasDirty"), std::string::npos);
}

// ---- The SD PSRAM header and the SDK's -----------------------------------------------------------

TEST(ZhTwHqFontPixelHeaders, TheSdHeaderNoLongerShadowsTheSdkFontPsram) {
  EXPECT_FALSE(exists("lib/EpdFont/FontPsram.h")) << "it hid freeink-sdk-x4c's FontPsram.h from TtfEpdFont.h";
  EXPECT_TRUE(exists("lib/EpdFont/SdFontPsram.h"));
  for (const char* user : {"lib/EpdFont/SdCardFont.cpp", "lib/EpdFont/SdGlyphCache.h", "src/SdCardFontSystem.cpp"}) {
    const auto text = source(user);
    EXPECT_NE(text.find("SdFontPsram.h"), std::string::npos) << user;
    EXPECT_EQ(text.find("#include \"FontPsram.h\""), std::string::npos) << user;
  }
  // The TTF path keeps the SDK header.
  EXPECT_NE(source("lib/EpdFont/TtfEpdFont.h").find("#include <FontPsram.h>"), std::string::npos);
}
