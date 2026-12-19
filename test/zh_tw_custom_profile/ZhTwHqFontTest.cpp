#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>

#include "CustomZhTwProfile.h"
#include "ZhTwHqFont.h"

using ZhTwHqFont::FileFacts;
using ZhTwHqFont::FileState;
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
size_t count(const std::string& text, const char* needle) {
  size_t n = 0;
  for (auto p = text.find(needle); p != std::string::npos; p = text.find(needle, p + 1)) ++n;
  return n;
}
constexpr Selection kManaged{true, true, true};
}  // namespace

// ---- Package contract ----------------------------------------------------------------------------

TEST(ZhTwHqFont, X3PackageIsTheSevenProfileSizesPlusItsLicence) {
  const auto& p = ZhTwHqFont::X3_PACKAGE;
  EXPECT_STREQ(p.family, "OrbitInkKaiHD");
  ASSERT_EQ(p.count, 8u);
  uint32_t mask = 0;
  for (size_t i = 0; i + 1 < p.count; ++i) {
    int size = 0;
    char tail[16] = {};
    ASSERT_EQ(std::sscanf(p.files[i].name, "OrbitInkKaiHD_%d%15s", &size, tail), 2) << p.files[i].name;
    EXPECT_STREQ(tail, ".cpfont");
    mask |= CustomZhTwProfile::sizeBit(static_cast<uint8_t>(size));
  }
  EXPECT_EQ(mask, CustomZhTwProfile::REQUIRED_SIZE_MASK) << "14 (UI) and every reader size 18..28";
  EXPECT_STREQ(p.files[p.count - 1].name, "OrbitInkKaiHD-OFL.txt");
}

TEST(ZhTwHqFont, X4cPackageIsTheOriginalTtfPlusItsLicence) {
  const auto& p = ZhTwHqFont::X4C_PACKAGE;
  EXPECT_STREQ(p.family, "KaiVector");
  ASSERT_EQ(p.count, 2u);
  EXPECT_STREQ(p.files[0].name, "GuanKiapTsingKhai.ttf");
  EXPECT_STREQ(p.files[1].name, "KaiVector-OFL.txt");
}

TEST(ZhTwHqFont, EveryFileHasALengthAHashAndASafeName) {
  for (const auto* p : {&ZhTwHqFont::X3_PACKAGE, &ZhTwHqFont::X4C_PACKAGE}) {
    EXPECT_LE(p->count, ZhTwHqFont::MAX_FILES);
    std::set<std::string> names;
    for (size_t i = 0; i < p->count; ++i) {
      const auto& f = p->files[i];
      uint8_t sha[32];
      EXPECT_TRUE(ZhTwHqFont::parseSha256(f.sha256, sha)) << f.name;
      EXPECT_GT(f.size, 0u) << f.name;
      EXPECT_TRUE(names.insert(f.name).second) << "duplicate " << f.name;
      EXPECT_EQ(std::strpbrk(f.name, "/\\ %?#"), nullptr) << f.name;
      EXPECT_NE(f.name[0], '.') << f.name;
      EXPECT_LT(std::strlen(f.name), 64u) << "the installer's URL buffer is BASE_URL + 64";
    }
  }
  EXPECT_EQ(ZhTwHqFont::totalBytes(ZhTwHqFont::X4C_PACKAGE), 14675776u + 4187u);
}

TEST(ZhTwHqFont, Sha256HexIsStrict) {
  uint8_t out[32];
  const std::string good(64, 'a');
  EXPECT_TRUE(ZhTwHqFont::parseSha256(good.c_str(), out));
  EXPECT_EQ(out[0], 0xAA);
  EXPECT_FALSE(ZhTwHqFont::parseSha256(std::string(63, 'a').c_str(), out));
  EXPECT_FALSE(ZhTwHqFont::parseSha256(std::string(65, 'a').c_str(), out));
  EXPECT_FALSE(ZhTwHqFont::parseSha256(std::string(64, 'A').c_str(), out));
  EXPECT_FALSE(ZhTwHqFont::parseSha256(nullptr, out));
}

