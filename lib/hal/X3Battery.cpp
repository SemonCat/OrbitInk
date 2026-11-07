#include "X3Battery.h"

#include <BoardConfig.h>

#include <atomic>

#if FREEINK_MCU_C3
#include <Wire.h>
#endif

namespace X3Battery {
namespace {
std::atomic<uint16_t> cachedPercentage{0};

Field readWord([[maybe_unused]] uint8_t reg) {
  Field result;
#if FREEINK_MCU_C3
  if (BoardConfig::ACTIVE.board != BoardConfig::Board::XteinkX3) return result;
  const auto& gauge = BoardConfig::ACTIVE.batteryGauge;
  // Initialization runs on main before rendering starts. Subsequent begin()
  // calls on this already initialized bus are avoided.
  static const bool ready = Wire.begin(gauge.i2cSda, gauge.i2cScl, gauge.i2cHz);
  if (!ready) return result;
  Wire.beginTransmission(gauge.gaugeAddr);
  Wire.write(reg);  // Register pointer only, never a gauge command/data write.
  result.error = Wire.endTransmission(false);
  if (result.error != Ok) return result;
  if (Wire.requestFrom(gauge.gaugeAddr, static_cast<uint8_t>(2), static_cast<uint8_t>(true)) != 2) {
    while (Wire.available()) Wire.read();
    result.error = ShortRead;
    return result;
  }
  const int lo = Wire.read();
  const int hi = Wire.read();
  if (lo < 0 || hi < 0) {
    result.error = ShortRead;
    return result;
  }
  result.raw = static_cast<uint16_t>(lo | (hi << 8));
#endif
  return result;
}
}  // namespace

Field readSoc() { return checkedSoc(readWord(0x2C)); }

void readDetails(Sample& sample) {
  // TI SLUUBD4, sections 2.6-2.10, 2.27-2.28 (standard read commands).
  sample.voltage = readWord(0x08);    // unsigned mV
  sample.current = readWord(0x0C);    // signed mA, positive into battery
  sample.remaining = readWord(0x10);  // unsigned mAh
  sample.full = readWord(0x12);       // unsigned mAh
  sample.status = readWord(0x0A);     // BatteryStatus, raw bits
  sample.operation = readWord(0x3A);  // OperationStatus, raw bits
  sample.design = readWord(0x3C);     // unsigned mAh
}

void publish(const State& state) {
  if (state.known) cachedPercentage.store(state.accepted, std::memory_order_relaxed);
}

uint16_t percentage() { return cachedPercentage.load(std::memory_order_relaxed); }
}  // namespace X3Battery
