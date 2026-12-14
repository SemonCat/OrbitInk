#include "LowBatteryGuard.h"
#include "LowBatteryGuardStub.h"

namespace LowBatteryGuard {
bool checkAtBoot() { return LowBatteryGuardStub::critical; }
void recheck(bool) {}
void poll() {}
void pollSoon() { ++LowBatteryGuardStub::pollRequests; }
bool unattendedAllowed() { return LowBatteryGuardStub::unattended; }
bool critical() { return LowBatteryGuardStub::critical; }
bool warning() { return !LowBatteryGuardStub::unattended; }
}  // namespace LowBatteryGuard