// Owner check against the published files: ORBITINK_HQ_FONT_MANIFEST=<manifest.tsv> (basename size sha256).
TEST(ZhTwHqFont, MatchesThePublishedManifestWhenGiven) {
  const char* path = std::getenv("ORBITINK_HQ_FONT_MANIFEST");
  if (path == nullptr) GTEST_SKIP() << "set ORBITINK_HQ_FONT_MANIFEST to compare with the release manifest";
  std::ifstream in(path);
  ASSERT_TRUE(in) << path;
  size_t matched = 0;
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream row(line);
    std::string name, sha;
    uint64_t size = 0;
    if (!(row >> name >> size >> sha)) continue;
    for (const auto* p : {&ZhTwHqFont::X3_PACKAGE, &ZhTwHqFont::X4C_PACKAGE}) {
      for (size_t i = 0; i < p->count; ++i) {
        if (name != p->files[i].name) continue;
        EXPECT_EQ(size, p->files[i].size) << name;
        EXPECT_EQ(sha, p->files[i].sha256) << name;
        ++matched;
      }
    }
  }
  EXPECT_EQ(matched, ZhTwHqFont::X3_PACKAGE.count + ZhTwHqFont::X4C_PACKAGE.count) << "every firmware file is listed";
}

// ---- Who gets changed ----------------------------------------------------------------------------

TEST(ZhTwHqFont, OnlyTheProfilesUntouchedEmbeddedChoiceIsManaged) {
  EXPECT_TRUE(ZhTwHqFont::isManagedDefault(kManaged));
  EXPECT_FALSE(ZhTwHqFont::isManagedDefault({false, true, true})) << "profile not applied";
  EXPECT_FALSE(ZhTwHqFont::isManagedDefault({true, false, true})) << "user picked OrbitInk Kai";
  EXPECT_FALSE(ZhTwHqFont::isManagedDefault({true, true, false})) << "legacy SD, KaiVector, custom or built-in";
}

TEST(ZhTwHqFont, AutoRunNeedsEveryCondition) {
  EXPECT_TRUE(ZhTwHqFont::shouldAutoStart(true, true, false, true, kManaged));
  EXPECT_FALSE(ZhTwHqFont::shouldAutoStart(false, true, false, true, kManaged)) << "no package for this board";
  EXPECT_FALSE(ZhTwHqFont::shouldAutoStart(true, false, false, true, kManaged))
      << "wake, silent restart, safe home, crash, reader resume";
  EXPECT_FALSE(ZhTwHqFont::shouldAutoStart(true, true, true, true, kManaged)) << "once per device";
  EXPECT_FALSE(ZhTwHqFont::shouldAutoStart(true, true, false, false, kManaged)) << "low battery";
  EXPECT_FALSE(ZhTwHqFont::shouldAutoStart(true, true, false, true, {true, false, true})) << "user choice";
}

TEST(ZhTwHqFont, ActivationTurnsOnTextAaOnlyWithTheFontChange) {
  const auto managed = ZhTwHqFont::activation(kManaged);
  EXPECT_TRUE(managed.apply);
  EXPECT_TRUE(managed.enableTextAa);
  const auto user = ZhTwHqFont::activation({true, false, true});
  EXPECT_FALSE(user.apply);
  EXPECT_FALSE(user.enableTextAa);
}

TEST(ZhTwHqFont, AMissingHqFontFallsBackToTheEmbeddedFontOnlyWhenWeAppliedIt) {
  EXPECT_TRUE(ZhTwHqFont::shouldRevertToEmbedded(true, true, false, true));
  EXPECT_FALSE(ZhTwHqFont::shouldRevertToEmbedded(true, true, true, true)) << "it loads";
  EXPECT_FALSE(ZhTwHqFont::shouldRevertToEmbedded(false, true, false, true)) << "the user picked it";
  EXPECT_FALSE(ZhTwHqFont::shouldRevertToEmbedded(true, false, false, true)) << "another selection";
  EXPECT_FALSE(ZhTwHqFont::shouldRevertToEmbedded(true, true, false, false)) << "no embedded font in this image";
}

// ---- Files ---------------------------------------------------------------------------------------

