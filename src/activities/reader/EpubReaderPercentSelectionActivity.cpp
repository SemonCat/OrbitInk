#include "EpubReaderPercentSelectionActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

// Keypad layout and behavior follow CrossPoint 2.1.0 (src/activities/reader/
// EpubReaderPercentSelectionActivity.cpp, MIT): 1-9 / Del 0 OK, first digit replaces the shown
// position, values above 100 refused. Drawn with OrbitInk's renderer primitives instead of the
// FreeInk UI toolkit, and driven by the physical buttons first.

void EpubReaderPercentSelectionActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

void EpubReaderPercentSelectionActivity::onExit() { Activity::onExit(); }

EpubReaderPercentSelectionActivity::Geometry EpubReaderPercentSelectionActivity::geometry() const {
  auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  const Rect screen = theme.getScreenSafeArea(renderer, true, false);
  Geometry g;
  g.readoutY = screen.y + metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing * 2;
  g.gap = 8;
  const int readoutHeight = renderer.getLineHeight(UI_12_FONT_ID) + metrics.verticalSpacing * 2;
  const int hintHeight = renderer.getLineHeight(SMALL_FONT_ID, tr(STR_PERCENT_KEYPAD_HINT)) + metrics.verticalSpacing;
  const int available =
      screen.y + screen.height - metrics.buttonHintsHeight - metrics.verticalSpacing - (g.readoutY + readoutHeight);
  const int gridWidth = std::min(screen.width - 2 * metrics.contentSidePadding, 360);
  g.cellWidth = (gridWidth - (PercentKeypad::COLUMNS - 1) * g.gap) / PercentKeypad::COLUMNS;
  g.cellHeight = std::clamp((available - hintHeight - (PercentKeypad::ROWS - 1) * g.gap) / PercentKeypad::ROWS,
                            renderer.getLineHeight(UI_12_FONT_ID) + 8, 90);
  g.gridX = screen.x + (screen.width - gridWidth) / 2;
  g.gridY = g.readoutY + readoutHeight;
  g.hintY = g.gridY + PercentKeypad::ROWS * g.cellHeight + (PercentKeypad::ROWS - 1) * g.gap + metrics.verticalSpacing;
  return g;
}

void EpubReaderPercentSelectionActivity::cancel() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void EpubReaderPercentSelectionActivity::handle(const PercentKeypad::Outcome outcome) {
  if (outcome == PercentKeypad::Outcome::Confirmed) {
    setResult(PercentResult{keypad.value()});
    finish();
    return;
  }
  if (outcome == PercentKeypad::Outcome::Changed) requestUpdate();
}

void EpubReaderPercentSelectionActivity::loop() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    cancel();
    return;
  }

  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const auto g = geometry();
    for (int i = 0; i < PercentKeypad::ROWS * PercentKeypad::COLUMNS; ++i) {
      const int x = g.gridX + (i % PercentKeypad::COLUMNS) * (g.cellWidth + g.gap);
      const int y = g.gridY + (i / PercentKeypad::COLUMNS) * (g.cellHeight + g.gap);
      if (tx >= x && tx < x + g.cellWidth && ty >= y && ty < y + g.cellHeight) {
        keypad.setFocus(i);
        requestUpdate();
        handle(keypad.pressFocused());
        return;
      }
    }
    return;
  }

  if (mappedInput.wasReleased(Button::Confirm)) {
    handle(keypad.pressFocused());
    return;
  }

  // Front buttons move along a row, the side buttons between rows (held: repeat).
  const auto moveBy = [this](const int rows, const int columns) {
    keypad.move(rows, columns);
    requestUpdate();
  };
  buttonNavigator.onPressAndContinuous({Button::Left}, [moveBy] { moveBy(0, -1); });
  buttonNavigator.onPressAndContinuous({Button::Right}, [moveBy] { moveBy(0, 1); });
  buttonNavigator.onPressAndContinuous({Button::Up}, [moveBy] { moveBy(-1, 0); });
  buttonNavigator.onPressAndContinuous({Button::Down}, [moveBy] { moveBy(1, 0); });
}

void EpubReaderPercentSelectionActivity::render(RenderLock&&) {
  renderer.clearScreen();

  auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  const Rect screen = theme.getScreenSafeArea(renderer, true, false);
  GUI.drawHeader(renderer, Rect{screen.x, screen.y + metrics.topPadding, screen.width, metrics.headerHeight},
                 tr(STR_GO_TO_PERCENT));

  const auto g = geometry();
  char readout[8];
  snprintf(readout, sizeof(readout), "%d%%", keypad.value());
  UITheme::drawCenteredText(renderer, screen, UI_12_FONT_ID, g.readoutY, readout, true, EpdFontFamily::BOLD);

  static constexpr const char* DIGITS[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
  for (int i = 0; i < PercentKeypad::ROWS * PercentKeypad::COLUMNS; ++i) {
    const int x = g.gridX + (i % PercentKeypad::COLUMNS) * (g.cellWidth + g.gap);
    const int y = g.gridY + (i / PercentKeypad::COLUMNS) * (g.cellHeight + g.gap);
    const int8_t key = PercentKeypad::KEYS[i];
    const char* label = key == PercentKeypad::KEY_DELETE ? tr(STR_KEYPAD_DELETE)
                        : key == PercentKeypad::KEY_OK   ? tr(STR_OK_BUTTON)
                                                         : DIGITS[key];
    const bool focused = i == keypad.focus();
    if (focused) {
      renderer.fillRect(x, y, g.cellWidth, g.cellHeight, true);
    } else {
      renderer.drawRect(x, y, g.cellWidth, g.cellHeight, 2, true);
    }
    const int textWidth = renderer.getTextWidth(UI_12_FONT_ID, label, EpdFontFamily::BOLD);
    const int textHeight = renderer.getLineHeight(UI_12_FONT_ID, label, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, x + (g.cellWidth - textWidth) / 2, y + (g.cellHeight - textHeight) / 2, label,
                      !focused, EpdFontFamily::BOLD);
  }

  const std::string hint =
      renderer.truncatedText(SMALL_FONT_ID, tr(STR_PERCENT_KEYPAD_HINT), screen.width - 2 * metrics.contentSidePadding);
  UITheme::drawCenteredText(renderer, screen, SMALL_FONT_ID, g.hintY, hint.c_str(), true);

  // Button hints follow the current front button layout.
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), "<", ">");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer();
}
