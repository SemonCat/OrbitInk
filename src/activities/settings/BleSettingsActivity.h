#pragma once

#include <cstdint>
#include <string>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Bluetooth page turner settings: on/off, pairing one remote, forgetting it, and learning which
// remote key turns to the next and the previous page. The radio runs only while this screen is
// open (for pairing and key learning) or while a book is in front.
class BleSettingsActivity final : public Activity {
 public:
  BleSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("BleSettings", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return learning_ != Learn::None || pairing_; }

 private:
  enum class Row : uint8_t { Enabled, Pair, Paired, LearnNext, LearnPrev, ResetKeys, Restart };
  enum class Learn : uint8_t { None, Next, Prev };

  int fixedRowCount() const;
  Row fixedRow(int index) const;
  int rowCount() const;
  void activate(int index);
  void startRadio();
  std::string rowTitle(int index) const;
  std::string rowValue(int index) const;
  std::string statusText() const;

  ButtonNavigator buttonNavigator_;
  int selected_ = 0;
  Learn learning_ = Learn::None;
  unsigned long learnStartedMs_ = 0;
  bool scanning_ = false;
  bool pairing_ = false;
  unsigned long pairStartedMs_ = 0;
  bool pairFailed_ = false;
  bool keySaved_ = false;
  bool radioRefused_ = false;
  unsigned long lastPollMs_ = 0;
  uint8_t lastFoundCount_ = 0;
};
