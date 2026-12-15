#pragma once

#include <CrossPointSettings.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalTiltSensor.h>
#include <Logging.h>
#include <components/bars/tap-zones.h>

#include "MappedInputManager.h"
#include "RefreshEligibility.h"
#include "activities/ActivityManager.h"

namespace ReaderUtils {

constexpr unsigned long GO_HOME_MS = 1000;
constexpr unsigned long GO_BACK_OR_HOME_MS = GO_HOME_MS;
constexpr unsigned long SKIP_HOLD_MS = 700;
constexpr unsigned long BOOKMARK_HOLD_MS = 400;
constexpr unsigned long BOOKMARK_MESSAGE_DURATION_MS = 2500;

enum ReaderTouchAction : freeink::ui::ActionId {
  READER_TOUCH_PREV = 1,
  READER_TOUCH_NEXT = 3,
};

inline void applyOrientation(GfxRenderer& renderer, const uint8_t orientation) {
  switch (orientation) {
    case CrossPointSettings::ORIENTATION::PORTRAIT:
      renderer.setOrientation(GfxRenderer::Orientation::Portrait);
      break;
    case CrossPointSettings::ORIENTATION::LANDSCAPE_CW:
      renderer.setOrientation(GfxRenderer::Orientation::LandscapeClockwise);
      break;
    case CrossPointSettings::ORIENTATION::INVERTED:
      renderer.setOrientation(GfxRenderer::Orientation::PortraitInverted);
      break;
    case CrossPointSettings::ORIENTATION::LANDSCAPE_CCW:
      renderer.setOrientation(GfxRenderer::Orientation::LandscapeCounterClockwise);
      break;
    default:
      break;
  }
}

struct PageTurnResult {
  bool prev;
  bool next;
  bool fromTilt;
};

inline PageTurnResult detectPageTurn(const MappedInputManager& input) {
  const bool usePress = SETTINGS.longPressButtonBehavior == SETTINGS.OFF;
  const bool tiltNext = SETTINGS.tiltPageTurn && halTiltSensor.wasTiltedForward();
  const bool tiltPrev = SETTINGS.tiltPageTurn && halTiltSensor.wasTiltedBack();
  const bool swapFront = input.isNavDirectionSwapped();
  const auto prevButton = swapFront ? MappedInputManager::Button::Right : MappedInputManager::Button::Left;
  const auto nextButton = swapFront ? MappedInputManager::Button::Left : MappedInputManager::Button::Right;
  const bool prev =
      tiltPrev ||
      (usePress ? (input.wasPressed(MappedInputManager::Button::PageBack) || input.wasPressed(prevButton))
                : (input.wasReleased(MappedInputManager::Button::PageBack) || input.wasReleased(prevButton)));
  const bool powerTurn = SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::PAGE_TURN &&
                         input.wasReleased(MappedInputManager::Button::Power);
  const bool next = tiltNext || (usePress ? (input.wasPressed(MappedInputManager::Button::PageForward) || powerTurn ||
                                             input.wasPressed(nextButton))
                                          : (input.wasReleased(MappedInputManager::Button::PageForward) || powerTurn ||
                                             input.wasReleased(nextButton)));
  return {prev, next, tiltPrev || tiltNext};
}

struct TouchPageTurn {
  bool prev;
  bool next;
  unsigned long heldMs;
};

inline TouchPageTurn detectTouchPageTurn(GfxRenderer& renderer, const MappedInputManager& input) {
  TouchPageTurn result{false, false, 0};
  if (!SETTINGS.touchReaderControls || !input.hasTouch()) {
    return result;
  }

  int x = 0;
  int y = 0;
  if (!input.wasScreenTapped(x, y)) {
    return result;
  }

  const int16_t width = static_cast<int16_t>(renderer.getScreenWidth());
  const int16_t height = static_cast<int16_t>(renderer.getScreenHeight());
  const int16_t previousZoneWidth = width / 3;
  const freeink::ui::TapZone zones[] = {
      {freeink::ui::Rect{0, 0, previousZoneWidth, height}, READER_TOUCH_PREV},
      {freeink::ui::Rect{previousZoneWidth, 0, static_cast<int16_t>(width - previousZoneWidth), height},
       READER_TOUCH_NEXT},
  };

  for (const auto& zone : zones) {
    if (!zone.enabled || !zone.rect.contains(static_cast<int16_t>(x), static_cast<int16_t>(y))) continue;
    result.prev = zone.action == READER_TOUCH_PREV;
    result.next = zone.action == READER_TOUCH_NEXT;
    break;
  }
  result.heldMs = gpio.lastTouchHeldMs();
  return result;
}

// Reader menu opens on a downward swipe from the top edge (replaces the old center tap-and-hold).
inline bool isTouchMenuGesture(const MappedInputManager& input) {
  return SETTINGS.touchReaderControls && input.hasTouch() && input.wasMenuGesture();
}

// One helper, blocking or deferred: the async form starts the refresh and
// returns so the caller can overlap CPU work with the panel's refresh time.
// Async callers must not touch the framebuffer until
// renderer.waitRefreshComplete() and must rebuild the differential baseline
// before the next page turn (the tiled grayscale cleanup does).
// eligibleForNoFlashMaintenance: when the scheduled maintenance boundary is reached
// (pagesUntilFullRefresh <= 1) and the caller has established this page is eligible (see
// RefreshEligibility.h), stay on FAST_REFRESH instead of promoting to the flashing HALF_REFRESH --
// unless consecutiveNoFlashMaintenance has already hit the bound in RefreshEligibility.h, in which
// case a real flash is forced regardless. consecutiveNoFlashMaintenance is owned by the caller
// (persists across calls) and is reset to 0 by any call that ends up flashing.
// Defaults to false so every existing caller keeps today's behavior unchanged.
inline void displayWithRefreshCycle(const GfxRenderer& renderer, int& pagesUntilFullRefresh,
                                    int& consecutiveNoFlashMaintenance, bool async = false,
                                    bool eligibleForNoFlashMaintenance = false) {
  const bool maintenanceDue = pagesUntilFullRefresh <= 1;
  const bool useNoFlash =
      maintenanceDue && eligibleForNoFlashMaintenance && !mustForceRealMaintenance(consecutiveNoFlashMaintenance);
  const auto mode = (maintenanceDue && !useNoFlash) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
  if (async) {
    renderer.displayBufferAsync(mode);
  } else {
    renderer.displayBuffer(mode);
  }
  if (maintenanceDue) {
    consecutiveNoFlashMaintenance = useNoFlash ? consecutiveNoFlashMaintenance + 1 : 0;
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  } else {
    pagesUntilFullRefresh--;
  }
}

// One-pass text AA (X4C, display.combinedTextGrayscale()): the B/W base is NOT shown here; the
// driver keeps it and displayGrayBuffer() shows base and grays as one waveform. A due maintenance
// refresh (or a forced clean one) asks for HALF, which the driver turns into its clean text pass.
// The cadence is committed separately, once the page is actually shown (commitCombinedRefreshCycle),
// so a superseded render leaves a due clean pass due. An AA page never takes the no-flash
// substitute. After CrossPoint 2.1.0 ReaderUtils::displayBaseWithRefreshCycle.
inline void displayCombinedBase(const GfxRenderer& renderer, const int pagesUntilFullRefresh, const bool forceClean) {
  const bool clean = pagesUntilFullRefresh <= 1 || forceClean;
  renderer.displayGrayscaleBase(clean ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

// Same bookkeeping as displayWithRefreshCycle, for the page displayCombinedBase() started.
inline void commitCombinedRefreshCycle(int& pagesUntilFullRefresh, int& consecutiveNoFlashMaintenance,
                                       const bool forceClean) {
  if (pagesUntilFullRefresh <= 1 || forceClean) {
    consecutiveNoFlashMaintenance = 0;
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  } else {
    pagesUntilFullRefresh--;
  }
}

// Book page presentation: while alive, the X4C panel drivers use their reading waveforms (stock
// page turns; one-pass text AA when available). No-op on the X3 and the simulator. From CrossPoint
// 2.1.0 ReaderUtils::ReaderRefreshScope (MIT).
// The X3 and the simulator (whose HalDisplay is the simulator library's) have no such waveforms.
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
struct ReaderRefreshScope {
  ReaderRefreshScope() { display.setReaderRefresh(true); }
  ~ReaderRefreshScope() { display.setReaderRefresh(false); }
  ReaderRefreshScope(const ReaderRefreshScope&) = delete;
  ReaderRefreshScope& operator=(const ReaderRefreshScope&) = delete;
};

// Overlay passes keep every gray level while alive (image pages).
struct OverlayFullToneScope {
  explicit OverlayFullToneScope(const bool fullTone) { display.setOverlayFullTone(fullTone); }
  ~OverlayFullToneScope() { display.setOverlayFullTone(false); }
  OverlayFullToneScope(const OverlayFullToneScope&) = delete;
  OverlayFullToneScope& operator=(const OverlayFullToneScope&) = delete;
};

// See HalDisplay::combinedTextGrayscale(); call inside a ReaderRefreshScope.
inline bool combinedTextGrayscale() { return display.combinedTextGrayscale(); }
#else
struct ReaderRefreshScope {};
struct OverlayFullToneScope {
  explicit OverlayFullToneScope(bool) {}
};
inline bool combinedTextGrayscale() { return false; }
#endif

// Grayscale anti-aliasing pass. Renders content twice (LSB + MSB) to build
// the grayscale buffer. Only the content callback is re-rendered — status bars
// and other overlays should be drawn before calling this.
// Kept as a template to avoid std::function overhead; instantiated once per reader type.
template <typename RenderFn>
void renderAntiAliased(GfxRenderer& renderer, RenderFn&& renderFn) {
  if (!renderer.storeBwBuffer()) {
    LOG_ERR("READER", "Failed to store BW buffer for anti-aliasing");
    return;
  }

  renderer.clearScreen(0x00);
  renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
  renderFn();
  renderer.copyGrayscaleLsbBuffers();

  renderer.clearScreen(0x00);
  renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
  renderFn();
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);

  renderer.restoreBwBuffer();
}

struct BackNavCallback {
  void* ctx;
  void (*fn)(void*);
};

// Returns true if the back button was consumed (caller should return).
// Long press (>= GO_BACK_OR_HOME_MS):
// - default: go to file browser
// - with backShortToFileBrowser: go home
// Short press (< GO_BACK_OR_HOME_MS):
// - default: go home
// - with backShortToFileBrowser: go to file browser.
inline bool handleBackNavigation(const MappedInputManager& mappedInput, ActivityManager& activityManager,
                                 const char* filePath, BackNavCallback goHome) {
  if (mappedInput.isPressed(MappedInputManager::Button::Back) && mappedInput.getHeldTime() >= GO_BACK_OR_HOME_MS) {
    if (SETTINGS.backShortToFileBrowser) {
      goHome.fn(goHome.ctx);
    } else {
      activityManager.goToFileBrowser(filePath);
    }
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) && mappedInput.getHeldTime() < GO_BACK_OR_HOME_MS) {
    if (SETTINGS.backShortToFileBrowser) {
      activityManager.goToFileBrowser(filePath);
    } else {
      goHome.fn(goHome.ctx);
    }
    return true;
  }
  return false;
}

}  // namespace ReaderUtils
