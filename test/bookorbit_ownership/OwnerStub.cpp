// Host stand-in for the firmware account derivation (BookOrbitSyncStateOwner.cpp).
#include "BookOrbitSyncStateStore.h"

std::string g_owner;

namespace BookOrbitSyncStateStore {
std::string currentOwner() { return g_owner; }
ProgressRecord::Owner currentEventOwner() { return BookOrbitSyncState::ownerFromHex(g_owner); }
}  // namespace BookOrbitSyncStateStore
