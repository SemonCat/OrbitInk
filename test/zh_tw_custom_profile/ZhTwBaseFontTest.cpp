// The basic Chinese font of UI-subset images (ZhTwBaseFont.h): the pinned file, the boot, offer and
// prompt decisions, the verified marker, the recovery header scan, and their wiring in the
// firmware sources (offline, incomplete, corrupt, upgrade and selection cases).
#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "ZhTwBaseFont.h"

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
size_t count(const std::string& text, const char* needle) {
  size_t n = 0;
  for (auto p = text.find(needle); p != std::string::npos; p = text.find(needle, p + 1)) ++n;
  return n;
}
bool readFile(const char* path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}
// The pinned asset's real first 96 bytes (OrbitInkKai-a6dffac61a87.oief).
std::vector<uint8_t> pinnedHeader() {
  const uint32_t words[] = {0x4645494Fu, 0x00600001u, 0x03E8002Cu, 0xFF880370u, 0x004803E8u, 0x00003FB9u,
                            0x00003FB9u, 0x00000000u, 0x00000060u, 0x00002060u, 0x00002160u, 0x00002160u,
                            0x00021F28u, 0x00021FB8u, 0x00023FB8u, 0x000E6BFDu, 0x0010ABB8u, 0x2A7E22A0u,
                            0x6962724Fu, 0x6B6E4974u, 0x0069614Bu, 0x00000000u, 0x00002D2Eu, 0x00000000u};
  std::vector<uint8_t> h;
  for (uint32_t w : words)
    for (int i = 0; i < 4; ++i) h.push_back((w >> (8 * i)) & 0xFF);
  return h;
}
}  // namespace

// ---- The pinned file -------------------------------------------------------------------------------

TEST(ZhTwBaseFont, PinnedFileNameUrlPathSizeAndHashAgree) {
  const auto& p = ZhTwBaseFont::PACKAGE;
  ASSERT_EQ(p.count, 1u);
  EXPECT_STREQ(p.family, "OrbitInkKai") << "the embedded family's own name";
  EXPECT_STREQ(p.root, "/fonts");
  EXPECT_TRUE(p.replaceMismatch);
  EXPECT_STREQ(p.baseUrl, "https://github.com/SemonCat/OrbitInk/releases/download/orbitink-fonts-base-v1/");
  EXPECT_STREQ(p.files[0].name, "OrbitInkKai-a6dffac61a87.oief");
  EXPECT_EQ(p.files[0].size, 1092536u);
  EXPECT_STREQ(p.files[0].sha256, "a6dffac61a870c51dfb406906c16edd065da2e543a826bba7aff87213e140ea9");
  EXPECT_EQ(std::string(p.files[0].sha256).substr(0, 12) + ".oief", std::string(p.files[0].name).substr(12))
      << "the name is content-addressed";
  EXPECT_EQ(std::string(ZhTwBaseFont::PATH),
            std::string(p.root) + "/" + p.family + "/" + p.files[0].name);
  uint8_t sha[32];
  EXPECT_TRUE(ZhTwHqFont::parseSha256(p.files[0].sha256, sha));
  EXPECT_LT(ZhTwHqFont::totalBytes(p), ZhTwHqFont::AUTO_ASK_ABOVE_BYTES) << "small: downloads like a v1 package";
}

TEST(ZhTwBaseFont, MatchesThePinnedFixtureWhenGiven) {
  const char* path = std::getenv("ORBITINK_EMBEDDED_FONT_ASSET");
  if (path == nullptr || *path == '\0') GTEST_SKIP() << "set ORBITINK_EMBEDDED_FONT_ASSET to the pinned .oief";
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(readFile(path, bytes));
  EXPECT_EQ(bytes.size(), ZhTwBaseFont::SIZE);
  EXPECT_TRUE(ZhTwBaseFont::isBaseHeader(bytes.data()));
  EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.begin() + 96), pinnedHeader());
}

