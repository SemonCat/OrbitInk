#pragma once

#include <string>

#include "activities/Activity.h"

// System -> About (CrossPoint 2.1.0 AboutActivity, MIT, reduced to what OrbitInk reports): device,
// firmware version, and the SD card's capacity, used and available space (util/SdSpaceText.h).
// Read-only; Back returns to Settings. Labels are translated (upstream keeps them in English for
// support screenshots; OrbitInk's zh-TW users read them first).
class AboutActivity final : public Activity {
 public:
  explicit AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("About", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static constexpr int ROWS = 5;
  std::string values[ROWS];
};
