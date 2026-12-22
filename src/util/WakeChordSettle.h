#pragma once

#include <cstdint>

// Power-button wake: how long setup() refreshes the buttons before it reads the boot keys -- Safe
// Home (physical BACK + POWER), the X3 recovery chord (UP + POWER) and the held logical Back that
// sends a reader wake to Home. Pure timing rules; main.cpp supplies millis()/gpio.update()/delay()
// and the key reads. Host-tested in test/x4c_recovery.
namespace wake_chord {

// The legacy settle: 10 ms refreshes for half a second, counted from the first sample. A cold or
// uncertain boot always runs it (the combined X4, an X3 power-on, any wake that is not a known X3
// deep-sleep button wake); both fast paths fall back to it, from the same start.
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
  // Read by the X3 path only (the X4C decision above ignores them, unchanged):
  bool up = false;               // HalGPIO::BTN_UP: the X3 recovery chord, which outranks Safe Home
  bool anyFrontOrSideKey = false;  // any of BTN_BACK..BTN_DOWN committed as held (POWER excluded)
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

// X3 fast path, for a known deep-sleep power-button wake of an X3 only (main.cpp checks
// gpio.deviceIsX3() and wakeup_policy::deepSleepButtonWake() first). The six front/side keys share
// two ADC ladders: a key on its way down passes through the other keys' voltage bands, so one
// committed sample is not trusted. X3_REFRESHES refreshes, each at least REFRESH_GAP_MS (> the SDK's
// 5 ms debounce) after the previous one ended: the first seeds a change the stale cache has not seen,
// and every later one must find nothing held and nothing in flight. Any front or side key held
// (Back, a mapped Back, UP for recovery, or any other, which could be a chord still settling), or a
// pending debounce on any refresh, falls back to the full settle from the original start, so UP keeps
// its recovery priority and the physical BACK its Safe Home exactly as before.
constexpr uint32_t X3_REFRESHES = 3;

inline bool decidesEarlyX3(const Keys& k) { return decidesEarly(k) && !k.up && !k.anyFrontOrSideKey; }

template <typename Hal>
bool settleEarlyX3(Hal& hal) {
  hal.refresh();
  uint32_t last = hal.now();
  for (uint32_t i = 1; i < X3_REFRESHES; ++i) {
    for (uint32_t gone; (gone = static_cast<uint32_t>(hal.now() - last)) < REFRESH_GAP_MS;) {
      hal.wait(REFRESH_GAP_MS - gone);
    }
    hal.refresh();
    last = hal.now();
    if (!decidesEarlyX3(hal.keys())) return false;
  }
  return true;
}

}  // namespace wake_chord