TEST(ZhTwBaseFont, HeaderRecognitionAndScanFindOnlyThePinnedAsset) {
  auto h = pinnedHeader();
  EXPECT_TRUE(ZhTwBaseFont::isBaseHeader(h.data()));
  for (const size_t at : {0u, 4u, 6u, 64u, 68u, 72u}) {
    auto bad = h;
    bad[at] ^= 0x01;
    EXPECT_FALSE(ZhTwBaseFont::isBaseHeader(bad.data())) << "byte " << at;
  }
  EXPECT_FALSE(ZhTwBaseFont::isBaseHeader(nullptr));
  // A fake image: the subset's own header (other size and hash) first, then the pinned one.
  std::vector<uint8_t> image(4096, 0xFF);
  auto subset = h;
  subset[64] = 0x10;
  std::copy(subset.begin(), subset.end(), image.begin() + 1000);
  std::copy(h.begin(), h.end(), image.begin() + 2052);
  image[3001] = 'O';  // unaligned magic is never a candidate
  image[3002] = 'I';
  image[3003] = 'E';
  image[3004] = 'F';
  std::vector<size_t> found;
  for (size_t i = ZhTwBaseFont::nextMagic(image.data(), image.size(), 0); i < image.size();
       i = ZhTwBaseFont::nextMagic(image.data(), image.size(), i + 1)) {
    found.push_back(i);
  }
  EXPECT_EQ(found, (std::vector<size_t>{1000, 2052}));
  EXPECT_FALSE(ZhTwBaseFont::isBaseHeader(image.data() + 1000));
  EXPECT_TRUE(ZhTwBaseFont::isBaseHeader(image.data() + 2052));
  EXPECT_EQ(ZhTwBaseFont::nextMagic(image.data(), 2, 0), 2u) << "never reads past the buffer";
  // The 4501 images' known offsets are aligned like every linked asset.
  for (const uint32_t off : ZhTwBaseFont::KNOWN_IMAGE_OFFSETS) EXPECT_EQ(off % ZhTwBaseFont::IMAGE_ALIGN, 0u);
}

// ---- Decisions ---------------------------------------------------------------------------------------

TEST(ZhTwBaseFont, RecoveryRetriesOnlyWhileAValidSourceMetAFailingCard) {
  EXPECT_TRUE(ZhTwBaseFont::shouldAttemptRecovery(true, false, false)) << "upgrade, or a damaged copy";
  EXPECT_FALSE(ZhTwBaseFont::shouldAttemptRecovery(true, false, true)) << "done: no repeat";
  EXPECT_FALSE(ZhTwBaseFont::shouldAttemptRecovery(true, true, false)) << "a usable copy is kept";
  EXPECT_FALSE(ZhTwBaseFont::shouldAttemptRecovery(false, false, false)) << "full or plain image";
  using ZhTwBaseFont::RecoveryOutcome;
  EXPECT_TRUE(ZhTwBaseFont::recoveryDoneAfter(RecoveryOutcome::NoSource)) << "an empty slot is scanned once";
  EXPECT_TRUE(ZhTwBaseFont::recoveryDoneAfter(RecoveryOutcome::Recovered));
  EXPECT_FALSE(ZhTwBaseFont::recoveryDoneAfter(RecoveryOutcome::Retry)) << "full card: next boot tries again";
}

TEST(ZhTwBaseFont, AutoOfferNeedsEveryCondition) {
  EXPECT_TRUE(ZhTwBaseFont::shouldAutoStart(true, false, true, false, true)) << "blank card, first Home";
  EXPECT_FALSE(ZhTwBaseFont::shouldAutoStart(false, false, true, false, true)) << "full or plain image";
  EXPECT_FALSE(ZhTwBaseFont::shouldAutoStart(true, true, true, false, true)) << "already on the card";
  EXPECT_FALSE(ZhTwBaseFont::shouldAutoStart(true, false, false, false, true)) << "not a cold boot to Home";
  EXPECT_FALSE(ZhTwBaseFont::shouldAutoStart(true, false, true, true, true)) << "skipped once: Settings retries";
  EXPECT_FALSE(ZhTwBaseFont::shouldAutoStart(true, false, true, false, false)) << "low battery";
}