TEST(ZhTwHqFont, ClassifyNeverOverwritesAndReusesWhatIsThere) {
  constexpr uint32_t kSize = 1000;
  EXPECT_EQ(ZhTwHqFont::classify(FileFacts{true, true, false, 0}, kSize), FileState::Installed);
  EXPECT_EQ(ZhTwHqFont::classify(FileFacts{true, false, true, 500}, kSize), FileState::Conflict)
      << "a different file of that name is the user's";
  EXPECT_EQ(ZhTwHqFont::classify(FileFacts{false, false, true, 0}, kSize), FileState::Staged);
  EXPECT_EQ(ZhTwHqFont::classify(FileFacts{false, false, false, 500}, kSize), FileState::Partial);
  EXPECT_EQ(ZhTwHqFont::classify(FileFacts{false, false, false, kSize}, kSize), FileState::Missing);
  EXPECT_EQ(ZhTwHqFont::classify(FileFacts{false, false, false, 0}, kSize), FileState::Missing);
  EXPECT_FALSE(ZhTwHqFont::needsNetwork(FileState::Installed));
  EXPECT_FALSE(ZhTwHqFont::needsNetwork(FileState::Staged));
  EXPECT_FALSE(ZhTwHqFont::needsNetwork(FileState::Conflict));
  EXPECT_TRUE(ZhTwHqFont::needsNetwork(FileState::Partial));
  EXPECT_TRUE(ZhTwHqFont::needsNetwork(FileState::Missing));
}

TEST(ZhTwHqFont, BytesStillNeededCreditsOnlyAValidPartialPrefix) {
  using ZhTwHqFont::bytesStillNeeded;
  constexpr uint32_t kSize = 1000;
  EXPECT_EQ(bytesStillNeeded(kSize, FileState::Missing, 0), kSize);
  EXPECT_EQ(bytesStillNeeded(kSize, FileState::Partial, 400), 600u);
  EXPECT_EQ(bytesStillNeeded(kSize, FileState::Partial, 999), 1u);
  EXPECT_EQ(bytesStillNeeded(kSize, FileState::Partial, kSize), kSize) << "no credit (and no wrap) for a bad prefix";
  EXPECT_EQ(bytesStillNeeded(kSize, FileState::Partial, kSize + 1), kSize);
  EXPECT_EQ(bytesStillNeeded(kSize, FileState::Missing, 400), kSize) << "only a Partial file is credited";
  for (const auto s : {FileState::Installed, FileState::Staged, FileState::Conflict}) {
    EXPECT_EQ(bytesStillNeeded(kSize, s, 400), 0u);
  }
}

// ---- Free space before any connection or write ---------------------------------------------------

TEST(ZhTwHqFont, SpaceCheckNeedsTheDownloadPlusTheReserve) {
  using ZhTwHqFont::checkSpace;
  using ZhTwHqFont::Space;
  constexpr uint64_t kReserve = ZhTwHqFont::SPACE_RESERVE;
  constexpr uint64_t kCard = 32ull << 30;
  EXPECT_EQ(kReserve, 4ull * 1024 * 1024);
  const uint64_t x4c = ZhTwHqFont::totalBytes(ZhTwHqFont::X4C_PACKAGE);
  EXPECT_EQ(checkSpace(true, kCard, x4c + kReserve, x4c), Space::Enough) << "exactly enough";
  EXPECT_EQ(checkSpace(true, kCard, x4c + kReserve - 1, x4c), Space::Low) << "one byte short of the reserve";
  EXPECT_EQ(checkSpace(true, kCard, x4c - 1, x4c), Space::Low);
  EXPECT_EQ(checkSpace(true, kCard, 0, x4c), Space::Low) << "full card";
  // The review's scenario: an X3 card with 30 MB free and the whole 52 MB package to download.
  const uint64_t x3 = ZhTwHqFont::totalBytes(ZhTwHqFont::X3_PACKAGE);
  EXPECT_EQ(checkSpace(true, kCard, 30ull << 20, x3), Space::Low);
  // Partial credit: 9 MB of a 14.7 MB TTF already on the card needs only the rest.
  constexpr uint32_t kPart = 9u << 20;
  const uint64_t rest = ZhTwHqFont::bytesStillNeeded(ZhTwHqFont::X4C_FILES[0].size, FileState::Partial, kPart) +
                        ZhTwHqFont::X4C_FILES[1].size;
  EXPECT_EQ(rest, x4c - kPart);
  EXPECT_EQ(checkSpace(true, kCard, rest + kReserve, rest), Space::Enough);
  EXPECT_EQ(checkSpace(true, kCard, rest + kReserve, x4c), Space::Low) << "without the credit it would not fit";
}

