#pragma once
#include <cstdint>
// The X4 Classic profile fields the timer-wake code reads (freeink-sdk-x4c XTEINK_X4_CLASSIC;
// src/platform/X4cBoardContract.cpp pins the same values).
namespace BoardConfig {
enum class GaugeType : uint8_t { Bq27220, Cw2017, Axp2101, Cw2015 };
struct HostProfile {
  struct { int8_t latch0 = 1, latch1 = -1; } power;
  struct { int8_t rst = 10, powerEnable = -1; } display;
  struct { int8_t powerEnable = 6; bool powerActiveHigh = false; } sd;
  struct { uint8_t gaugeAddr = 0x63; uint8_t i2cBus = 0; GaugeType gaugeType = GaugeType::Cw2017; } batteryGauge;
};
inline HostProfile ACTIVE;
}  // namespace BoardConfig