TEST(ZhTwBaseFont, SelectionsWaitForTheFontAndArePromptedOncePerBoot) {
  EXPECT_TRUE(ZhTwBaseFont::keepsSelectionWithoutFont(true, false, true));
  EXPECT_FALSE(ZhTwBaseFont::keepsSelectionWithoutFont(true, true, true)) << "loads normally";
  EXPECT_FALSE(ZhTwBaseFont::keepsSelectionWithoutFont(true, false, false)) << "another family: old rules";
  EXPECT_FALSE(ZhTwBaseFont::keepsSelectionWithoutFont(false, false, true)) << "full image: old rules";
  EXPECT_TRUE(ZhTwBaseFont::promptOnOpen(true, false, true, false, true, false)) << "the first open, any route";
  EXPECT_FALSE(ZhTwBaseFont::promptOnOpen(true, false, true, true, true, false)) << "once per boot";
  EXPECT_FALSE(ZhTwBaseFont::promptOnOpen(true, false, true, false, true, true))
      << "declined: not again on a wake into the book (a chip reset clears the per-boot flag)";
  EXPECT_FALSE(ZhTwBaseFont::promptOnOpen(true, false, false, false, true, false)) << "an HQ or SD family reads";
  EXPECT_FALSE(ZhTwBaseFont::promptOnOpen(true, false, true, false, false, false)) << "BMP and XTC need no font";
  EXPECT_FALSE(ZhTwBaseFont::promptOnOpen(true, true, true, false, true, false));
  EXPECT_FALSE(ZhTwBaseFont::promptOnOpen(false, false, true, false, true, false));
}

TEST(ZhTwBaseFont, VerifiedMarkerDescribesOnlyThatExactFile) {
  char text[ZhTwBaseFont::MARKER_MAX];
  const int n = ZhTwBaseFont::formatMarker(text, sizeof(text), ZhTwBaseFont::SIZE, 0x5A21, 0x6000);
  ASSERT_GT(n, 0);
  ASSERT_LT(static_cast<size_t>(n), sizeof(text));
  EXPECT_TRUE(ZhTwBaseFont::markerMatches(text, n, ZhTwBaseFont::SIZE, 0x5A21, 0x6000));
  EXPECT_FALSE(ZhTwBaseFont::markerMatches(text, n, ZhTwBaseFont::SIZE, 0x5A21, 0x6001)) << "copied again";
  EXPECT_FALSE(ZhTwBaseFont::markerMatches(text, n, ZhTwBaseFont::SIZE - 1, 0x5A21, 0x6000)) << "truncated";
  EXPECT_FALSE(ZhTwBaseFont::markerMatches(text, n - 1, ZhTwBaseFont::SIZE, 0x5A21, 0x6000)) << "short marker";
  EXPECT_FALSE(ZhTwBaseFont::markerMatches("", 0, ZhTwBaseFont::SIZE, 0, 0)) << "empty marker";
  EXPECT_FALSE(ZhTwBaseFont::markerMatches(nullptr, 0, ZhTwBaseFont::SIZE, 0, 0));
  text[10] = text[10] == 'a' ? 'b' : 'a';
  EXPECT_FALSE(ZhTwBaseFont::markerMatches(text, n, ZhTwBaseFont::SIZE, 0x5A21, 0x6000)) << "foreign hash";
}

// ---- Wiring --------------------------------------------------------------------------------------------

