// X4C early SD firmware recovery. The decisions are the production header main.cpp and
// X4cRecoveryActivity call (src/util/X4cRecoveryPolicy.h); the boot wiring, which needs ESP-IDF and
// the panel, is checked against the real sources (the same approach as test/progress_sync_retry).
// Nothing here runs ESP-IDF, the panel or the buttons.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "util/WakeChordSettle.h"
#include "util/X4cRecoveryPolicy.h"

// 1 when freeink-sdk-x4c is initialized, 0 for an X3-only checkout (see CMakeLists.txt). Required, so
// a build that forgets it cannot silently drop the SDK check.
#ifndef X4C_SDK_INITIALIZED
#error "X4C_SDK_INITIALIZED must be defined to 0 or 1 by test/x4c_recovery/CMakeLists.txt"
#endif

namespace {

using namespace x4c_recovery;
using Verdict = HoldDetector::Verdict;

std::string source(const char* path) {
  std::ifstream in(std::string(REPO_ROOT) + path);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The brace-balanced body that starts at the first '{' after `from`.
std::string braced(const std::string& text, const size_t from) {
  if (from == std::string::npos) return {};
  const auto open = text.find('{', from);
  if (open == std::string::npos) return {};
  int depth = 0;
  for (size_t i = open; i < text.size(); ++i) {
    if (text[i] == '{') ++depth;
    if (text[i] == '}' && --depth == 0) return text.substr(open, i - open + 1);
  }
  return {};
}

size_t count(const std::string& text, const std::string& needle) {
  size_t n = 0;
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
  return n;
}

std::string erase(std::string text, const std::string& part) {
  const auto at = part.empty() ? std::string::npos : text.find(part);
  if (at != std::string::npos) text.erase(at, part.size());
  return text;
}

// Holds the keys from t=0 and samples every 10 ms, as main.cpp's x4cRecoveryHeld() does.
Verdict holdFor(const Wake wake, const uint32_t heldMs, const bool down, const bool power, uint32_t t0 = 0) {
  HoldDetector d(wake);
  Verdict v = Verdict::Pending;
  for (uint32_t t = 0; v == Verdict::Pending && t <= 3000; t += 10) {
    const bool stillHeld = t < heldMs;
    v = d.feed(t0 + t, down && stillHeld, power && stillHeld);
  }
  return v;
}

Slots slots(const bool runningKnown, const bool distinct, const SlotState state) {
  Slots s;
  s.runningKnown = runningKnown;
  s.distinctUpdateSlot = distinct;
  s.running = state;
  return s;
}

constexpr SlotState ALL_STATES[] = {SlotState::Unknown, SlotState::New,     SlotState::PendingVerify,
                                    SlotState::Valid,   SlotState::Invalid, SlotState::Aborted,
                                    SlotState::Undefined};

// --- activation and false activation ------------------------------------------------------------

TEST(X4cRecoveryHold, EveryResetAndPowerOnEntersOnDownAloneNeverATimerWake) {
  for (const Wake w : {Wake::UsbPower, Wake::AfterFlash, Wake::Reset}) {
    EXPECT_EQ(holdFor(w, 5000, true, false), Verdict::Enter) << static_cast<int>(w);
  }
  EXPECT_EQ(holdFor(Wake::PowerButton, 5000, true, true), Verdict::Enter) << "POWER + DOWN from deep sleep";
  EXPECT_EQ(holdFor(Wake::Timer, 5000, true, true), Verdict::Normal) << "headless timer wake never shows UI";
}

TEST(X4cRecoveryHold, NormalBootIsDecidedOnTheFirstSample) {
  for (const Wake w : {Wake::PowerButton, Wake::UsbPower, Wake::AfterFlash, Wake::Reset, Wake::Timer}) {
    HoldDetector d(w);
    EXPECT_EQ(d.feed(0, false, false), Verdict::Normal) << static_cast<int>(w);
  }
  HoldDetector backOnly(Wake::PowerButton);  // Safe Home (BACK + POWER) is not recovery
  EXPECT_EQ(backOnly.feed(0, false, true), Verdict::Normal);
}

TEST(X4cRecoveryHold, FalseActivationShortHoldsAndPowerTapsBootNormally) {
  EXPECT_EQ(holdFor(Wake::Reset, HOLD_MS - 10, true, false), Verdict::Normal) << "released at 990 ms";
  EXPECT_EQ(holdFor(Wake::Reset, HOLD_MS + 10, true, false), Verdict::Enter);
  // Deep-sleep wake: something pressing DOWN plus a POWER tap (a bag, a case) is not a request.
  EXPECT_EQ(holdFor(Wake::PowerButton, 5000, true, false), Verdict::Normal);
  HoldDetector tap(Wake::PowerButton);
  EXPECT_EQ(tap.feed(0, true, true), Verdict::Pending);
  EXPECT_EQ(tap.feed(200, true, false), Verdict::Normal) << "POWER let go mid-window";
  EXPECT_EQ(tap.feed(1500, true, true), Verdict::Normal) << "a verdict is final";
}

TEST(X4cRecoveryHold, MillisWrapAndFinalEnter) {
  EXPECT_EQ(holdFor(Wake::UsbPower, 5000, true, false, 0xFFFFFF00u), Verdict::Enter);
  HoldDetector d(Wake::Reset);
  EXPECT_EQ(d.feed(100, true, false), Verdict::Pending);
  EXPECT_EQ(d.feed(100 + HOLD_MS, true, false), Verdict::Enter);
  EXPECT_EQ(d.feed(100 + HOLD_MS + 10, false, false), Verdict::Enter);
}

// --- OTA eligibility: fail closed ---------------------------------------------------------------

TEST(X4cRecoveryPlan, OtadataStatesMapFromIdfValues) {
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_NEW), SlotState::New);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_PENDING_VERIFY), SlotState::PendingVerify);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_VALID), SlotState::Valid);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_INVALID), SlotState::Invalid);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_ABORTED), SlotState::Aborted);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_UNDEFINED), SlotState::Undefined);
  EXPECT_EQ(slotStateFrom(true, 0x77), SlotState::Unknown) << "unrecognised value";
  EXPECT_EQ(slotStateFrom(false, OTA_IMG_VALID), SlotState::Unknown) << "read failed";
}

TEST(X4cRecoveryPlan, OnlyAKnownRunningSlotADistinctUpdateSlotAndAHealthyStateInstall) {
  EXPECT_EQ(planFor(slots(true, true, SlotState::Valid)), Plan::Install);
  EXPECT_EQ(planFor(slots(true, true, SlotState::New)), Plan::InstallNoRollback);
  EXPECT_EQ(planFor(slots(true, true, SlotState::Undefined)), Plan::InstallNoRollback);
  // Exhaustive: everything else never installs.
  for (const bool runningKnown : {false, true}) {
    for (const bool distinct : {false, true}) {
      for (const SlotState s : ALL_STATES) {
        const Plan plan = planFor(slots(runningKnown, distinct, s));
        const bool allowed = runningKnown && distinct &&
                             (s == SlotState::Valid || s == SlotState::New || s == SlotState::Undefined);
        EXPECT_EQ(installs(plan), allowed) << runningKnown << distinct << static_cast<int>(s);
        EXPECT_EQ(mountsCard(plan), allowed) << "no SD access unless installing";
      }
    }
  }
}

TEST(X4cRecoveryPlan, FailsClosedOnEveryUncertainOrUnhealthySlot) {
  for (const SlotState s : ALL_STATES) {
    EXPECT_EQ(planFor(slots(false, true, s)), Plan::Refuse) << "running partition null, state " << static_cast<int>(s);
  }
  for (const SlotState s : {SlotState::Valid, SlotState::New, SlotState::Undefined}) {
    EXPECT_EQ(planFor(slots(true, false, s)), Plan::Refuse) << "no or same update slot, state " << static_cast<int>(s);
  }
  for (const SlotState s : {SlotState::Unknown, SlotState::Invalid, SlotState::Aborted}) {
    EXPECT_EQ(planFor(slots(true, true, s)), Plan::Refuse) << "read failure/unrecognised/INVALID/ABORTED";
  }
  for (const bool card : {false, true}) {
    EXPECT_EQ(screenFor(Plan::Refuse, card), Screen::Refused);
    EXPECT_FALSE(screenInstalls(screenFor(Plan::Refuse, card)));
  }
}

