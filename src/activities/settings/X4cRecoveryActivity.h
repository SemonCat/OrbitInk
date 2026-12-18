#pragma once

#include "activities/Activity.h"
#include "util/X4cRecoveryPolicy.h"

// X4C early SD firmware recovery screen (main.cpp runX4cRecovery()). The root of an activity stack
// that runs only in recovery's own loop: no stores, SD fonts, diagnostics, sync, sleep or timers.
// Install opens the existing SdFirmwareUpdateActivity (picker, image validation, on-device
// confirmation, flash, restart); anything that comes back from it returns here. Every exit is a
// restart. Built-in fonts and the default (English) UI only. Device code is X4C-only.
class X4cRecoveryActivity final : public Activity {
 public:
  X4cRecoveryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, x4c_recovery::Screen screen)
      : Activity("X4cRecovery", renderer, mappedInput), gate(screen) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override { return true; }  // no Home in recovery

 private:
  x4c_recovery::Gate gate;
};