TEST(ZhTwBaseFont, BootRecoversOnceReadOnlyThenVerifiesBeforeAttaching) {
  const auto setup = source("src/util/ZhTwBaseFontSetup.cpp");
  const auto boot = between(setup, "void prepareAtBoot()", "\n}\n");
  ASSERT_FALSE(boot.empty());
  EXPECT_LT(boot.find("SETTINGS.zhTwBaseFontRecoveryDone = 1;"), boot.find("recoverFromPreviousApp()"))
      << "recorded before the attempt: a crash never repeats it";
  EXPECT_LT(boot.find("SETTINGS.saveToFile();"), boot.find("recoverFromPreviousApp()"));
  const auto retry = between(boot, "if (!ZhTwBaseFont::recoveryDoneAfter(outcome))", "}");
  EXPECT_NE(retry.find("SETTINGS.zhTwBaseFontRecoveryDone = 0;"), std::string::npos) << "cleared only for Retry";
  EXPECT_NE(retry.find("SETTINGS.saveToFile();"), std::string::npos);
  EXPECT_LT(boot.find("usable = copyUsable();"), boot.find("attach();")) << "checked before first use";
  EXPECT_NE(boot.find("if (!usable)"), std::string::npos);
  const auto usable = between(setup, "bool copyUsable()", "\n}\n");
  EXPECT_LT(usable.find("markerSaysVerified()"), usable.find("verifyFile(")) << "hashed once, not every boot";
  const auto recoverFn = between(setup, "ZhTwBaseFont::RecoveryOutcome recoverFromPreviousApp()", "\n}\n");
  EXPECT_LT(recoverFn.find("return RecoveryOutcome::NoSource;"), recoverFn.find("copyToStaging("))
      << "no valid source: done for good";
  EXPECT_NE(between(recoverFn, "if (!copyToStaging(", ";").find("RecoveryOutcome::Retry"), std::string::npos)
      << "a full or failing card after a valid source: retried";
  for (const char* loop : {"bool flashSha256Matches(", "bool locate(", "bool copyToStaging("}) {
    EXPECT_NE(between(setup, loop, "\n}\n").find("yield();"), std::string::npos) << loop << " lets other tasks run";
  }
  EXPECT_EQ(count(setup, "esp_partition_write"), 0u) << "the previous slot is only read";
  EXPECT_EQ(count(setup, "esp_partition_erase"), 0u);
  EXPECT_EQ(count(setup, "esp_ota_set_boot"), 0u);
  const auto recover = between(setup, "ZhTwBaseFont::RecoveryOutcome recoverFromPreviousApp()", "\n}\n");
  EXPECT_LT(recover.find("flashSha256Matches("), recover.find("copyToStaging(")) << "checked before any write";
  EXPECT_LT(recover.find("copyToStaging("), recover.find("installer.inspect(")) << "then checked from the card";
  EXPECT_NE(recover.find("part->address == running->address"), std::string::npos) << "never the running slot";
  const auto copy = between(setup, "bool copyToStaging(", "\n}\n");
  EXPECT_LT(copy.find("ZhTwHqFont::checkSpace("), copy.find("Storage.open(")) << "no write to a full card";
  EXPECT_NE(copy.find("ZhTwHqFont::STAGING_DIR"), std::string::npos) << "only the staging folder is written";
  // Before the first font loads, before the registry is scanned.
  const auto system = source("src/SdCardFontSystem.cpp");
  const auto begin = between(system, "void SdCardFontSystem::begin(", "bool profileAlreadyLoaded");
  EXPECT_LT(begin.find("zh_tw_base_font::prepareAtBoot();"), begin.find("registry_.discover();"));
}