TEST(X4cRecoveryPlan, FirstBootOfAnUnconfirmedImageNeverWrites) {
  // Rollback-capable bootloader, first boot of a new image (crashing later in setup()).
  EXPECT_EQ(planFor(slots(true, true, SlotState::PendingVerify)), Plan::RestartMayRollBack);
  EXPECT_EQ(planFor(slots(true, false, SlotState::PendingVerify)), Plan::RestartMayRollBack);
  EXPECT_FALSE(mountsCard(Plan::RestartMayRollBack));
  EXPECT_EQ(screenFor(Plan::RestartMayRollBack, true), Screen::PendingRestart);
  Gate gate(Screen::PendingRestart);
  EXPECT_EQ(gate.step(false, false, false), Action::None);
  EXPECT_EQ(gate.step(false, true, false), Action::Restart) << "Confirm restarts; the picker never opens";
}

TEST(X4cRecoveryPlan, NoRollbackLoaderGetsItsOwnWarningScreen) {
  EXPECT_EQ(screenFor(Plan::InstallNoRollback, true), Screen::InstallNoRollback);
  EXPECT_EQ(screenFor(Plan::Install, true), Screen::Install);
  EXPECT_EQ(screenFor(Plan::InstallNoRollback, false), Screen::NoCard);
  EXPECT_EQ(screenFor(Plan::Install, false), Screen::NoCard);
}

// --- missing SD, cancel and the input gate ------------------------------------------------------

TEST(X4cRecoveryGate, OnlyInstallScreensEverOpenThePicker) {
  for (const Screen s : {Screen::Install, Screen::InstallNoRollback, Screen::PendingRestart, Screen::Refused,
                         Screen::NoCard}) {
    Gate gate(s);
    gate.step(false, false, false);
    EXPECT_EQ(gate.step(false, true, false), screenInstalls(s) ? Action::OpenPicker : Action::Restart)
        << static_cast<int>(s);
    Gate back(s);
    back.step(false, false, false);
    EXPECT_EQ(back.step(false, false, true), Action::Restart) << static_cast<int>(s);
  }
  EXPECT_FALSE(screenInstalls(Screen::NoCard)) << "missing SD only restarts";
}

TEST(X4cRecoveryGate, TheBootHoldNeverActsUntilEveryKeyIsReleased) {
  Gate gate(Screen::Install);
  EXPECT_EQ(gate.step(true, false, false), Action::None) << "DOWN (+POWER) still held";
  EXPECT_EQ(gate.step(true, true, true), Action::None) << "edges while any key is held are ignored";
  // The pass that sees everything released may carry the hold's own release edges: still nothing.
  EXPECT_EQ(gate.step(false, true, true), Action::None);
  EXPECT_EQ(gate.step(false, false, false), Action::None);
  EXPECT_EQ(gate.step(false, true, false), Action::OpenPicker);
}

TEST(X4cRecoveryGate, CancelFailureOrDeclineComesBackAndNeedsAFreshRelease) {
  Gate gate(Screen::InstallNoRollback);
  gate.step(false, false, false);
  ASSERT_EQ(gate.step(false, true, false), Action::OpenPicker);
  // The picker closed on a Back *press* (failed image); its release must not restart the device.
  gate.disarm();
  EXPECT_EQ(gate.step(true, false, false), Action::None);
  EXPECT_EQ(gate.step(false, false, true), Action::None);
  EXPECT_EQ(gate.step(false, true, false), Action::OpenPicker) << "try another file";
  gate.disarm();
  gate.step(false, false, false);
  EXPECT_EQ(gate.step(false, false, true), Action::Restart) << "or leave: a restart, never Home";
}

// --- bounded idle sleep -------------------------------------------------------------------------

// One ordinary 20 ms loop pass ending at `end`.
IdleSleep::Pass quietPass(const uint32_t end, const bool edge = false) {
  IdleSleep::Pass p;
  p.startMs = end - 2;
  p.endMs = end;
  p.inputEdge = edge;
  p.settled = true;
  return p;
}

// Runs quiet 20 ms passes from `from` until sleep is due; returns the pass end time (or 0 if never
// within `limit`).
uint32_t sleepsAt(IdleSleep& idle, const uint32_t from, const uint32_t limit = 10u * 60u * 1000u) {
  for (uint32_t t = from; static_cast<uint32_t>(t - from) <= limit; t += 20) {
    if (idle.due(quietPass(t))) return t;
  }
  return 0;
}

TEST(X4cRecoveryIdle, AJammedDownCannotKeepTheDeviceAwake) {
  // DOWN held from boot through the recovery screen: no press/release edges ever arrive (the gate
  // also never arms, so no menu action is possible). Sleep comes after IDLE_SLEEP_MS anyway.
  IdleSleep idle(1000);
  const uint32_t at = sleepsAt(idle, 1020);
  EXPECT_GE(at - 1000, IDLE_SLEEP_MS);
  EXPECT_LT(at - 1000, IDLE_SLEEP_MS + 40);
  EXPECT_EQ(IDLE_SLEEP_MS, 120000u);
}

TEST(X4cRecoveryIdle, OnlyRealInputEdgesRebaseTheClock) {
  IdleSleep idle(0);
  EXPECT_FALSE(idle.due(quietPass(IDLE_SLEEP_MS - 20)));
  EXPECT_FALSE(idle.due(quietPass(IDLE_SLEEP_MS - 10, /*edge=*/true))) << "a press just before the deadline";
  EXPECT_FALSE(idle.due(quietPass(IDLE_SLEEP_MS + 1000)));
  EXPECT_TRUE(idle.due(quietPass(IDLE_SLEEP_MS - 10 + IDLE_SLEEP_MS)));
}

TEST(X4cRecoveryIdle, MillisRolloverDoesNotSleepEarlyOrNever) {
  const uint32_t start = 0xFFFFFFFFu - 30000u;  // wraps 30 s in
  IdleSleep idle(start);
  const uint32_t at = sleepsAt(idle, start + 20);
  EXPECT_NE(at, 0u);
  EXPECT_LT(at, start) << "wrapped";
  EXPECT_GE(static_cast<uint32_t>(at - start), IDLE_SLEEP_MS);
  EXPECT_LT(static_cast<uint32_t>(at - start), IDLE_SLEEP_MS + 40);
}

TEST(X4cRecoveryIdle, LongSynchronousWorkNeverLeadsStraightIntoSleep) {
  // Validating or writing a large image blocks inside one pass (or keeps the activity busy) for
  // longer than the idle limit. Neither the work nor its end may count as idle time.
  IdleSleep idle(0);
  IdleSleep::Pass validate = quietPass(5000);
  validate.startMs = 5000;
  validate.endMs = 5000 + 3 * IDLE_SLEEP_MS;  // one blocking pass
  EXPECT_FALSE(idle.due(validate));
  EXPECT_FALSE(idle.due(quietPass(validate.endMs + 20))) << "the pass right after the work";
  const uint32_t after = sleepsAt(idle, validate.endMs + 40);
  ASSERT_NE(after, 0u);
  EXPECT_GE(after - validate.endMs, IDLE_SLEEP_MS) << "a full idle period counted from the work's end";

  IdleSleep busy(0);
  for (uint32_t t = 20; t < 3 * IDLE_SLEEP_MS; t += 20) {
    IdleSleep::Pass p = quietPass(t);
    p.busy = true;  // SdFirmwareUpdateActivity VALIDATING / UPDATING
    ASSERT_FALSE(busy.due(p)) << t;
  }
  EXPECT_FALSE(busy.due(quietPass(3 * IDLE_SLEEP_MS)));
  EXPECT_GE(sleepsAt(busy, 3 * IDLE_SLEEP_MS + 20) - (3 * IDLE_SLEEP_MS - 20), IDLE_SLEEP_MS);

  IdleSleep::Pass justShort = quietPass(100);
  justShort.startMs = 100 - (LONG_PASS_MS - 1);
  IdleSleep edge(0);
  EXPECT_FALSE(edge.due(justShort));
  EXPECT_TRUE(edge.due(quietPass(IDLE_SLEEP_MS))) << "a 499 ms pass is not work: no re-base";
}

TEST(X4cRecoveryIdle, NeverMidRenderOrWithPowerHeldButStillBounded) {
  IdleSleep idle(0);
  IdleSleep::Pass rendering = quietPass(IDLE_SLEEP_MS + 100);
  rendering.settled = false;
  EXPECT_FALSE(idle.due(rendering));
  IdleSleep::Pass power = quietPass(IDLE_SLEEP_MS + 200);
  power.powerHeld = true;
  EXPECT_FALSE(idle.due(power)) << "the SDK would wait, unresponsive, for POWER release";
  EXPECT_TRUE(idle.due(quietPass(IDLE_SLEEP_MS + 220))) << "deferred, not re-based: sleeps once settled";
}

// --- the real boot wiring -----------------------------------------------------------------------

