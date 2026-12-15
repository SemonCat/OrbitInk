#pragma once

#include <BookOrbitSyncState.h>

#include <string>

// SD adapter for BookOrbitSyncState: one small JSON per book at <epub cache>/bookorbit_sync.json,
// written temp+rename (AtomicFileReplace). Owner-scoped: a record of another account is ignored,
// never shown or reused. Firmware-only (derives the owner through BookOrbitCredentialStore).
namespace BookOrbitSyncStateStore {
// BookOrbitOwnerId hex of the configured account, empty when none.
std::string currentOwner();
bool load(const std::string& cachePath, BookOrbitSyncState::Record& out);
// Applies BookOrbitSyncState::shouldReplace against what is stored; false only on I/O failure.
bool save(const std::string& cachePath, const BookOrbitSyncState::Record& record);
// progress.bin as a snapshot (xpath left empty: sameLocal() then compares the event only).
BookOrbitSyncState::LocalSnapshot readLocal(const std::string& cachePath);
// State to display for this book now.
BookOrbitSyncState::State current(const std::string& cachePath, const std::string& document);
}  // namespace BookOrbitSyncStateStore
