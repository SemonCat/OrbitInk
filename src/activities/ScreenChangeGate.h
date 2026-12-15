#pragma once

#include <cstdint>

// When a screen change carries a progress sync (closing a book, or opening one with a remote
// check), the Bluetooth page turner's radio must be down before Wi-Fi starts. Stopping it can take
// more than one main-loop pass on the X4C SDK. Instead of letting the sync give up ("sync
// deferred") the change waits here, a bounded number of passes, with the outgoing screen no longer
// running: it must not act on a book it has already released (it could send the user Home over the
// pending change). Adapted from CrossPoint 2.1.0 #4533 (MIT, Copyright (c) 2025 CrossPoint Reader
// organization) for OrbitInk's synchronous radio, whose BLE/Wi-Fi exclusion and timeouts are
// unchanged: after the wait the sync's own prepareForWifi() still decides, as before.
namespace screenchange {

// Same budget as prepareForWifi(): the wait never extends the existing worst case by more than one
// radio stop.
inline constexpr uint32_t kRadioStopWaitMs = 3000;

enum class Step : uint8_t { Proceed, Wait };

struct Inputs {
  bool carriesSync = false;  // close sync or open-time remote check attached to this change
  bool forSleep = false;     // the sleep screen must paint now; beforeSleep() owns the radio
  bool radioBusy = false;    // radio up or still stopping (bleturner::holdsCpu())
  bool waiting = false;      // this change already started waiting
  uint32_t waitedMs = 0;     // since it started waiting
};

constexpr Step decide(const Inputs& in) {
  if (in.forSleep || !in.carriesSync || !in.radioBusy) return Step::Proceed;
  if (in.waiting && in.waitedMs >= kRadioStopWaitMs) return Step::Proceed;  // the sync decides, as before
  return Step::Wait;
}

}  // namespace screenchange
