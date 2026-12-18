// X4C early SD firmware recovery. The decisions are the production header main.cpp and
// X4cRecoveryActivity call (src/util/X4cRecoveryPolicy.h); the boot wiring, which needs ESP-IDF and
// the panel, is checked against the real sources (the same approach as test/progress_sync_retry).
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "util/X4cRecoveryPolicy.h"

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

// --- OTA eligibility and first-boot failure -----------------------------------------------------

TEST(X4cRecoveryPlan, OtadataStatesMapFromIdfValues) {
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_NEW), SlotState::New);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_PENDING_VERIFY), SlotState::PendingVerify);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_VALID), SlotState::Valid);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_INVALID), SlotState::Invalid);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_ABORTED), SlotState::Aborted);
  EXPECT_EQ(slotStateFrom(true, OTA_IMG_UNDEFINED), SlotState::Undefined);
  EXPECT_EQ(slotStateFrom(true, 0x77), SlotState::Unknown);
  EXPECT_EQ(slotStateFrom(false, OTA_IMG_PENDING_VERIFY), SlotState::Unknown) << "read failed";
}

TEST(X4cRecoveryPlan, FirstBootOfAnUnconfirmedImageNeverErasesTheRollbackSlot) {
  // Rollback-capable bootloader, first boot of a new image (crashing later in setup()).
  EXPECT_EQ(planFor(SlotState::PendingVerify, true), Plan::RestartToRollBack);
  EXPECT_EQ(planFor(SlotState::PendingVerify, false), Plan::RestartToRollBack);
  EXPECT_FALSE(mountsCard(Plan::RestartToRollBack)) << "no SD access at all";
  EXPECT_EQ(screenFor(Plan::RestartToRollBack, false), Screen::RollBack);
  Gate gate(Screen::RollBack);
  EXPECT_EQ(gate.step(false, false, false), Action::None);
  EXPECT_EQ(gate.step(false, true, false), Action::Restart) << "Confirm restarts; the picker never opens";
}

TEST(X4cRecoveryPlan, OtherStatesInstallIntoTheNextSlot) {
  // NEW: a bootloader without rollback (it never moves NEW to PENDING_VERIFY). Valid / Undefined /
  // Unknown: confirmed, or USB-flashed with blank otadata. Invalid/Aborted running: a last resort.
  for (const SlotState s : {SlotState::New, SlotState::Valid, SlotState::Undefined, SlotState::Unknown,
                            SlotState::Invalid, SlotState::Aborted}) {
    EXPECT_EQ(planFor(s, true), Plan::InstallFromSd) << static_cast<int>(s);
    EXPECT_EQ(planFor(s, false), Plan::NoUpdateSlot) << static_cast<int>(s);
  }
  EXPECT_TRUE(mountsCard(Plan::InstallFromSd));
  EXPECT_FALSE(mountsCard(Plan::NoUpdateSlot));
  EXPECT_EQ(screenFor(Plan::NoUpdateSlot, true), Screen::NoUpdateSlot);
}

// --- missing SD, cancel and the input gate ------------------------------------------------------

