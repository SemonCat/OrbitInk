// CrossPoint 2.1 UX ports: the pure decisions behind the UI font picker, the Controls groups, the
// landscape side-button swap, the "Go to %" keypad and the About SD rows.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "activities/reader/PercentKeypad.h"
#include "activities/settings/ControlsGroups.h"
#include "util/SdSpaceText.h"
#include "util/SideButtonOrientation.h"
#include "util/UiFontPolicy.h"

namespace {

// ---- UI font ----------------------------------------------------------------------------------

TEST(UiFontPolicy, OnlyFamiliesThatCoverEveryUiSizeOrRenderAnySizeAreOffered) {
  using ui_font::FamilyFacts;
  EXPECT_TRUE(ui_font::offered(FamilyFacts{true, false}, false)) << "X3 .cpfont family with the 14pt UI size";
  EXPECT_FALSE(ui_font::offered(FamilyFacts{false, false}, false)) << "reader-only sizes: never offered";
  EXPECT_FALSE(ui_font::offered(FamilyFacts{false, true}, false)) << "a TTF is not renderable on the X3";
  EXPECT_TRUE(ui_font::offered(FamilyFacts{false, true}, true)) << "X4C renders a TTF at the UI size";
}

TEST(UiFontPolicy, X3HeapGuardsBeforeAndAfterLoading) {
  EXPECT_FALSE(ui_font::roomToLoad(ui_font::MIN_LARGEST_BLOCK_BEFORE - 1));
  EXPECT_TRUE(ui_font::roomToLoad(ui_font::MIN_LARGEST_BLOCK_BEFORE));
  EXPECT_FALSE(ui_font::roomAfterLoad(ui_font::MIN_FREE_AFTER - 1)) << "kept only with room left for sync TLS";
  EXPECT_TRUE(ui_font::roomAfterLoad(ui_font::MIN_FREE_AFTER));
  EXPECT_GE(ui_font::MIN_LARGEST_BLOCK_BEFORE, 20u * 1024u) << "at least the TLS block BookOrbit sync needs";
}

TEST(UiFontPolicy, AbsentOrUnusableFamiliesFallBackToTheDefaultFonts) {
  using ui_font::Source;
  EXPECT_EQ(ui_font::sourceFor(false, false, false, false), Source::Default);
  EXPECT_EQ(ui_font::sourceFor(true, false, false, false), Source::Unavailable) << "card removed / renamed";
  EXPECT_EQ(ui_font::sourceFor(true, true, false, false), Source::Unavailable) << "found but not offered";
  EXPECT_EQ(ui_font::sourceFor(true, true, true, true), Source::ReaderFonts) << "shares the reader's loaded sizes";
  EXPECT_EQ(ui_font::sourceFor(true, true, true, false), Source::OwnFonts);
}

// ---- Controls groups --------------------------------------------------------------------------

TEST(ControlsGroups, EveryControlsKeyLandsInTheGroupUpstreamUses) {
  using controls_groups::Group;
  using controls_groups::inGroup;
  EXPECT_TRUE(inGroup("frontButtonFollowOrientation", Group::Front));
  EXPECT_TRUE(inGroup("readerFrontButtonsEnabled", Group::Front));
  EXPECT_TRUE(inGroup("longPressMenuFunction", Group::Front));
  EXPECT_TRUE(inGroup("backShortToFileBrowser", Group::Front));
  EXPECT_TRUE(inGroup("sideButtonLayout", Group::Side));
  EXPECT_TRUE(inGroup("sideButtonFollowOrientation", Group::Side));
  EXPECT_TRUE(inGroup("shortPwrBtn", Group::Power));
  EXPECT_TRUE(inGroup("pwrBtnFootnoteBack", Group::Power));
  EXPECT_TRUE(inGroup("touchReaderControls", Group::Touch));
  // Shared by both button pages, as in CrossPoint 2.1.
  EXPECT_TRUE(inGroup("longPressButtonBehavior", Group::Front));
  EXPECT_TRUE(inGroup("longPressButtonBehavior", Group::Side));
  EXPECT_FALSE(inGroup("longPressButtonBehavior", Group::Root));
  // Everything else stays on the Controls page itself.
  for (const char* key : {"tiltPageTurn", "hideButtonHints", static_cast<const char*>(nullptr)}) {
    EXPECT_TRUE(inGroup(key, Group::Root)) << (key ? key : "(action)");
    EXPECT_FALSE(inGroup(key, Group::Front));
    EXPECT_FALSE(inGroup(key, Group::Side));
  }
}

// ---- Side buttons -----------------------------------------------------------------------------

TEST(SideButtons, DefaultsAndPortraitAreUnchanged) {
  using namespace side_buttons;
  for (const auto o : {Orientation::Portrait, Orientation::LandscapeClockwise, Orientation::PortraitInverted,
                       Orientation::LandscapeCounterClockwise}) {
    EXPECT_FALSE(swapped(o, false)) << "opt-in: off by default";
  }
  EXPECT_FALSE(swapped(Orientation::Portrait, true));
  EXPECT_FALSE(swapped(Orientation::PortraitInverted, true)) << "OrbitInk keeps its inverted mapping";
  EXPECT_EQ(pageButton(Layout::PrevNext, false, false), Physical::Up);
  EXPECT_EQ(pageButton(Layout::PrevNext, true, false), Physical::Down);
  EXPECT_EQ(pageButton(Layout::NextPrev, false, false), Physical::Down);
  EXPECT_EQ(pageButton(Layout::NextPrev, true, false), Physical::Up);
  EXPECT_EQ(pageButton(Layout::Disabled, false, false), Physical::None);
  EXPECT_EQ(pageButton(Layout::Disabled, true, true), Physical::None);
}

TEST(SideButtons, LandscapeReversesBothLayoutsWhenFollowing) {
  using namespace side_buttons;
  EXPECT_TRUE(swapped(Orientation::LandscapeClockwise, true));
  EXPECT_TRUE(swapped(Orientation::LandscapeCounterClockwise, true));
  EXPECT_EQ(pageButton(Layout::PrevNext, false, true), Physical::Down);
  EXPECT_EQ(pageButton(Layout::PrevNext, true, true), Physical::Up);
  EXPECT_EQ(pageButton(Layout::NextPrev, false, true), Physical::Up);
  EXPECT_EQ(pageButton(Layout::NextPrev, true, true), Physical::Down);
}

// ---- Percent keypad ---------------------------------------------------------------------------

TEST(PercentKeypad, FirstDigitReplacesThenDigitsAppendUpTo100) {
  PercentKeypad k(37);
  EXPECT_EQ(k.value(), 37);
  EXPECT_FALSE(k.typed());
  EXPECT_EQ(k.press(4), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.value(), 4) << "first digit replaces the starting position";
  EXPECT_EQ(k.press(2), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.value(), 42);
  EXPECT_EQ(k.press(0), PercentKeypad::Outcome::Refused) << "420 > 100";
  EXPECT_EQ(k.value(), 42);
  EXPECT_EQ(k.press(PercentKeypad::KEY_DELETE), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.value(), 4);
  EXPECT_EQ(k.press(PercentKeypad::KEY_DELETE), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.value(), 0);
  EXPECT_EQ(k.press(1), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.press(0), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.press(0), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.value(), 100);
  EXPECT_EQ(k.press(0), PercentKeypad::Outcome::Refused);
  EXPECT_EQ(k.press(PercentKeypad::KEY_OK), PercentKeypad::Outcome::Confirmed);
  EXPECT_EQ(k.value(), 100);
}

TEST(PercentKeypad, StartingValueIsClampedAndOkKeepsItUntyped) {
  EXPECT_EQ(PercentKeypad(-5).value(), 0);
  EXPECT_EQ(PercentKeypad(250).value(), 100);
  PercentKeypad k(63);
  EXPECT_EQ(k.press(PercentKeypad::KEY_OK), PercentKeypad::Outcome::Confirmed);
  EXPECT_EQ(k.value(), 63);
}

TEST(PercentKeypad, FocusWrapsAcrossRowsAndColumnsAndSelectPressesIt) {
  PercentKeypad k(10);
  EXPECT_EQ(k.focus(), 0) << "starts on 1, as upstream";
  k.move(0, -1);
  EXPECT_EQ(k.focus(), 2) << "left from 1 wraps to 3";
  k.move(-1, 0);
  EXPECT_EQ(k.focus(), 11) << "up from 3 wraps to OK";
  EXPECT_EQ(k.pressFocused(), PercentKeypad::Outcome::Confirmed);
  k.move(0, -1);  // 0
  EXPECT_EQ(PercentKeypad::KEYS[k.focus()], 0);
  k.move(0, -1);  // Del
  EXPECT_EQ(PercentKeypad::KEYS[k.focus()], PercentKeypad::KEY_DELETE);
  k.move(1, 0);  // wraps to the top row
  EXPECT_EQ(PercentKeypad::KEYS[k.focus()], 1);
  EXPECT_EQ(k.pressFocused(), PercentKeypad::Outcome::Changed);
  EXPECT_EQ(k.value(), 1);
  k.setFocus(99);  // out of range: ignored
  EXPECT_EQ(PercentKeypad::KEYS[k.focus()], 1);
}

// ---- About SD rows ----------------------------------------------------------------------------

TEST(SdSpace, ReportsCapacityUsedAndAvailable) {
  constexpr uint64_t GIB = 1024ull * 1024 * 1024;
  const auto r = sd_space::rows(true, 32 * GIB, 20 * GIB + GIB / 2);
  ASSERT_TRUE(r.known);
  EXPECT_EQ(r.total, "32.0 GB");
  EXPECT_EQ(r.used, "11.5 GB");
  EXPECT_EQ(r.available, "20.5 GB");
  EXPECT_EQ(sd_space::formatBytes(35ull * 1024 * 1024), "35 MB");
  EXPECT_EQ(sd_space::formatBytes(1024ull * GIB), "1024.0 GB") << "no 32-bit overflow on large cards";
}

TEST(SdSpace, UnreadableOrImplausibleFiguresAreUnknown) {
  EXPECT_FALSE(sd_space::rows(false, 32ull << 30, 1).known) << "getSpace failed";
  EXPECT_FALSE(sd_space::rows(true, 0, 0).known) << "no capacity reported";
  EXPECT_FALSE(sd_space::rows(true, 100, 200).known) << "more free than capacity";
  const auto full = sd_space::rows(true, 8ull << 30, 0);
  ASSERT_TRUE(full.known);
  EXPECT_EQ(full.available, "0 MB");
}

}  // namespace

