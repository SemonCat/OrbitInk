#include <Arduino.h>
#include <BoardConfig.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
#include <X4cTimerWake.h>
#endif
#include <HalStorage.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <PerfTrace.h>
#include <SPI.h>
#include <WiFi.h>
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
#include <XteinkDetect.h>
#endif
#include <builtinFonts/all.h>
#include <esp_ota_ops.h>

#include <cstring>

#ifdef SIMULATOR
#include <SleepTestHooks.h>
#endif

#include "BookOrbitCredentialStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "FinishedBooksStore.h"
#include "KOReaderCredentialStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "PinnedBookStore.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "WifiCredentialStore.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/settings/BookOrbitSetupGuideActivity.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#include "activities/settings/X4cRecoveryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "images/LoadingIcon.h"
#include "util/BookOrbitAutoSync.h"
#include "util/BookOrbitMigration.h"
#include "util/BatteryDiagnostics.h"
#include "util/ButtonNavigator.h"
#include "util/LowBatteryGuard.h"
#include "util/ZhTwHqFontInstaller.h"
#include "util/ProgressSyncNetwork.h"
#include "util/ProgressSyncDeferred.h"
#include "util/ProgressSyncReceipt.h"
#include "util/ProgressSyncRetry.h"
#include "util/ProgressSyncSchedule.h"
#include "util/SyncQuietHours.h"
#include "util/ReadingResumeSync.h"
#include "util/ScreenshotUtil.h"
#include "util/DeviceTarget.h"
#include "util/WakeChordSettle.h"
#include "BlePageTurnerHost.h"

GfxRenderer renderer(display);
MappedInputManager mappedInputManager(gpio, renderer);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts());
static unsigned long allowSleepAt = 0;