TEST(ZhTwHqFont, SpaceCheckNeverOverflowsAndDistrustsBadReports) {
  using ZhTwHqFont::checkSpace;
  using ZhTwHqFont::Space;
  constexpr uint64_t kMax = UINT64_MAX;
  EXPECT_EQ(checkSpace(true, kMax, kMax, kMax), Space::Low) << "needed + reserve would wrap";
  EXPECT_EQ(checkSpace(true, kMax, kMax, kMax - ZhTwHqFont::SPACE_RESERVE), Space::Enough);
  EXPECT_EQ(checkSpace(true, kMax, kMax, kMax - ZhTwHqFont::SPACE_RESERVE + 1), Space::Low);
  EXPECT_EQ(checkSpace(true, kMax, ZhTwHqFont::SPACE_RESERVE - 1, 0), Space::Low)
      << "the reserve applies with nothing to do";
  EXPECT_EQ(checkSpace(false, 1ull << 30, 1ull << 30, 1), Space::Unknown) << "getSpace() failed";
  EXPECT_EQ(checkSpace(true, 0, 1ull << 30, 1), Space::Unknown) << "no capacity";
  EXPECT_EQ(checkSpace(true, 1ull << 30, (1ull << 30) + 1, 1), Space::Unknown) << "more free than capacity";
}

// ---- Resume: start over only on a real Range refusal --------------------------------------------

TEST(ZhTwHqFont, OnlyARealRangeRefusalStartsAPartialFileOver) {
  using ZhTwHqFont::FetchEnd;
  using ZhTwHqFont::restartAfterRangeRefusal;
  constexpr uint32_t kPart = 9u << 20;
  // Refusals: whole file (200), another range (206 rejected by checkContinuation), 416.
  EXPECT_TRUE(restartAfterRangeRefusal(kPart, true, FetchEnd::BadResponse, 200));
  EXPECT_TRUE(restartAfterRangeRefusal(kPart, true, FetchEnd::BadResponse, 206));
  EXPECT_TRUE(restartAfterRangeRefusal(kPart, true, FetchEnd::HttpStatus, 416));
  // Transient or unrelated: the partial file is kept.
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::BadResponse, 0)) << "header TLS drop / peer close";
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::BadResponse, 302)) << "unusable redirect";
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::BadResponse, 416));
  for (const int status : {403, 404, 429, 500, 502, 503}) {
    EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::HttpStatus, status)) << status;
  }
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::HttpStatus, 200));
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::Other, 206)) << "timeout, truncation, connect";
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, true, FetchEnd::Other, 0));
  // Only a resumed file, and only once.
  EXPECT_FALSE(restartAfterRangeRefusal(0, true, FetchEnd::BadResponse, 200)) << "nothing to start over";
  EXPECT_FALSE(restartAfterRangeRefusal(0, true, FetchEnd::HttpStatus, 416));
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, false, FetchEnd::BadResponse, 200)) << "second attempt";
  EXPECT_FALSE(restartAfterRangeRefusal(kPart, false, FetchEnd::HttpStatus, 416));
}

// ---- Wiring (source checks: the device code is not host-buildable) -------------------------------

TEST(ZhTwHqFont, ResumeRestartIsGatedRemovesFirstAndKeepsTheCountRight) {
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto one = between(installer, "Result Installer::downloadOne(", "\n}\n");
  ASSERT_FALSE(one.empty());
  EXPECT_EQ(one.find("r == ota_fetch::Result::BAD_RESPONSE || r == ota_fetch::Result::HTTP_STATUS"),
            std::string::npos)
      << "the old any-error restart";
  const auto restart =
      between(one, "if (ZhTwHqFont::restartAfterRangeRefusal(offset, attempt == 0, fetchEnd(r), status))", "continue;");
  ASSERT_FALSE(restart.empty());
  const auto removed = restart.find("if (!Storage.remove(partP))");
  ASSERT_NE(removed, std::string::npos) << "a failed remove must not fall back to a truncating restart";
  EXPECT_LT(removed, restart.find("partSizes_[index] = 0;"));
  EXPECT_LT(restart.find("return Result::SD_ERROR;"), restart.find("partSizes_[index] = 0;"));
  EXPECT_NE(restart.find("done_ = attemptDone;"), std::string::npos);
  EXPECT_NE(restart.find("total_ = total_ + offset;"), std::string::npos) << "the prefix is downloaded again";
  EXPECT_LT(one.find("const uint64_t attemptDone = done_;"), one.find("getResumable("));
  const auto download = between(installer, "Result Installer::download(", "\n}\n");
  EXPECT_NE(download.find("dlTotal = total_;"), std::string::npos) << "later files keep the grown total";
}

