// Source contracts for the reader integration of the CrossPoint 2.1.0 reader/display ports
// (queued turns #4428, X4C reader refresh scope and one-pass text AA, PSRAM gray planes #4601).
// The reader itself needs the device runtime; these pin the wiring the pure helpers rely on.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

namespace {
std::string source(const char* path) {
  std::ifstream file(std::string(REPO_ROOT) + "/" + path);
  return {std::istreambuf_iterator<char>(file), {}};
}
std::string between(const std::string& text, const char* from, const char* to) {
  const auto a = text.find(from);
  if (a == std::string::npos) return {};
  const auto b = text.find(to, a + 1);
  return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}
const std::string kReader = source("src/activities/reader/EpubReaderActivity.cpp");
}  // namespace

TEST(ReaderQueuedTurns, QueuedTurnsDrainUnderATryLockAndTurnWithoutRetakingIt) {
  const auto loop = between(kReader, "void EpubReaderActivity::loop()", "\nbool EpubReaderActivity::isAtEndOfBook()");
  ASSERT_FALSE(loop.empty());
  EXPECT_NE(loop.find("RenderLock lock(/*wait=*/false);"), std::string::npos);
  EXPECT_NE(loop.find("drainQueuedTurns(pendingManualTurn, section != nullptr"), std::string::npos);
  EXPECT_NE(loop.find("pendingManualTurn = queueTurn(pendingManualTurn, !prevTriggered);"), std::string::npos);
  EXPECT_NE(loop.find("if (longPress) pendingManualTurn = 0;"), std::string::npos);
  const auto apply = between(kReader, "int8_t EpubReaderActivity::applyQueuedTurns", "\n}\n");
  EXPECT_NE(apply.find("pageTurn(forward, /*lockHeld=*/true)"), std::string::npos);
  EXPECT_NE(apply.find("splitQueuedForwardTurns(queued, section->isBuilding()"), std::string::npos);
  EXPECT_NE(apply.find("isAtEndOfBook() ? 0 : queuedTurnsToCarry"), std::string::npos);
  // One render for the whole run: applyQueuedTurns requests it once after the turns.
  const auto turn = between(kReader, "bool EpubReaderActivity::pageTurn(bool isForwardTurn, const bool lockHeld)", "\n}\n");
  EXPECT_NE(turn.find("if (!lockHeld) lock.emplace(*this);"), std::string::npos);
  EXPECT_NE(between(kReader, "void EpubReaderActivity::openReaderMenu()", "\n}\n").find("pendingManualTurn = 0;"),
            std::string::npos);
}

TEST(ReaderDisplayScope, BookPagesRenderInsideTheReaderRefreshScope) {
  const auto render = between(kReader, "void EpubReaderActivity::renderContents(", "\nvoid EpubReaderActivity::renderStatusBar()");
  ASSERT_FALSE(render.empty());
  EXPECT_NE(render.find("const ReaderUtils::ReaderRefreshScope readerRefresh;"), std::string::npos);
  EXPECT_NE(render.find("const ReaderUtils::OverlayFullToneScope fullTone(pageHasImages);"), std::string::npos);
  // One-pass text AA: text pages only, never faked for 1-bit fonts or unsupported drivers.
  EXPECT_NE(render.find("needsTextGrayscale && !pageHasImages && ReaderUtils::combinedTextGrayscale()"),
            std::string::npos);
  EXPECT_NE(render.find("SETTINGS.textAntiAliasing && readerFontSupportsGrayscale"), std::string::npos);
  EXPECT_NE(render.find("ReaderUtils::displayCombinedBase(renderer, pagesUntilFullRefresh"), std::string::npos);
  // The cadence is consumed only where the deferred page is actually shown: after each
  // displayGrayBuffer() and on the OOM commit, never before the gray passes that may go stale.
  const auto base = render.find("ReaderUtils::displayCombinedBase(");
  const auto firstCommit = render.find("commitCombinedCadence();");
  ASSERT_NE(firstCommit, std::string::npos);
  EXPECT_LT(base, firstCommit);
  size_t commits = 0;
  for (auto at = render.find("commitCombinedCadence();"); at != std::string::npos;
       at = render.find("commitCombinedCadence();", at + 1)) {
    ++commits;
  }
  EXPECT_EQ(commits, 3u) << "two displayGrayBuffer() paths and the OOM commit";
  EXPECT_NE(render.find("renderer.displayGrayBuffer();\n      commitCombinedCadence();"), std::string::npos);
  EXPECT_NE(render.find("renderer.displayGrayBuffer();\n        commitCombinedCadence();"), std::string::npos);
  // Strip-scratch OOM on the one-pass base still commits the base so the page appears.
  EXPECT_NE(render.find("if (overlapRefresh || combinedTextAa) {"), std::string::npos);
  EXPECT_NE(render.find("psramGrayPlanePair(planeBytes)"), std::string::npos);
}

