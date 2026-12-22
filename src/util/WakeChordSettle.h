#pragma once

#include <cstdint>

// Power-button wake: how long setup() refreshes the buttons before it reads the boot keys -- Safe
// Home (physical BACK + POWER), the X3 recovery chord (UP + POWER) and the held logical Back that
// sends a reader wake to Home. Pure timing rules; main.cpp supplies millis()/gpio.update()/delay()
// and the key reads. Host-tested in test/x4c_recovery.
namespace wake_chord {

// The legacy settle: 10 ms refreshes for half a second, counted from the first sample. The X3 (and
// the combined X4) build always runs it; the X4C falls back to it, from the same start.
constexpr uint32_t FULL_SETTLE_MS = 500;
constexpr uint32_t POLL_MS = 10;

// X4C fast path: two refreshes at least this far apart in millis(), the clock InputManager uses. The
// SDK commits a raw change on the first update() more than DEBOUNCE_DELAY (5 ms) after it saw it, so
// a key that is steady across both refreshes is committed by the second one -- even when the cache
// is stale (a short-press-allowed wake skips verifyPowerButtonWakeup()'s own updates).
constexpr uint32_t REFRESH_GAP_MS = 10;

struct Keys {
  bool physicalBack = false;     // HalGPIO::BTN_BACK: Safe Home
  bool mappedBack = false;       // MappedInputManager::Button::Back: a reader wake lands on Home
  bool debouncePending = false;  // a raw change not yet committed (would surface as a late edge)
};

// Decide early only when nothing that could change the boot is held or still in flight. A held
// (physical or mapped) Back or a pending debounce keeps the full legacy settle before deciding. A
// mapped Back never becomes Safe Home: main.cpp still checks only the physical BTN_BACK for that.
inline bool decidesEarly(const Keys& k) { return !k.physicalBack && !k.mappedBack && !k.debouncePending; }

// The X4C fast path. Hal: uint32_t now(); void refresh(); void wait(uint32_t ms); Keys keys().
// The gap is measured from the end of the first refresh, so the second refresh samples at least
// REFRESH_GAP_MS after the first did, however long the first one took. Returns true when the boot
// keys are decided; false means the caller runs the full settle from its original start.
template <typename Hal>
bool settleEarly(Hal& hal) {
  hal.refresh();
  const uint32_t first = hal.now();
  for (uint32_t gone; (gone = static_cast<uint32_t>(hal.now() - first)) < REFRESH_GAP_MS;) {
    hal.wait(REFRESH_GAP_MS - gone);
  }
  hal.refresh();
  return decidesEarly(hal.keys());
}

}  // namespace wake_chord
