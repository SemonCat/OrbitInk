#include "X4cRecoveryActivity.h"

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <Logging.h>

#include "MappedInputManager.h"
#include "SdFirmwareUpdateActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

using x4c_recovery::Action;
using x4c_recovery::Screen;

// Physical keys, read directly: recovery never depends on the button remap or reader mapping.
bool anyKeyHeld() {
  for (uint8_t button = HalGPIO::BTN_BACK; button <= HalGPIO::BTN_POWER; ++button) {
    if (gpio.isPressed(button)) return true;
  }
  return false;
}

// English only: recovery draws with the built-in fonts, which have no CJK glyphs.
// No sentence promises a way back or a battery check: the X4C guarantees neither (the X3 low-battery
// guard is a no-op on this build).
const char* headline(const Screen screen) {
  switch (screen) {
    case Screen::Install: return "Install firmware from SD card";
    case Screen::InstallNoRollback: return "WARNING: install without rollback";
    case Screen::PendingRestart: return "Unconfirmed firmware: restart only";
    case Screen::Refused: return "Cannot install safely";
    case Screen::NoCard: return "No SD card found";
  }
  return "";
}

const char* body(const Screen screen) {
  switch (screen) {
    case Screen::Install:
      return "Installing overwrites the other firmware slot (usually the previous firmware). A way "
             "back is not guaranteed. Battery is not checked: charge first. Release all buttons. "
             "Confirm: choose a .bin file (checked, then confirmed again before writing). Back: restart.";
    case Screen::InstallNoRollback:
      return "This bootloader shows no rollback support. Installing OVERWRITES the other firmware slot "
             "and there is NO automatic way back if the new firmware fails. Battery is not checked: "
             "charge first. Release all buttons. Confirm: choose a .bin file (checked, then confirmed "
             "again before writing). Back: restart.";
    case Screen::PendingRestart:
      return "This firmware has not been confirmed yet, so nothing is installed. Restarting MAY return "
             "to the other slot, but only if the bootloader supports rollback and that slot holds a "
             "valid image. Release all buttons, then press Confirm or Back to restart.";
    case Screen::Refused:
      return "The firmware slot state could not be confirmed, so nothing will be written. Release all "
             "buttons, then press Confirm or Back to restart.";
    case Screen::NoCard:
      return "Insert the SD card. Release all buttons, then press Confirm or Back to restart; hold "
             "DOWN again to return here.";
  }
  return "";
}

}  // namespace

void X4cRecoveryActivity::onEnter() {
  Activity::onEnter();
  LOG_INF("RECOVERY", "X4C recovery screen %u", static_cast<unsigned>(gate.screen()));
  requestUpdate();
}

void X4cRecoveryActivity::loop() {
  const Action action = gate.step(anyKeyHeld(), gpio.wasReleased(HalGPIO::BTN_CONFIRM),
                                  gpio.wasReleased(HalGPIO::BTN_BACK));
  if (action == Action::OpenPicker && x4c_recovery::screenInstalls(gate.screen())) {
    // Plain mode, not SdFirmwareUpdateActivity's recoveryMode: a cancelled pick, a rejected image or
    // a declined confirmation returns to this screen; only a completed flash restarts from inside.
    startActivityForResult(std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) { gate.disarm(); });
    return;
  }
  if (action == Action::Restart) {
    // No write of any kind first; an unconfirmed (PENDING_VERIFY) image stays unconfirmed.
    LOG_INF("RECOVERY", "Restart requested from recovery");
    delay(50);
    ESP.restart();
  }
}

void X4cRecoveryActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  const Screen screen = gate.screen();

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_RECOVERY_MODE));

  const int top = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing * 2;
  renderer.drawCenteredText(UI_12_FONT_ID, top, headline(screen), true, EpdFontFamily::BOLD);
  const int bodyTop = top + renderer.getLineHeight(UI_12_FONT_ID) + metrics.verticalSpacing * 2;
  const Rect bodyBounds{metrics.contentSidePadding, bodyTop, pageWidth - metrics.contentSidePadding * 2,
                        pageHeight - bodyTop - metrics.buttonHintsHeight - metrics.verticalSpacing};
  UITheme::drawCenteredWrappedText(renderer, bodyBounds, UI_10_FONT_ID, body(screen), 14, true,
                                   EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);

  const char* confirmLabel = x4c_recovery::screenInstalls(screen) ? tr(STR_SELECT) : "Restart";
  const auto labels = mappedInput.mapLabels("Restart", confirmLabel, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

#endif  // ORBITINK_TARGET_X4C
