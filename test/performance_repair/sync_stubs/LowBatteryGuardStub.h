#pragma once
// Host control of the src/util/LowBatteryGuard gates seen by ProgressSyncNetwork.
namespace LowBatteryGuardStub {
inline bool unattended = true;
inline bool critical = false;
inline int pollRequests = 0;
}  // namespace LowBatteryGuardStub
