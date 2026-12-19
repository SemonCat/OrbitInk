// Render-task idle preload of the reader's next page (EpubReaderActivity::renderIdle()).
// The decisions are pure (IdlePrewarmPolicy.h); the wiring needs the device runtime, so its
// contracts are pinned on the source: it runs on the render task under a try-taken, generation-
// tracked render lock, stops on input or a render request, never draws or persists anything, and
// on the X4C rasterizes vector faces that the scan alone never touches.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "CustomZhTwProfile.h"
#include "IdlePrewarmPolicy.h"

namespace {
using namespace idle_prewarm;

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
const std::string kManager = source("src/activities/ActivityManager.cpp");

Inputs ready(const Stage stage = Stage::Scan) {
  Inputs in;
  in.stage = stage;
  in.samePosition = true;
  in.sectionReady = true;
  in.frameBuffer = true;
  in.heapOk = true;
  in.sinceShownMs = SETTLE_MS;
  in.sinceInputMs = SETTLE_MS;
  return in;
}
}  // namespace

TEST(IdlePrewarmPolicy, TheZhTwBuildsRunItOnTheRenderTaskWithTheMainLoopPathStillOff) {
  EXPECT_FALSE(CustomZhTwProfile::IDLE_PAGE_PREWARM_ENABLED);
  EXPECT_TRUE(CustomZhTwProfile::RENDER_TASK_PAGE_PREWARM_ENABLED);
  EXPECT_EQ(SETTLE_MS, 400u);
}

TEST(IdlePrewarmPolicy, RunsOnlyOnceThePageAndTheLastInputHaveSettled) {
  EXPECT_EQ(decide(ready()).action, Action::Run);
  auto shown = ready();
  shown.sinceShownMs = 150;
  EXPECT_EQ(decide(shown).action, Action::Wait);
  EXPECT_EQ(decide(shown).delayMs, 250u);
  EXPECT_FALSE(decide(shown).countsRetry);
  auto input = ready();
  input.sinceInputMs = 390;
  EXPECT_EQ(decide(input).action, Action::Wait);
  EXPECT_EQ(decide(input).delayMs, 10u);
  // The later of the two settles wins.
  auto both = ready();
  both.sinceShownMs = 300;
  both.sinceInputMs = 100;
  EXPECT_EQ(decide(both).delayMs, 300u);
  // Rapid input keeps pushing it back without spending retries.
  for (uint32_t since = 0; since < SETTLE_MS; since += 50) {
    auto rapid = ready();
    rapid.sinceInputMs = since;
    rapid.retries = MAX_RETRIES;
    EXPECT_EQ(decide(rapid).action, Action::Wait) << since;
  }
}

TEST(IdlePrewarmPolicy, BusyOrShortHeapWaitsABoundedNumberOfTimes) {
  for (int which = 0; which < 4; ++which) {
    auto in = ready();
    if (which == 0) in.sectionReady = false;
    if (which == 1) in.held = true;
    if (which == 2) in.frameBuffer = false;
    if (which == 3) in.heapOk = false;
    const auto wait = decide(in);
    EXPECT_EQ(wait.action, Action::Wait) << which;
    EXPECT_TRUE(wait.countsRetry) << which;
    EXPECT_EQ(wait.delayMs, which == 3 ? HEAP_RETRY_MS : BUSY_RETRY_MS) << which;
    in.retries = MAX_RETRIES;
    EXPECT_EQ(decide(in).action, Action::Drop) << which;
  }
}

TEST(IdlePrewarmPolicy, AnotherPageOrAFinishedJobIsDropped) {
  auto moved = ready();
  moved.samePosition = false;
  EXPECT_EQ(decide(moved).action, Action::Drop);
  EXPECT_EQ(decide(ready(Stage::None)).action, Action::Drop);
  EXPECT_EQ(decide(ready(Stage::Done)).action, Action::Drop);
  EXPECT_EQ(decide(ready(Stage::Vector)).action, Action::Run);
}