constexpr const char* HOOK = "if (x4cRecoveryHeld(gpio.getWakeupReason())) runX4cRecovery();";

struct Setup {
  std::string text;
  size_t hook = std::string::npos;
};

Setup setupBody() {
  Setup s;
  const auto main = source("/src/main.cpp");
  s.text = braced(main, main.find("void setup() {"));
  s.hook = s.text.find(HOOK);
  return s;
}

std::string runBody() {
  const auto main = source("/src/main.cpp");
  return braced(main, main.find("[[noreturn]] static void runX4cRecovery()"));
}

TEST(X4cRecoveryWiring, DecidedAfterBootBasicsBeforeCardStoresDiagnosticsAndFonts) {
  const auto s = setupBody();
  ASSERT_NE(s.hook, std::string::npos);
  EXPECT_EQ(count(s.text, "runX4cRecovery()"), 1u);
  EXPECT_NE(s.text.rfind("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C", s.hook), std::string::npos);
  for (const char* before : {"HalSystem::recordBootIdentity()", "BoardConfig::holdPowerRails()",
                             "HalGPIO::WakeupReason::Timer", "gpio.begin()", "powerManager.begin()",
                             "LowBatteryGuard::checkAtBoot()"}) {
    const auto at = s.text.find(before);
    ASSERT_NE(at, std::string::npos) << before;
    EXPECT_LT(at, s.hook) << before;
  }
  for (const char* after : {"halTiltSensor.begin()", "halClock.begin()", "Storage.begin()",
                            "BatteryDiagnostics::begin()", "HalSystem::checkPanic()",
                            "migrateLegacySettingsFile()", "SETTINGS.loadFromFile()", "APP_STATE.loadFromFile()",
                            "BookOrbitMigration::runOnce()", "pageturner::begin()", "UITheme::getInstance().reload()",
                            "ProgressSyncReceipt::begin(", "setupDisplayAndFonts(",
                            "esp_ota_mark_app_valid_cancel_rollback()"}) {
    const auto at = s.text.find(after);
    ASSERT_NE(at, std::string::npos) << after;
    EXPECT_GT(at, s.hook) << after;
  }
}

// Corrupt settings / state / store JSON, a corrupt or truncated SD font, a bad crash dump target or
// a broken book cache are only ever read through these entry points. None is reachable before the
// decision or from recovery, so their contents cannot change or crash the recovery path. (A
// source-reachability check: the readers are not executed here.)
constexpr const char* SD_AND_STORE_READERS[] = {
    "Storage.",     "loadFromFile",  "saveToFile",    "SETTINGS.",  "APP_STATE",     "RECENT_BOOKS",
    "_STORE",       "sdFontSystem",  "SdCardFont",    "I18N.",      "BookOrbit",     "ProgressSync",
    "checkPanic",   "BatteryDiagnostics", "migrateLegacySettingsFile", "UITheme::getInstance().reload",
    "setupDisplayAndFonts(", "halClock", "pageturner"};

TEST(X4cRecoveryBypass, CorruptStoresAndFontsAreNeverReadBeforeTheDecision) {
  const auto s = setupBody();
  ASSERT_NE(s.hook, std::string::npos);
  const auto prefix = s.text.substr(0, s.hook);
  // The timer branch returns into synchronizeProgressHeadlessly() and never reaches the hook.
  const auto timer = braced(prefix, prefix.find("if (gpio.getWakeupReason() == HalGPIO::WakeupReason::Timer)"));
  ASSERT_NE(timer.find("return;"), std::string::npos);
  const auto interactive = erase(prefix, timer);
  for (const char* reader : SD_AND_STORE_READERS) {
    EXPECT_EQ(interactive.find(reader), std::string::npos) << reader << " before the recovery decision";
  }
  // The callees that do run first touch no card, store or font either.
  const auto system = source("/lib/hal/HalSystem.cpp");
  const auto gpioSrc = source("/lib/hal/HalGPIO.cpp");
  // LowBatteryGuard.cpp: the device build is the #ifndef SIMULATOR branch; the #else stubs are the
  // simulator's and say nothing about the X4C image.
  const auto battery = source("/src/util/LowBatteryGuard.cpp");
  const auto deviceStart = battery.find("#ifndef SIMULATOR");
  const auto simulatorStart = battery.find("\n#else", deviceStart);
  ASSERT_NE(deviceStart, std::string::npos);
  ASSERT_NE(simulatorStart, std::string::npos);
  const auto device = battery.substr(deviceStart, simulatorStart - deviceStart);
  const auto deviceCheck = braced(device, device.find("bool checkAtBoot() {"));
  const std::string callees[] = {
      braced(system, system.find("void recordBootIdentity()")), braced(system, system.find("void begin()")),
      braced(gpioSrc, gpioSrc.find("void HalGPIO::begin()")),
      braced(source("/lib/hal/HalPowerManager.cpp"), source("/lib/hal/HalPowerManager.cpp").find("void HalPowerManager::begin()")),
      deviceCheck};
  for (const auto& body : callees) {
    ASSERT_FALSE(body.empty());
    for (const char* reader : {"Storage", "SDCard", "loadFromFile", "SETTINGS", "sdFont"}) {
      EXPECT_EQ(body.find(reader), std::string::npos) << reader << " in\n" << body.substr(0, 80);
    }
  }
  // Production X4C: checkAtBoot() returns false before reading anything, because deviceIsX3() is a
  // compile-time false there. No battery reading, so no X4C low-battery protection either.
  EXPECT_EQ(deviceCheck.find("if (!gpio.deviceIsX3()) return false;"), deviceCheck.find_first_not_of("{ \n"));
  const auto hal = source("/lib/hal/HalGPIO.h");
  const auto x4cHal = hal.find("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C\n  static constexpr bool deviceIsX3() { return false; }");
  EXPECT_NE(x4cHal, std::string::npos);
  // Settings are compiled-in defaults until loaded; constructing them reads nothing.
  EXPECT_NE(source("/src/CrossPointSettings.h").find("CrossPointSettings() = default;"), std::string::npos);
  EXPECT_NE(source("/src/SdCardFontSystem.cpp").find("SdCardFontSystem::SdCardFontSystem() = default;"),
            std::string::npos);
}

TEST(X4cRecoveryBypass, CorruptStoresAndFontsAreNeverReadDuringRecovery) {
  const auto run = runBody();
  ASSERT_FALSE(run.empty());
  // Storage.begin() (mount only, gated on an install plan) is the single card call in recovery.
  EXPECT_EQ(count(run, "Storage."), 1u);
  EXPECT_NE(run.find("x4c_recovery::mountsCard(plan) && Storage.begin()"), std::string::npos);
  for (const char* reader : SD_AND_STORE_READERS) {
    if (std::string(reader) == "Storage.") continue;
    EXPECT_EQ(run.find(reader), std::string::npos) << reader << " in runX4cRecovery()";
  }
  const auto main = source("/src/main.cpp");
  const auto builtin = braced(main, main.find("static void setupDisplayAndBuiltinFonts("));
  ASSERT_FALSE(builtin.empty());
  for (const char* reader : SD_AND_STORE_READERS) {
    // Its comment names CrossPoint's setupDisplayAndFonts() call site; that is not a call.
    if (std::string(reader) == "setupDisplayAndFonts(") continue;
    EXPECT_EQ(builtin.find(reader), std::string::npos) << reader << " in setupDisplayAndBuiltinFonts()";
  }
  EXPECT_EQ(count(builtin, "setupDisplayAndFonts("), count(builtin, "CrossPoint 2.0.0 setupDisplayAndFonts()"));
  EXPECT_NE(braced(main, main.find("void setupDisplayAndFonts(")).find("sdFontSystem.begin(renderer)"),
            std::string::npos);
  // Every activity recovery can show, and the flasher: card reads of the picked .bin only, built-in
  // fonts only. (FileBrowser's one settings read is showHiddenFiles at its compiled-in default.)
  for (const char* path : {"/src/activities/settings/X4cRecoveryActivity.cpp",
                           "/src/activities/settings/SdFirmwareUpdateActivity.cpp",
                           "/src/activities/home/FileBrowserActivity.cpp", "/src/activities/util/ConfirmationActivity.cpp",
                           "/src/network/FirmwareFlasher.cpp", "/src/network/OtaBootSwitch.cpp"}) {
    const auto text = source(path);
    ASSERT_FALSE(text.empty()) << path;
    for (const char* reader : {"loadFromFile", "saveToFile", "sdFontSystem", "SdCardFont", "APP_STATE",
                               "RECENT_BOOKS.", "BookOrbit", "ProgressSync", "I18N.setLanguage"}) {
      EXPECT_EQ(text.find(reader), std::string::npos) << reader << " in " << path;
    }
  }
  EXPECT_EQ(count(source("/src/activities/home/FileBrowserActivity.cpp"), "SETTINGS."), 1u);
}

