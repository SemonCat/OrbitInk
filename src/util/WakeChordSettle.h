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
  // Raw readings just before and just after the SDK's sample (HalGPIO::updateBracketed()).
  bool rawRead = false;          // both readings were taken
  int ladder1Before = -1;        // raw ADC, Back / Confirm / Left / Right ladder
  int ladder2Before = -1;        // raw ADC, Up / Down ladder
  int ladder1After = -1;
  int ladder2After = -1;
  bool powerBefore = false;      // the power pin
  bool powerAfter = false;
  bool powerCommitted = false;   // HalGPIO::BTN_POWER as committed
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
// two ADC ladders: a key on its way down passes through the other keys' voltage bands, and the SDK's
// committed state lags the raw reading by its 5 ms debounce. So X3_REFRESHES refreshes, each at
// least REFRESH_GAP_MS after the previous one ended, and EVERY one of them, the first included, must
// be clean: both ladders read positively idle just before AND just after the SDK's sample (raw in
// LADDER_IDLE_MIN..LADDER_MAX, so a missing or failed reading is never idle), no front or side key
// committed (Back, a mapped Back, UP, any other, stale or not), and a pending debounce only where
// the power pin alone explains it (the power pin, steady across both readings, differs from the
// committed POWER; the ladders are idle on both sides of the sample). Anything else falls back to the
// full settle from the original start, so UP keeps its recovery priority and the physical BACK its
// Safe Home exactly as before, even for a key that was down at the first sample, released and
// pressed again.
constexpr uint32_t X3_REFRESHES = 3;
// The SDK's getButtonFromADC() maps a reading at or below ADC_NO_BUTTON (3900) to a key; 4095 is the
// 12-bit ADC maximum.
constexpr int LADDER_IDLE_MIN = 3901;
constexpr int LADDER_MAX = 4095;

constexpr bool ladderIdle(const int raw) { return raw >= LADDER_IDLE_MIN && raw <= LADDER_MAX; }

inline bool decidesEarlyX3(const Keys& k) {
  if (k.physicalBack || k.mappedBack || k.up || k.anyFrontOrSideKey) return false;
  if (!k.rawRead || !ladderIdle(k.ladder1Before) || !ladderIdle(k.ladder2Before) || !ladderIdle(k.ladder1After) ||
      !ladderIdle(k.ladder2After)) {
    return false;
  }
  return !k.debouncePending || (k.powerBefore == k.powerAfter && k.powerAfter != k.powerCommitted);
}

template <typename Hal>
bool settleEarlyX3(Hal& hal) {
  hal.refresh();
  if (!decidesEarlyX3(hal.keys())) return false;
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