TEST(IdlePrewarmPolicy, VectorFacesGetTheRasterStageAfterTheScan) {
  EXPECT_EQ(nextStage(Stage::Scan, /*vectorFace=*/false, true), Stage::Done) << "X3 / .cpfont only";
  EXPECT_EQ(nextStage(Stage::Scan, /*vectorFace=*/true, true), Stage::Vector) << "X4C TTF/OTF";
  EXPECT_EQ(nextStage(Stage::Vector, true, /*vectorFinished=*/false), Stage::Vector);
  EXPECT_EQ(nextStage(Stage::Vector, true, /*vectorFinished=*/true), Stage::Done);
  EXPECT_EQ(delayAfterStep(Stage::Vector, false), SLICE_GAP_MS);
  EXPECT_EQ(delayAfterStep(Stage::Done, false), 0u);
  EXPECT_EQ(delayAfterStep(Stage::Scan, /*cancelled=*/true), BUSY_RETRY_MS);
  // A slice leaves the main loop at least one awake pass (10 ms) between lock holds.
  EXPECT_GE(SLICE_GAP_MS, 10u);
  EXPECT_LE(VECTOR_SLICE_MS, 20u);
}

TEST(IdlePrewarmWiring, TheRenderTaskRunsIdleWorkOnlyOnATimeoutAndNeverWaitsForTheLock) {
  const auto loop = between(kManager, "void ActivityManager::renderTaskLoop()", "\n}\n");
  ASSERT_FALSE(loop.empty());
  EXPECT_NE(loop.find("if (waitForRenderRequest(idleWorkWaitTicks()) == 0) {"), std::string::npos);
  // Devices wait on native FreeRTOS; the host on the owned timed adapter (the pinned shim ignores
  // timeouts, so idle work would never run there).
  const auto wait = between(kManager, "static uint32_t waitForRenderRequest(", "\n}\n");
  EXPECT_NE(wait.find("#ifdef SIMULATOR\n  return crossfadeSimTaskNotifyTake(ticks);\n#else\n"
                      "  return ulTaskNotifyTake(pdTRUE, ticks);\n#endif"),
            std::string::npos);
  EXPECT_LT(loop.find("runIdleWork();"), loop.find("currentActivity->render(std::move(lock));"));
  const auto run = between(kManager, "void ActivityManager::runIdleWork()", "\n}\n");
  EXPECT_NE(run.find("if (!idleWorkArmed.exchange(false)) return;"), std::string::npos);
  EXPECT_NE(run.find("RenderLock lock(/*wait=*/false, /*trackRenderGeneration=*/true);"), std::string::npos);
  EXPECT_NE(run.find("if (currentActivity) currentActivity->renderIdle(lock);"), std::string::npos);
  // Leaving or covering the activity disarms it; a stacked reader never runs it.
  EXPECT_NE(between(kManager, "void ActivityManager::exitActivity(", "\n}\n").find("idleWorkArmed.store(false"),
            std::string::npos);
  EXPECT_NE(kManager.find("idleWorkArmed.store(false, std::memory_order_release);\n        stackActivities.push_back("),
            std::string::npos);
  // Input is noted before any main-loop handler can act on it.
  const auto main = source("src/main.cpp");
  const auto note = main.find("if (userInput) activityManager.noteUserInput();");
  ASSERT_NE(note, std::string::npos);
  EXPECT_LT(note, main.find("activityManager.loop();", note));
  EXPECT_LT(note, main.find("enterDeepSleep();", note));
}