TEST(ZhTwBaseFont, BookTextNeverReadsWithTheSubsetAndSelectionsAreKept) {
  const auto manager = source("lib/EpdFont/SdCardFontManager.cpp");
  const auto load = between(manager, "int SdCardFontManager::loadEmbedded(", "\n}\n");
  EXPECT_NE(load.find("reader ? embedded_font::readerAsset() : embedded_font::uiAsset()"), std::string::npos);
  EXPECT_EQ(load.find("linkedAsset()"), std::string::npos);
  const auto system = source("src/SdCardFontSystem.cpp");
  const auto keeps = between(system, "bool SdCardFontSystem::keepsSelectionOnFailure(", "\n}\n");
  EXPECT_NE(keeps.find("ZhTwBaseFont::keepsSelectionWithoutFont("), std::string::npos);
  EXPECT_LT(keeps.find("keepsSelectionWithoutFont"), keeps.find("pixelFailureKeepsSelection"));
  const auto standIn = between(system, "bool SdCardFontSystem::loadReaderFamily(", "\n}\n");
  EXPECT_NE(standIn.find("embedded_font::readerAsset() == nullptr"), std::string::npos)
      << "a legacy or KaiPixel stand-in needs the full font";
  // The profile still applies on a blank card (the subset renders the UI) without loading a reader.
  const auto profile = between(system, "const auto tryProfile = [&]", "};");
  EXPECT_LT(profile.find("embedded_font::readerAsset() == nullptr"), profile.find("manager_.loadFamily("));
  const auto ui = between(system, "void SdCardFontSystem::ensureEmbeddedUiFallbacks(", "\n}\n");
  EXPECT_NE(ui.find("embedded_font::uiAsset()"), std::string::npos) << "titles and authors from the SD copy";
}

TEST(ZhTwBaseFont, HomeOffersItFirstAndTheReaderAndSettingsReachIt) {
  for (const char* home : {"src/activities/home/HomeActivity.cpp", "src/activities/home/BookOrbitHomeActivity.cpp"}) {
    const auto text = source(home);
    const auto base = text.find("zh_tw_hq_font::beginBaseAutoRun(zh_tw_base_font::fontAvailable())");
    ASSERT_NE(base, std::string::npos) << home;
    EXPECT_LT(base, text.find("zh_tw_hq_font::beginAutoRun()")) << home << ": before the optional HQ run";
    EXPECT_NE(text.find("ZhTwHqFontActivity::Kind::Base"), std::string::npos) << home;
  }
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto autoRun = between(installer, "bool beginBaseAutoRun(", "\n}\n");
  EXPECT_LT(autoRun.find("SETTINGS.zhTwBaseFontAutoDone = 1;"), autoRun.find("return true;"));
  EXPECT_LT(autoRun.find("armed = false;"), autoRun.find("return true;")) << "consumed only when it starts";
  EXPECT_LT(autoRun.find("return false;"), autoRun.find("armed = false;"));
  const auto reader = source("src/activities/reader/ReaderActivity.cpp");
  const auto enter = between(reader, "void ReaderActivity::onEnter()", "void ReaderActivity::openBook()");
  EXPECT_LT(enter.find("sdFontSystem.ensureLoaded(renderer);"), enter.find("ZhTwBaseFont::promptOnOpen("));
  EXPECT_NE(enter.find("ZhTwHqFontActivity::Mode::Prompt"), std::string::npos);
  EXPECT_NE(enter.find("skipInitialRender = false;"), std::string::npos) << "no stale Quick Resume frame";
  EXPECT_NE(enter.find("[this](const ActivityResult&) { openBook(); }"), std::string::npos) << "Back reads on";
  EXPECT_NE(enter.find("SETTINGS.zhTwBaseFontPromptDeclined != 0"), std::string::npos) << "a decline is kept";
  const auto settings = source("src/activities/settings/SettingsActivity.cpp");
  EXPECT_NE(settings.find("StrId::STR_ZH_BASE_FONT, SettingAction::ZhTwBaseFont"), std::string::npos);
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  const auto finish = between(activity, "void ZhTwHqFontActivity::finishInstall()", "\n}\n");
  const auto baseBranch = between(finish, "if (kind_ == Kind::Base) {", "} else {");
  EXPECT_EQ(baseBranch.find("activateIfManaged"), std::string::npos) << "the base font changes no setting";
  EXPECT_NE(baseBranch.find("rememberVerified()"), std::string::npos);
  EXPECT_NE(activity.find("ZhTwBaseFont::PATH"), std::string::npos) << "the offline copy path is shown";
  // Never Wi-Fi uninvited: the basic font's automatic offer always asks and never counts down.
  const auto check = between(activity, "void ZhTwHqFontActivity::runCheck()", "\n}\n");
  EXPECT_NE(check.find("const bool baseAuto = kind_ == Kind::Base && mode_ == Mode::Auto;"), std::string::npos);
  EXPECT_NE(check.find("if (mode_ == Mode::Prompt || baseAuto ||"), std::string::npos);
  EXPECT_NE(check.find("mode_ == Mode::Auto && kind_ == Kind::Hq, savedNetwork,"), std::string::npos);
}

