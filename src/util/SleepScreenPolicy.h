#pragma once

#include <cstdint>

// Resolved once while the outgoing activity still identifies the sleep context.
// Preserving a Home overlay needs rollback storage, but never a reader fast boot.
struct SleepScreenPolicy {
  uint8_t screen;
  bool fromReader;
  bool preserveView;
  bool resumeReader;
  // Cover (also Cover + Custom) from a reader: the panel keeps the book cover through deep sleep,
  // and the next power-button wake back into that reader skips the splash. The page is then
  // rendered normally (full fidelity, text AA as set), never a Quick Resume frame or skip.
  bool directReaderWake;
};

namespace sleep_wake {

// Boot-time half of SleepScreenPolicy::directReaderWake. `armed`: the persisted one-shot flag the
// last sleep wrote. `powerButtonWake`: HalGPIO's wake classification, so cold boots on the X4C, USB
// and flash resets, timer wakes and panics keep the splash. `splashBoot`: neither Quick Resume nor a
// silent restart. `resumeReaderOnBoot`: main.cpp's routing back into the open book (no Safe Home,
// recovery, panic report, crashed reader, held Back or missing book). Pure; test/sleep_policy.
constexpr bool skipSplashForReader(const bool armed, const bool powerButtonWake, const bool splashBoot,
                                   const bool resumeReaderOnBoot) {
  return armed && powerButtonWake && splashBoot && resumeReaderOnBoot;
}

}  // namespace sleep_wake
