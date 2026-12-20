#pragma once
namespace freeink {
struct I2cBusLock {
  inline static int depth = 0, taken = 0;
  I2cBusLock() { ++depth; ++taken; }
  ~I2cBusLock() { --depth; }
};
}  // namespace freeink