TEST(X4cRecoveryGate, MissingCardOnlyRestarts) {
  EXPECT_EQ(screenFor(Plan::InstallFromSd, false), Screen::NoCard);
  EXPECT_EQ(screenFor(Plan::InstallFromSd, true), Screen::Install);
  for (const Screen s : {Screen::NoCard, Screen::NoUpdateSlot, Screen::RollBack}) {
    Gate gate(s);
    gate.step(false, false, false);
    EXPECT_EQ(gate.step(false, true, false), Action::Restart) << static_cast<int>(s);
    Gate back(s);
    back.step(false, false, false);
    EXPECT_EQ(back.step(false, false, true), Action::Restart) << static_cast<int>(s);
  }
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
  Gate gate(Screen::Install);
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

// --- the real boot wiring -----------------------------------------------------------------------

struct Setup {
  std::string text;
  size_t hook = std::string::npos;
};

Setup setupBody() {
  Setup s;
  const auto main = source("/src/main.cpp");
  s.text = braced(main, main.find("void setup() {"));
  s.hook = s.text.find("if (x4cRecoveryHeld(gpio.getWakeupReason())) runX4cRecovery();");
  return s;
}

TEST(X4cRecoveryWiring, DecidedAfterTheBatteryGateBeforeCardStoresDiagnosticsAndFonts) {
  const auto s = setupBody();
  ASSERT_NE(s.hook, std::string::npos);
  EXPECT_NE(s.text.rfind("#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C", s.hook), std::string::npos);
  for (const char* before : {"HalSystem::recordBootIdentity()", "BoardConfig::holdPowerRails()",
                             "HalGPIO::WakeupReason::Timer", "gpio.begin()", "powerManager.begin()",
                             "LowBatteryGuard::checkAtBoot()"}) {
    const auto at = s.text.find(before);
    ASSERT_NE(at, std::string::npos) << before;
    EXPECT_LT(at, s.hook) << before;
  }
  // Corrupt settings/state/fonts/caches or a crash-report write can no longer stop recovery: none
  // of it has run when the decision is made.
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

TEST(X4cRecoveryWiring, IsolatedLoopNeverWritesSleepsSyncsLoadsOrConfirms) {
  const auto main = source("/src/main.cpp");
  const auto decl = main.find("[[noreturn]] static void runX4cRecovery()");
  ASSERT_NE(decl, std::string::npos);
  const auto run = braced(main, decl);
  for (const char* need : {"setupDisplayAndBuiltinFonts(false)", "activityManager.lockToRecovery()",
                           "x4c_recovery::mountsCard(plan) && Storage.begin()", "for (;;)",
                           "esp_ota_get_state_partition(", "ButtonNavigator::setMappedInputManager("}) {
    EXPECT_NE(run.find(need), std::string::npos) << need;
  }
  for (const char* never :
       {"loadFromFile", "saveToFile", "sdFontSystem", "setupDisplayAndFonts(", "checkPanic", "BatteryDiagnostics",
        "ProgressSync", "BookOrbit", "startDeepSleep", "enterDeepSleep", "esp_ota_mark_app", "esp_ota_set_boot",
        "WiFi", "pageturner", "halClock", "halTiltSensor", "LowBatteryGuard::poll", "Storage.remove",
        "openFileForWrite", "goHome", "return"}) {
    EXPECT_EQ(run.find(never), std::string::npos) << never;
  }
  const auto builtin = braced(main, main.find("static void setupDisplayAndBuiltinFonts("));
  ASSERT_FALSE(builtin.empty());
  EXPECT_EQ(builtin.find("sdFontSystem"), std::string::npos);
  EXPECT_EQ(builtin.find("Storage"), std::string::npos);
  EXPECT_NE(braced(main, main.find("void setupDisplayAndFonts(")).find("sdFontSystem.begin(renderer)"),
            std::string::npos);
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
  EXPECT_NE(activity.find("std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInput)"), std::string::npos)
      << "plain mode: cancel/failure/decline finish() back to the recovery screen";
  EXPECT_NE(activity.find("gate.disarm()"), std::string::npos);
  EXPECT_NE(activity.find("ESP.restart()"), std::string::npos);
  for (const char* never : {"finish()", "SETTINGS", "APP_STATE", "Storage.", "saveToFile", "goHome", "onGoHome",
                            "recoveryMode=*/true", "mappedInput.wasReleased", "mappedInput.isPressed"}) {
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

TEST(X4cRecoveryWiring, OnlyTheCompletedNormalBootConfirmsAnImage) {
  const auto main = source("/src/main.cpp");
  const auto first = main.find("esp_ota_mark_app_valid_cancel_rollback()");
  ASSERT_NE(first, std::string::npos);
  EXPECT_EQ(main.find("esp_ota_mark_app_valid_cancel_rollback()", first + 1), std::string::npos);
  EXPECT_GT(first, main.find("void setup() {"));
  // The flasher writes the next slot and otadata only after the on-device confirmation.
  const auto sd = source("/src/activities/settings/SdFirmwareUpdateActivity.cpp");
  const auto confirmed = braced(sd, sd.find("void SdFirmwareUpdateActivity::onConfirmationResult("));
  EXPECT_LT(confirmed.find("if (result.isCancelled)"), confirmed.find("performUpdate()"));
  EXPECT_NE(source("/src/platform/X4cOtaRollback.cpp").find("bool verifyRollbackLater() { return true; }"),
            std::string::npos)
      << "Arduino's initArduino() must not confirm the image before setup()";
}

}  // namespace