TEST(ZhTwHqFont, SpaceIsCheckedAfterInspectAndBeforeAnyNetworkOnly) {
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  const auto check = between(activity, "void ZhTwHqFontActivity::runCheck()", "\n}\n");
  ASSERT_FALSE(check.empty());
  const auto inspect = check.find("installer_.inspect(");
  const auto local = check.find("finishInstall();");
  const auto space = check.find("installer_.checkSpace()");
  ASSERT_NE(space, std::string::npos);
  EXPECT_LT(inspect, space);
  EXPECT_LT(local, space) << "a verified local install is never blocked";
  for (const char* network : {"State::Downloading", "State::Offer", "startNetwork();"}) {
    EXPECT_LT(space, check.find(network)) << network;
  }
  EXPECT_NE(check.find("fail(space);"), std::string::npos);
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  const auto impl = between(installer, "Result Installer::checkSpace() const", "\n}\n");
  EXPECT_NE(impl.find("Storage.getSpace(totalBytes, freeBytes)"), std::string::npos);
  EXPECT_NE(impl.find("bytesToDownload()"), std::string::npos);
  EXPECT_NE(impl.find("return Result::NO_SPACE;"), std::string::npos);
  EXPECT_NE(impl.find("return Result::SD_ERROR;"), std::string::npos) << "unknown space never downloads";
  const auto text = between(activity, "const char* failureText(", "\n}\n");
  EXPECT_NE(text.find("case Result::NO_SPACE:\n      return tr(STR_HQ_FONT_ERR_SPACE);"), std::string::npos);
  EXPECT_NE(text.find("case Result::SD_ERROR:\n      return tr(STR_HQ_FONT_ERR_SD);"), std::string::npos);
}

TEST(ZhTwHqFont, IdleTimerAndFontRegistryAreRefreshed) {
  const auto activity = source("src/activities/settings/ZhTwHqFontActivity.cpp");
  const auto net = between(activity, "void ZhTwHqFontActivity::startNetwork()", "\n}\n");
  EXPECT_LT(net.find("activityManager.requestIdleTimerReset();"), net.find("WifiSelectionActivity"));
  const auto finish = between(activity, "void ZhTwHqFontActivity::finishInstall()", "\n}\n");
  const auto commit = finish.find("installer_.commit()");
  const auto dirty = finish.find("sdFontSystem.markRegistryDirty();");
  ASSERT_NE(dirty, std::string::npos);
  EXPECT_LT(commit, dirty);
  EXPECT_LT(finish.find("return;"), dirty) << "only after a successful commit";
  EXPECT_EQ(finish.find("#if"), std::string::npos) << "simulator included";
}

TEST(ZhTwHqFont, OnlyANormalColdBootToHomeArmsTheAutoRun) {
  const auto main = source("src/main.cpp");
  ASSERT_EQ(count(main, "zh_tw_hq_font::armFirstHome()"), 1u);
  const auto branch = between(main, "APP_STATE.readerActivityLoadCount > 0) {", "} else {");
  ASSERT_FALSE(branch.empty());
  EXPECT_NE(branch.find("zh_tw_hq_font::armFirstHome()"), std::string::npos) << "only the plain Home branch";
  EXPECT_NE(branch.find("resume == BootResume::Splash"), std::string::npos) << "never a wake or silent restart";
  EXPECT_NE(branch.find("APP_STATE.readerActivityLoadCount == 0"), std::string::npos) << "never after a reader crash";
}