// Review b2d4bdf P2-1: a UI family loaded on its own gives way before the reader loads that family
// (the same family and point size map to one font id, so the reader's load would fail and clear
// the reader selection, e.g. the reader at 14 pt on zh-TW builds or 8/10/12 pt elsewhere).
TEST(UiFontPolicy, AUiFamilyLoadedOnItsOwnYieldsWhenTheReaderLoadsTheSameFamily) {
  using ui_font::uiFontYieldsToReader;
  EXPECT_TRUE(uiFontYieldsToReader(true, "Bookerly", "Bookerly", false, "OrbitInkKai"));
  EXPECT_FALSE(uiFontYieldsToReader(true, "Bookerly", "Literata", false, "OrbitInkKai")) << "another reader family";
  EXPECT_FALSE(uiFontYieldsToReader(false, "Bookerly", "Bookerly", false, "OrbitInkKai")) << "no UI font of its own";
  EXPECT_FALSE(uiFontYieldsToReader(true, "", "Bookerly", false, "OrbitInkKai"));
  // The legacy zh-TW family read through the embedded family on an embedded-font image.
  EXPECT_TRUE(uiFontYieldsToReader(true, "OrbitInkKai", "GuanKiapTsingKhai", true, "OrbitInkKai"));
  EXPECT_FALSE(uiFontYieldsToReader(true, "OrbitInkKai", "GuanKiapTsingKhai", false, "OrbitInkKai"))
      << "an image without the embedded font never reads it";
  EXPECT_TRUE(uiFontYieldsToReader(true, "OrbitInkKai", "OrbitInkKai", false, "OrbitInkKai"));
}

