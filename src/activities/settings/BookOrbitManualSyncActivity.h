#pragma once

#include "activities/Activity.h"
#include "util/BookOrbitAutoSync.h"
#include "util/ProgressSyncDeferred.h"

/**
 * "Sync Now" manual trigger for BookOrbit progress sync, reachable from BookOrbitSettingsActivity.
 *
 * Resolves direction automatically from origin timestamps. Invalid protocol/clock chronology is
 * reported without changing either side.
 *
 * Also unlike BookOrbitAuthActivity, this never launches an interactive WifiSelectionActivity:
 * syncNow() connects using the last-saved WiFi network the same way the silent auto-sync triggers
 * do, so "no saved network" reports as a plain NO_WIFI result rather than prompting to pick one.
 */
class BookOrbitManualSyncActivity final : public Activity {
 public:
  explicit BookOrbitManualSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("BookOrbitManualSync", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == SYNCING; }

 private:
  enum State { SYNCING, DONE };

  State state = SYNCING;
  BookOrbitAutoSync::SyncNowResult result = BookOrbitAutoSync::SyncNowResult::ALREADY_SYNCED;
  std::string errorDetail;
  // Durable per-book state after this attempt (local / pending / verified / needs attention).
  BookOrbitSyncState::State bookState = BookOrbitSyncState::State::Local;
  // "When positions differ": which way BookOrbit is (KEPT_LOCAL, CHOICE_NEEDED), whether the Ask
  // question was put on screen yet (once), and whether it was left with Back.
  PositionDifferencePolicy::Direction direction = PositionDifferencePolicy::Direction::Unknown;
  bool choiceShown = false;
  bool choiceDismissed = false;
  // The question was asked only because this is a manual sync and the setting says Stay
  // (ProgressSyncDeferred::PositionChoice::stayIsTheSetting): Back keeps the place as Stay would.
  bool choiceStayIsTheSetting = false;
  // PULL_PENDING with the outcome already decided (ProgressSyncDeferred::PendingLayout::WillApply):
  // the open applies it, whatever the settings would say about an undecided one.
  bool pendingWillApply = false;
  // PULL_PENDING over a local place whose page count does not fit (ProgressSyncDeferred::
  // lastPendingCountUnusable()): "Decided when you open the book", no setting-based promise.
  bool pendingCountUnusable = false;
  void performSync();
  void askPositionChoice();
  void refreshBookState();
};
