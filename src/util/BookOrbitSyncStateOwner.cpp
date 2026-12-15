// Firmware-only half of BookOrbitSyncStateStore: the account fingerprint comes from the configured
// credentials. Kept apart so the store's persistence logic links into host tests unchanged.
#include <BookOrbitCredentialStore.h>
#include <BookOrbitOwnerId.h>

#include "BookOrbitSyncStateStore.h"

namespace BookOrbitSyncStateStore {
std::string currentOwner() {
  if (!BOOKORBIT_STORE.hasCredentials()) return {};
  return BookOrbitOwnerId::derive(BOOKORBIT_STORE.getBaseUrl(), BOOKORBIT_STORE.getUsername()).toHex();
}

ProgressRecord::Owner currentEventOwner() {
  ProgressRecord::Owner owner;
  owner.known = true;
  if (!BOOKORBIT_STORE.hasCredentials()) return owner;  // "no account configured"
  const auto id = BookOrbitOwnerId::derive(BOOKORBIT_STORE.getBaseUrl(), BOOKORBIT_STORE.getUsername());
  static_assert(sizeof(id.bytes) == ProgressRecord::OWNER_BYTES, "owner fingerprint size");
  for (size_t i = 0; i < ProgressRecord::OWNER_BYTES; ++i) owner.bytes[i] = id.bytes[i];
  return owner;
}
}  // namespace BookOrbitSyncStateStore
