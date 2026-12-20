#pragma once
namespace freeink {
struct I2cBusLock {
  I2cBusLock() {}  // user-provided, as the SDK's: a held lock is not an unused variable
};
}  // namespace freeink
