// Host stand-in for the firmware owner derivation (BookOrbitOwnerId over the credential store).
#include <string>

#include "BookOrbitSyncStateStore.h"

std::string g_testBookOrbitOwner;

namespace BookOrbitSyncStateStore {
std::string currentOwner() { return g_testBookOrbitOwner; }
}  // namespace BookOrbitSyncStateStore
