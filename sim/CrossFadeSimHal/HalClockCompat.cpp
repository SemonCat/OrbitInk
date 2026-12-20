// Owned simulator adapter: the one HalClock method CrossFade adds on top of the pinned
// crosspoint-simulator HAL. See sim/CrossFadeSimHal/HalClock.h for why this lives here rather than in the
// dependency, and sim/README.md for the boundary rules.

#include <HalClock.h>
#include <HalPowerManager.h>

#include <cstdlib>
#include <ctime>
#include <string>

namespace {
// Opt-in deterministic wall clock for scenario fixtures (sim/README.md):
//   CROSSFADE_SIM_UTC_NOW=<epoch s>  the UTC second the RTC reads at the first read of the run;
//                                    from then on it follows HalPowerManager::rtcClockMicros(), so
//                                    accelerated timer sleeps and CROSSFADE_SIM_BUTTON_SLEEP_US count.
//   CROSSFADE_SIM_UTC_ANCHOR_US      internal: the RTC clock at that first read, carried across
//                                    relaunches like RTC memory.
// Only the CrossFade getters below see it; the simulator's own nowUtc() keeps the host clock.
bool fixtureSeconds(std::time_t& seconds) {
  const char* base = std::getenv("CROSSFADE_SIM_UTC_NOW");
  if (!base || !*base) return false;
  const uint64_t now = HalPowerManager::rtcClockMicros();
  uint64_t anchor = now;
  if (const char* stored = std::getenv("CROSSFADE_SIM_UTC_ANCHOR_US")) {
    anchor = std::strtoull(stored, nullptr, 10);
  } else {
    setenv("CROSSFADE_SIM_UTC_ANCHOR_US", std::to_string(now).c_str(), 1);
  }
  seconds = static_cast<std::time_t>(std::strtoll(base, nullptr, 10)) +
            static_cast<std::time_t>((now >= anchor ? now - anchor : 0) / 1000000ULL);
  return true;
}

std::time_t currentSeconds(const HalClock& clock) {
  std::time_t seconds = 0;
  return fixtureSeconds(seconds) ? seconds : clock.nowUtc();
}
}  // namespace

// Device semantics (lib/hal/HalClock.h): whole UTC minutes since 1970-01-01, false when the RTC
// is absent or holds no trustworthy time. Implemented purely through the simulator's public
// nowUtc()/hasValidTime()/isAvailable() -- no access to its private state -- so this stays correct
// however the simulator stores its clock offset internally.
//
// nowUtc() is the host wall clock, so simulator timestamps advance in real time rather than being
// frozen. Callers that only need monotonic minute deltas (BookOrbit session clock, KOSync
// debounce) behave the same as on device; anything asserting an exact timestamp would not.
bool HalClock::getEpochMinutes(uint32_t& epochMinutes) const {
  if (!isAvailable() || !hasValidTime()) return false;
  const std::time_t nowSeconds = currentSeconds(*this);
  if (nowSeconds <= 0) return false;
  epochMinutes = static_cast<uint32_t>(nowSeconds / 60);
  return true;
}

// Device semantics (lib/hal/HalClock.h): fresh UTC Unix seconds, false when the RTC is absent or
// holds no trustworthy time. The device version reads the RTC directly to skip its own 10s cache;
// the simulator's nowUtc() has no such cache, so there is nothing to bypass here.
bool HalClock::getEpochSeconds(uint64_t& epochSeconds) const {
  // Opt-in RTC-loss repro: mirror a present but unset hardware RTC until the
  // firmware actually calls syncFromNTP(). Never alter persisted event times.
  if (std::getenv("CROSSFADE_SIM_RTC_UNSET") && syncState() != ClockSyncState::Succeeded) return false;
  if (!isAvailable() || !hasValidTime()) return false;
  const std::time_t nowSeconds = currentSeconds(*this);
  if (nowSeconds <= 0) return false;
  epochSeconds = static_cast<uint64_t>(nowSeconds);
  return true;
}
