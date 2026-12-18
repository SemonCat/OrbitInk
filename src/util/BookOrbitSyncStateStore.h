#pragma once

#include <BookOrbitSyncState.h>

#include <optional>
#include <string>

// SD adapter for BookOrbitSyncState: one small JSON per (account, document) at
// <epub cache>/bosync_<owner hex>_<document hex>.json, written temp+rename (AtomicFileReplace).
// Both ids must be 32 lower-case hex digits; anything else is refused before it reaches a path.
// currentOwner() is firmware-only (BookOrbitSyncStateOwner.cpp, from BookOrbitCredentialStore).
namespace BookOrbitSyncStateStore {
// BookOrbitOwnerId hex of the configured account, empty when none.
std::string currentOwner();
bool load(const std::string& cachePath, const std::string& owner, const std::string& document,
          BookOrbitSyncState::Record& out);
// Applies BookOrbitSyncState::shouldReplace against what is stored; false only on I/O failure.
bool save(const std::string& cachePath, const BookOrbitSyncState::Record& record);
// progress.bin as a snapshot (xpath left empty: sameLocal() then compares the event only).
BookOrbitSyncState::LocalSnapshot readLocal(const std::string& cachePath);
// Claim the book's current local reading event for `owner` (see BookOrbitSyncState::claimFor).
// Persisted at <epub cache>/bosync_claim.json; written only when the event changes. Foreign means
// the event belongs to another account and must not be pushed with this account's credentials.
// An unreadable claim file counts as absent; an invalid owner never claims (returns Own); a claim
// that cannot be written returns Foreign (conservative: no upload of unattributed events).
BookOrbitSyncState::ClaimDecision claimLocal(const std::string& cachePath, const std::string& owner,
                                             const BookOrbitSyncState::LocalSnapshot& local);
// Owner of the local event: the account recorded with it in progress.bin when there is one
// (no SD write), otherwise claimLocal(). A claim that cannot be persisted returns Foreign.
BookOrbitSyncState::ClaimDecision ownership(const std::string& cachePath, const std::string& owner,
                                            const BookOrbitSyncState::LocalSnapshot& local);
// Account to record with a genuine reading event saved now (firmware only): the configured
// account's fingerprint, or "no account" when none is configured.
ProgressRecord::Owner currentEventOwner();
// A staged remote record mapped onto this local event's own page (equal event time): store it as
// Verified with the remote as its known equivalent, so the next sync recognises it instead of
// pulling it again (review 810e8e7 #2). False on an invalid id or I/O failure.
bool recordEquivalent(const std::string& cachePath, const std::string& owner, const std::string& document,
                      const BookOrbitSyncState::LocalSnapshot& local, const std::string& remoteXpath,
                      uint64_t remoteTimestamp);
// --- Another account's local event replaced by a pull or reset (review 810e8e7 #5) --------------
// Account A read offline, then account B's newer position (or web reset) is applied: A's unsynced
// event would be overwritten. It is first held in A's own private file,
// <epub cache>/bosync_held_<A>_<document>.json, and put back when A is configured again
// (restoreHeld). Nothing of it is shown to, decided on, or uploaded by any other account.
//
// Owner hex of the local event: the account recorded with it, else the account whose claim
// names this event; empty when unknown (older firmware, never claimed), no account, or damaged.
std::string eventOwner(const std::string& cachePath, const BookOrbitSyncState::LocalSnapshot& local);
// Before `replacingOwner`'s position replaces `local`: hold `local` for its own account when that
// is another known account. True when nothing needs holding or the hold is durable; false means
// the caller must not replace progress.bin. A newer held event of that account is kept.
bool holdBeforeReplace(const std::string& cachePath, const std::string& document,
                       const BookOrbitSyncState::LocalSnapshot& local, const std::string& replacingOwner);
// The reader's save of a NEW reading event (`nextOwner`'s page turn) over the event persisted in
// progress.bin (`persisted`). Same account (or nothing persisted): true at once, no SD access -- so
// every later page of the same account costs nothing. Another account's event (recorded or
// claimed): held for it first (holdBeforeReplace); false when that hold is not durable, and the
// caller must then keep progress.bin and retry on its next save (review 4ed173d #1).
bool prepareReaderReplace(const std::string& cachePath, const std::string& document,
                          const BookOrbitSyncState::LocalSnapshot& persisted, const ProgressRecord::Owner& nextOwner);
// `pageStart`: the page start held with the event (see restoreHeld), when one was recorded.
bool loadHeld(const std::string& cachePath, const std::string& owner, const std::string& document,
              BookOrbitSyncState::LocalSnapshot& out, std::optional<uint32_t>* pageStart = nullptr);
// Put `owner`'s held event back into progress.bin when the current local event is absent or
// recorded for another account (which is held for that account first). The restored event keeps
// its own time and owner, and the page start held with it (proved for that very event when it was
// held; layout-independent) is rebound in page_start.bin -- never the other account's; it is then synced normally (pushed when the remote is older, replaced by
// a newer remote). The held copy is removed once this account's own event, as new or newer, is
// seen in progress.bin. Failed: progress.bin is unchanged.
enum class RestoreResult : uint8_t { None, Restored, Failed };
RestoreResult restoreHeld(const std::string& cachePath, const std::string& owner, const std::string& document,
                          const BookOrbitSyncState::LocalSnapshot& current);
// --- "When positions differ": a newer remote kept out on this device -----------------------------
// <epub cache>/bosync_kept_<owner>_<document>.json, one per account and document (the latest kept
// event; a later one replaces it). False on an invalid id or I/O failure / when absent or damaged.
bool saveKept(const std::string& cachePath, const std::string& owner, const std::string& document,
              const PositionDifferencePolicy::Kept& kept);
bool loadKept(const std::string& cachePath, const std::string& owner, const std::string& document,
              PositionDifferencePolicy::Kept& out);
// State to display for this book now.
BookOrbitSyncState::State current(const std::string& cachePath, const std::string& document);
}  // namespace BookOrbitSyncStateStore