// Fonts
// ORBITINK_EMBEDDED_ZH_TW_FONT images (scripts/embedded_font_build.py) leave the built-in Noto
// Serif/Sans italic and bold-italic styles unlinked to make room for the embedded zh-TW font:
// EpdFontFamily resolves a missing italic to regular and a missing bold-italic to bold, so both
// families keep every size and real metrics; their font ids differ (fontIds.h), so no section
// cache crosses variants.
#if defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT
#define ORBITINK_BUILTIN_ITALIC(font) nullptr
#else
#define ORBITINK_BUILTIN_ITALIC(font) (&font)
#endif
EpdFont notoserif14RegularFont(&notoserif_14_regular);
EpdFont notoserif14BoldFont(&notoserif_14_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif14ItalicFont(&notoserif_14_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif14BoldItalicFont(&notoserif_14_bolditalic);
#endif
EpdFontFamily notoserif14FontFamily(&notoserif14RegularFont, &notoserif14BoldFont, ORBITINK_BUILTIN_ITALIC(notoserif14ItalicFont),
                                    ORBITINK_BUILTIN_ITALIC(notoserif14BoldItalicFont));
#ifndef OMIT_FONTS
EpdFont notoserif10RegularFont(&notoserif_10_regular);
EpdFont notoserif10BoldFont(&notoserif_10_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif10ItalicFont(&notoserif_10_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif10BoldItalicFont(&notoserif_10_bolditalic);
#endif
EpdFontFamily notoserif10FontFamily(&notoserif10RegularFont, &notoserif10BoldFont, ORBITINK_BUILTIN_ITALIC(notoserif10ItalicFont),
                                    ORBITINK_BUILTIN_ITALIC(notoserif10BoldItalicFont));
EpdFont notoserif12RegularFont(&notoserif_12_regular);
EpdFont notoserif12BoldFont(&notoserif_12_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif12ItalicFont(&notoserif_12_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif12BoldItalicFont(&notoserif_12_bolditalic);
#endif
EpdFontFamily notoserif12FontFamily(&notoserif12RegularFont, &notoserif12BoldFont, ORBITINK_BUILTIN_ITALIC(notoserif12ItalicFont),
                                    ORBITINK_BUILTIN_ITALIC(notoserif12BoldItalicFont));
EpdFont notoserif16RegularFont(&notoserif_16_regular);
EpdFont notoserif16BoldFont(&notoserif_16_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif16ItalicFont(&notoserif_16_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif16BoldItalicFont(&notoserif_16_bolditalic);
#endif
EpdFontFamily notoserif16FontFamily(&notoserif16RegularFont, &notoserif16BoldFont, ORBITINK_BUILTIN_ITALIC(notoserif16ItalicFont),
                                    ORBITINK_BUILTIN_ITALIC(notoserif16BoldItalicFont));
EpdFont notoserif18RegularFont(&notoserif_18_regular);
EpdFont notoserif18BoldFont(&notoserif_18_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif18ItalicFont(&notoserif_18_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notoserif18BoldItalicFont(&notoserif_18_bolditalic);
#endif
EpdFontFamily notoserif18FontFamily(&notoserif18RegularFont, &notoserif18BoldFont, ORBITINK_BUILTIN_ITALIC(notoserif18ItalicFont),
                                    ORBITINK_BUILTIN_ITALIC(notoserif18BoldItalicFont));

EpdFont notosans10RegularFont(&notosans_10_regular);
EpdFont notosans10BoldFont(&notosans_10_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans10ItalicFont(&notosans_10_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans10BoldItalicFont(&notosans_10_bolditalic);
#endif
EpdFontFamily notosans10FontFamily(&notosans10RegularFont, &notosans10BoldFont, ORBITINK_BUILTIN_ITALIC(notosans10ItalicFont),
                                   ORBITINK_BUILTIN_ITALIC(notosans10BoldItalicFont));
EpdFont notosans12RegularFont(&notosans_12_regular);
EpdFont notosans12BoldFont(&notosans_12_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans12ItalicFont(&notosans_12_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans12BoldItalicFont(&notosans_12_bolditalic);
#endif
EpdFontFamily notosans12FontFamily(&notosans12RegularFont, &notosans12BoldFont, ORBITINK_BUILTIN_ITALIC(notosans12ItalicFont),
                                   ORBITINK_BUILTIN_ITALIC(notosans12BoldItalicFont));
EpdFont notosans14RegularFont(&notosans_14_regular);
EpdFont notosans14BoldFont(&notosans_14_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans14ItalicFont(&notosans_14_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans14BoldItalicFont(&notosans_14_bolditalic);
#endif
EpdFontFamily notosans14FontFamily(&notosans14RegularFont, &notosans14BoldFont, ORBITINK_BUILTIN_ITALIC(notosans14ItalicFont),
                                   ORBITINK_BUILTIN_ITALIC(notosans14BoldItalicFont));
EpdFont notosans16RegularFont(&notosans_16_regular);
EpdFont notosans16BoldFont(&notosans_16_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans16ItalicFont(&notosans_16_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans16BoldItalicFont(&notosans_16_bolditalic);
#endif
EpdFontFamily notosans16FontFamily(&notosans16RegularFont, &notosans16BoldFont, ORBITINK_BUILTIN_ITALIC(notosans16ItalicFont),
                                   ORBITINK_BUILTIN_ITALIC(notosans16BoldItalicFont));
EpdFont notosans18RegularFont(&notosans_18_regular);
EpdFont notosans18BoldFont(&notosans_18_bold);
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans18ItalicFont(&notosans_18_italic);
#endif
#if !(defined(ORBITINK_EMBEDDED_ZH_TW_FONT) && ORBITINK_EMBEDDED_ZH_TW_FONT)
EpdFont notosans18BoldItalicFont(&notosans_18_bolditalic);
#endif
EpdFontFamily notosans18FontFamily(&notosans18RegularFont, &notosans18BoldFont, ORBITINK_BUILTIN_ITALIC(notosans18ItalicFont),
                                   ORBITINK_BUILTIN_ITALIC(notosans18BoldItalicFont));

#endif  // OMIT_FONTS

EpdFont smallFont(&notosans_8_regular);
EpdFontFamily smallFontFamily(&smallFont);

EpdFont ui10RegularFont(&ubuntu_10_regular);
EpdFont ui10BoldFont(&ubuntu_10_bold);
EpdFontFamily ui10FontFamily(&ui10RegularFont, &ui10BoldFont);

EpdFont ui12RegularFont(&ubuntu_12_regular);
EpdFont ui12BoldFont(&ubuntu_12_bold);
EpdFontFamily ui12FontFamily(&ui12RegularFont, &ui12BoldFont);

// Journal theme masthead (Latin display face, one style; see convert-builtin-fonts.sh).
EpdFont mastheadFont(&notoserif_28_bold);
EpdFontFamily mastheadFontFamily(&mastheadFont);

// measurement of power button press duration calibration value
unsigned long t1 = 0;
unsigned long t2 = 0;

// Definitions for SilentRestart.h. RTC_NOINIT survives ESP.restart() but not power loss.
RTC_NOINIT_ATTR uint32_t silentRebootMagic;
RTC_NOINIT_ATTR uint32_t silentRebootTarget;
constexpr uint32_t SILENT_REBOOT_MAGIC = 0xC1EAB007;
constexpr uint32_t SILENT_REBOOT_TARGET_HOME = 0;
constexpr uint32_t SILENT_REBOOT_TARGET_READER = 1;
constexpr uint32_t SILENT_REBOOT_TARGET_READER_OPEN_SYNC = 2;
constexpr uint32_t SILENT_REBOOT_TARGET_HOME_LIBRARY = 3;

// How the device is coming back to life, resolved once at boot. Both resume
// flows suppress the splash and leave the panel holding its pre-boot frame; a
// plain boot shows the splash. See setup() for the resolution.
enum class BootResume : uint8_t {
  Splash,       // cold boot, flash, panic, or plain reboot
  Silent,       // heap-defrag ESP.restart() (RTC flag; lost on power loss)
  QuickResume,  // wake from a quick-resume deep sleep (SD flag; survives power loss)
};

// Latched true once enterDeepSleep() commits to sleeping, before it tears down
// the current activity. WiFi activities call silentRestart() in onExit() to
// clear heap fragmentation on the way out, but deep sleep is a full chip reset
// on wake and already clears the heap, so rebooting here would just power the
// device back up against the user's sleep gesture. Never cleared:
// startDeepSleep() does not return, so a set latch only ends at the wakeup reset.
static bool deepSleepInProgress = false;

void silentRestart() {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
  silentRebootTarget = SILENT_REBOOT_TARGET_HOME;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
  LOG_DBG("MAIN", "Silent restart (target=home)");
  // E-ink retains the previous frame until Home's first paint lands (~2-3s).
  // Without an overlay, users don't see the reboot and fire input through to
  // Home. Select on the default selectorIndex=0 then opens the most-recent
  // book, looking like a trampoline back to the reader they just exited.
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

void silentRestartToReader() {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
  silentRebootTarget = SILENT_REBOOT_TARGET_READER;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
  LOG_DBG("MAIN", "Silent restart (target=reader)");
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

static void silentRestartTo(const uint32_t target, const char* label) {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
  silentRebootTarget = target;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
  LOG_DBG("MAIN", "Silent restart (target=%s)", label);
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

void silentRestartToReaderWithSync() {
  silentRestartTo(SILENT_REBOOT_TARGET_READER_OPEN_SYNC, "reader+sync");
  // Reached only when no reboot happened: a deep sleep is in progress (sleep wins, nothing to do)
  // or ESP.restart() returned (the host simulator). The boot path would have opened the reader
  // with the open sync (setup(): goToReader(..., checkRemoteProgress=true)); run that same sync
  // before the already-queued reader enters, so the simulator matches the device. A device that
  // reboots never gets here, so it never syncs twice.
  if (!deepSleepInProgress) {
    silentRebootMagic = 0;  // no boot consumed it
    activityManager.syncBeforeEnteringReader(APP_STATE.openEpubPath);
  }
}
void silentRestartToHomeLibrary() { silentRestartTo(SILENT_REBOOT_TARGET_HOME_LIBRARY, "home-library"); }

void waitForPowerRelease() {
  gpio.update();
  while (gpio.isPressed(HalGPIO::BTN_POWER)) {
    delay(50);
    gpio.update();
  }
}

constexpr char SLEEP_FRAME_FILE[] = "/.crosspoint/sleep_frame.bin";

static bool saveSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForWrite("SLP", SLEEP_FRAME_FILE, file)) return false;
  const bool written = file.write(renderer.getFrameBuffer(), renderer.getBufferSize()) == renderer.getBufferSize();
  const bool closed = file.close();
  if (!written || !closed) {
    Storage.remove(SLEEP_FRAME_FILE);
    return false;
  }
  return true;
}

static bool loadSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForRead("SLP", SLEEP_FRAME_FILE, file)) return false;
  const size_t bufferSize = display.getBufferSize();
  const size_t bytesRead = file.read(display.getFrameBuffer(), bufferSize);
  file.close();
  if (bytesRead != bufferSize) {
    Storage.remove(SLEEP_FRAME_FILE);
    return false;
  }
  Storage.remove(SLEEP_FRAME_FILE);
  return true;
}

// X3 at SYSDWN/FD or critical voltage while awake: panel and radio off, then
// deep sleep. No SD or APP_STATE write (a brownout mid-write is worse than the
// position the TDA warning and the reader's debounce already saved), no sleep
// screen, prompt, sync, diagnostics or timer. The button wakes, and boots once
// the battery has been charged past SYSDWN. Never returns.
static void sleepOnCriticalBattery() {
  LOG_INF("SLP", "Critical battery: sleeping without sleep screen, sync, writes or timer");
  HalPowerManager::Lock powerLock;
  deepSleepInProgress = true;
  pageturner::beforeSleep();
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  BatteryDiagnostics::closeGauge();  // never leave a capacity load in CONFIG UPDATE
  {
    RenderLock lock;  // an in-flight render (and its SD font reads) finishes first; loop() starts no other
    halTiltSensor.deepSleep();
    display.deepSleep();
  }
  powerManager.startDeepSleep(gpio, 0);
}

// After a sync's radio teardown, which can take more than the 12 s the reference
// X3 needed from SYSDWN to FD: read the battery again before any receipt,
// diagnostics write or timer. Critical sleeps here with nothing written or
// armed (the caller has put the panel to sleep, or never woke it); otherwise
// returns whether the periodic cadence may be armed (false at Low or untrusted).
static bool batteryAllowsCadenceAfterSync(const bool rendering) {
  BatteryDiagnostics::closeGauge();
  LowBatteryGuard::recheck(rendering);
  if (LowBatteryGuard::critical()) {
    LOG_INF("SLP", "Critical battery after sync: sleeping without receipt, diagnostics or timer");
    powerManager.startDeepSleep(gpio, 0);
    return false;  // host builds only: startDeepSleep() does not return on the device
  }
  return LowBatteryGuard::unattendedAllowed();
}

// The please-charge prompt, drawn over whatever the screen shows.
static void drawLowBatteryPrompt() {
  RenderLock lock;
  GUI.drawPopup(renderer, tr(STR_LOW_BATTERY_CHARGE));
}

// Enter deep sleep mode
void enterDeepSleep(bool fromTimeout = false) {
  // Stage timing for the "Sleep stages" line below (durations only, nothing about the book).
  const unsigned long sleepRequestMs = millis();
  PERF_MARK("sleep.request");
  LowBatteryGuard::recheck(true);
  if (LowBatteryGuard::critical()) {
    sleepOnCriticalBattery();
    return;
  }
  // TDA: the sleep screen carries the prompt; the sync below is refused.
  const bool lowBattery = LowBatteryGuard::warning();
  HalPowerManager::Lock powerLock;  // Ensure we are at normal CPU frequency for sleep preparation
  // The radio goes first: a sleep-time sync may start Wi-Fi below, and the two never run together.
  pageturner::beforeSleep();
  APP_STATE.lastSleepFromReader = activityManager.isReaderActivity();
  // Must be read before goToSleep() below replaces currentActivity with SleepActivity.
  const bool quickResumeCleanBaseView = activityManager.isQuickResumeBaseViewEligible();

  const auto sleepPolicy = SETTINGS.sleepScreenPolicy(APP_STATE.lastSleepFromReader);
  LOG_DBG("SLP", "Sleep entry trigger=%s reader=%d selected=%u screen=%u preserve=%d resume=%d direct=%d",
          fromTimeout ? "idle" : "manual", sleepPolicy.fromReader, SETTINGS.sleepScreen, sleepPolicy.screen,
          sleepPolicy.preserveView, sleepPolicy.resumeReader, sleepPolicy.directReaderWake);
  APP_STATE.showBootScreen = !sleepPolicy.resumeReader;
  // Cover from the reader: the next power-button wake renders the page without the splash.
  APP_STATE.directReaderWake = sleepPolicy.directReaderWake;
  // Consumed once at the next QuickResume boot to additionally gate skipping the initial page
  // render (see the BootResume::QuickResume case below). Also requires the on-disk section cache
  // and saved page to validate at boot time -- this bit alone is necessary but not sufficient.
  APP_STATE.quickResumeSkipRenderEligible = sleepPolicy.resumeReader && quickResumeCleanBaseView;

  // Save the clean view before decoration, also as rollback for a failed overlay decode.
  if (sleepPolicy.preserveView) {
    RenderLock lock;
    if (!saveSleepFrameBuffer()) APP_STATE.quickResumeSkipRenderEligible = false;
  }
  APP_STATE.saveToFile();

  // Commit to sleeping before goToSleep() runs the outgoing activity's onExit():
  // a WiFi activity would otherwise silentRestart() here and reboot instead.
  deepSleepInProgress = true;
  activityManager.goToSleep(sleepPolicy);
  const unsigned long sleepScreenMs = millis();
  PERF_MARK("sleep.screen");
  if (sleepPolicy.preserveView && !sleepPolicy.resumeReader) Storage.remove(SLEEP_FRAME_FILE);
  // After the clean Quick Resume frame was saved, so resume restores the page without it.
  if (lowBattery) drawLowBatteryPrompt();

  // Each provider keeps its own outcome and TLS session within one radio interval.
  ProgressSyncReceipt::begin(ProgressSyncReceipt::Trigger::Sleep);
  if (LowBatteryGuard::unattendedAllowed()) {
    ProgressSyncNetwork::Batch syncBatch(APP_STATE.openEpubPath, &renderer);
    BookOrbitAutoSync::syncOnSleep(renderer);
  }

  // Tear down WiFi so the modem power domain isn't held alive across deep sleep. Wake from deep
  // sleep is effectively a chip reset, so no state needs to survive. Usually a no-op by this point
  // -- pushOnSleep() already disconnects on every exit path -- but stays as a hard guarantee this
  // never enters deep sleep with the radio left on, regardless of what changes upstream.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  // Request to sleep screen done (reader exit, popup, cover and its refreshes), then the sync.
  LOG_INF("SLP", "Sleep stages: screen %lu ms, sync %lu ms", sleepScreenMs - sleepRequestMs,
          millis() - sleepScreenMs);

  halTiltSensor.deepSleep();
  display.deepSleep();
  LOG_DBG("MAIN", "Entering deep sleep");

  // Low after the sync: no cadence, and the receipt says so (0) instead of a delay the gate drops.
  uint64_t nextSyncDelayMicros =
      batteryAllowsCadenceAfterSync(true) ? ProgressSyncRetry::sleepDelayMicros() : 0;
  // Aggressive quiet hours: a timer that would land in 02:00-08:00 lands at 08:00 instead.
  nextSyncDelayMicros = SyncQuietHours::sleepDelayMicros(nextSyncDelayMicros);
  // A timer is new unattended work: on the X4C a fresh read-only gauge check decides it too.
  if (nextSyncDelayMicros != 0 && !LowBatteryGuard::backgroundAllowed()) nextSyncDelayMicros = 0;
  // The user's sleep starts here: timer wakes and rejected button presses keep this anchor and the
  // book's identity, so the next interactive wake knows how long the reader slept, and in which
  // book (ReadingResumeSync). Not from the reader, or no EPUB: neither is kept.
  const uint64_t sleepBook = APP_STATE.lastSleepFromReader && FsHelpers::hasEpubExtension(APP_STATE.openEpubPath)
                                 ? ReadingResumeSync::bookIdentity(APP_STATE.openEpubPath)
                                 : 0;
  HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_BOOK, sleepBook);
  HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR,
                                   sleepBook != 0 ? HalPowerManager::rtcClockMicros() + 1 : 0);
  ProgressSyncReceipt::commit(nextSyncDelayMicros);
  BatteryDiagnostics::beforeSleep();
  powerManager.startDeepSleep(gpio, nextSyncDelayMicros);
}

// Boot paths that go straight back to sleep keep the periodic cadence and leave a receipt.
static void returnToSleep(const ProgressSyncReceipt::Trigger trigger) {
  ProgressSyncReceipt::begin(trigger);
  uint64_t nextSyncDelayMicros = ProgressSyncRetry::sleepDelayMicros();
  nextSyncDelayMicros = SyncQuietHours::sleepDelayMicros(nextSyncDelayMicros);
  if (nextSyncDelayMicros != 0 && !LowBatteryGuard::backgroundAllowed()) nextSyncDelayMicros = 0;
  ProgressSyncReceipt::commit(nextSyncDelayMicros);
  BatteryDiagnostics::beforeSleep();
  powerManager.startDeepSleep(gpio, nextSyncDelayMicros);
}

// Panel, render task and the built-in fonts only: no SD access (X4C recovery uses exactly this).
static void setupDisplayAndBuiltinFonts(const bool seamless, const bool directWake = false) {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // X4C panel auto-detect (SSD1677 / UC8179 / UC8279 on the same pinout): the SDK's half-duplex VER
  // probe picks the driver; it must run before display.begin() selects and initializes one. Same
  // call site as CrossPoint 2.0.0 setupDisplayAndFonts(). NVS hw_calib/screenType is only read.
  static bool controllerResolved = false;
  if (!controllerResolved) {
    controllerResolved = true;
    if (freeink::applyXteinkDisplayController()) {
      LOG_INF("MAIN", "Panel controller: UltraChip UC81xx variant selected");
    }
  }
#endif
#ifndef SIMULATOR
  if (directWake) {
    display.beginForDirectWake();
  } else {
    display.begin(seamless);
  }
#else
  (void)directWake;  // the simulator's display has no panel sync to arm
  display.begin(seamless);
#endif
  renderer.begin();
  activityManager.begin();
  LOG_DBG("MAIN", "Display initialized");
  PERF_MARK("boot.display_init");

  // Initialize font decompressor for compressed reader fonts
  if (!fontDecompressor.init()) {
    LOG_ERR("MAIN", "Font decompressor init failed");
  }
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  renderer.insertFont(NOTOSERIF_14_FONT_ID, notoserif14FontFamily);
#ifndef OMIT_FONTS
  renderer.insertFont(NOTOSERIF_10_FONT_ID, notoserif10FontFamily);
  renderer.insertFont(NOTOSERIF_12_FONT_ID, notoserif12FontFamily);
  renderer.insertFont(NOTOSERIF_16_FONT_ID, notoserif16FontFamily);
  renderer.insertFont(NOTOSERIF_18_FONT_ID, notoserif18FontFamily);

  renderer.insertFont(NOTOSANS_10_FONT_ID, notosans10FontFamily);
  renderer.insertFont(NOTOSANS_12_FONT_ID, notosans12FontFamily);
  renderer.insertFont(NOTOSANS_14_FONT_ID, notosans14FontFamily);
  renderer.insertFont(NOTOSANS_16_FONT_ID, notosans16FontFamily);
  renderer.insertFont(NOTOSANS_18_FONT_ID, notosans18FontFamily);
#endif  // OMIT_FONTS
  renderer.insertFont(UI_10_FONT_ID, ui10FontFamily);
  renderer.insertFont(UI_12_FONT_ID, ui12FontFamily);
  renderer.insertFont(SMALL_FONT_ID, smallFontFamily);
  renderer.insertFont(MASTHEAD_FONT_ID, mastheadFontFamily);
  PERF_MARK("boot.builtin_fonts");
}

void setupDisplayAndFonts(bool seamless = false, bool directWake = false) {
  setupDisplayAndBuiltinFonts(seamless, directWake);
  // Discover and load SD card fonts
  sdFontSystem.begin(renderer);

  LOG_DBG("MAIN", "Fonts setup");
}

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
// X4C early SD firmware recovery (docs/x4c-sd-recovery.md). Decided right after
// LowBatteryGuard::checkAtBoot() -- which is a no-op on the X4C (X3-only guard): there is NO X4C
// low-battery protection here or in recovery -- and before the SD card, stores, diagnostics, crash
// dump, clock, SD fonts or any write, so corrupt settings, fonts or caches cannot stop it.
static_assert(x4c_recovery::OTA_IMG_NEW == ESP_OTA_IMG_NEW && x4c_recovery::OTA_IMG_PENDING_VERIFY ==
                  ESP_OTA_IMG_PENDING_VERIFY && x4c_recovery::OTA_IMG_VALID == ESP_OTA_IMG_VALID &&
                  x4c_recovery::OTA_IMG_INVALID == ESP_OTA_IMG_INVALID &&
                  x4c_recovery::OTA_IMG_ABORTED == ESP_OTA_IMG_ABORTED &&
                  x4c_recovery::OTA_IMG_UNDEFINED == ESP_OTA_IMG_UNDEFINED,
              "x4c_recovery slot states mirror esp_ota_img_states_t");

static x4c_recovery::Wake recoveryWake(const HalGPIO::WakeupReason reason) {
  switch (reason) {
    case HalGPIO::WakeupReason::PowerButton: return x4c_recovery::Wake::PowerButton;
    case HalGPIO::WakeupReason::AfterUSBPower: return x4c_recovery::Wake::UsbPower;
    case HalGPIO::WakeupReason::AfterFlash: return x4c_recovery::Wake::AfterFlash;
    case HalGPIO::WakeupReason::Timer: return x4c_recovery::Wake::Timer;
    case HalGPIO::WakeupReason::Other: break;
  }
  return x4c_recovery::Wake::Reset;
}

// Physical DOWN (GPIO7), plus POWER on a deep-sleep button wake, held for HOLD_MS. Read-only; a
// normal boot pays the ~30 ms debounce settle and one sample.
static bool x4cRecoveryHeld(const HalGPIO::WakeupReason reason) {
  x4c_recovery::HoldDetector detector(recoveryWake(reason));
  for (int i = 0; i < 3; ++i) {  // commit InputManager's 5 ms debounce from its zero state
    gpio.update();
    delay(10);
  }
  for (;;) {
    gpio.update();
    const auto verdict =
        detector.feed(millis(), gpio.isPressed(HalGPIO::BTN_DOWN), gpio.isPressed(HalGPIO::BTN_POWER));
    if (verdict != x4c_recovery::HoldDetector::Verdict::Pending) {
      return verdict == x4c_recovery::HoldDetector::Verdict::Enter;
    }
    delay(10);
  }
}

// Recovery's idle sleep (x4c_recovery::IdleSleep). Writes nothing: no sleep screen or frame file,
// no settings/state/receipt/diagnostics, no timer (startDeepSleep(gpio, 0) disables it). The
// RenderLock waits out any render in flight and keeps the render task off the panel until reset;
// startDeepSleep() unmounts the card only if recovery mounted it, holds the X4C rails and waits for
// POWER to be released before arming its wake. The image is not confirmed: a PENDING_VERIFY slot
// stays pending, so the reset of the next wake may roll back (rollback-capable bootloader only).
[[noreturn]] static void sleepFromX4cRecovery() {
  LOG_INF("MAIN", "X4C recovery idle %lu ms: deep sleep", static_cast<unsigned long>(x4c_recovery::IDLE_SLEEP_MS));
  RenderLock lock;
  GUI.drawPopup(renderer, "Recovery idle: sleeping. POWER wakes.");
  display.deepSleep();
  powerManager.startDeepSleep(gpio, 0);
  for (;;) delay(1000);  // host builds only: startDeepSleep() does not return on the device
}

// Never returns: every exit is a restart (X4cRecoveryActivity, ActivityManager::lockToRecovery(),
// or a completed flash) or sleepFromX4cRecovery(). setup()'s mark-valid is never reached, so a
// PENDING_VERIFY image stays unconfirmed. Reads otadata; mounts the card only when
// x4c_recovery::planFor() allows an install; writes nothing until the user has confirmed a
// validated image in SdFirmwareUpdateActivity.
[[noreturn]] static void runX4cRecovery() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  esp_ota_img_states_t rawState = ESP_OTA_IMG_UNDEFINED;
  const bool stateRead = running && esp_ota_get_state_partition(running, &rawState) == ESP_OK;
  x4c_recovery::Slots slots;
  slots.runningKnown = running != nullptr;
  slots.distinctUpdateSlot = running && next && next != running && next->type == ESP_PARTITION_TYPE_APP &&
                             next->address != running->address;
  slots.running = x4c_recovery::slotStateFrom(stateRead, static_cast<uint32_t>(rawState));
  const auto plan = x4c_recovery::planFor(slots);  // fails closed: anything uncertain never writes
  const bool cardMounted = x4c_recovery::mountsCard(plan) && Storage.begin();
  LOG_INF("MAIN", "X4C recovery: slot=%s next=%s state=%u read=%d plan=%u card=%d", running ? running->label : "?",
          next ? next->label : "?", static_cast<unsigned>(slots.running), stateRead ? 1 : 0,
          static_cast<unsigned>(plan), cardMounted ? 1 : 0);

  setupDisplayAndBuiltinFonts(false);
  ButtonNavigator::setMappedInputManager(mappedInputManager);
  activityManager.lockToRecovery();
  activityManager.replaceActivity(std::make_unique<X4cRecoveryActivity>(
      renderer, mappedInputManager, x4c_recovery::screenFor(plan, cardMounted)));
  // Recovery's own loop: input, the activity stack, the bounded idle sleep and a short delay --
  // none of loop()'s battery diagnostics, sleep screen, sleep chord, screenshots, page turner, tilt,
  // sync or timer.
  x4c_recovery::IdleSleep idle(millis());
  for (;;) {
    x4c_recovery::IdleSleep::Pass pass;
    pass.startMs = millis();
    gpio.update();
    pass.inputEdge = gpio.wasAnyPressed() || gpio.wasAnyReleased();
    activityManager.loop();
    pass.endMs = millis();
    pass.busy = activityManager.preventAutoSleep() || activityManager.isFirmwareFlashing();
    pass.settled = activityManager.isRenderSettled();
    pass.powerHeld = gpio.isPressed(HalGPIO::BTN_POWER);
    if (idle.due(pass)) sleepFromX4cRecovery();
    if (activityManager.skipLoopDelay()) {
      yield();
    } else {
      delay(20);
    }
  }
}
#endif

// A missing file is configuration (nothing saved yet, or deliberately removed); a file that exists
// but cannot be read on this wake is a card failure that must not be mistaken for configuration.
template <typename Store>
static bool loadedOrAbsent(Store& store) {
  return store.loadFromFile() || Storage.probePath(Store::getFilePath()) == HalStorage::PathStatus::Absent;
}

// Timer wake never enters the display/UI boot path, including SD failure. The
// uninitialized renderer only supplies a null font-cache pointer to push code.
static void synchronizeProgressHeadlessly() {
  gpio.begin();
  powerManager.begin();
  // X3 low battery (TDA, SYSDWN, FD, low voltage) or an untrusted gauge, or an X4C whose fresh
  // read-only CW2017 voltage check failed: no SD, receipt, diagnostics or radio. Only RTC memory is
  // consulted: a cadence keeps its retained delay (the unmoved cadence if the Aggressive quiet hours
  // moved it, ProgressSyncSchedule::blindRearmDelay), which startDeepSleep()'s timer gate keeps (X3)
  // only for a bounded run of unreadable wakes after a healthy one, or re-checks (X4C); a Smart
  // retry counts this skipped wake against its three and moves on, or ends.
  LowBatteryGuard::checkAtBoot();
  LowBatteryGuard::checkTimerWake();
  if (!LowBatteryGuard::unattendedAllowed()) {
    LOG_INF("MAIN", "Timer wake skipped: low battery or unreadable gauge");
    const auto skipped = ProgressSyncSchedule::skippedWakeFallback(
        ProgressSyncSchedule::blindRearmDelay(HalPowerManager::retainedTimerDelayMicros(),
                                              HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_QUIET)),
        HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_RETRY));
    HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_RETRY, skipped.word);
    powerManager.startDeepSleep(gpio, skipped.delayMicros);
    return;
  }
  ProgressSyncReceipt::begin(ProgressSyncReceipt::Trigger::Timer);
  uint64_t nextSyncDelayMicros = 0;
  const bool storageReady = Storage.begin();
  BatteryDiagnostics::begin();
  // Evaluated in order and all-or-nothing: a partial load would read as "no WiFi" or "no
  // credentials" and silently stop the schedule.
  const bool storesReady = storageReady && APP_STATE.loadFromFile() && loadedOrAbsent(SETTINGS) &&
                           loadedOrAbsent(WIFI_STORE) && loadedOrAbsent(BOOKORBIT_STORE);
  if (storesReady) {
    // Aggressive quiet hours, checked again on every wake before the retry bookkeeping and any
    // radio: inside 02:00-08:00 (the RTC timer ran early, or the clock was unknown when it was
    // armed) or without a trusted clock, nothing is synced or counted; only the next timer is armed.
    // Saver, Smart and Aggressive with the switch off always Run, without reading the clock.
    const auto quiet = SyncQuietHours::checkTimerWake();
    if (quiet.wake == ProgressSyncSchedule::QuietWake::Run) {
      // The reading sync mode decides: Aggressive syncs on its cadence, Smart only retries a pending
      // upload (bounded), and a timer that outlived its reason (Saver, nothing pending) syncs nothing.
      const std::string path = ProgressSyncRetry::timerWakeTarget();
      if (!path.empty()) {
        // Optional RTC access preserves the shared success timestamp; it does not
        // gate scheduling or require a valid wall clock.
        halClock.begin();
        ProgressSyncNetwork::Batch syncBatch(path, nullptr, ProgressSyncNetwork::UNATTENDED_CONNECT_BUDGET_MS);
        BookOrbitAutoSync::syncHeadlessly(path);
      }
      nextSyncDelayMicros = ProgressSyncRetry::sleepDelayMicros();
      nextSyncDelayMicros = SyncQuietHours::sleepDelayMicros(nextSyncDelayMicros);
    } else {
      nextSyncDelayMicros = SyncQuietHours::skippedWakeDelayMicros(quiet, ProgressSyncRetry::sleepDelayMicros());
    }
  } else {
    // A card or store that cannot be read on this one wake must not end the overnight cadence:
    // keep the interval the previous sleep armed (the unmoved cadence if the Aggressive quiet hours
    // moved or shortened it: ProgressSyncSchedule::blindRearmDelay). Settings, and therefore Off, are
    // only reachable through the stores, which is why there is nothing else to consult here. A Smart
    // retry instead moves on to its next delay and ends after the last one (ProgressSyncSchedule).
    ProgressSyncReceipt::noteStoreFailure();
    nextSyncDelayMicros = HalPowerManager::retainedTimerDelayMicros();
    const auto fallback = ProgressSyncSchedule::skippedWakeFallback(
        ProgressSyncSchedule::blindRearmDelay(nextSyncDelayMicros,
                                              HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_QUIET)),
        HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_RETRY));
    HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_RETRY, fallback.word);
    nextSyncDelayMicros = fallback.delayMicros;
  }
  // Also covers a wake with no eligible providers.
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  // No render task on this path: the re-check reads without RenderLock.
  if (!batteryAllowsCadenceAfterSync(false)) nextSyncDelayMicros = 0;
  if (nextSyncDelayMicros != 0 && !LowBatteryGuard::backgroundAllowed()) nextSyncDelayMicros = 0;
  if (storageReady) ProgressSyncReceipt::commit(nextSyncDelayMicros);
  BatteryDiagnostics::beforeSleep();
  powerManager.startDeepSleep(gpio, nextSyncDelayMicros);
}

namespace {
// wake_chord::settleEarly()/settleEarlyX3()'s view of the real buttons: the same reads setup()
// decides with.
struct WakeChordGpio {
  // The raw readings around the last refresh's SDK sample (HalGPIO::updateBracketed()).
  mutable HalGPIO::BootKeyRaw before;
  mutable HalGPIO::BootKeyRaw after;
  mutable bool rawRead = false;
  uint32_t now() const { return millis(); }
  void refresh() const {
    if (device_target::X4C) {
      gpio.update();  // the X4C path, unchanged: it reads no raw ladders
    } else {
      rawRead = gpio.updateBracketed(before, after);
    }
  }
  void wait(const uint32_t ms) const { delay(ms); }
  wake_chord::Keys keys() const {
    wake_chord::Keys k;
    k.physicalBack = gpio.isPressed(HalGPIO::BTN_BACK);
    k.mappedBack = mappedInputManager.isPressed(MappedInputManager::Button::Back);
    k.debouncePending = gpio.isDebouncePending();
    k.up = gpio.isPressed(HalGPIO::BTN_UP);
    for (uint8_t button = HalGPIO::BTN_BACK; button <= HalGPIO::BTN_DOWN; ++button) {
      k.anyFrontOrSideKey = k.anyFrontOrSideKey || gpio.isPressed(button);
    }
    // The X3 decision needs both ladders positively idle on both sides of the SDK's sample.
    k.rawRead = rawRead;
    k.ladder1Before = before.ladder1;
    k.ladder2Before = before.ladder2;
    k.ladder1After = after.ladder1;
    k.ladder2After = after.ladder2;
    k.powerBefore = before.power;
    k.powerAfter = after.power;
    k.powerCommitted = gpio.isPressed(HalGPIO::BTN_POWER);
    return k;
  }
};
}  // namespace

void setup() {
  // Must run before anything else that could hang or panic -- see
  // HalSystem::recordBootIdentity()/isRebootFromPanic().
  HalSystem::recordBootIdentity();

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // X4C timer wake: the panel rail, panel RESET and SD enable keep the level the sleep held them
  // at with no gap before holdPowerRails() releases the latch hold, so the panel stays in the deep
  // sleep the user's sleep put it in (no display init on this path). Raw reset cause only, no I/O.
  if (x4c_timer_wake::isTimerWakeReset()) x4c_timer_wake::keepSleepPinsForTimerWake();
#endif
  BoardConfig::holdPowerRails();

  if (gpio.getWakeupReason() == HalGPIO::WakeupReason::Timer) {
    synchronizeProgressHeadlessly();
    return;
  }

  t1 = millis();
  PERF_MARK("boot.entry");

#ifdef ENABLE_SERIAL_LOG
  // Earliest possible Serial setup. The 250 ms stall before begin() lets the
  // USB Serial/JTAG peripheral finish power-on and lets the host complete USB
  // enumeration before we touch the CDC state — otherwise cold boot races
  // and the host has to be physically replugged for logs to flow. Warm reboot
  // worked without the delay because USB was already enumerated.
  delay(250);
  Serial.begin(115200);
#if LOG_SERIAL_HAS_TX_TIMEOUT
  logSerial.setTxTimeoutMs(1);  // This is a load-bearing 1. Do not modify.
#endif
#endif
  PERF_MARK("boot.serial");

  HalSystem::begin();

  // Read-and-clear so a panic later in setup() doesn't loop into silent reboot.
  // Bound the target range too — RTC_NOINIT memory is uninitialized on cold boot.
  const bool isSilentReboot = (silentRebootMagic == SILENT_REBOOT_MAGIC);
  const uint32_t snapshotTarget =
      (isSilentReboot && silentRebootTarget <= SILENT_REBOOT_TARGET_HOME_LIBRARY) ? silentRebootTarget : 0;
  silentRebootMagic = 0;
  silentRebootTarget = 0;

  gpio.begin();
  powerManager.begin();
  // X3 low-battery gate for cold, button, USB, flash and restart boots, before
  // the tilt sensor, clock, SD, display or WiFi. Charging does not release it:
  // the charger works in deep sleep and the button boots once SYSDWN/FD clear.
  // Also on the first boot of a new OTA image: it is not marked valid, so the
  // bootloader may roll it back -- safer than a full boot at SYSDWN.
  if (LowBatteryGuard::checkAtBoot()) {
    LOG_INF("MAIN", "Critical battery: back to sleep before boot work");
    powerManager.startDeepSleep(gpio, 0);
  }
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  if (x4cRecoveryHeld(gpio.getWakeupReason())) runX4cRecovery();
#endif
  halTiltSensor.begin();
  halClock.begin();
  PERF_MARK("boot.hw");

  LOG_INF("MAIN", "Hardware detect: %s", device_target::name());
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  // Acceptance evidence: large allocations (font arenas, cover decode buffers > 4 KiB) prefer PSRAM
  // via CONFIG_SPIRAM_USE_MALLOC and fall back to internal RAM if PSRAM is absent or exhausted.
  LOG_INF("MAIN", "PSRAM: %s, %u bytes free; internal heap %u free", psramFound() ? "present" : "ABSENT",
          static_cast<unsigned>(ESP.getFreePsram()), static_cast<unsigned>(ESP.getFreeHeap()));
#endif

  // SD Card Initialization
  // We need 6 open files concurrently when parsing a new chapter
  const bool storageReady = Storage.begin();
  BatteryDiagnostics::begin();
  PERF_MARK("boot.storage", storageReady);
  if (!storageReady) {
    LOG_ERR("MAIN", "SD card initialization failed");
    setupDisplayAndFonts(isSilentReboot);
    activityManager.goToFullScreenMessage("SD card error", EpdFontFamily::BOLD);
    return;
  }

  HalSystem::checkPanic();

  CrossPointSettings::migrateLegacySettingsFile();
  SETTINGS.loadFromFile();
  APP_STATE.loadFromFile();
  RECENT_BOOKS.loadFromFile();
  FINISHED_BOOKS.loadFromFile();
  PINNED_BOOK.loadFromFile();
  WIFI_STORE.loadFromFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  // koreader.json is read only by the one-shot BookOrbitMigration below (an older build's
  // opportunistic BookOrbit detection); no KOSync provider runs in this product.
  KOREADER_STORE.loadFromFile();
  BOOKORBIT_STORE.loadFromFile();
  BookOrbitMigration::runOnce();
  // Already-configured devices (including after web setup, whose exit reboots) never see the first-run
  // guide, even if the credentials are cleared later. One guarded write; reader resume is unaffected.
  BookOrbitSetupGuideActivity::recordHandledIfConfigured();
  OPDS_STORE.loadFromFile();
  pageturner::begin();
  UITheme::getInstance().reload();
  ButtonNavigator::setMappedInputManager(mappedInputManager);
  PERF_MARK("boot.stores");

  const auto wakeupReason = gpio.getWakeupReason();
  switch (wakeupReason) {
    case HalGPIO::WakeupReason::PowerButton:
      LOG_DBG("MAIN", "Verifying power button press duration");
      if (!gpio.verifyPowerButtonWakeup(SETTINGS.getPowerButtonDuration(),
                                        SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP)) {
        returnToSleep(ProgressSyncReceipt::Trigger::RejectedWake);
      }
      break;
    case HalGPIO::WakeupReason::AfterUSBPower:
      LOG_DBG("MAIN", "Wakeup reason: After USB Power");
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
      // X4C (native S3 USB): a post-flash reset reads as POWERON with USB present. Sleeping here
      // would strand the device in a USB-replug boot loop and drop USB Serial/JTAG, so stay up
      // (CrossPoint 2.0.0 does the same for its X4C/X4 Pro builds).
      break;
#else
      // If USB power caused a cold boot, go back to sleep
      returnToSleep(ProgressSyncReceipt::Trigger::UsbBoot);
      break;
#endif
    case HalGPIO::WakeupReason::AfterFlash:
      // After flashing, just proceed to boot
    case HalGPIO::WakeupReason::Other:
    default:
      break;
  }
  // How long the user's sleep lasted: only a verified power-button wake from deep sleep with the
  // anchor that sleep left knows it (cold boot, restart and lost RTC power read none). Consumed by
  // every interactive boot, so no later boot can reuse it.
  uint64_t sleptMicros = 0;
  const bool sleptKnown =
      wakeupReason == HalGPIO::WakeupReason::PowerButton &&
      ProgressSyncSchedule::sleptSince(HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR),
                                       HalPowerManager::rtcClockMicros(), sleptMicros);
  // The book the user slept in (identity only, never a path), checked against the one resumed.
  const uint64_t sleepBook = HalPowerManager::retainedWord(ProgressSyncSchedule::RTC_SLEEP_BOOK);
  HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_ANCHOR, 0);
  HalPowerManager::setRetainedWord(ProgressSyncSchedule::RTC_SLEEP_BOOK, 0);
  // Retries RTC memory saw (skipped timer wakes, the last one included) join the card's count for
  // the same chain; the record stays until the next sleep rewrites it, so nothing restarts a chain.
  ProgressSyncRetry::absorbRetainedAttempts();
  if (sleptKnown) LOG_INF("MAIN", "Slept %llu s", static_cast<unsigned long long>(sleptMicros / 1000000ULL));
  // One line per interactive boot: with the line written by the sleep before it, this shows
  // whether the device actually came back from that deep sleep (see ProgressSyncReceipt.h).
  ProgressSyncReceipt::begin(ProgressSyncReceipt::Trigger::Boot);
  ProgressSyncReceipt::commit(0);
  PERF_MARK("boot.wake", static_cast<uint32_t>(wakeupReason));

  // Recovery firmware mode: hold left side button (BTN_UP) together with the power button at
  // boot to skip directly to the SD-card firmware update screen. Useful on devices where USB
  // flashing has been locked down (e.g. recent X3 firmware).
  bool recoveryFirmwareMode = false;
  // Safe Home: hold the physical Back button (BTN_BACK, not the remappable logical Back) together
  // with the power button at boot to bypass Quick Resume entirely -- no frame restore, no
  // skip-render -- and land on Home. Escape hatch if a stuck book or bad quick-resume state needs
  // a clean recovery path, checked with the raw physical button for the same reason the recovery
  // chord is: it must work even if settings haven't loaded yet and can't be remapped away.
  bool safeHomeMode = false;
  if (wakeupReason == HalGPIO::WakeupReason::PowerButton) {
    // Refresh the cached button state a few times — isPressed() needs ~half a second to settle
    // after boot per the HalGPIO contract. Use a millis-based deadline so we always wait the full
    // settle window even if the loop body takes longer than expected on slow boots.
    // X4C: two refreshes >= 10 ms apart commit any steady key past the SDK's 5 ms debounce, so a
    // wake with no Back (physical or mapped) held and no debounce pending decides right away. Held
    // Back or a pending debounce keeps the full window below, still counted from the first sample.
    // Back therefore has to be held from the POWER press: one pressed after this point is not seen.
    // X3: only a known deep-sleep button wake of a fingerprinted X3 decides early, after three
    // refreshes >= 10 ms apart that are all clean, the first included: both ADC ladders read idle,
    // no front or side key committed, and no debounce pending except the power pin's own
    // (the keys share ADC ladders, see WakeChordSettle.h). A cold power-on, the combined
    // build's X4 or an unidentified board, any held key (UP for recovery, Back for Safe Home or a
    // mapped Back) or a pending debounce keeps the full window, counted from the first sample.
    // The chord keys likewise have to be held from the POWER press.
    const unsigned long settleStart = millis();
    WakeChordGpio chordGpio;
    const bool x3DeepSleepWake = !device_target::X4C && gpio.deviceIsX3() && gpio.isDeepSleepButtonWake();
    const bool settledEarly = device_target::X4C ? wake_chord::settleEarly(chordGpio)
                                                 : x3DeepSleepWake && wake_chord::settleEarlyX3(chordGpio);
    while (!settledEarly && millis() - settleStart < 500) {
      gpio.update();
      delay(10);
    }
    // X4C: recovery was decided before the SD card and stores (x4cRecoveryHeld()); its BTN_UP is
    // GPIO0, the ESP32-S3 download-mode strap, and is never a recovery key. This chord is X3 only.
    if (!device_target::X4C && gpio.isPressed(HalGPIO::BTN_UP)) {
      recoveryFirmwareMode = true;
      LOG_INF("MAIN", "Recovery firmware mode (UP + POWER held at boot)");
    } else if (gpio.isPressed(HalGPIO::BTN_BACK)) {
      safeHomeMode = true;
      LOG_INF("MAIN", "Safe Home mode (BACK + POWER held at boot)");
    }
    PERF_MARK("boot.chord", settledEarly);
  }

  // First serial output only here to avoid timing inconsistencies for power button press duration verification
  LOG_DBG("MAIN", "Starting OrbitInk version " CROSSPOINT_VERSION);

  // Resolve the single boot-presentation decision. Skipping the splash also
  // skips the panel-clearing pass and the X3 initial-full-sync arming (see
  // HalDisplay::begin), so the first paint is FAST_REFRESH (~500ms) over the
  // retained frame and input dispatches against a visible UI.
  // Safe Home bypasses Quick Resume entirely: force the normal splash, which also skips the
  // frame restore/skip-render path below.
  const BootResume resume = safeHomeMode                ? BootResume::Splash
                            : isSilentReboot            ? BootResume::Silent
                            : !APP_STATE.showBootScreen ? BootResume::QuickResume
                                                        : BootResume::Splash;
  const bool silentReaderTarget =
      resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER;
  const bool sleepingReaderTarget = resume != BootResume::Silent && APP_STATE.lastSleepFromReader &&
                                    !mappedInputManager.isPressed(MappedInputManager::Button::Back);
  const bool resumeReaderOnBoot = !recoveryFirmwareMode && !safeHomeMode && !HalSystem::isRebootFromPanic() &&
                                  !APP_STATE.openEpubPath.empty() && APP_STATE.readerActivityLoadCount == 0 &&
                                  (silentReaderTarget || sleepingReaderTarget);

  // A button/cold resume performs NO network transaction of its own -- that would delay getting
  // back into the book. Any remote-ahead position already staged by an earlier periodic wake,
  // sleep, open, or close sync is still applied below, after setupDisplayAndFonts(); this only
  // consumes prior work, it never blocks resume on a fresh GET/compare.
  bool allowFastInitialReaderRefresh = false;
  // Additionally gated at boot (beyond the sleep-time bit) by validating the on-disk section
  // cache and saved page against the CURRENT render spec -- see EpubReaderActivity::onEnter().
  bool quickResumeSkipRenderRequested = false;

  // After a Cover sleep from the reader (SleepScreenPolicy::directReaderWake), a power-button wake
  // back into that book skips the splash: the cover stays on the panel until the reader's first
  // page, an ordinary full render (text AA as set, no Quick Resume frame or skip) whose paint is
  // the panel's clean sync. Cold boots, Home, Safe Home, recovery, panic, OTA/flash resets, Quick
  // Resume, silent restarts and a missing or crashed book keep their splash and routing.
  const bool directReaderWake =
      sleep_wake::skipSplashForReader(APP_STATE.directReaderWake, wakeupReason == HalGPIO::WakeupReason::PowerButton,
                                      resume == BootResume::Splash, resumeReaderOnBoot);
  if (APP_STATE.directReaderWake) {
    // One-shot, consumed before any painting: a hang or crash below boots with the splash.
    APP_STATE.directReaderWake = false;
    APP_STATE.saveToFile();
  }
  if (directReaderWake) LOG_INF("MAIN", "Direct reader wake: no splash, normal first page render");

  PERF_MARK("boot.resume", static_cast<uint32_t>(resume), resumeReaderOnBoot);
  PERF_MARK("boot.direct_reader", directReaderWake);
  setupDisplayAndFonts(resume != BootResume::Splash, directReaderWake);
  PERF_MARK("boot.display_fonts");

  // The provider sessions (and their TLS transports) are gone before this can construct Sections
  // or use fonts. stage() already removed a stale Quick Resume frame; applying here also ensures
  // ReaderActivity observes the new progress.bin on its very first load.
  if (resumeReaderOnBoot) {
    ProgressSyncDeferred::applyForBook(APP_STATE.openEpubPath, renderer);
  }

  switch (resume) {
    case BootResume::Silent:
      // Splash skipped: the routing block below picks the target activity; the
      // panel keeps showing the pre-reboot popup until that first paint lands.
      break;
    case BootResume::QuickResume: {
      // One-shot flags: re-arm the splash and clear the skip-render bit for the next
      // non-quick-resume boot. Save before any painting so a hang in the blocking paint path
      // can't strand us in a quick-resume-with-no-frame loop on the next boot.
      const bool skipRenderEligibleAtSleep = APP_STATE.quickResumeSkipRenderEligible;
      APP_STATE.showBootScreen = true;
      APP_STATE.quickResumeSkipRenderEligible = false;
      APP_STATE.saveToFile();
      if (loadSleepFrameBuffer()) {
        quickResumeSkipRenderRequested = skipRenderEligibleAtSleep;
        const bool useDifferentialRefresh = gpio.deviceIsX3();
        if (useDifferentialRefresh) {
          // begin() clears the X3 controller RAM, so restore the saved frame as
          // the baseline before replacing the moon with the loading icon.
          renderer.cleanupGrayscaleWithFrameBuffer();
        }

        const auto pageHeight = renderer.getScreenHeight();
        renderer.drawImage(LoadingIcon, 0, pageHeight - LOADINGICON_HEIGHT, LOADINGICON_WIDTH, LOADINGICON_HEIGHT);
        if (useDifferentialRefresh) {
          renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
          allowFastInitialReaderRefresh = true;
        } else {
          renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        }
      } else {
        activityManager.goToBoot();  // frame file missing, fall back to the splash
      }
      break;
    }
    case BootResume::Splash:
      if (!directReaderWake) activityManager.goToBoot();
      break;
  }

  if (recoveryFirmwareMode) {
    // Skip normal home/reader routing: jump straight into the SD firmware picker.
    activityManager.replaceActivity(
        std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInputManager, /*recoveryMode=*/true));
  } else if (safeHomeMode) {
    // resume was already forced to Splash above, so no frame was restored and no render was
    // skipped -- this unconditionally lands on Home regardless of openEpubPath/lastSleepFromReader
    // state, independent of how Back is currently remapped.
    activityManager.goHome();
  } else if (HalSystem::isRebootFromPanic()) {
    // If we rebooted from a panic, go to crash report screen to show the panic info
    activityManager.goToCrashReport();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER &&
             !APP_STATE.openEpubPath.empty()) {
    activityManager.goToReader(APP_STATE.openEpubPath);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER_OPEN_SYNC &&
             !APP_STATE.openEpubPath.empty()) {
    // Opened from the BookOrbit library: the same open path Home uses, including the open sync.
    activityManager.goToReader(APP_STATE.openEpubPath, /*allowFastInitialRefresh=*/false,
                               /*checkRemoteProgress=*/true);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_HOME_LIBRARY) {
    activityManager.goHome(HomeMenuItem::BOOKORBIT_LIBRARY);
  } else if (resume == BootResume::Silent) {
    // target == home (or reader with no open book): land on home — don't fall
    // through to the sleep-wake "resume reader" logic, which fires on stale
    // openEpubPath + lastSleepFromReader from a prior session.
    activityManager.goHome();
  } else if (APP_STATE.openEpubPath.empty() || !APP_STATE.lastSleepFromReader ||
             mappedInputManager.isPressed(MappedInputManager::Button::Back) || APP_STATE.readerActivityLoadCount > 0) {
    // Boot to home screen if no book is open, last sleep was not from reader, back button is held, or reader activity
    // crashed (indicated by readerActivityLoadCount > 0)
    // A splash boot that lands on Home may start the zh-TW HQ font run once: a cold boot (every
    // install or upgrade restarts this way) or a power-button wake from a sleep outside the reader.
    // Never a reader Quick Resume, silent restart, Safe Home, recovery, crash report, crashed reader
    // or held Back; the battery is checked again at Home (ZhTwHqFontInstaller.h).
    if (resume == BootResume::Splash && APP_STATE.readerActivityLoadCount == 0 &&
        !mappedInputManager.isPressed(MappedInputManager::Button::Back)) {
      zh_tw_hq_font::armFirstHome();
    }
    // Back pressed after the direct-wake decision: Home still starts behind the splash.
    if (directReaderWake) activityManager.goToBoot();
    activityManager.goHome();
  } else {
    // Clear app state to avoid getting into a boot loop if the epub doesn't load
    const auto path = APP_STATE.openEpubPath;
    // Smart/Aggressive after a long sleep: one BookOrbit compare once the first page is shown and
    // idle (ReadingResumeSync); nothing here waits on the network.
    // Same book as the sleep: its identity (path and size) must match what that sleep recorded,
    // so a state.json or card that names another book after the sleep never arms it. The file is
    // only stat'ed for a known long sleep.
    const bool epub = FsHelpers::hasEpubExtension(path);
    const bool longSleep = sleptKnown && sleptMicros >= ProgressSyncSchedule::LONG_SLEEP_MICROS;
    const bool sameBook =
        longSleep && epub && ProgressSyncSchedule::sameSleepBook(sleepBook, ReadingResumeSync::bookIdentity(path));
    if (longSleep && epub && !sameBook) LOG_INF("MAIN", "Long sleep, but not the book that slept: no compare");
    if (ProgressSyncSchedule::resumeCompareDue(SETTINGS.readingSyncMode,
                                               wakeupReason == HalGPIO::WakeupReason::PowerButton, sleptKnown,
                                               sleptMicros, resumeReaderOnBoot, epub, sameBook)) {
      ReadingResumeSync::arm(path);
    }
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    activityManager.goToReader(path, allowFastInitialReaderRefresh, /*checkRemoteProgress=*/false,
                               quickResumeSkipRenderRequested);
  }

  PERF_MARK("boot.route");

  if (resume == BootResume::Silent) {
    // Block until the first paint physically completes. refreshDisplay()
    // waits on the panel BUSY pin so when this returns the user can see the
    // new activity. Without the wait, an edge captured by gpio.update()
    // during boot dispatches against an invisible Home and the default
    // selectorIndex=0 opens the most-recent book.
    activityManager.requestUpdateAndWait();
    // Absorb any button held at this point into currentState as a non-edge:
    // two gpio.update() calls separated by > InputManager's 5ms debounce
    // transition the held bit through lastDebounceTime into currentState
    // without setting pressedEvents, so the first loop()'s own gpio.update()
    // sees state == currentState and emits nothing.
    gpio.update();
    delay(10);
    gpio.update();
  }

  // Ensure we're not still holding the power button before leaving setup
  waitForPowerRelease();
  allowSleepAt = millis() + 2000;
  PERF_MARK("boot.setup_exit");

  // Confirms this boot as good to a rollback-aware bootloader's otadata state machine (harmless
  // no-op if this partition is already marked valid, or if the currently-flashed bootloader
  // doesn't have CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE at all -- see the platformio.ini comment
  // next to that option for why enabling it here doesn't retroactively reach already-deployed
  // bootloaders). Skipped on the one boot that's reporting a panic from the previous run, so a
  // repeatedly-crashing image stays eligible for the bootloader to revert automatically instead
  // of getting confirmed valid on the very boot where we know something went wrong.
  //
  // Only call the mark-valid API when otadata actually has this slot pending verification.
  // A USB/esptool flash writes the app partition directly and never touches otadata, so its
  // state there is whatever was last written -- typically ESP_OTA_IMG_VALID/UNDEFINED, not
  // PENDING_VERIFY. Confirming a slot that was never marked pending is a no-op at best, so
  // gating on the real state avoids exercising this call in a boot path it was never meant for.
  if (!HalSystem::isRebootFromPanic()) {
    const esp_partition_t* runningPartition = esp_ota_get_running_partition();
    esp_ota_img_states_t otaState = ESP_OTA_IMG_UNDEFINED;
    if (runningPartition && esp_ota_get_state_partition(runningPartition, &otaState) == ESP_OK &&
        otaState == ESP_OTA_IMG_PENDING_VERIFY) {
      const esp_err_t rollbackErr = esp_ota_mark_app_valid_cancel_rollback();
      if (rollbackErr != ESP_OK) {
        LOG_DBG("MAIN", "esp_ota_mark_app_valid_cancel_rollback: %s", esp_err_to_name(rollbackErr));
      }
    }
  }
}

// TDA or low voltage, once per boot and low episode: save the reading position
// and boot routing early, then show the prompt once nothing would paint over it.
// Never at Critical (no writes there) and never while firmware is being written.
static void warnLowBattery() {
  static bool warned = false;
  if (!LowBatteryGuard::warning()) {
    if (LowBatteryGuard::unattendedAllowed()) warned = false;  // charged: a new episode warns again
    return;
  }
  if (warned || LowBatteryGuard::critical() || activityManager.isFirmwareFlashing() || millis() < allowSleepAt ||
      !activityManager.isRenderSettled()) {
    return;
  }
  warned = true;
  if (activityManager.persistForPowerLoss()) {
    LOG_INF("MAIN", "Low battery: progress saved, prompt shown");
  } else {
    LOG_ERR("MAIN", "Low battery: progress NOT saved, prompt shown");
  }
  drawLowBatteryPrompt();
}

void loop() {
  static unsigned long maxLoopDuration = 0;
  const unsigned long loopStartTime = millis();
  static unsigned long lastMemPrint = 0;

  gpio.setSharedConfirmPowerShortPressEmitsPower(SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
  gpio.update();
#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE
  if (gpio.wasAnyPressed()) PERF_MARK("input.press");
#endif
  // Battery first, so a critical reading sleeps before this loop's diagnostics
  // write. Between activity loops, so no SD write or flash step is cut mid-way;
  // a firmware write or validation runs to completion first.
  LowBatteryGuard::poll();
  if (LowBatteryGuard::critical() && !activityManager.isFirmwareFlashing()) {
    sleepOnCriticalBattery();
    return;
  }
  BatteryDiagnostics::poll(gpio.wasUsbStateChanged());
  warnLowBattery();
  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isReaderActivity());
  // Bluetooth page turner: a delivered remote press becomes this loop's page-turn key frame.
  const bool remoteActed = pageturner::tick();
  mappedInputManager.beginRemoteFrame();

  renderer.setFadingFix(SETTINGS.fadingFix);

  if (Serial && millis() - lastMemPrint >= 10000) {
    LOG_INF("MEM", "Free: %d bytes, Total: %d bytes, Min Free: %d bytes, MaxAlloc: %d bytes", ESP.getFreeHeap(),
            ESP.getHeapSize(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
    lastMemPrint = millis();
  }

  // Handle incoming serial commands,
  // nb: we use logSerial from logging to avoid deprecation warnings
  if (logSerial.available() > 0) {
    String line = logSerial.readStringUntil('\n');
    if (line.startsWith("CMD:")) {
      String cmd = line.substring(4);
      cmd.trim();
      if (cmd == "SCREENSHOT") {
        const uint32_t bufferSize = display.getBufferSize();
        logSerial.printf("SCREENSHOT_START:%d\n", bufferSize);
        uint8_t* buf = display.getFrameBuffer();
        logSerial.write(buf, bufferSize);
        logSerial.printf("SCREENSHOT_END\n");
      }
    }
  }

  // Check for any user activity (button press or release) or active background work
  static unsigned long lastActivityTime = millis();
  // Consumed unconditionally (not short-circuited inside the condition below) so the one-shot
  // latch is always cleared on the iteration it is seen -- see requestIdleTimerReset(). An
  // activity that blocked the main loop for minutes uses it to re-base the inactivity timer once
  // it finishes, instead of having to prevent auto-sleep forever.
  const bool idleBaselineResetRequested = activityManager.consumeIdleTimerReset();
  const bool tiltActivity = halTiltSensor.hadActivity();  // consuming: read once per pass
  const bool userInput = gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity() ||
                         tiltActivity || remoteActed;
  // Before any handler below: render-task idle work (the reader's next-page glyph preload) stops at
  // its next check, so the input is handled without waiting for it.
  if (userInput) activityManager.noteUserInput();
  // A press, touch, tilt or remote turn means the reader is in use: no resume compare this wake.
  if (gpio.wasAnyPressed() || gpio.wasTouchActivity() || tiltActivity || remoteActed) {
    ReadingResumeSync::noteInput();
  }
  if (userInput || activityManager.preventAutoSleep() || idleBaselineResetRequested) {
    lastActivityTime = millis();         // Reset inactivity timer
    powerManager.setPowerSaving(false);  // Restore normal CPU frequency on user activity
  }

  static bool screenshotButtonsReleased = true;
  static bool screenshotComboActive = false;
  if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.isPressed(HalGPIO::BTN_DOWN)) {
    screenshotComboActive = true;
    if (screenshotButtonsReleased) {
      screenshotButtonsReleased = false;
      {
        RenderLock lock;
        ScreenshotUtil::takeScreenshot(renderer);
      }
    }
    return;
  }
  if (screenshotComboActive) {
    if (gpio.isPressed(HalGPIO::BTN_POWER)) return;
    if (gpio.wasReleased(HalGPIO::BTN_POWER)) {
      screenshotButtonsReleased = true;
      screenshotComboActive = false;
      return;
    }
    screenshotButtonsReleased = true;
    screenshotComboActive = false;
  }

  const unsigned long sleepTimeoutMs =
#ifdef SIMULATOR
      crossfadeSimSleepTimeoutMs(SETTINGS.getSleepTimeoutMs());
#else
      SETTINGS.getSleepTimeoutMs();
#endif
  if (sleepTimeoutMs > 0 && millis() - lastActivityTime >= sleepTimeoutMs) {
    LOG_DBG("SLP", "Auto-sleep triggered after %lu ms of inactivity", sleepTimeoutMs);
    enterDeepSleep(true);
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  if (millis() >= allowSleepAt && gpio.isPressed(HalGPIO::BTN_POWER) &&
      gpio.getPowerButtonHeldTime() > SETTINGS.getPowerButtonDuration()) {
    // If the screenshot combination is potentially being pressed, don't sleep
    if (gpio.isPressed(HalGPIO::BTN_DOWN)) {
      return;
    }
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // Refresh screen when power button is short-pressed with FORCE_REFRESH setting.
  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Power)) {
    LOG_DBG("MAIN", "Manual screen refresh triggered");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }

  // Refresh the battery icon when USB is plugged or unplugged.
  // Placed after sleep guards so we never queue a render that won't be processed.
  if (gpio.wasUsbStateChanged()) {
    activityManager.requestUpdate();
  }

  const unsigned long activityStartTime = millis();
  activityManager.loop();
  mappedInputManager.endRemoteFrame();
  const unsigned long activityDuration = millis() - activityStartTime;
#if defined(ORBITINK_PERF_TRACE) && ORBITINK_PERF_TRACE
  // Print a few buffered timing marks while no render is in flight (see PerfTrace.h).
  if (!RenderLock::peek()) PERF_FLUSH([] { return RenderLock::peek(); });
#endif

  const unsigned long loopDuration = millis() - loopStartTime;
  if (loopDuration > maxLoopDuration) {
    maxLoopDuration = loopDuration;
    if (maxLoopDuration > 50) {
      LOG_DBG("LOOP", "New max loop duration: %lu ms (activity: %lu ms)", maxLoopDuration, activityDuration);
    }
  }

  // Add delay at the end of the loop to prevent tight spinning
  // When an activity requests skip loop delay (e.g., webserver running), use yield() for faster response
  // Otherwise, use longer delay to save power
  if (activityManager.skipLoopDelay()) {
    powerManager.setPowerSaving(false);  // Make sure we're at full performance when skipLoopDelay is requested
    yield();                             // Give FreeRTOS a chance to run tasks, but return immediately
  } else if (pageturner::holdsCpu()) {
    // The BLE radio needs a steady CPU clock while it is up or stopping.
    powerManager.setPowerSaving(false);
    delay(10);
  } else if (activityManager.canEnterReaderIdlePowerSaving() && !gpio.wasAnyPressed() && !gpio.wasAnyReleased()) {
    // X3 reader idle: drop to low power immediately, without the generic inactivity wait below --
    // the reader has nothing else to do while waiting for a page-turn button. Re-poll quickly
    // while a raw button edge is still inside its debounce window, or a press shorter than the
    // slow poll period would be missed entirely. Never light sleep here -- it can drop the X3
    // power latch.
    powerManager.setPowerSaving(true);
    delay(gpio.isDebouncePending() ? 10 : 50);
  } else {
    if (millis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS) {
      // If we've been inactive for a while, increase the delay to save power
      powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
      delay(50);
    } else {
      // Short delay to prevent tight loop while still being responsive
      delay(10);
    }
  }
}