TEST(ZhTwBaseFont, InstallerSetsADamagedCopyAsideOnlyForTheBaseFont) {
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto inspect = between(installer, "Result Installer::inspect(", "\n}\n");
  const auto aside = between(inspect, "if (!facts.finalMatches && package_.replaceMismatch)", "\n      }\n");
  ASSERT_FALSE(aside.empty());
  EXPECT_NE(aside.find("Storage.rename(finalP, badP)"), std::string::npos) << "kept, never deleted";
  EXPECT_EQ(count(installer, "Storage.remove(finalP"), 0u);
  EXPECT_NE(inspect.find("packageHasRegistryFont &&"), std::string::npos)
      << "an .oief competes with no vector file in its folder";
  for (const auto* p : {&ZhTwHqFont::X3_PACKAGE, &ZhTwHqFont::X4C_PACKAGE, &ZhTwHqFont::X4C_PIXEL_PACKAGE}) {
    EXPECT_FALSE(p->replaceMismatch) << p->family << ": a different file is the user's";
    EXPECT_EQ(p->root, nullptr) << p->family;
  }
}

TEST(ZhTwBaseFont, ADeclinedReaderPromptStaysDeclinedUntilTheFontIsAttached) {
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  const auto skip = between(activity, "case ZhTwHqFont::OfferStep::Skip:", "break;");
  EXPECT_NE(skip.find("if (mode_ == Mode::Prompt) zh_tw_base_font::rememberPromptDeclined();"), std::string::npos);
  const auto noWifi = between(activity, "void ZhTwHqFontActivity::onWifiResult(", "\n}\n");
  EXPECT_NE(noWifi.find("if (mode_ == Mode::Prompt) zh_tw_base_font::rememberPromptDeclined();"), std::string::npos)
      << "backing out of the network list declines too";
  EXPECT_EQ(count(activity, "rememberPromptDeclined()"), 2u) << "a failed download is not a decline";
  const auto setup = source("src/util/ZhTwBaseFontSetup.cpp");
  const auto remember = between(setup, "void rememberPromptDeclined()", "\n}\n");
  EXPECT_LT(remember.find("return;"), remember.find("SETTINGS.saveToFile();")) << "saved once, not per skip";
  const auto boot = between(setup, "void prepareAtBoot()", "\n}\n");
  EXPECT_LT(boot.find("attach();"), boot.find("SETTINGS.zhTwBaseFontPromptDeclined = 0;"))
      << "cleared once the font is attached";
}

