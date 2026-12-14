#pragma once
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "activities/RenderLock.h"
#include "esp_timer.h"

// Just enough of the X3's BQ27220, after the model in Free-Ink/freeink-sdk #132
// (c664d9d): keys, CONFIG UPDATE, and Data Memory blocks that only take a write
// in CONFIG UPDATE with FULL ACCESS and the right checksum. Like the X3's gauge,
// it ignores keys sent less than 1.5 s apart, drops a second key sent 4 s or more
// after the first, moves MACData() to the next block when MACDataSum() is read,
// and misses a block select sent right after a block write. FullChargeCapacity()
// copies Learned FCC at each reinit (fccLag ms later; missReinits reinits are
// lost, as in the X3's 650/3000 partial load). CFGUPDATE can show up to cfgDelay
// ms after ENTER_CFG_UPDATE (TRM 2.2.21); an exit before then is ignored.
// OperationStatus() shows INITCOMP from initAt on (a gauge reset with the cell
// reports placeholders before that). transientRead injects one odd FCC read.
constexpr uint16_t DM_BASE = 0x9280;
constexpr uint16_t DM_FCC = 0x929D;
constexpr uint16_t DM_DC = 0x929F;

struct FakeGauge {
  uint8_t sec = 3;  // SEC[1:0]: 3 sealed, 2 unsealed, 1 full access
  bool cfg = false;
  int refuse = -1;          // index of the transaction the bus refuses
  bool dead = false;        // every transaction refused
  bool ignoreExit = false;  // CFGUPDATE never clears
  bool ignoreSeal = false;
  bool requireLock = false;
  uint32_t cfgDelay = 0;
  bool entering = false;
  uint32_t enterAt = 0;
  int reinits = 0;
  int missReinits = 0;
  uint32_t fccLag = 0;
  uint32_t fccAt = 0;
  uint16_t fccNext = 0;
  uint32_t initAt = 0;
  int fccReads = 0;      // FullChargeCapacity() reads so far
  int transientRead = 0;  // that read (1-based) returns transientFcc once
  uint16_t transientFcc = 0;
  uint16_t fcc = 3000;  // FullChargeCapacity()
  std::array<uint16_t, 256> registers{};
  std::vector<std::string> log;
  std::array<uint8_t, 0x100> dm{};  // from DM_BASE
  uint16_t mac = 0;
  uint16_t staged = 0;
  uint16_t lastKey = 0;
  uint32_t lastKeyAt = 0;
  uint32_t committedAt = 0;

  FakeGauge() {
    for (size_t i = 0; i < dm.size(); ++i) dm[i] = static_cast<uint8_t>(i * 37 + 11);
    set(DM_FCC, 3000);
    set(DM_DC, 3000);
  }
  void set(uint16_t address, uint16_t value) {
    dm.at(address - DM_BASE) = value >> 8;
    dm.at(address - DM_BASE + 1) = value & 0xFF;
  }
  uint16_t get(uint16_t address) const { return dm.at(address - DM_BASE) << 8 | dm.at(address - DM_BASE + 1); }
  uint8_t sum(uint8_t first, uint8_t second) const {
    unsigned total = (mac & 0xFF) + (mac >> 8) + first + second;
    for (int i = 2; i < 32; ++i) total += dm.at(mac - DM_BASE + i);
    return static_cast<uint8_t>(255 - total);
  }
  bool keyFollows(uint16_t first, uint16_t second, uint16_t word) const {
    const uint32_t gap = testMillis - lastKeyAt;
    return word == second && lastKey == first && gap >= 1500 && gap < 4000;
  }
  int writes() const {
    int count = 0;
    for (const auto& entry : log) count += entry[0] == 'W';
    return count;
  }

