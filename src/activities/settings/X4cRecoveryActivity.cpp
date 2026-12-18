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
const char* headline(const Screen screen) {
  switch (screen) {
    case Screen::Install: return "Install firmware from SD card";
    case Screen::RollBack: return "Restart to return to the previous firmware";
    case Screen::NoUpdateSlot: return "No firmware update slot";
    case Screen::NoCard: return "No SD card found";
  }
  return "";
}

const char* body(const Screen screen) {
  switch (screen) {
    case Screen::Install:
      return "Release all buttons. Confirm: choose a .bin file (checked, then confirmed again before "
             "writing). Back: restart.";
    case Screen::RollBack:
      return "This firmware has not finished its first start. The other slot holds the previous "
             "firmware, so nothing is installed here. Release all buttons, then press Confirm or Back: "
             "the device restarts and the bootloader returns to the previous firmware.";
    case Screen::NoUpdateSlot:
      return "Release all buttons, then press Confirm or Back to restart.";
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
  if (action == Action::OpenPicker) {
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
  UITheme::drawCenteredWrappedText(renderer, bodyBounds, UI_10_FONT_ID, body(screen), 10, true,
                                   EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);

  const char* confirmLabel = screen == Screen::Install ? tr(STR_SELECT) : "Restart";
  const auto labels = mappedInput.mapLabels("Restart", confirmLabel, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

#endif  // ORBITINK_TARGET_X4C
