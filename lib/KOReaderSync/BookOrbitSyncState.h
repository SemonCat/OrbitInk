#pragma once

#include <cstdint>
#include <string>

#include "PositionDifferencePolicy.h"
#include "ProgressRecord.h"

// Per-book, per-account BookOrbit progress sync state shown on the manual sync screen:
//   Local    - progress exists only on this device (never synced for this account)
//   Pending  - a local change, offline retry, or a newer remote awaiting layout is outstanding
//   Verified - the server's selected record was read back equal to this exact local record
//   Conflict - needs attention: the server kept a different position (3.11 drops a late push that
//              is not further) or chronology is unverifiable. Nothing is restamped or discarded;
//              the remote position is kept here so it can be recovered.
// Pure logic + JSON codec; the SD adapter lives in src/util/BookOrbitSyncStateStore.
namespace BookOrbitSyncState {

enum class State : uint8_t { Local = 0, Pending = 1, Verified = 2, Conflict = 3 };
enum class Reason : uint8_t {
  None = 0,
  LocalChanged = 1,         // local record differs from the one last verified
  Offline = 2,              // network/server unavailable; retried on the next event
  RemoteNewerStaged = 3,    // newer remote staged, waiting for layout to apply
  ServerKeptOther = 4,      // PUT accepted but readback selected an older/other position
  ReadbackUnavailable = 5,  // PUT sent, readback failed: unknown, retried
  ChronologyUnknown = 6,    // local or remote time not trustworthy: held, never guessed
  AccountChanged = 7,       // local event was first synced under another account: never pushed here
  KeptLocal = 8,            // a newer remote elsewhere in the book was not applied ("When positions
                            // differ": Stay); this device's place is kept and nothing uploaded for it
};

// The saved local reading record (progress.bin + its resolved XPointer).
struct LocalSnapshot {
  bool has = false;
  uint64_t timestamp = 0;
  bool legacy = false;
  uint16_t spine = 0;
  uint16_t page = 0;
  uint16_t pages = 0;
  std::string xpath;
  // Account recorded with the event in progress.bin (ProgressRecord::Owner); not part of the
  // event identity, and never serialized into sync state records.
  ProgressRecord::Owner owner;
};

// Lower-case hex of a recorded owner; empty for "unknown" and for "no account configured".
inline std::string ownerHexOf(const ProgressRecord::Owner& owner) {
  if (!owner.known || owner.none()) return {};
  static constexpr char kHex[] = "0123456789abcdef";
  std::string hex;
  hex.reserve(ProgressRecord::OWNER_BYTES * 2);
  for (const uint8_t b : owner.bytes) {
    hex.push_back(kHex[b >> 4]);
    hex.push_back(kHex[b & 0x0F]);
  }
  return hex;
}

// Same recorded owner: the same account, or both "no account". Damaged or unknown never matches a
// known owner, so replacing such an event always consults the claim/hold path.
inline bool sameRecordedOwner(const ProgressRecord::Owner& a, const ProgressRecord::Owner& b) {
  return !a.damaged && !b.damaged && a.known == b.known && ownerHexOf(a) == ownerHexOf(b);
}

inline ProgressRecord::Owner ownerFromHex(const std::string& hex) {
  ProgressRecord::Owner owner;
  owner.known = true;  // an empty/invalid id records "no account" rather than "unknown"
  if (hex.size() != ProgressRecord::OWNER_BYTES * 2) return owner;
  const auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  ProgressRecord::Owner parsed;
  parsed.known = true;
  for (size_t i = 0; i < ProgressRecord::OWNER_BYTES; ++i) {
    const int hi = nibble(hex[2 * i]);
    const int lo = nibble(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return owner;
    parsed.bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return parsed;
}

struct Record {
  std::string owner;     // BookOrbitOwnerId hex of the account this record belongs to
  std::string document;  // binary partial MD5 (same name, different file => different record)
  State state = State::Local;
  Reason reason = Reason::None;
  LocalSnapshot local;
  // Last remote record that is not ours and is unresolved (recoverable; never auto-applied here).
  std::string remoteXpath;
  float remotePercentage = 0.0f;
  uint64_t remoteTimestamp = 0;
  // A server record already resolved to this local event's own page (equal event time, page
  // containment checked against the local layout): the same position written in another anchor
  // format. Remembered so later syncs neither pull nor restage it (review 810e8e7 #2).
  std::string equivalentXpath;
  uint64_t equivalentTimestamp = 0;
  // Held events only (bosync_held_*): the page start the reader recorded for this event
  // (PageStartRecord), so a restore can rebind it. Absent in records written before it.
  bool hasPageStart = false;
  uint32_t pageStart = 0;
};

// Same reading event: equal origin timestamp (or, without one, equal page) and equal anchor.
inline bool sameLocal(const LocalSnapshot& a, const LocalSnapshot& b) {
  if (a.has != b.has || a.legacy != b.legacy || a.timestamp != b.timestamp) return false;
  if (a.timestamp == 0 && (a.spine != b.spine || a.page != b.page || a.pages != b.pages)) return false;
  return a.xpath.empty() || b.xpath.empty() || a.xpath == b.xpath;
}

// What to show now. A record from another account or file never leaks into this one.
inline State effective(const Record* record, const std::string& owner, const std::string& document,
                       const LocalSnapshot& local) {
  if (!record || owner.empty() || record->owner != owner || record->document != document) return State::Local;
  if ((record->state == State::Verified || record->state == State::Conflict) && local.has &&
      !sameLocal(record->local, local)) {
    return State::Pending;  // read on since: the new event is not yet confirmed
  }
  return record->state;
}

// The event itself, without its derived anchor or recorded account.
inline LocalSnapshot eventIdentity(const LocalSnapshot& local) {
  LocalSnapshot id = local;
  id.xpath.clear();  // the anchor is derived and may be recomputed; the event is time + page
  id.owner = {};
  return id;
}

// --- Same position across anchor formats (review 810e8e7 #2) -------------------------------
// The server's record is this installation's own push of this very event: same device id and the
// same origin time. After an upgrade its XPointer is in the old anchor format and no longer equal
// to the recomputed local one, yet it names the same reading event and must not be pulled.
inline bool remoteIsOwnEvent(const LocalSnapshot& local, const std::string& remoteDeviceId,
                             const uint64_t remoteTimestamp, const std::string& ourDeviceId) {
  return local.has && !local.legacy && local.timestamp != 0 && remoteTimestamp == local.timestamp &&
         !ourDeviceId.empty() && remoteDeviceId == ourDeviceId;
}

// The stored record says this exact remote record (anchor AND time) was already found to be this
// event's own position: on its page at the same time, or 3.11's shared web echo of its old-format
// push at server time (at or after the event). Any other remote -- a newer one, a reread -- does
// not match, and a new local event never matches an old record.
inline bool remoteKnownEquivalent(const Record* record, const std::string& owner, const std::string& document,
                                  const LocalSnapshot& local, const std::string& remoteXpath,
                                  const uint64_t remoteTimestamp) {
  return record && record->owner == owner && record->document == document && !record->equivalentXpath.empty() &&
         record->equivalentXpath == remoteXpath && record->equivalentTimestamp == remoteTimestamp &&
         remoteTimestamp >= local.timestamp && sameLocal(eventIdentity(record->local), eventIdentity(local));
}

// An event older firmware saved (14-byte progress.bin: valid time, no recorded owner): the only
// events whose push may have been in that firmware's paragraph-start format.
inline bool savedByOlderFirmware(const LocalSnapshot& local) {
  return local.has && !local.legacy && local.timestamp != 0 && !local.owner.known && !local.owner.damaged;
}

// The pull policy's "local is the same position as remote" input. A web reset is never the same
// position, even at the same anchor: its handshake (stage, mark, acknowledge) must run
// (review 810e8e7 #3). Otherwise equal anchors, our own event, or a known equivalent are.
inline bool sameAsRemote(const bool anchorsEqual, const bool remoteIsWebReset, const bool ownEvent,
                         const bool knownEquivalent) {
  if (remoteIsWebReset) return false;
  return anchorsEqual || ownEvent || knownEquivalent;
}

// 3.11 drops a late push that is not further and keeps answering with the same older record.
// Re-sending the same local event against the same kept record would only loop; wait for a new
// reading event (or a different remote) instead. The remote state is always fetched first.
inline bool suppressRepeatPush(const Record* record, const std::string& owner, const std::string& document,
                               const LocalSnapshot& local, const std::string& remoteXpath, uint64_t remoteTimestamp) {
  return record && record->owner == owner && record->document == document && record->state == State::Conflict &&
         record->reason == Reason::ServerKeptOther && sameLocal(record->local, local) &&
         record->remoteXpath == remoteXpath && record->remoteTimestamp == remoteTimestamp;
}

// Result of a verified push, from BookOrbitSyncClient::updateProgressAndVerify().
enum class PushResult : uint8_t { Confirmed, NotConfirmed, Failed };

// Record after a push of `local` (sent with origin timestamp local.timestamp). `selected*` is
// the readback record (empty xpath = none). A readback that is newer than what we sent means
// another device moved on: pull it next time. One that is not newer but different means the
// server kept another position (3.11 drops a late push that is not further): keep both, flag it.
inline Record afterPush(const std::string& owner, const std::string& document, const LocalSnapshot& local,
                        PushResult result, const std::string& selectedXpath, float selectedPercentage,
                        uint64_t selectedTimestamp) {
  Record r;
  r.owner = owner;
  r.document = document;
  r.local = local;
  if (result == PushResult::Confirmed) {
    r.state = State::Verified;
    return r;
  }
  if (result == PushResult::Failed || selectedXpath.empty()) {
    r.state = State::Pending;
    r.reason = result == PushResult::Failed ? Reason::Offline : Reason::ReadbackUnavailable;
    return r;
  }
  r.remoteXpath = selectedXpath;
  r.remotePercentage = selectedPercentage;
  r.remoteTimestamp = selectedTimestamp;
  if (selectedTimestamp > local.timestamp) {
    r.state = State::Pending;
    r.reason = Reason::RemoteNewerStaged;
  } else {
    r.state = State::Conflict;
    r.reason = Reason::ServerKeptOther;
  }
  return r;
}

// The local event is the server's own record: a remote this device applied (or found on this
// event's own page) is remembered as the event's equivalent with the event's own origin time
// (BookOrbitSyncStateStore::recordEquivalent). Such an event has nothing to upload. The record
// keeps this through later saves of the same event (a failed sync's Pending/Offline included); a
// page turn is a new event with a new time and is not covered.
inline bool localIsServerRecord(const Record* stored, const std::string& owner, const std::string& document,
                                const LocalSnapshot& local) {
  return stored && stored->owner == owner && stored->document == document && !stored->equivalentXpath.empty() &&
         local.has && !local.legacy && local.timestamp != 0 && stored->equivalentTimestamp == local.timestamp &&
         sameLocal(eventIdentity(stored->local), eventIdentity(local));
}

// Whether this local reading event may still have to be uploaded, as far as the record stored
// before a transaction knows: never for an event that is never pushed (no valid origin time, an
// old record without one, another account's), nor for the server's own record (an applied pull),
// nor once a record for this very event settled it (verified, a held conflict, or older than a
// staged newer remote). Otherwise -- never synced, read on since, or a push that failed or could
// not be read back -- it may be. The Smart mode retries only a failure while this holds
// (ProgressSyncRetry::Upload).
inline bool uploadOutstanding(const Record* stored, const std::string& owner, const std::string& document,
                              const LocalSnapshot& local, const bool foreign) {
  if (foreign || !local.has || local.legacy || !ProgressTimestamp::valid(local.timestamp)) return false;
  if (localIsServerRecord(stored, owner, document, local)) return false;
  if (!stored || stored->owner != owner || stored->document != document || !sameLocal(stored->local, local)) {
    return true;
  }
  if (stored->state == State::Verified || stored->state == State::Conflict) return false;
  return !(stored->state == State::Pending && stored->reason == Reason::RemoteNewerStaged);
}

// A failed or skipped transaction must not erase a confirmation of the same local event, nor an
// unresolved conflict's recoverable remote position.
inline bool shouldReplace(const Record* existing, const Record& next) {
  if (!existing || existing->owner != next.owner || existing->document != next.document) return true;
  if (!sameLocal(existing->local, next.local)) return true;
  if (next.state == State::Pending && next.reason == Reason::Offline) {
    return existing->state != State::Verified && existing->state != State::Conflict;
  }
  return true;
}

// Which account a local reading event belongs to. The first account whose transaction sees an
// event claims it (stored per book, event identity only); another account later sees the same
// event as Foreign and must not upload it with its own credentials -- not even on an automatic
// retry of a push that failed under the first account. A new reading event is claimed afresh.
enum class ClaimDecision : uint8_t { Take, Own, Foreign };

// An event saved by this firmware records its account in progress.bin: that decides directly.
// Events without one (saved by older firmware, or with no account configured) need the claim.
inline bool hasRecordedOwner(const LocalSnapshot& local) { return !ownerHexOf(local.owner).empty(); }
inline ClaimDecision recordedOwnership(const LocalSnapshot& local, const std::string& owner) {
  return ownerHexOf(local.owner) == owner ? ClaimDecision::Own : ClaimDecision::Foreign;
}

inline ClaimDecision claimFor(const Record* claim, const std::string& owner, const LocalSnapshot& local) {
  if (!claim || !sameLocal(claim->local, eventIdentity(local))) return ClaimDecision::Take;
  return claim->owner == owner ? ClaimDecision::Own : ClaimDecision::Foreign;
}

const char* stateName(State state);
std::string encode(const Record& record);
bool decode(const std::string& json, Record& out);

// The remote event kept out on this device (PositionDifferencePolicy::Kept), stored per account
// and document next to the record above.
std::string encodeKept(const PositionDifferencePolicy::Kept& kept);
bool decodeKept(const std::string& json, PositionDifferencePolicy::Kept& out);

}  // namespace BookOrbitSyncState
