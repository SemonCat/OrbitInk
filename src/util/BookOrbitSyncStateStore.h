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
// State to display for this book now.
BookOrbitSyncState::State current(const std::string& cachePath, const std::string& document);
}  // namespace BookOrbitSyncStateStore
