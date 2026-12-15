#pragma once

#include <cstdint>
#include <string>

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
};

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

inline LocalSnapshot eventIdentity(const LocalSnapshot& local) {
  LocalSnapshot id = local;
  id.xpath.clear();  // the anchor is derived and may be recomputed; the event is time + page
  return id;
}

inline ClaimDecision claimFor(const Record* claim, const std::string& owner, const LocalSnapshot& local) {
  if (!claim || !sameLocal(claim->local, eventIdentity(local))) return ClaimDecision::Take;
  return claim->owner == owner ? ClaimDecision::Own : ClaimDecision::Foreign;
}

const char* stateName(State state);
std::string encode(const Record& record);
bool decode(const std::string& json, Record& out);

}  // namespace BookOrbitSyncState
