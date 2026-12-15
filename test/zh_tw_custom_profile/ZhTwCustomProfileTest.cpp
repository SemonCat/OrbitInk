#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "CustomZhTwProfile.h"

TEST(ZhTwCustomProfile, RequiresEveryPackagedFontSizeBeforeMigration) {
  EXPECT_TRUE(CustomZhTwProfile::assetsComplete(CustomZhTwProfile::REQUIRED_SIZE_MASK));
  EXPECT_FALSE(CustomZhTwProfile::assetsComplete(CustomZhTwProfile::REQUIRED_SIZE_MASK & ~(1u << 14)));
  EXPECT_FALSE(CustomZhTwProfile::assetsComplete(CustomZhTwProfile::REQUIRED_SIZE_MASK & ~(1u << 28)));
}

TEST(ZhTwCustomProfile, MigratesAnExistingInstallExactlyOnce) {
  EXPECT_TRUE(CustomZhTwProfile::shouldApplyDefaults(false, CustomZhTwProfile::REQUIRED_SIZE_MASK));
  EXPECT_FALSE(CustomZhTwProfile::shouldApplyDefaults(true, CustomZhTwProfile::REQUIRED_SIZE_MASK));
  EXPECT_FALSE(CustomZhTwProfile::shouldApplyDefaults(false, 0));
}

TEST(ZhTwCustomProfile, AppliesPerformanceDefaultsOnceAfterFontProfile) {
  EXPECT_TRUE(CustomZhTwProfile::shouldApplyPerformanceDefaults(true, false));
  EXPECT_FALSE(CustomZhTwProfile::shouldApplyPerformanceDefaults(false, false));
  EXPECT_FALSE(CustomZhTwProfile::shouldApplyPerformanceDefaults(true, true));
}

TEST(ZhTwCustomProfile, UsesResponsiveX3Defaults) {
  EXPECT_FALSE(CustomZhTwProfile::DEFAULT_TEXT_ANTI_ALIASING);
  EXPECT_FALSE(CustomZhTwProfile::IDLE_PAGE_PREWARM_ENABLED);
}

TEST(ZhTwCustomProfile, JournalMigrationMovesOnlyTheProductDefaultTheme) {
  using CustomZhTwProfile::journalMigration;
  using CustomZhTwProfile::THEME_BOOKORBIT;
  using CustomZhTwProfile::THEME_JOURNAL;
  // The prior product default (set by the Home migration) moves to Journal and is marked.
  const auto fromDefault = journalMigration(true, false, THEME_BOOKORBIT);
  EXPECT_TRUE(fromDefault.markApplied);
  EXPECT_EQ(fromDefault.theme, THEME_JOURNAL);
  // Any other saved theme is preserved, but the marker is still recorded, so a later deliberate
  // BookOrbit choice is never migrated.
  for (uint8_t theme : {0, 1, 2, 3, 4, 5, 7}) {
    const auto other = journalMigration(true, false, theme);
    EXPECT_TRUE(other.markApplied);
    EXPECT_EQ(other.theme, theme);
  }
  // Once marked, nothing changes -- including a later deliberate BookOrbit.
  const auto chosen = journalMigration(true, true, THEME_BOOKORBIT);
  EXPECT_FALSE(chosen.markApplied);
  EXPECT_EQ(chosen.theme, THEME_BOOKORBIT);
  // Never before the font profile is known-good (the device would otherwise render tofu).
  const auto noFonts = journalMigration(false, false, THEME_BOOKORBIT);
  EXPECT_FALSE(noFonts.markApplied);
  EXPECT_EQ(noFonts.theme, THEME_BOOKORBIT);
}

TEST(ZhTwCustomProfile, FreshProfileReachesJournalThroughBothMigrations) {
  // A fresh device: font profile applied, then the Home migration sets BOOKORBIT, then Journal.
  ASSERT_TRUE(CustomZhTwProfile::shouldApplyHomeDefaults(true, false));
  const auto j = CustomZhTwProfile::journalMigration(true, false, CustomZhTwProfile::THEME_BOOKORBIT);
  EXPECT_EQ(j.theme, CustomZhTwProfile::THEME_JOURNAL);
}

// Embedded-font images: which font the one-time profile applies, and when the SD package later
// replaces an embedded font the profile chose.
TEST(ZhTwCustomProfile, ProfileFontPrefersTheCompletePackageThenTheEmbeddedFont) {
  using CustomZhTwProfile::ProfileFont;
  const uint32_t full = CustomZhTwProfile::REQUIRED_SIZE_MASK;
  const uint32_t partial = full & ~(1u << 22);
  EXPECT_EQ(CustomZhTwProfile::profileFont(false, full, true), ProfileFont::Sd);
  EXPECT_EQ(CustomZhTwProfile::profileFont(false, full, false), ProfileFont::Sd);
  EXPECT_EQ(CustomZhTwProfile::profileFont(false, partial, true), ProfileFont::Embedded);
  EXPECT_EQ(CustomZhTwProfile::profileFont(false, 0, true), ProfileFont::Embedded) << "a blank card";
  EXPECT_EQ(CustomZhTwProfile::profileFont(false, partial, false), ProfileFont::None) << "standard images: as before";
  EXPECT_EQ(CustomZhTwProfile::profileFont(true, 0, true), ProfileFont::None) << "applied once only";
}

