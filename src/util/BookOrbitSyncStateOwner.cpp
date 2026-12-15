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
}  // namespace BookOrbitSyncStateStore