TEST(ReaderDisplayScope, TheHalOnlyTalksToTheX4cSdkOnX4c) {
  const auto hal = source("lib/hal/HalDisplay.cpp");
  const auto guarded = between(hal, "#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C", "#endif");
  EXPECT_NE(guarded.find("einkDisplay.setReaderRefresh(reading)"), std::string::npos);
  EXPECT_NE(guarded.find("caps.base == freeink::GrayscaleBase::Combined && caps.stripUploads"), std::string::npos);
  EXPECT_NE(hal.find("bool HalDisplay::combinedTextGrayscale() const { return false; }"), std::string::npos);
  // No VCOM measurement or calibration is ever started by this firmware.
  for (const char* path : {"lib/hal/HalDisplay.cpp", "lib/hal/HalDisplay.h", "src/activities/reader/EpubReaderActivity.cpp",
                           "src/main.cpp"}) {
    const auto text = source(path);
    EXPECT_EQ(text.find("refreshVcom"), std::string::npos) << path;
    EXPECT_EQ(text.find("calibrateVcom"), std::string::npos) << path;
  }
}

TEST(ReaderVectorPrefetch, OnlyX4cTtfFacesAreRasterizedAheadInShortSlicesUnderTheLock) {
  const auto tick = between(kReader, "void EpubReaderActivity::vectorGlyphPrefetchTick()", "\n}\n");
  ASSERT_FALSE(tick.empty());
  EXPECT_NE(tick.find("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C"), std::string::npos);
  EXPECT_NE(tick.find("!regular->vectorBitmapHandler || !regular->is2Bit"), std::string::npos);
  EXPECT_NE(tick.find("RenderLock lock(true, true);"), std::string::npos);
  EXPECT_NE(tick.find("PREFETCH_SLICE_MS = 15"), std::string::npos);
  EXPECT_NE(tick.find("pendingManualTurn != 0"), std::string::npos) << "queued turns go first";
}

TEST(ReaderQueuedTurns, ARealPositionQuestionDropsTurnsStillQueuedFromTheFirstPaint) {
  const auto open = between(kReader, "void EpubReaderActivity::openPositionChoice()", "startActivityForResult(");
  ASSERT_FALSE(open.empty());
  const auto flush = open.find("flushPendingProgress();");
  const auto pending = open.find("if (!ProgressSyncDeferred::pendingChoice(epub->getPath(), choice)) return;");
  const auto clear = open.find("pendingManualTurn = 0;");
  ASSERT_NE(flush, std::string::npos);
  ASSERT_NE(pending, std::string::npos);
  ASSERT_NE(clear, std::string::npos);
  // Applied turns reach disk first (and withdraw a stale question); only a real question clears
  // the turns not yet applied.
  EXPECT_LT(flush, pending);
  EXPECT_LT(pending, clear);
}

TEST(ReaderVectorPrefetch, TheFontIsLookedUpUnderTheRenderLock) {
  const auto tick = between(kReader, "void EpubReaderActivity::vectorGlyphPrefetchTick()", "\n}\n");
  ASSERT_FALSE(tick.empty());
  EXPECT_LT(tick.find("RenderLock lock(true, true);"), tick.find("renderer.getFontMap()"));
}