TEST(ZhTwCustomProfile, OnlyTheProfilesOwnEmbeddedChoiceMovesToACompletePackage) {
  const uint32_t full = CustomZhTwProfile::REQUIRED_SIZE_MASK;
  EXPECT_TRUE(CustomZhTwProfile::shouldMoveToSdPackage(true, true, true, full));
  EXPECT_FALSE(CustomZhTwProfile::shouldMoveToSdPackage(true, false, true, full)) << "the user picked it";
  EXPECT_FALSE(CustomZhTwProfile::shouldMoveToSdPackage(true, true, false, full)) << "another font is selected";
  EXPECT_FALSE(CustomZhTwProfile::shouldMoveToSdPackage(true, true, true, full & ~(1u << 14))) << "incomplete";
  EXPECT_FALSE(CustomZhTwProfile::shouldMoveToSdPackage(false, true, true, full));
}

TEST(ZhTwCustomProfile, EmbeddedSelectionWithoutTheFontRecoversAReadableUi) {
  // Settings saved by an embedded image (ZH_TW, OrbitInkKai, applied) on the standard image.
  const auto r = CustomZhTwProfile::embeddedSelectionRecovery(false, true, false, true);
  EXPECT_TRUE(r.recover);
  EXPECT_TRUE(r.reapplyProfile) << "a complete package re-applies zh-TW";
  EXPECT_TRUE(r.switchToEnglish) << "Latin UI until then";

  const auto otherLanguage = CustomZhTwProfile::embeddedSelectionRecovery(false, true, false, false);
  EXPECT_TRUE(otherLanguage.recover);
  EXPECT_FALSE(otherLanguage.reapplyProfile) << "never switches a chosen language back to Chinese";
  EXPECT_FALSE(otherLanguage.switchToEnglish);

  EXPECT_FALSE(CustomZhTwProfile::embeddedSelectionRecovery(true, true, false, true).recover) << "image has it";
  EXPECT_FALSE(CustomZhTwProfile::embeddedSelectionRecovery(false, true, true, true).recover)
      << "a real SD family of that name loads as usual";
  EXPECT_FALSE(CustomZhTwProfile::embeddedSelectionRecovery(false, false, false, true).recover)
      << "other selections keep their existing handling";
}

TEST(ZhTwCustomProfile, RecoveredSettingsReachTheSdPackageOrStayInEnglish) {
  const uint32_t full = CustomZhTwProfile::REQUIRED_SIZE_MASK;
  const auto r = CustomZhTwProfile::embeddedSelectionRecovery(false, true, false, true);
  const bool applied = !r.reapplyProfile;
  EXPECT_EQ(CustomZhTwProfile::profileFont(applied, full, false), CustomZhTwProfile::ProfileFont::Sd);
  EXPECT_EQ(CustomZhTwProfile::profileFont(applied, full & ~(1u << 28), false), CustomZhTwProfile::ProfileFont::None);
  EXPECT_EQ(CustomZhTwProfile::profileFont(applied, 0, true), CustomZhTwProfile::ProfileFont::Embedded)
      << "an embedded image reflashed later applies its font again";
}

namespace {
std::string repoSource(const char* path) {
  std::ifstream file(std::string(REPO_ROOT) + "/" + path);
  return {std::istreambuf_iterator<char>(file), {}};
}
std::string between(const std::string& text, const char* from, const char* to) {
  const auto a = text.find(from);
  if (a == std::string::npos) return {};
  const auto b = text.find(to, a);
  return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}
size_t count(const std::string& text, const char* needle) {
  size_t n = 0;
  for (auto p = text.find(needle); p != std::string::npos; p = text.find(needle, p + 1)) ++n;
  return n;
}
}  // namespace

TEST(ZhTwCustomProfile, ExplicitFamilySelectionClearsTheProfilesEmbeddedMarker) {
  // Settings list (device and web): both the built-in and SD branches of the family setter.
  const auto setter = between(repoSource("src/SettingsList.h"), "s.valueSetter = [sdFamilyNames]", "return s;");
  ASSERT_FALSE(setter.empty());
  EXPECT_EQ(count(setter, "SETTINGS.zhTwEmbeddedFontAuto = 0;"), 2u);

  // Reader text settings: a new family, or confirming the current one; the size tab leaves it.
  const auto text = between(repoSource("src/activities/settings/TextSettingsActivity.cpp"),
                            "void TextSettingsActivity::activateRow", "\n}\n");
  const auto family = between(text, "case Tab::Family:", "case Tab::Size:");
  ASSERT_FALSE(family.empty());
  EXPECT_EQ(count(family, "SETTINGS.zhTwEmbeddedFontAuto = 0;"), 2u);
  EXPECT_EQ(count(between(text, "case Tab::Size:", "default:"), "zhTwEmbeddedFontAuto"), 0u);
  const auto applySize = between(repoSource("src/activities/settings/TextSettingsActivity.cpp"),
                                 "void TextSettingsActivity::applySize", "\n}\n");
  ASSERT_FALSE(applySize.empty());
  EXPECT_EQ(count(applySize, "zhTwEmbeddedFontAuto"), 0u);
}
