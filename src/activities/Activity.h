#pragma once
#include <Logging.h>

#include <cassert>
#include <memory>
#include <string>
#include <utility>

#include "ActivityManager.h"  // for using the ActivityManager singleton
#include "ActivityResult.h"
#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "RenderLock.h"
#include "util/ScreenshotInfo.h"

class Activity {
  friend class ActivityManager;

 protected:
  std::string name;
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;

  ActivityResultHandler resultHandler;
  ActivityResult result;

 public:
  explicit Activity(std::string name, GfxRenderer& renderer, MappedInputManager& mappedInput)
      : name(std::move(name)), renderer(renderer), mappedInput(mappedInput) {}
  virtual ~Activity() = default;
  virtual void onEnter();
  virtual void onExit();
  virtual void loop() {}

  virtual void render(RenderLock&&) {}

  // Optional deferred work on the render task, run after the activity called
  // activityManager.scheduleIdleWork() and no render was requested meanwhile. The render lock is
  // held (generation-tracked: lock.isStale() turns true on any new render request). It must draw
  // nothing, change no visible or persisted state and return promptly; to continue, schedule again.
  virtual void renderIdle(RenderLock&) {}

  // If immediate is true, the update will be triggered immediately.
  // Otherwise, it will be deferred until the end of the current loop iteration.
  virtual void requestUpdate(bool immediate = false);

  // Request an immediate render and block until it completes.
  virtual void requestUpdateAndWait();

  virtual bool skipLoopDelay() { return false; }
  virtual bool preventAutoSleep() { return false; }
  virtual bool isReaderActivity() const { return false; }
  // Bluetooth page turner (BlePageTurnerHost): a reader reports whether its page is on screen and
  // whether it is still building a section, so the radio starts only once the page is up and
  // never beside a section build.
  virtual bool remotePageShown() const { return true; }
  virtual bool remoteBuildingLayout() const { return false; }
  // X3 low battery: persist what onExit() would (reading position) without
  // leaving the activity. Main loop with no RenderLock held, also for stacked
  // activities; an override takes RenderLock itself when render() shares the
  // state it flushes. False on a failed write.
  virtual bool persistForPowerLoss() { return true; }
  // Opt-in for the X3 immediate reader-idle low-power path (see main.cpp's loop() tail): true
  // only for a reader activity's own base idle wait, where dropping straight to 10 MHz without
  // the generic 3s inactivity wait is safe.
  virtual bool allowReaderIdlePowerSaving() const { return false; }
  // True when this activity is showing its clean, interactive base view with no menu/popup/
  // footnote overlay -- gates whether a quick-resume-sleep snapshot may be trusted for a
  // render-skipping resume. Default false (most activities don't participate in Quick Resume).
  virtual bool isQuickResumeEligibleBaseView() const { return false; }
  // Returns true when the activity schedules its own forced refresh.
  virtual bool handleForcedRefresh() { return false; }
  virtual bool isHomeActivity() const { return false; }
  virtual bool handleHomeGesture() { return false; }
  virtual ScreenshotInfo getScreenshotInfo() const { return {}; }

  // Start a new activity without destroying the current one
  // Note: requestUpdate() will be invoked automatically once resultHandler finishes
  void startActivityForResult(std::unique_ptr<Activity>&& activity, ActivityResultHandler resultHandler);

  // Set the result to be passed back to the previous activity when this activity finishes
  void setResult(ActivityResult&& result);

  // Finish this activity and return to the previous one on the stack (if any)
  void finish();

  // Convenience method to facilitate API transition to ActivityManager
  // TODO: remove this in near future
  void onGoHome(HomeMenuItem item = HomeMenuItem::NONE);
  void onSelectBook(const std::string& path);

 protected:
  enum class ListTouchResult : uint8_t {
    None,      // touch did not hit the list
    Consumed,  // touchdown moved the highlight (repaint already requested)
    Activated  // tap landed on a row: selectedIndex is updated, caller activates it
  };

  // Shared touch handling for selectable list screens: touchdown highlights the
  // touched row, a tap selects and reports Activated. The caller supplies the
  // list band and runs its own activate action on Activated.
  ListTouchResult handleListTouch(int& selectedIndex, int itemCount, int listTop, int listHeight, bool hasSubtitle);
};
