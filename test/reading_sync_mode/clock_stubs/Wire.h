#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>
// One I2C RTC at `device`: a register file with an auto-incrementing pointer, as the DS3231 and the
// PCF8563/BM8563 both behave. Any other address NACKs. Every transaction is counted.
struct TwoWire {
  uint8_t device = 0;
  std::map<uint8_t, uint8_t> regs;
  uint8_t address = 0;
  std::vector<uint8_t> pending;
  uint8_t pointer = 0;
  int transactions = 0;
  bool begin(int, int, uint32_t) { return true; }
  void beginTransmission(uint8_t addr) {
    address = addr;
    pending.clear();
  }
  size_t write(uint8_t b) {
    pending.push_back(b);
    return 1;
  }
  uint8_t endTransmission(bool = true) {
    ++transactions;
    if (address != device) return 2;
    if (!pending.empty()) {
      pointer = pending[0];
      for (size_t i = 1; i < pending.size(); ++i) regs[static_cast<uint8_t>(pointer + i - 1)] = pending[i];
    }
    return 0;
  }
  uint8_t requestFrom(uint8_t addr, uint8_t len, uint8_t) {
    ++transactions;
    return addr == device ? len : 0;
  }
  int read() { return regs[pointer++]; }
};
inline TwoWire Wire;
