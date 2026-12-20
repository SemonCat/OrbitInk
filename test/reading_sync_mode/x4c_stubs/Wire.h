#pragma once
#include <map>
#include "I2cBusLock.h"
#include "X4cStubLog.h"
// One CW2017 on the bus. Each transaction's written bytes are recorded: a read sends exactly one
// (the register pointer); a register write would send two.
struct HostWire {
  std::map<uint8_t, uint8_t> registers;
  bool nack = false;
  uint8_t address = 0;
  std::vector<uint8_t> pending;
  std::vector<std::vector<uint8_t>> transactions;
  int unlockedTransfers = 0;
  int8_t pointer = -1;
  void beginTransmission(uint8_t addr) {
    address = addr;
    pending.clear();
  }
  size_t write(uint8_t b) {
    pending.push_back(b);
    return 1;
  }
  uint8_t endTransmission(bool = true) {
    if (freeink::I2cBusLock::depth == 0) ++unlockedTransfers;
    transactions.push_back(pending);
    pointer = pending.empty() ? -1 : pending[0];
    x4cEvents.push_back({"i2cWrite", address, static_cast<int>(pending.size())});
    return nack || address != 0x63 ? 2 : 0;
  }
  uint8_t requestFrom(uint8_t addr, uint8_t qty, uint8_t) {
    if (freeink::I2cBusLock::depth == 0) ++unlockedTransfers;
    if (nack || addr != 0x63 || pointer < 0 || !registers.count(static_cast<uint8_t>(pointer))) return 0;
    return qty;
  }
  int read() { return registers[static_cast<uint8_t>(pointer)]; }
};
inline HostWire Wire;