namespace {
std::string repoSource(const char* path) {
  std::ifstream file(std::string(REPO_ROOT) + "/" + path);
  return {std::istreambuf_iterator<char>(file), {}};
}
std::string section(const std::string& text, const char* from, const char* to) {
  const auto a = text.find(from);
  if (a == std::string::npos) return {};
  return text.substr(a, text.find(to, a + 1) - a);
}
}  // namespace

TEST(UiFontPolicy, TheReaderLoadRunsAfterTheCollidingUiFontIsUnloaded) {
  const auto fs = repoSource("src/SdCardFontSystem.cpp");
  const auto ensure = section(fs, "void SdCardFontSystem::ensureLoaded(GfxRenderer& renderer) {", "\n}\n");
  ASSERT_FALSE(ensure.empty());
  const auto yields = ensure.find("ui_font::uiFontYieldsToReader(");
  const auto unload = ensure.find("unloadUiFont(renderer);");
  const auto load = ensure.find("ensureLoadedImpl(renderer);");
  ASSERT_NE(yields, std::string::npos);
  EXPECT_LT(yields, unload);
  EXPECT_LT(unload, load);
  EXPECT_NE(ensure.find("registry_.findFamilyOrEmbedded(SETTINGS.sdFontFamilyName)"), std::string::npos);
  EXPECT_NE(ensure.find("embedded_font::LEGACY_SD_FAMILY"), std::string::npos);
}

// Review b2d4bdf P2-2: screens opened on a Select PRESS must not act on that press's release.
TEST(NewScreens, AboutClosesOnAPressNotOnTheReleaseOfTheSelectThatOpenedIt) {
  const auto about = section(repoSource("src/activities/settings/AboutActivity.cpp"), "void AboutActivity::loop()", "\n}\n");
  ASSERT_FALSE(about.empty());
  EXPECT_NE(about.find("wasPressed(MappedInputManager::Button::Confirm)"), std::string::npos);
  EXPECT_NE(about.find("wasPressed(MappedInputManager::Button::Back)"), std::string::npos);
  EXPECT_EQ(about.find("wasReleased"), std::string::npos);
}