TEST(IdlePrewarmWiring, TheReaderArmsAfterAShownPageAndKeepsTheOldPathsOff) {
  const auto render = between(kReader, "void EpubReaderActivity::render(RenderLock&& lock)", "\nbool EpubReaderActivity::");
  ASSERT_FALSE(render.empty());
  const auto shown = render.find("lastRenderCompleteMs = millis();");
  ASSERT_NE(shown, std::string::npos);
  EXPECT_LT(shown, render.find("armIdlePrewarm();"));
  const auto arm = between(kReader, "void EpubReaderActivity::armIdlePrewarm()", "\n}\n");
  EXPECT_NE(arm.find("activityManager.scheduleIdleWork(idle_prewarm::SETTLE_MS);"), std::string::npos);
  EXPECT_NE(arm.find("section->currentPage + 1 >= static_cast<int>(section->pageCount)"), std::string::npos)
      << "same chapter only";
  const auto loop = between(kReader, "void EpubReaderActivity::loop()", "\nbool EpubReaderActivity::isAtEndOfBook()");
  EXPECT_NE(loop.find("CustomZhTwProfile::IDLE_PAGE_PREWARM_ENABLED && section"), std::string::npos)
      << "the old synchronous path stays behind its disabled flag";
  EXPECT_NE(loop.find("if (!CustomZhTwProfile::RENDER_TASK_PAGE_PREWARM_ENABLED) vectorGlyphPrefetchTick();"),
            std::string::npos);
  EXPECT_NE(loop.find("idlePrewarmHeld.store(pendingManualTurn != 0 || automaticPageTurnActive || remotePositionPending"),
            std::string::npos);
}

TEST(IdlePrewarmWiring, IdleStepsAreCancellableAndChangeNothingVisibleOrPersisted) {
  const auto idle = between(kReader, "void EpubReaderActivity::renderIdle(RenderLock& lock)",
                            "\n// Caller holds the render lock and has a section.");
  ASSERT_FALSE(idle.empty());
  // Runs under the lock the render task already holds: never takes another one.
  EXPECT_EQ(idle.find("RenderLock lock"), std::string::npos);
  for (const char* forbidden : {"displayBuffer", "displayGray", "clearScreen", "drawPopup", "requestUpdate",
                                "saveProgress", "saveToFile", "SETTINGS.save", "renderStatusBar", "pagesUntilFullRefresh",
                                "currentPage = ", "currentSpineIndex = ", "markReadingPositionChanged"}) {
    EXPECT_EQ(idle.find(forbidden), std::string::npos) << forbidden;
  }
  EXPECT_NE(idle.find("idle_prewarm::decide(in)"), std::string::npos);
  EXPECT_NE(idle.find("HalPowerManager::Lock powerLock;"), std::string::npos);
  // Scan: the same scope the page render uses, cancelled by input or a render request.
  const auto scan = between(kReader, "bool EpubReaderActivity::runIdlePrewarmScan(", "\n}\n");
  EXPECT_NE(scan.find("auto scope = fcm->createPrewarmScope();"), std::string::npos);
  EXPECT_NE(scan.find("scope.endScanAndPrewarm(idlePrewarmCancelled, &cancel)"), std::string::npos);
  EXPECT_NE(scan.find("if (!completed) scope.cancel();"), std::string::npos);
  const auto cancel = between(kReader, "bool idlePrewarmCancelled(const void* context)", "\n}\n");
  EXPECT_NE(cancel.find("cancel->lock->isStale()"), std::string::npos);
  EXPECT_NE(cancel.find("activityManager.userInputGeneration() != cancel->inputGeneration"), std::string::npos);
}

