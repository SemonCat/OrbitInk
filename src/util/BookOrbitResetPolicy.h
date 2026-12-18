#pragma once

#include <string>

namespace BookOrbitResetPolicy {

struct Decision {
  bool standingReset = false;
  bool acknowledgeStart = false;
  bool pushAdvance = false;
  bool holdUnknown = false;
};

// Once a web reset has been durably applied, BookOrbit keeps returning a synthetic start with a
// fresh timestamp until this device sends start once and later sends a non-start position. Treat
// that repeated GET as protocol state rather than as a newer reading event.
constexpr Decision decide(bool remoteIsWebReset, bool markerMatches, bool acknowledged, bool hasLocal,
                          bool localIsStart, bool localTimestampValid) {
  if (!remoteIsWebReset || !markerMatches) return {};
  Decision result;
  result.standingReset = true;
  result.acknowledgeStart = !acknowledged;
  if (!hasLocal || (!localIsStart && !localTimestampValid)) {
    result.holdUnknown = true;
  } else if (!localIsStart) {
    result.pushAdvance = true;
  }
  return result;
}

// Whether the stored reset marker is this account's. A marker records the account that applied
// the reset; one from another account never matches, so this account neither ACKs nor clears it.
// Markers written before 1215 carry no account: one is adopted only when the local reading event
// belongs to the current account (it was the reset's applied position, or read on from it).
inline bool markerBelongsTo(const std::string& markerOwner, const std::string& owner, bool localOwnedByOwner) {
  if (owner.empty()) return false;
  if (markerOwner.empty()) return localOwnedByOwner;
  return markerOwner == owner;
}

}  // namespace BookOrbitResetPolicy
