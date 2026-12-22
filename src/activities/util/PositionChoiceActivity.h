#pragma once

#include <string>

#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "util/ProgressSyncDeferred.h"

// "When positions differ" set to Ask (or Stay, on a manual sync only, with a line saying so):
// BookOrbit holds a newer position elsewhere in the open book.
// Shows which way and both places, then asks with the physical buttons (Up/Down or Left/Right to
// move, Confirm to choose, Back to decide later). "Stay here" is preselected, so a stray Confirm
// never moves the reader. The screen closes only once every button is up again, so the press that
// answered never reaches the screen underneath. Both places show their percentage (with as many
// decimals as it takes to tell them apart) and chapter. Result: PositionChoiceResult{jump}; Back (or a tap outside) reports
// isCancelled. Nothing is applied or saved here: the caller hands the answer to
// ProgressSyncDeferred::answer().
class PositionChoiceActivity final : public Activity {
 public:
  PositionChoiceActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                         const ProgressSyncDeferred::PositionChoice& choice);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  ProgressSyncDeferred::PositionChoice choice;
  std::string remoteLine;
  std::string localLine;
  OptionPopup popup;
  bool answered = false;   // the result is set; waiting for an idle frame
  bool finishing = false;  // finish() called once
  void settle(ActivityResult&& result);
  bool inputIdle() const;
};