TEST(IdlePrewarmWiring, X4cVectorFacesAreRasterizedInSlicesNotOnlyScanned) {
  const auto slice = between(kReader, "bool EpubReaderActivity::runIdlePrewarmVectorSlice(", "\n}\n");
  ASSERT_FALSE(slice.empty());
  EXPECT_NE(slice.find("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C"), std::string::npos);
  EXPECT_NE(slice.find("prefetchableVectorFamily(renderer, job.fontId)"), std::string::npos);
  EXPECT_NE(slice.find("faultPageGlyphs(*job.nextPage, *family, job.element, job.word"), std::string::npos);
  EXPECT_NE(slice.find("idle_prewarm::VECTOR_SLICE_MS"), std::string::npos);
  EXPECT_NE(slice.find("idlePrewarmCancelled(&cancel)"), std::string::npos);
  EXPECT_NE(slice.find("vector_fonts::rasterizedGlyphs()"), std::string::npos) << "trace evidence";
  const auto family = between(kReader, "const EpdFontFamily* prefetchableVectorFamily(", "\n}\n");
  EXPECT_NE(family.find("!regular->vectorBitmapHandler || !regular->is2Bit || EmbeddedEpdFont::owns(regular)"),
            std::string::npos);
  // The glyph walk faults each codepoint through the family: for TtfEpdFont that is the raster.
  const auto walk = between(kReader, "bool faultPageGlyphs(", "\n}\n");
  EXPECT_NE(walk.find("family.getGlyph(cp, style);"), std::string::npos);
  const auto ttf = source("lib/EpdFont/TtfEpdFont.cpp");
  const auto fault = between(ttf, "const EpdGlyph* TtfEpdFont::faultGlyph(", "\n}\n");
  EXPECT_LT(fault.find("rasterizeGlyph26_6"), fault.find("++vector_fonts::glyphRasterizations;"));
  EXPECT_NE(between(ttf, "const EpdGlyph* TtfEpdFont::missThunk(", "\n}\n").find("faultGlyph"), std::string::npos);
}

TEST(IdlePrewarmWiring, TheSimulatorAdapterHonoursTimeoutsWithTheShimsOwnNotifyState) {
  const auto adapter = source("sim/CrossFadeSimHal/SimTaskNotify.h");
  ASSERT_FALSE(adapter.empty());
  EXPECT_NE(adapter.find("#ifdef SIMULATOR"), std::string::npos);
  EXPECT_NE(adapter.find("std::unique_lock<std::mutex> lock(task->mtx);"), std::string::npos);
  EXPECT_NE(adapter.find("if (ticksToWait == portMAX_DELAY) {\n    task->cv.wait(lock, notified);"),
            std::string::npos);
  EXPECT_NE(adapter.find("task->cv.wait_for(lock, std::chrono::milliseconds("), std::string::npos);
  EXPECT_NE(adapter.find("portTICK_PERIOD_MS"), std::string::npos);
  EXPECT_NE(adapter.find("return 0;"), std::string::npos);
  EXPECT_NE(adapter.find("task->notifyCount--;\n  return 1;"), std::string::npos);
}

TEST(SimulatorWakeReason, TheFirstWakeCauseServesEveryCallInTheProcess) {
  // setup() asks for the wake reason more than once; the simulator's own getter consumes its
  // power-button marker, so the owned adapter resolves it once and repeats it.
  const auto compat = source("sim/CrossFadeSimHal/HalGPIOCompat.cpp");
  const auto body = between(compat, "HalGPIO::WakeupReason HalGPIO::crossfadeWakeupReason() const {", "\n}\n");
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("static const WakeupReason reason = [this] {"), std::string::npos);
  EXPECT_NE(body.find("return timerWake ? WakeupReason::Timer : simulated;"), std::string::npos);
  EXPECT_NE(body.find("return reason;"), std::string::npos);
  size_t calls = 0;
  for (auto at = body.find("getWakeupReason()"); at != std::string::npos; at = body.find("getWakeupReason()", at + 1)) {
    ++calls;
  }
  EXPECT_EQ(calls, 1u) << "the consuming simulator getter runs once, inside the one-time initializer";
  const auto main = source("src/main.cpp");
  const auto setup = main.substr(main.find("void setup()"));
  EXPECT_LT(setup.find("if (gpio.getWakeupReason() == HalGPIO::WakeupReason::Timer)"),
            setup.find("const auto wakeupReason = gpio.getWakeupReason();"))
      << "the early timer check runs first; the wake switch must still see the same cause";
}
