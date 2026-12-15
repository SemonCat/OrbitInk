#pragma once

#include "MappedInputManager.h"
#include "PercentKeypad.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// "Go to %": a numeric keypad (CrossPoint 2.1.0's percent keypad, adapted to OrbitInk's physical
// buttons) instead of the former slider. Front Left/Right move along a row, the side buttons move
// between rows, Select presses the focused key, Back cancels without jumping. The value is always
// 0..100 (PercentKeypad.h). Taps on a key work on touch boards.
class EpubReaderPercentSelectionActivity final : public Activity {
 public:
  explicit EpubReaderPercentSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                              const int initialPercent)
      : Activity("EpubReaderPercentSelection", renderer, mappedInput), keypad(initialPercent) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  PercentKeypad keypad;
  ButtonNavigator buttonNavigator;

  struct Geometry {
    int readoutY = 0;
    int gridX = 0;
    int gridY = 0;
    int cellWidth = 0;
    int cellHeight = 0;
    int gap = 0;
    int hintY = 0;
  };
  Geometry geometry() const;
  void handle(PercentKeypad::Outcome outcome);
  void cancel();
};