TEST(X4cRecoveryWiring, SlotFactsAreReadFailClosed) {
  const auto run = runBody();
  ASSERT_FALSE(run.empty());
  for (const char* need :
       {"slots.runningKnown = running != nullptr;",
        "slots.distinctUpdateSlot = running && next && next != running && next->type == ESP_PARTITION_TYPE_APP &&",
        "next->address != running->address;",
        "const bool stateRead = running && esp_ota_get_state_partition(running, &rawState) == ESP_OK;",
        "slots.running = x4c_recovery::slotStateFrom(stateRead, static_cast<uint32_t>(rawState));",
        "const auto plan = x4c_recovery::planFor(slots);"}) {
    EXPECT_NE(run.find(need), std::string::npos) << need;
  }
  // The flasher only ever writes the same next-update slot the plan checked, after confirmation.
  const auto flasher = source("/src/network/FirmwareFlasher.cpp");
  const auto flash = braced(flasher, flasher.find("Result flashFromSdPath("));
  EXPECT_LT(flash.find("esp_ota_get_next_update_partition(nullptr)"), flash.find("esp_partition_erase_range("));
}

TEST(X4cRecoveryWiring, IdleSleepIsFedFromTheLoopAndSleepsWithoutWrites) {
  const auto run = runBody();
  const auto loop = braced(run, run.find("for (;;)"));
  ASSERT_FALSE(loop.empty());
  const auto start = loop.find("pass.startMs = millis();");
  const auto update = loop.find("gpio.update();");
  const auto edge = loop.find("pass.inputEdge = gpio.wasAnyPressed() || gpio.wasAnyReleased();");
  const auto manager = loop.find("activityManager.loop();");
  const auto end = loop.find("pass.endMs = millis();");
  const auto busy = loop.find("pass.busy = activityManager.preventAutoSleep() || activityManager.isFirmwareFlashing();");
  const auto settled = loop.find("pass.settled = activityManager.isRenderSettled();");
  const auto power = loop.find("pass.powerHeld = gpio.isPressed(HalGPIO::BTN_POWER);");
  const auto due = loop.find("if (idle.due(pass)) sleepFromX4cRecovery();");
  for (const auto at : {start, update, edge, manager, end, busy, settled, power, due}) ASSERT_NE(at, std::string::npos);
  // The pass brackets the whole manager pass (where validation/flash block), edges come from this
  // pass's input, and the busy/settled facts are read after the manager pass, right before deciding.
  EXPECT_LT(start, update);
  EXPECT_LT(update, edge);
  EXPECT_LT(edge, manager);
  EXPECT_LT(manager, end);
  for (const auto at : {busy, settled, power}) {
    EXPECT_LT(end, at);
    EXPECT_LT(at, due);
  }
  EXPECT_NE(run.find("x4c_recovery::IdleSleep idle(millis());"), std::string::npos);
  EXPECT_LT(run.find("x4c_recovery::IdleSleep idle(millis());"), run.find("for (;;)"));
  EXPECT_EQ(count(run, "sleepFromX4cRecovery()"), 1u);

  const auto main = source("/src/main.cpp");
  const auto sleep = braced(main, main.find("[[noreturn]] static void sleepFromX4cRecovery()"));
  ASSERT_FALSE(sleep.empty());
  const auto renderLock = sleep.find("RenderLock lock;");
  const auto popup = sleep.find("GUI.drawPopup(renderer, ");
  const auto panel = sleep.find("display.deepSleep();");
  const auto halSleep = sleep.find("powerManager.startDeepSleep(gpio, 0);");
  for (const auto at : {renderLock, popup, panel, halSleep}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(renderLock, popup) << "no render in flight while the panel is driven";
  EXPECT_LT(popup, panel);
  EXPECT_LT(panel, halSleep) << "panel deep-sleep command while its rail is still up";
  for (const char* never : {"Storage.", "saveToFile", "loadFromFile", "saveSleepFrameBuffer", "ProgressSync",
                            "BatteryDiagnostics", "BookOrbit", "WiFi", "Screenshot", "retainedTimerDelayMicros",
                            "esp_sleep_enable_timer_wakeup", "esp_ota_mark_app", "goToSleep", "enterDeepSleep",
                            "APP_STATE", "SETTINGS", "tr("}) {
    EXPECT_EQ(sleep.find(never), std::string::npos) << never;
  }
  // The HAL sleep: X4C card release (a no-op when recovery never mounted it), rail hold, no timer,
  // and it waits for POWER release before arming the POWER wake.
  const auto hal = source("/lib/hal/HalPowerManager.cpp");
  const auto halBody = braced(hal, hal.find("void HalPowerManager::startDeepSleep("));
  EXPECT_NE(halBody.find("Storage.prepareForDeepSleep();"), std::string::npos);
  EXPECT_NE(halBody.find("esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);"), std::string::npos);
  // Recovery passes 0, and a zero request arms nothing on any board (timer_wake::armedDelay) and,
  // by short circuit, reads no gauge for the X4C timer gate.
  EXPECT_NE(halBody.find("timer_wake::supported(target) && retryDelayMicros != 0"), std::string::npos);
  EXPECT_NE(halBody.find("target == timer_wake::Target::X4C && retryDelayMicros != 0 && unattendedBatteryCheck()"),
            std::string::npos);
  EXPECT_NE(halBody.find("freeink::PowerManager::deepSleepUntilPowerButton();"), std::string::npos);
}

TEST(X4cRecoveryWiring, IsolatedLoopDrivesTheActivityStackCorrectly) {
  const auto run = runBody();
  ASSERT_FALSE(run.empty());
  // Panel + render task (activityManager.begin()) and the lock exist before the first activity.
  const auto main = source("/src/main.cpp");
  EXPECT_NE(braced(main, main.find("static void setupDisplayAndBuiltinFonts(")).find("activityManager.begin()"),
            std::string::npos);
  const auto display = run.find("setupDisplayAndBuiltinFonts(false)");
  const auto nav = run.find("ButtonNavigator::setMappedInputManager(mappedInputManager)");
  const auto lock = run.find("activityManager.lockToRecovery()");
  const auto first = run.find("activityManager.replaceActivity(std::make_unique<X4cRecoveryActivity>(");
  const auto loop = run.find("for (;;)");
  for (const auto at : {display, nav, lock, first, loop}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(display, first);
  EXPECT_LT(nav, first);
  EXPECT_LT(lock, first);
  EXPECT_LT(first, loop);
  // Each pass: fresh input first, then exactly one manager pass (pending push/pop/replace and the
  // render request), then a yield/delay. Nothing after the endless loop.
  const auto body = braced(run, loop);
  EXPECT_EQ(count(run, "activityManager.loop()"), 1u);
  EXPECT_LT(body.find("gpio.update();"), body.find("activityManager.loop();"));
  EXPECT_NE(body.find("delay("), std::string::npos);
  EXPECT_NE(body.find("yield()"), std::string::npos);
  // ActivityManager::loop(): with no reader sync pending, the screen-change gate short-circuits
  // before ProgressSyncNetwork; the remote-frame and page-turner state are idle (never begun).
  const auto manager = source("/src/activities/ActivityManager.cpp");
  const auto amLoop = braced(manager, manager.find("void ActivityManager::loop()"));
  EXPECT_NE(amLoop.find("!pendingReaderSyncPath.empty()) &&\n                         ProgressSyncNetwork::available();"),
            std::string::npos);
  EXPECT_NE(amLoop.find("goHome();"), std::string::npos) << "an emptied stack goes through goHome()";
  EXPECT_NE(source("/src/MappedInputManager.h").find("uint8_t remoteActive = REMOTE_NONE;"), std::string::npos);
}

TEST(X4cRecoveryWiring, PhysicalDownNeverGpio0AndTheLateChordIsX3Only) {
  const auto main = source("/src/main.cpp");
  const auto held = braced(main, main.find("static bool x4cRecoveryHeld("));
  EXPECT_NE(held.find("gpio.isPressed(HalGPIO::BTN_DOWN)"), std::string::npos);
  EXPECT_NE(held.find("gpio.isPressed(HalGPIO::BTN_POWER)"), std::string::npos);
  EXPECT_EQ(held.find("BTN_UP"), std::string::npos);
  EXPECT_EQ(held.find("mappedInput"), std::string::npos) << "the remap is never consulted";
  const auto s = setupBody();
  EXPECT_NE(s.text.find("if (!device_target::X4C && gpio.isPressed(HalGPIO::BTN_UP))"), std::string::npos);
  EXPECT_EQ(s.text.find("device_target::X4C ? HalGPIO::BTN_DOWN"), std::string::npos);
  // Safe Home (BACK + POWER) still follows the X3 chord check.
  EXPECT_NE(s.text.find("} else if (gpio.isPressed(HalGPIO::BTN_BACK)) {"), std::string::npos);
}

TEST(X4cRecoveryWiring, RecoveryScreenCannotEscapeIntoTheNormalUi) {
  const auto activity = source("/src/activities/settings/X4cRecoveryActivity.cpp");
  ASSERT_FALSE(activity.empty());
  EXPECT_NE(activity.find("if (action == Action::OpenPicker && x4c_recovery::screenInstalls(gate.screen()))"),
            std::string::npos);
  EXPECT_EQ(count(activity, "std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInput)"), 1u)
      << "plain mode (not staged, not recoveryMode): cancel/failure/decline finish() back here";
  EXPECT_NE(activity.find("gate.disarm()"), std::string::npos);
  EXPECT_NE(activity.find("ESP.restart()"), std::string::npos);
  for (const char* never : {"finish()", "SETTINGS", "APP_STATE", "Storage.", "saveToFile", "goHome", "onGoHome",
                            "recoveryMode=*/true", "StagedImage", "mappedInput.wasReleased", "mappedInput.isPressed"}) {
    EXPECT_EQ(activity.find(never), std::string::npos) << never;
  }
  EXPECT_NE(source("/src/activities/settings/X4cRecoveryActivity.h").find("bool handleHomeGesture() override { return true; }"),
            std::string::npos);
  // An emptied stack (or a Home gesture over the picker) goes through goHome(): locked, it restarts.
  const auto manager = source("/src/activities/ActivityManager.cpp");
  const auto goHome = braced(manager, manager.find("void ActivityManager::goHome("));
  const auto guard = goHome.find("if (recoveryLocked)");
  ASSERT_NE(guard, std::string::npos);
  EXPECT_LT(guard, goHome.find("replaceActivity("));
  EXPECT_NE(braced(goHome, guard).find("ESP.restart()"), std::string::npos);
}

// The firmware picker and the plain SD update flow never delete, rename or write SD files.
TEST(X4cRecoveryPicker, PickFirmwareModeHasNoDestructiveFileAction) {
  const auto browser = source("/src/activities/home/FileBrowserActivity.cpp");
  const auto loop = braced(browser, browser.find("void FileBrowserActivity::loop()"));
  ASSERT_FALSE(loop.empty());
  // A picked .bin returns its path before any other branch can run.
  const auto pick = loop.find("if (mode == Mode::PickFirmware && !isDirectory)");
  ASSERT_NE(pick, std::string::npos);
  EXPECT_NE(braced(loop, pick).find("finish();\n      return;"), std::string::npos);
  // Delete (the only removeDirFile caller) is the Books-mode long press only.
  const auto del = loop.find("if (mode == Mode::Books && mappedInput.getHeldTime() >= GO_HOME_MS)");
  ASSERT_NE(del, std::string::npos);
  EXPECT_LT(pick, del);
  const auto deleteBlock = braced(loop, del);
  EXPECT_EQ(count(browser, "removeDirFile("), 2u) << "definition + one call";
  EXPECT_EQ(count(deleteBlock, "removeDirFile("), 1u);
  // Outside that block (and removeDirFile itself) nothing removes, renames or writes.
  const auto rest = erase(erase(browser, braced(browser, browser.find("bool FileBrowserActivity::removeDirFile("))),
                          deleteBlock);
  for (const char* write : {"Storage.remove(", "Storage.removeDir(", "Storage.rmdir(", "Storage.rename(",
                            "Storage.mkdir(", "openFileForWrite", "clearBookCache(", "O_WRITE"}) {
    EXPECT_EQ(rest.find(write), std::string::npos) << write;
  }
  // Root Back in the picker cancels to the caller; Home only in Books mode.
  EXPECT_NE(loop.find("} else if (mode == Mode::PickFirmware) {"), std::string::npos);

  // SdFirmwareUpdateActivity: the only SD file it removes is the web-staged image, and only in
  // staged mode (recovery uses the plain constructor, stagedMode == false).
  auto sd = source("/src/activities/settings/SdFirmwareUpdateActivity.cpp");
  sd = erase(sd, braced(sd, sd.find("void SdFirmwareUpdateActivity::runStagedCheck()")));
  sd = erase(sd, braced(sd, sd.find("if (stagedMode && firmware_staging::recheckStaged(")));
  std::set<std::string> unguarded;
  for (auto at = sd.find("removeStaged()"); at != std::string::npos; at = sd.find("removeStaged()", at + 1)) {
    const auto lineStart = sd.rfind('\n', at) + 1;
    const auto line = sd.substr(lineStart, at - lineStart);
    if (line.find("if (stagedMode)") == std::string::npos) unguarded.insert(line);
  }
  EXPECT_TRUE(unguarded.empty()) << *unguarded.begin();
  EXPECT_NE(sd.find("stagedCheckPending = true;"), std::string::npos);
  for (const char* write : {"Storage.remove", "Storage.rename", "openFileForWrite"}) {
    EXPECT_EQ(sd.find(write), std::string::npos) << write;
  }
  const auto flasher = source("/src/network/FirmwareFlasher.cpp");
  for (const char* write : {"Storage.remove", "Storage.rename", "openFileForWrite", "O_WRITE"}) {
    EXPECT_EQ(flasher.find(write), std::string::npos) << write;
  }
}

// --- strings and claims -------------------------------------------------------------------------

TEST(X4cRecoveryText, EveryTranslatedStringExistsInEnglish) {
  // gen_i18n.py takes its key list from english.yaml (other languages fall back to it), and
  // recovery never calls I18N.setLanguage(), so English is what is shown.
  const auto english = source("/lib/I18n/translations/english.yaml");
  ASSERT_FALSE(english.empty());
  const std::regex key(R"(tr\((STR_[A-Z0-9_]+)\))");
  for (const char* path : {"/src/activities/settings/X4cRecoveryActivity.cpp",
                           "/src/activities/settings/SdFirmwareUpdateActivity.cpp"}) {
    const auto text = source(path);
    size_t found = 0;
    for (std::sregex_iterator it(text.begin(), text.end(), key), end; it != end; ++it, ++found) {
      EXPECT_NE(english.find("\n" + (*it)[1].str() + ":"), std::string::npos) << (*it)[1].str() << " in " << path;
    }
    EXPECT_GT(found, 0u) << path;
  }
  EXPECT_NE(english.find("\nSTR_RECOVERY_MODE: "), std::string::npos);
  EXPECT_NE(source("/src/activities/settings/X4cRecoveryActivity.cpp").find("tr(STR_RECOVERY_MODE)"),
            std::string::npos);
}

TEST(X4cRecoveryText, NoPromiseOfAWayBackOrBatteryProtectionAndAnExplicitOverwriteWarning) {
  const auto activity = source("/src/activities/settings/X4cRecoveryActivity.cpp");
  const auto body = braced(activity, activity.find("const char* body(const Screen screen)"));
  const auto noRollback = body.substr(body.find("case Screen::InstallNoRollback:"));
  EXPECT_NE(noRollback.find("OVERWRITES the other firmware slot"), std::string::npos);
  EXPECT_NE(noRollback.find("NO automatic way back"), std::string::npos);
  const auto pending = body.substr(body.find("case Screen::PendingRestart:"));
  EXPECT_NE(pending.find("MAY return"), std::string::npos);
  EXPECT_NE(pending.find("only if the bootloader supports rollback and that slot holds a"), std::string::npos);
  EXPECT_NE(pending.find("valid image"), std::string::npos);
  const auto install = body.substr(0, body.find("case Screen::InstallNoRollback:"));
  EXPECT_NE(install.find("overwrites the other firmware slot"), std::string::npos);
  EXPECT_NE(install.find("back is not guaranteed"), std::string::npos);
  EXPECT_NE(body.find("Battery is not checked"), std::string::npos);
  for (const char* claim : {"returns to the previous", "will return", "guaranteed return", "holds the previous",
                            "battery protect", "Battery protect"}) {
    EXPECT_EQ(activity.find(claim), std::string::npos) << claim;
  }
  const auto doc = source("/docs/x4c-sd-recovery.md");
  ASSERT_FALSE(doc.empty());
  for (const char* claim : {"必要的低電量保護", "開啟上一版", "會回到上一版"}) {
    EXPECT_EQ(doc.find(claim), std::string::npos) << claim;
  }
  EXPECT_NE(doc.find("X4C 沒有低電量保護"), std::string::npos);
  // Idle sleep is documented, including that the next wake may roll a pending image back; no
  // private local path, the official upstream source instead.
  EXPECT_EQ(doc.find("/tmp/"), std::string::npos);
  EXPECT_NE(doc.find("https://github.com/crosspoint-reader/crosspoint-reader/tree/2.1.0"), std::string::npos);
  EXPECT_NE(doc.find("67cd59b8ee37008f0d766fd36ee4be4cebf0fb50"), std::string::npos);
  EXPECT_NE(source("/NOTICE").find("67cd59b8ee37008f0d766fd36ee4be4cebf0fb50"), std::string::npos);
  EXPECT_NE(doc.find("閒置 2 分鐘"), std::string::npos);
  EXPECT_NE(doc.find("下一次喚醒的重開**可能**讓 bootloader 回滾"), std::string::npos);
  for (const char* stale : {"不會自動睡眠", "沒有自動睡眠", "無睡眠、"}) {
    EXPECT_EQ(doc.find(stale), std::string::npos) << stale;
  }
}

TEST(X4cRecoveryWiring, OnlyTheCompletedNormalBootConfirmsAnImage) {
  const auto main = source("/src/main.cpp");
  const auto first = main.find("esp_ota_mark_app_valid_cancel_rollback()");
  ASSERT_NE(first, std::string::npos);
  EXPECT_EQ(main.find("esp_ota_mark_app_valid_cancel_rollback()", first + 1), std::string::npos);
  EXPECT_GT(first, main.find("void setup() {"));
  for (const char* never : {"esp_ota_mark_app", "esp_ota_set_boot", "return"}) {
    EXPECT_EQ(runBody().find(never), std::string::npos) << never;
  }
  // The flasher writes the next slot and otadata only after the on-device confirmation.
  const auto sd = source("/src/activities/settings/SdFirmwareUpdateActivity.cpp");
  const auto confirmed = braced(sd, sd.find("void SdFirmwareUpdateActivity::onConfirmationResult("));
  EXPECT_LT(confirmed.find("if (result.isCancelled)"), confirmed.find("performUpdate()"));
  EXPECT_NE(source("/src/platform/X4cOtaRollback.cpp").find("bool verifyRollbackLater() { return true; }"),
            std::string::npos)
      << "Arduino's initArduino() must not confirm the image before setup()";
}

// --- power-button wake: the boot-key settle (src/util/WakeChordSettle.h) -------------------------
//
// A deterministic millis() clock drives the production wake_chord::settleEarly() against a model of
// the pinned SDK's DigitalButtons debounce (InputManager::update() / applyStateChange(); the model
// is anchored to that source below). "Legacy" is the fixed 500 ms loop the X3 still runs and the
// X4C falls back to; "candidate" is main.cpp's X4C path. Only the settle's own milliseconds are
// compared -- nothing here measures a device.

constexpr uint8_t KEY_BACK = 1u << 0;     // HalGPIO::BTN_BACK
constexpr uint8_t KEY_CONFIRM = 1u << 1;  // HalGPIO::BTN_CONFIRM
constexpr uint8_t KEY_LEFT = 1u << 2;     // HalGPIO::BTN_LEFT
constexpr uint8_t KEY_POWER = 1u << 6;    // HalGPIO::BTN_POWER
constexpr uint32_t SDK_DEBOUNCE_MS = 5;   // InputManager::DEBOUNCE_DELAY

struct SdkButtons {
  uint8_t currentState = 0;
  uint8_t lastState = 0;
  uint8_t pressedEvents = 0;
  uint8_t releasedEvents = 0;
  uint32_t lastDebounceTime = 0;

  void update(const uint32_t now, const uint8_t raw) {
    pressedEvents = 0;
    releasedEvents = 0;
    if (raw != lastState) {
      lastDebounceTime = now;
      lastState = raw;
    }
    if (static_cast<uint32_t>(now - lastDebounceTime) > SDK_DEBOUNCE_MS && raw != currentState) {
      pressedEvents = static_cast<uint8_t>(raw & ~currentState);
      releasedEvents = static_cast<uint8_t>(currentState & ~raw);
      currentState = raw;
      lastState = raw;
    }
  }
  bool debouncePending() const { return lastState != currentState; }
};

// One power-button wake, from the top of the settle. The cache is whatever the early X4C recovery
// check (or verifyPowerButtonWakeup()) left; a short-press-allowed wake refreshes nothing since.
struct WakeBoot {
  uint32_t t = 0;                // millis()
  SdkButtons sdk;
  uint8_t (*raw)(uint32_t sinceStart) = nullptr;
  uint32_t start = 0;
  uint8_t mappedBackKey = KEY_BACK;  // the physical key the user's logical Back is mapped to
  uint32_t refreshCost = 0;          // one gpio.update() (the X4C also reads the CW2017 over I2C)
  uint32_t delayShortBy = 0;         // delay() may return up to one FreeRTOS tick early
  std::vector<uint32_t> samples;     // the millis() each SDK update() saw

  uint32_t now() const { return t; }
  void refresh() {
    samples.push_back(t);
    sdk.update(t, raw(t - start));
    t += refreshCost;
  }
  void wait(const uint32_t ms) { t += ms > delayShortBy ? ms - delayShortBy : 1; }
  wake_chord::Keys keys() const {
    wake_chord::Keys k;
    k.physicalBack = sdk.currentState & KEY_BACK;
    k.mappedBack = sdk.currentState & mappedBackKey;
    k.debouncePending = sdk.debouncePending();
    return k;
  }
};

struct WakeOutcome {
  uint32_t chordWaitMs = 0;
  bool settledEarly = false;
  bool safeHome = false;    // main.cpp: gpio.isPressed(HalGPIO::BTN_BACK)
  bool mappedBack = false;  // main.cpp: mappedInputManager.isPressed(Back) -> Home
  bool pending = false;
  uint8_t laterEdges = 0;   // edges the next gpio.update() (waitForPowerRelease()) would emit
};

WakeOutcome finish(WakeBoot& b, const bool settledEarly) {
  WakeOutcome o;
  o.chordWaitMs = b.t - b.start;
  o.settledEarly = settledEarly;
  o.safeHome = b.sdk.currentState & KEY_BACK;
  o.mappedBack = b.sdk.currentState & b.mappedBackKey;
  o.pending = b.sdk.debouncePending();
  SdkButtons later = b.sdk;
  const uint32_t at = b.t + 200;  // setup() work before waitForPowerRelease()
  later.update(at, b.raw(at - b.start));
  o.laterEdges = later.pressedEvents | later.releasedEvents;
  return o;
}

// main.cpp before this change (and the X3 build after it): `while (millis() - settleStart < 500)`.
WakeOutcome legacySettle(WakeBoot b) {
  b.start = b.t;
  while (b.t - b.start < wake_chord::FULL_SETTLE_MS) {
    b.refresh();
    b.wait(wake_chord::POLL_MS);
  }
  return finish(b, false);
}

// main.cpp's X4C path (WakeSettle.MainCppRunsExactlyThisSettle pins the source to it).
WakeOutcome candidateSettle(WakeBoot b, std::vector<uint32_t>* samples = nullptr) {
  b.start = b.t;
  const bool settledEarly = wake_chord::settleEarly(b);
  while (!settledEarly && b.t - b.start < wake_chord::FULL_SETTLE_MS) {
    b.refresh();
    b.wait(wake_chord::POLL_MS);
  }
  if (samples) *samples = b.samples;
  return finish(b, settledEarly);
}

// Five runs: different millis() origins (one wraps mid-settle), update costs and early delays.
struct WakeRun {
  uint32_t t0;
  uint32_t refreshCost;
  uint32_t delayShortBy;
};
constexpr WakeRun WAKE_RUNS[] = {{0, 0, 0}, {7, 1, 1}, {1234, 2, 0}, {60000, 1, 1}, {0xFFFFFFF0u, 3, 1}};

WakeBoot wakeBoot(const WakeRun& run, uint8_t (*raw)(uint32_t), const uint8_t cached) {
  WakeBoot b;
  b.t = run.t0;
  b.raw = raw;
  b.refreshCost = run.refreshCost;
  b.delayShortBy = run.delayShortBy;
  b.sdk.currentState = cached;
  b.sdk.lastState = cached;
  b.sdk.lastDebounceTime = run.t0 - 300;  // committed during the early recovery check
  return b;
}

uint8_t nothingHeld(uint32_t) { return 0; }
uint8_t powerStillHeld(uint32_t) { return KEY_POWER; }
uint8_t backHeldFromTheStart(uint32_t) { return KEY_BACK | KEY_POWER; }
uint8_t leftHeldFromTheStart(uint32_t) { return KEY_LEFT | KEY_POWER; }
uint8_t backBetweenTheRefreshes(const uint32_t ms) { return ms >= 5 ? KEY_BACK : 0; }
uint8_t backPressedLate(const uint32_t ms) { return ms >= 40 ? KEY_BACK : 0; }
// Any key going down just as the second refresh samples (it lands 10-13 ms in on every run) and
// released before the old half second ends.
uint8_t confirmInFlight(const uint32_t ms) { return ms >= 9 && ms < 40 ? KEY_CONFIRM : 0; }

void expectSameBoot(const WakeOutcome& legacy, const WakeOutcome& candidate, const int run) {
  EXPECT_EQ(candidate.safeHome, legacy.safeHome) << "run " << run;
  EXPECT_EQ(candidate.mappedBack, legacy.mappedBack) << "run " << run;
  EXPECT_FALSE(candidate.pending) << "run " << run;
  EXPECT_FALSE(legacy.pending) << "run " << run;
  EXPECT_EQ(candidate.laterEdges, 0u) << "no boot-time edge reaches the first loop(), run " << run;
  EXPECT_EQ(legacy.laterEdges, 0u) << "run " << run;
}

TEST(WakeSettle, OrdinaryX4cWakeDecidesAfterTwoRefreshesNotHalfASecond) {
  // Short press allowed: POWER was committed as held by the early recovery check and is now up
  // (stale cache), or the long-press wake still holds it. No Back anywhere.
  for (const auto raw : {nothingHeld, powerStillHeld}) {
    int i = 0;
    for (const WakeRun& run : WAKE_RUNS) {
      const auto legacy = legacySettle(wakeBoot(run, raw, KEY_POWER));
      const auto candidate = candidateSettle(wakeBoot(run, raw, KEY_POWER));
      expectSameBoot(legacy, candidate, i);
      EXPECT_FALSE(candidate.safeHome);
      EXPECT_FALSE(candidate.mappedBack);
      EXPECT_TRUE(candidate.settledEarly) << "run " << i;
      EXPECT_GE(legacy.chordWaitMs, wake_chord::FULL_SETTLE_MS) << "run " << i;
      EXPECT_GE(candidate.chordWaitMs, wake_chord::REFRESH_GAP_MS) << "run " << i;
      EXPECT_LE(candidate.chordWaitMs, wake_chord::REFRESH_GAP_MS + 2 * run.refreshCost) << "run " << i;
      ++i;
    }
  }
}

TEST(WakeSettle, HeldPhysicalBackKeepsTheFullSettleAndStillReachesSafeHome) {
  int i = 0;
  for (const WakeRun& run : WAKE_RUNS) {
    for (const uint8_t cached : {static_cast<uint8_t>(KEY_BACK | KEY_POWER), KEY_POWER}) {  // fresh / stale
      // Logical Back on the physical key (default) or remapped elsewhere: either way BACK decides.
      for (const uint8_t mapped : {KEY_BACK, KEY_LEFT}) {
        WakeBoot boot = wakeBoot(run, backHeldFromTheStart, cached);
        boot.mappedBackKey = mapped;
        const auto legacy = legacySettle(boot);
        const auto candidate = candidateSettle(boot);
        expectSameBoot(legacy, candidate, i);
        EXPECT_TRUE(candidate.safeHome) << "run " << i;
        EXPECT_FALSE(candidate.settledEarly) << "run " << i << " mapped " << int(mapped);
        EXPECT_GE(candidate.chordWaitMs, wake_chord::FULL_SETTLE_MS) << "counted from the first sample";
        EXPECT_LE(candidate.chordWaitMs, legacy.chordWaitMs + wake_chord::POLL_MS + run.refreshCost) << "run " << i;
      }
    }
    ++i;
  }
}

TEST(WakeSettle, MappedBackKeepsTheFullSettleButIsNeverPromotedToSafeHome) {
  int i = 0;
  for (const WakeRun& run : WAKE_RUNS) {
    WakeBoot boot = wakeBoot(run, leftHeldFromTheStart, KEY_LEFT | KEY_POWER);
    boot.mappedBackKey = KEY_LEFT;  // logical Back remapped to the front Left key
    const auto legacy = legacySettle(boot);
    const auto candidate = candidateSettle(boot);
    expectSameBoot(legacy, candidate, i);
    EXPECT_FALSE(candidate.settledEarly);
    EXPECT_TRUE(candidate.mappedBack) << "a reader wake still lands on Home";
    EXPECT_FALSE(candidate.safeHome) << "Safe Home is the physical BACK only";
    EXPECT_GE(candidate.chordWaitMs, wake_chord::FULL_SETTLE_MS);
    ++i;
  }
}

TEST(WakeSettle, APendingDebounceKeepsTheFullSettle) {
  int i = 0;
  for (const WakeRun& run : WAKE_RUNS) {
    // BACK first seen by the second refresh: not committed yet, so the X4C waits it out.
    const auto legacy = legacySettle(wakeBoot(run, backBetweenTheRefreshes, KEY_POWER));
    const auto candidate = candidateSettle(wakeBoot(run, backBetweenTheRefreshes, KEY_POWER));
    expectSameBoot(legacy, candidate, i);
    EXPECT_FALSE(candidate.settledEarly);
    EXPECT_TRUE(candidate.safeHome);
    // Any other key still in flight at the second refresh: its edges are absorbed in the settle,
    // as before, instead of surfacing in the first loop().
    const auto otherLegacy = legacySettle(wakeBoot(run, confirmInFlight, 0));
    const auto other = candidateSettle(wakeBoot(run, confirmInFlight, 0));
    expectSameBoot(otherLegacy, other, i);
    EXPECT_FALSE(other.settledEarly) << "run " << i;
    EXPECT_GE(other.chordWaitMs, wake_chord::FULL_SETTLE_MS);
    ++i;
  }
}

TEST(WakeSettle, BackMustBeHeldFromThePowerPressNotPressedLate) {
  // The documented behaviour change: a Back pressed after the two refreshes is not seen on the
  // X4C (the old half second would have caught it). It is not lost as a stray edge either: it
  // commits later as an ordinary, real press.
  for (const WakeRun& run : WAKE_RUNS) {
    const auto legacy = legacySettle(wakeBoot(run, backPressedLate, KEY_POWER));
    const auto candidate = candidateSettle(wakeBoot(run, backPressedLate, KEY_POWER));
    EXPECT_TRUE(legacy.safeHome);
    EXPECT_TRUE(candidate.settledEarly);
    EXPECT_FALSE(candidate.safeHome);
    EXPECT_FALSE(candidate.mappedBack);
  }
}

// BACK contact bounce and release around the two refreshes (the second one lands 10-13 ms in on
// every run). The cache starts as the early recovery check left it.
uint8_t backBouncesThenHeld(const uint32_t ms) { return ms < 8 && ms % 2 == 0 ? KEY_POWER : KEY_BACK | KEY_POWER; }
uint8_t backReleasedBeforeTheSettle(uint32_t) { return KEY_POWER; }
uint8_t backReleaseBouncesAcrossTheRefreshes(const uint32_t ms) {
  return ms < 12 && ms % 2 == 1 ? KEY_BACK | KEY_POWER : KEY_POWER;
}

TEST(WakeSettle, BackBounceAndReleaseEndAsTheLegacySettleDoes) {
  int i = 0;
  for (const WakeRun& run : WAKE_RUNS) {
    // A bouncing press that ends held: never decided early, Safe Home as before.
    const auto pressLegacy = legacySettle(wakeBoot(run, backBouncesThenHeld, KEY_POWER));
    const auto press = candidateSettle(wakeBoot(run, backBouncesThenHeld, KEY_POWER));
    expectSameBoot(pressLegacy, press, i);
    EXPECT_TRUE(press.safeHome) << "run " << i;
    EXPECT_FALSE(press.settledEarly) << "run " << i;
    EXPECT_GE(press.chordWaitMs, wake_chord::FULL_SETTLE_MS);

    // BACK cached as held but already up (stale cache): the release commits by the second refresh,
    // so no Safe Home and no full wait.
    const auto staleLegacy = legacySettle(wakeBoot(run, backReleasedBeforeTheSettle, KEY_BACK | KEY_POWER));
    const auto stale = candidateSettle(wakeBoot(run, backReleasedBeforeTheSettle, KEY_BACK | KEY_POWER));
    expectSameBoot(staleLegacy, stale, i);
    EXPECT_FALSE(stale.safeHome) << "run " << i;
    EXPECT_FALSE(stale.mappedBack) << "run " << i;
    EXPECT_TRUE(stale.settledEarly) << "run " << i;
    EXPECT_LE(stale.chordWaitMs, wake_chord::REFRESH_GAP_MS + 2 * run.refreshCost) << "run " << i;

    // A release still bouncing as the refreshes sample it: whichever path is taken, it ends released
    // with nothing pending and no edge left for the first loop().
    const auto bounceLegacy =
        legacySettle(wakeBoot(run, backReleaseBouncesAcrossTheRefreshes, KEY_BACK | KEY_POWER));
    const auto bounce = candidateSettle(wakeBoot(run, backReleaseBouncesAcrossTheRefreshes, KEY_BACK | KEY_POWER));
    expectSameBoot(bounceLegacy, bounce, i);
    EXPECT_FALSE(bounce.safeHome) << "run " << i;
    ++i;
  }
}

TEST(WakeSettle, TheTwoRefreshesAreAtLeastTheGapApartAndCommitASteadyKey) {
  static_assert(wake_chord::REFRESH_GAP_MS > SDK_DEBOUNCE_MS, "the second refresh must be able to commit");
  for (const WakeRun& run : WAKE_RUNS) {
    for (uint32_t cost : {0u, 1u, 4u, 9u, 25u}) {  // however long the first update() takes
      WakeRun slow = run;
      slow.refreshCost = cost;
      std::vector<uint32_t> samples;
      const auto o = candidateSettle(wakeBoot(slow, nothingHeld, KEY_POWER), &samples);
      ASSERT_EQ(samples.size(), 2u);
      EXPECT_GE(static_cast<uint32_t>(samples[1] - samples[0]), wake_chord::REFRESH_GAP_MS) << cost;
      EXPECT_TRUE(o.settledEarly) << "the stale POWER release committed by the second refresh";
    }
  }
  wake_chord::Keys k;
  EXPECT_TRUE(wake_chord::decidesEarly(k));
  k.physicalBack = true;
  EXPECT_FALSE(wake_chord::decidesEarly(k));
  k = {};
  k.mappedBack = true;
  EXPECT_FALSE(wake_chord::decidesEarly(k));
  k = {};
  k.debouncePending = true;
  EXPECT_FALSE(wake_chord::decidesEarly(k));
  EXPECT_EQ(wake_chord::FULL_SETTLE_MS, 500u);
  EXPECT_EQ(wake_chord::POLL_MS, 10u);
}

TEST(WakeSettle, MainCppRunsExactlyThisSettleOnlyOnTheX4c) {
  const auto s = setupBody();
  const auto wake = braced(s.text, s.text.find("if (wakeupReason == HalGPIO::WakeupReason::PowerButton) {"));
  ASSERT_FALSE(wake.empty());
  const auto start = wake.find("const unsigned long settleStart = millis();");
  const auto early = wake.find("const bool settledEarly = device_target::X4C && wake_chord::settleEarly(chordGpio);");
  const auto loop = wake.find(
      "while (!settledEarly && millis() - settleStart < 500) {\n      gpio.update();\n      delay(10);\n    }");
  const auto up = wake.find("if (!device_target::X4C && gpio.isPressed(HalGPIO::BTN_UP)) {");
  const auto back = wake.find("} else if (gpio.isPressed(HalGPIO::BTN_BACK)) {\n      safeHomeMode = true;");
  const auto mark = wake.find("PERF_MARK(\"boot.chord\", settledEarly);");
  for (const auto at : {start, early, loop, up, back, mark}) ASSERT_NE(at, std::string::npos);
  EXPECT_LT(start, early) << "the full settle is counted from before the first sample";
  EXPECT_LT(early, loop);
  EXPECT_LT(loop, up);
  EXPECT_LT(up, back);
  EXPECT_LT(back, mark);
  // The X3 still runs the legacy loop untouched (device_target::X4C is a compile-time false), and
  // Safe Home is decided from the physical key alone: no mapped read in this block.
  EXPECT_EQ(count(wake, "safeHomeMode = true;"), 1u);
  EXPECT_EQ(count(wake, "recoveryFirmwareMode = true;"), 1u);
  EXPECT_EQ(wake.find("mappedInputManager"), std::string::npos);
  EXPECT_EQ(count(s.text, "settleEarly("), 1u);

  // The adapter reads the same keys the boot decides with, through the real HAL calls.
  const auto main = source("/src/main.cpp");
  const auto adapter = braced(main, main.find("struct WakeChordGpio {"));
  for (const char* need : {"return millis();", "gpio.update();", "delay(ms);",
                           "k.physicalBack = gpio.isPressed(HalGPIO::BTN_BACK);",
                           "k.mappedBack = mappedInputManager.isPressed(MappedInputManager::Button::Back);",
                           "k.debouncePending = gpio.isDebouncePending();"}) {
    EXPECT_NE(adapter.find(need), std::string::npos) << need;
  }
  EXPECT_NE(s.text.find("!mappedInputManager.isPressed(MappedInputManager::Button::Back);"), std::string::npos)
      << "the held logical Back the fast path protects";

  // No edge is read between the decision and waitForPowerRelease(), whose own update() clears them.
  const auto chord = s.text.find("PERF_MARK(\"boot.chord\"");
  const auto release = s.text.find("waitForPowerRelease();", chord);
  ASSERT_NE(release, std::string::npos);
  const auto between = s.text.substr(chord, release - chord);
  for (const char* edge : {"wasPressed", "wasReleased", "wasAnyPressed", "wasAnyReleased", "getHeldTime"}) {
    EXPECT_EQ(between.find(edge), std::string::npos) << edge;
  }
  const auto wait = braced(main, main.find("void waitForPowerRelease() {"));
  EXPECT_EQ(wait.find("gpio.update();"), wait.find_first_not_of("{ \n"));
  // The pending flag is the HAL's own (checked here with or without the X4C SDK checked out).
  EXPECT_NE(source("/lib/hal/HalGPIO.cpp")
                .find("bool HalGPIO::isDebouncePending() const { return inputMgr.isDebouncePending(); }"),
            std::string::npos);
}

// Registered only with an initialized freeink-sdk-x4c (X4C_SDK_INITIALIZED, see CMakeLists.txt). An
// initialized SDK missing or changing any of these files fails here rather than being skipped.
#if X4C_SDK_INITIALIZED
TEST(WakeSettle, DebounceModelMatchesThePinnedSdk) {
  const auto header = source("/freeink-sdk-x4c/libs/hardware/InputManager/include/InputManager.h");
  const auto impl = source("/freeink-sdk-x4c/libs/hardware/InputManager/src/InputManager.cpp");
  ASSERT_FALSE(header.empty());
  ASSERT_FALSE(impl.empty());
  EXPECT_NE(header.find("static constexpr unsigned long DEBOUNCE_DELAY = 5;"), std::string::npos);
  EXPECT_NE(header.find("bool isDebouncePending() const { return lastState != currentState; }"), std::string::npos);
  const auto update = braced(impl, impl.find("void InputManager::update() {"));
  for (const char* need :
       {"if (state != lastState) {\n    lastDebounceTime = currentTime;\n    lastState = state;\n  }",
        "if ((currentTime - lastDebounceTime) > DEBOUNCE_DELAY) {\n    if (state != currentState) {\n"
        "      applyStateChange(state, currentTime);"}) {
    EXPECT_NE(update.find(need), std::string::npos) << need;
  }
  const auto apply = braced(impl, impl.find("void InputManager::applyStateChange("));
  for (const char* need : {"pressedEvents = state & ~currentState;", "releasedEvents = currentState & ~state;",
                           "currentState = state;", "lastState = state;"}) {
    EXPECT_NE(apply.find(need), std::string::npos) << need;
  }
  // The X4C takes that plain debounced path (none of the hold-style early returns).
  const auto board = source("/freeink-sdk-x4c/libs/hardware/BoardConfig/include/BoardConfig.h");
  EXPECT_NE(board.find("constexpr BoardProfile XTEINK_X4_CLASSIC = {\n    Board::XteinkX4Classic,\n"
                       "    \"xteink_x4_classic\",\n    InputStyle::DigitalButtons,"),
            std::string::npos);
  EXPECT_NE(source("/lib/hal/HalGPIO.cpp")
                .find("bool HalGPIO::isDebouncePending() const { return inputMgr.isDebouncePending(); }"),
            std::string::npos);
}
#endif  // X4C_SDK_INITIALIZED

}  // namespace