TEST(ZhTwHqFont, BothHomesStartTheAutoRunAndTheSettingsEntryIsReachable) {
  for (const char* home : {"src/activities/home/HomeActivity.cpp", "src/activities/home/BookOrbitHomeActivity.cpp"}) {
    const auto text = source(home);
    EXPECT_EQ(count(text, "zh_tw_hq_font::beginAutoRun()"), 1u) << home;
    EXPECT_NE(text.find("ZhTwHqFontActivity::Mode::Auto"), std::string::npos) << home;
  }
  const auto settings = source("src/activities/settings/SettingsActivity.cpp");
  const auto zhBranch = between(settings, "#if !CROSSFADE_CUSTOM_ZH_TW\n  readerSettings.insert", "#endif");
  EXPECT_NE(zhBranch.find("StrId::STR_HQ_FONT, SettingAction::ZhTwHqFont"), std::string::npos)
      << "zh-TW builds list it under Reader";
  EXPECT_NE(settings.find("ZhTwHqFontActivity::Mode::Manual"), std::string::npos);
}

TEST(ZhTwHqFont, InstallerOnlyAddsFilesAndActivationKeepsSizeAndLayout) {
  const auto installer = source("src/util/ZhTwHqFontInstaller.cpp");
  EXPECT_EQ(count(installer, "Storage.remove(finalP"), 0u) << "never deletes in the family folder";
  EXPECT_EQ(count(installer, "removeDir"), 0u);
  EXPECT_EQ(count(installer, "Storage.rename(stagedP, finalP)"), 1u) << "the only way into the family folder";
  const auto commit = between(installer, "Result Installer::commit()", "\n}\n");
  EXPECT_NE(commit.find("if (Storage.exists(finalP))"), std::string::npos) << "an existing file is never replaced";
  const auto activate = between(installer, "bool activateIfManaged(", "\n}\n");
  ASSERT_FALSE(activate.empty());
  for (const char* kept : {"fontPointSize =", "lineSpacing =", "uiFontFamilyName", "fontFamily ="}) {
    EXPECT_EQ(activate.find(kept), std::string::npos) << kept;
  }
  EXPECT_NE(activate.find("SETTINGS.textAntiAliasing = 1;"), std::string::npos);
  const auto autoRun = between(installer, "bool beginAutoRun()", "\n}\n");
  EXPECT_LT(autoRun.find("SETTINGS.zhTwHqFontAutoDone = 1;"), autoRun.find("return true;"))
      << "recorded before any network use";
}

TEST(ZhTwHqFont, SettingsPersistAndUserChoicesClearTheHqMarker) {
  const auto settings = source("src/CrossPointSettings.cpp");
  for (const char* key : {"zhTwHqFontAutoDone", "zhTwHqFontAuto"}) {
    EXPECT_NE(settings.find(std::string("doc[\"") + key + "\"] = " + key + ";"), std::string::npos) << key;
    EXPECT_NE(settings.find(std::string(key) + " = doc[\"" + key + "\"] | static_cast<uint8_t>(0);"),
              std::string::npos)
        << key;
  }
  const auto setter = between(source("src/SettingsList.h"), "s.valueSetter = [sdFamilyNames]", "return s;");
  EXPECT_EQ(count(setter, "SETTINGS.zhTwHqFontAuto = 0;"), 2u);
  const auto activateRow = between(source("src/activities/settings/TextSettingsActivity.cpp"),
                                   "void TextSettingsActivity::activateRow", "\n}\n");
  const auto family = between(activateRow, "case Tab::Family:", "case Tab::Size:");
  EXPECT_EQ(count(family, "SETTINGS.zhTwHqFontAuto = 0;"), 2u);
}

TEST(ZhTwHqFont, HqFamilyOffersOnlyReaderSizesAndEveryStringIsTranslated) {
  const auto sizes = source("src/ReaderFontSizes.cpp");
  EXPECT_NE(sizes.find(std::string("family->name == \"") + ZhTwHqFont::X3_PACKAGE.family + "\""), std::string::npos)
      << "14 pt stays UI-only";
  const auto en = source("lib/I18n/translations/english.yaml");
  const auto zh = source("lib/I18n/translations/chinese-traditional.yaml");
  size_t keys = 0;
  for (auto p = en.find("\nSTR_HQ_FONT"); p != std::string::npos; p = en.find("\nSTR_HQ_FONT", p + 1)) {
    const std::string key = en.substr(p + 1, en.find(':', p) - p - 1);
    EXPECT_NE(zh.find("\n" + key + ":"), std::string::npos) << key;
    ++keys;
  }
  EXPECT_GE(keys, 10u);
}
