#pragma once

#include <BookOrbitSyncState.h>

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
// State to display for this book now.
BookOrbitSyncState::State current(const std::string& cachePath, const std::string& document);
}  // namespace BookOrbitSyncStateStore
