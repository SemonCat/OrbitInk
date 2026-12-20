#pragma once
#include <cstdint>
// The part of each SDK's BoardConfig its Rtc.cpp reads. The values are the active board's sensor
// tuple; QuietClockSdkTest checks them against the SDK's real BoardConfig.h text.
#define FREEINK_CAP_RTC 1
namespace BoardConfig {
#if QUIET_CLOCK_SDK_X4C
enum class RtcType : uint8_t { None, Pcf8563, Pcf85063, Ds3231, Rx8130 };
#else
enum class RtcType : uint8_t { None, Pcf8563, Ds3231 };
#endif
struct SensorsConfig {
  int8_t i2cSda;
  int8_t i2cScl;
  uint32_t i2cHz;
  uint8_t rtcAddr;
  uint8_t tempHumidityAddr;
  uint8_t imuAddr;
  uint8_t i2cBus = 0;
  RtcType rtcType = RtcType::None;
};
struct BoardProfile {
  SensorsConfig sensors;
};
#if QUIET_CLOCK_SDK_X4C
// XTEINK_X4_CLASSIC: BM8563 (PCF8563-compatible) at 0x51 on SDA39/SCL38.
inline BoardProfile ACTIVE = {{39, 38, 400000, 0x51, 0, 0x6B, 0, RtcType::Pcf8563}};
#else
// XTEINK_X3: DS3231 at 0x68 on SDA20/SCL0.
inline BoardProfile ACTIVE = {{20, 0, 400000, 0x68, 0, 0x6B, 0, RtcType::Ds3231}};
#endif
}  // namespace BoardConfig
