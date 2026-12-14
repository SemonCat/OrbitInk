#include "LowBatteryGuard.h"
#include "LowBatteryGuardStub.h"

namespace LowBatteryGuard {
bool checkAtBoot() { return LowBatteryGuardStub::critical; }
void checkBeforeSleep() {}
void poll() {}
bool unattendedAllowed() { return LowBatteryGuardStub::unattended; }
bool critical() { return LowBatteryGuardStub::critical; }
bool warning() { return !LowBatteryGuardStub::unattended; }
}  // namespace LowBatteryGuard