  bool write(uint8_t reg, uint16_t word) {
    if (!record("W" + hex(reg) + "=" + hex(word, 4))) return false;
    if (reg == 0x00) {
      if (sec == 3 && keyFollows(0x0414, 0x3672, word)) sec = 2;
      if (sec == 2 && keyFollows(0xFFFF, 0xFFFF, word)) sec = 1;
      if (word == 0x0090 && sec == 1 && !cfg) {
        entering = true;
        enterAt = testMillis + cfgDelay;
        tick();
      }
      if (word == 0x0091 && cfg && !ignoreExit) {
        if (missReinits > 0) {
          --missReinits;
        } else {
          ++reinits;
          fccNext = get(DM_FCC);
          fccAt = testMillis + fccLag;
        }
      }
      if ((word == 0x0091 || word == 0x0092) && !ignoreExit) cfg = false;
      if (word == 0x0030 && !ignoreSeal) sec = 3;
      lastKey = word;
      lastKeyAt = testMillis;
    }
    if (reg == 0x3E && testMillis - committedAt >= 100) mac = word;
    if (reg == 0x40) staged = word;
    if (reg == 0x60 && cfg && sec == 1 && word == (0x2400 | sum(staged & 0xFF, staged >> 8))) {
      dm.at(mac - DM_BASE) = staged & 0xFF;
      dm.at(mac - DM_BASE + 1) = staged >> 8;
      committedAt = testMillis;
    }
    return true;
  }

  bool read(uint8_t reg, uint16_t& word) {
    if (!record("R" + hex(reg))) return false;
    word = registers[reg];
    if (reg == 0x3A) word = static_cast<uint16_t>((cfg ? 0x0400 : 0) | (testMillis >= initAt ? 0x20 : 0) | sec << 1);
    if (reg == 0x3C) word = get(DM_DC);
    if (reg == 0x12) word = ++fccReads == transientRead ? transientFcc : fcc;
    if (reg == 0x40) word = static_cast<uint16_t>(dm.at(mac - DM_BASE) | dm.at(mac - DM_BASE + 1) << 8);
    if (reg == 0x60) {
      word = static_cast<uint16_t>(0x2400 | sum(dm.at(mac - DM_BASE), dm.at(mac - DM_BASE + 1)));
      mac += 32;
    }
    return true;
  }

 private:
  static std::string hex(unsigned value, int digits = 2) {
    char text[8];
    std::snprintf(text, sizeof(text), "%0*X", digits, value);
    return text;
  }
  void tick() {
    if (fccNext && testMillis >= fccAt) {
      fcc = fccNext;
      fccNext = 0;
    }
    if (entering && testMillis >= enterAt) {
      cfg = true;
      entering = false;
    }
  }
  bool record(const std::string& entry) {
    if (requireLock) assert(RenderLock::held);
    tick();
    const bool ok = !dead && static_cast<int>(log.size()) != refuse;
    log.push_back(entry + (ok ? "" : "!"));
    return ok;
  }
};
inline FakeGauge gauge;

struct FakeWire {
  std::vector<uint8_t> tx;
  uint8_t rx[2] = {};
  int rxLength = 0, rxPos = 0;
  bool begin(int, int, unsigned) { return true; }
  void beginTransmission(uint8_t addr) {
    assert(addr == 0x55);
    tx.clear();
  }
  void write(uint8_t value) { tx.push_back(value); }
  uint8_t endTransmission(bool stop) {
    if (!stop && tx.size() == 1) return 0;  // register pointer for a read
    assert(stop && tx.size() == 3);         // one transaction per word
    return gauge.write(tx[0], static_cast<uint16_t>(tx[1] | tx[2] << 8)) ? 0 : 2;
  }
  int requestFrom(uint8_t, uint8_t length, uint8_t stop) {
    assert(length == 2 && stop && tx.size() == 1);
    uint16_t word = 0;
    rxPos = 0;
    rxLength = gauge.read(tx[0], word) ? 2 : 0;
    rx[0] = word & 0xFF;
    rx[1] = word >> 8;
    return rxLength;
  }
  int available() const { return rxPos < rxLength; }
  int read() { return available() ? rx[rxPos++] : -1; }
};
inline FakeWire Wire;