TEST(ZhTwBaseFont, APartialLegacyPackageWaitsForTheFontInsteadOfReadingLatin) {
  const auto system = source("src/SdCardFontSystem.cpp");
  const auto waits = between(system, "bool SdCardFontSystem::readerWaitsForBaseFont() const {", "\n}\n");
  ASSERT_FALSE(waits.empty());
  EXPECT_NE(waits.find("std::strcmp(name, embedded_font::LEGACY_SD_FAMILY) == 0;"), std::string::npos);
  EXPECT_EQ(waits.find("registry_.findFamily(name) == nullptr"), std::string::npos)
      << "a family on the card whose wanted size only the full font serves still waits (and prompts)";
  EXPECT_LT(waits.find("manager_.currentFamilyName().empty()"), waits.find("LEGACY_SD_FAMILY"))
      << "a legacy size that loads from its own file reads as before";
  EXPECT_TRUE(ZhTwBaseFont::keepsSelectionWithoutFont(true, false, true)) << "family and size are kept";
}

TEST(ZhTwBaseFont, TheFontScreensLeaveOnlyAfterTheKeyIsReleased) {
  EXPECT_FALSE(ZhTwHqFont::leaveNow(true, true)) << "Back still down: its release would reach the book";
  EXPECT_TRUE(ZhTwHqFont::leaveNow(true, false)) << "the frame of the release";
  EXPECT_FALSE(ZhTwHqFont::leaveNow(false, false));
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  EXPECT_EQ(count(activity, "finish();"), 2u) << "close() and the closing branch of loop() only";
  const auto close = between(activity, "void ZhTwHqFontActivity::close()", "\n}\n");
  EXPECT_NE(close.find("ZhTwHqFont::leaveNow(closing_, buttonHeld())"), std::string::npos);
  EXPECT_NE(close.find("finish();"), std::string::npos);
  const auto loop = between(activity, "void ZhTwHqFontActivity::loop()", "\n}\n");
  const auto closing = loop.find("if (closing_) {");
  ASSERT_NE(closing, std::string::npos);
  EXPECT_LT(closing, loop.find("if (workPending_)")) << "checked before anything else runs";
  EXPECT_NE(between(loop, "if (closing_) {", "return;\n  }").find("ZhTwHqFont::leaveNow(closing_, buttonHeld())"),
            std::string::npos);
  for (const char* exit : {"case ZhTwHqFont::OfferStep::Skip:", "case State::Done:", "case State::Failed:"}) {
    const auto branch = between(loop, exit, "break;");
    EXPECT_NE(branch.find("close();"), std::string::npos) << exit;
  }
  EXPECT_NE(between(activity, "void ZhTwHqFontActivity::onWifiResult(", "\n}\n").find("close();"), std::string::npos)
      << "the network list closes on a press: delayed transitions wait too";
  const auto held = between(activity, "bool ZhTwHqFontActivity::buttonHeld() const {", "\n}\n");
  for (const char* key : {"B::Back", "B::Confirm", "B::Power", "B::PageBack", "B::PageForward"}) {
    EXPECT_NE(held.find(key), std::string::npos) << key;
  }
}

TEST(ZhTwBaseFont, SettingsPersistAndEveryNewStringIsTranslated) {
  const auto settings = source("src/CrossPointSettings.cpp");
  for (const char* key : {"zhTwBaseFontAutoDone", "zhTwBaseFontRecoveryDone", "zhTwBaseFontPromptDeclined"}) {
    EXPECT_NE(settings.find(std::string("doc[\"") + key + "\"] = " + key + ";"), std::string::npos) << key;
    EXPECT_NE(settings.find(std::string(key) + " = doc[\"" + key + "\"] | static_cast<uint8_t>(0);"),
              std::string::npos)
        << key;
  }
  const auto en = source("lib/I18n/translations/english.yaml");
  const auto zh = source("lib/I18n/translations/chinese-traditional.yaml");
  for (const char* key : {"STR_ZH_BASE_FONT:", "STR_ZH_BASE_FONT_OFFER:", "STR_ZH_BASE_FONT_COPY_HINT:"}) {
    EXPECT_NE(en.find(std::string("\n") + key), std::string::npos) << key;
    EXPECT_NE(zh.find(std::string("\n") + key), std::string::npos) << key;
  }
}
