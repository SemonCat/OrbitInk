#pragma once
#include <array>
#include <cassert>
#include <cstdint>
#include <vector>
#include "activities/RenderLock.h"

struct FakeWire {
  std::array<uint16_t, 256> registers{};
  std::array<uint8_t, 256> errors{};
  std::array<int, 256> lengths{};
  std::vector<uint8_t> reads;
  int pointerWrites = 0;
  bool requireLock = false;
  uint8_t reg = 0;
  int index = 0;
  FakeWire() { lengths.fill(2); }
  bool begin(int, int, unsigned) { return true; }
  void beginTransmission(uint8_t addr) {
    assert(addr == 0x55);
    if (requireLock) assert(RenderLock::held);
    pointerWrites = 0;
  }
  void write(uint8_t value) { reg = value; ++pointerWrites; }
  uint8_t endTransmission(bool stop) {
    assert(!stop && pointerWrites == 1);  // No payload/config/command writes
    return errors[reg];
  }
  int requestFrom(uint8_t, uint8_t length, uint8_t stop) {
    assert(length == 2 && stop);
    reads.push_back(reg);
    index = 0;
    return lengths[reg];
  }
  int available() const { return index < lengths[reg]; }
  int read() {
    if (!available()) return -1;
    return (registers[reg] >> (8 * index++)) & 255;
  }
};
inline FakeWire Wire;
