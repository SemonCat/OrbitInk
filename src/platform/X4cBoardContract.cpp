// Compile-time contract for the Xteink X4 Classic (X4C) target. Built only into
// [env:x4c_zh_tw_custom] (ORBITINK_TARGET_X4C). If the pinned SDK profile ever drifts from the
// hardware this port was written for, the build fails here instead of shipping a firmware that
// drives the wrong pins. Values: freeink-sdk f588436 (CrossPoint 2.1.0; the pins are unchanged from 5e94fe7)
// docs/xteink-x4c-support.md and the
// XTEINK_X4_CLASSIC profile in BoardConfig.h. None of this is a claim of verified hardware
// behaviour; it pins what the SDK profile says.
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C

#include <BoardConfig.h>
#include <soc/soc_caps.h>

namespace {
using namespace BoardConfig;
constexpr const BoardProfile& P = XTEINK_X4_CLASSIC;

static_assert(FREEINK_DEVICE_X4CLASSIC && !FREEINK_DEVICE_X3 && !FREEINK_DEVICE_X4 && !FREEINK_DEVICE_X4PRO,
              "X4C image must compile exactly one board profile");
static_assert(!FREEINK_MCU_C3 && FREEINK_MCU_S3, "X4C is an ESP32-S3 board; no C3 paths may compile");
// main.cpp calls BoardConfig::holdPowerRails() and (via getWakeupReason) BatteryMonitor before
// HalGPIO::begin() runs selectDevice(): both read ACTIVE, which starts as DEFAULT_DEVICE.
static_assert(DEFAULT_DEVICE.board == Board::XteinkX4Classic,
              "ACTIVE must already be the X4C profile before selectDevice() (GPIO1 latch, CW2017 bus)");
#if !defined(CONFIG_IDF_TARGET_ESP32S3)
#error "x4c_zh_tw_custom must be built for the ESP32-S3"
#endif

// No touchscreen, no frontlight (PWM or I2C).
static_assert(!FREEINK_CAP_TOUCH, "X4C has no touch controller");
static_assert(!FREEINK_CAP_FRONTLIGHT, "X4C has no frontlight");
static_assert(P.touch.controller == TouchController::None && P.touch.powerEnable == PIN_UNASSIGNED, "no touch");
static_assert(P.frontlight.gpio == PIN_UNASSIGNED && P.frontlight.gpioWarm == PIN_UNASSIGNED &&
                  !P.frontlight.viaPm1Pwm,
              "no PWM frontlight");
static_assert(P.i2cFrontlight.controller == I2cFrontlightController::None, "no I2C frontlight");

// GPIO1 is the master peripheral/panel rail: asserted by holdPowerRails() at boot and held HIGH
// through deep sleep by HalPowerManager::startDeepSleep(). Nothing else is a latch.
static_assert(P.power.latch0 == 1 && P.power.latch1 == PIN_UNASSIGNED, "GPIO1 is the only power latch");

// CW2017 gauge at 0x63 on SDA39/SCL38; GPIO21 charge STAT, active-high. Not the X3 BQ27220 (0x55).
static_assert(P.batteryGauge.gaugeType == GaugeType::Cw2017 && P.batteryGauge.gaugeAddr == 0x63, "CW2017 @0x63");
static_assert(P.batteryGauge.i2cSda == 39 && P.batteryGauge.i2cScl == 38, "gauge bus SDA39/SCL38");
static_assert(P.batteryAdc == PIN_UNASSIGNED, "battery is read from the gauge, not an ADC pin");
static_assert(P.batteryChargeStatus == 21 && P.batteryChargeStatusActiveHigh, "GPIO21 STAT active-high");
static_assert(FREEINK_BATTERY_I2C_GAUGE, "I2C gauge backend compiled");

// BM8563 (PCF8563-compatible) RTC at 0x51.
static_assert(FREEINK_CAP_RTC && P.sensors.rtcAddr == 0x51 && P.sensors.rtcType == RtcType::Pcf8563, "BM8563 RTC");

// Native 1-bit SDMMC: CLK41 CMD42 D0=40, GPIO6 active-low card power.
static_assert(FREEINK_SD_SDMMC, "SDMMC backend compiled");
static_assert(P.sdmmc.busWidth == 1 && P.sdmmc.clk == 41 && P.sdmmc.cmd == 42 && P.sdmmc.d0 == 40, "SDMMC pins");
static_assert(P.sd.powerEnable == 6 && !P.sd.powerActiveHigh, "GPIO6 active-low SD power");

// Seven discrete active-low keys (six navigation + power): back9 confirm8 left5 right2 up0 down7 power3.
// GPIO4 is a plain input in the stock image, not a key (role pending in the SDK doc).
static_assert(P.inputStyle == InputStyle::DigitalButtons, "GPIO buttons, not an ADC ladder");
static_assert(P.input.back == 9 && P.input.confirm == 8 && P.input.left == 5 && P.input.right == 2 &&
                  P.input.up == 0 && P.input.down == 7 && P.input.power == 3 && !P.input.powerActiveHigh,
              "X4C key map");
static_assert(SOC_PM_SUPPORT_EXT1_WAKEUP, "power-key wake uses RTC ext1 on the S3");

// 800x480 panel on SCLK12 MOSI11 CS13 DC14 RST10 BUSY18; controller auto-detected at boot.
static_assert(P.displayWidth == 800 && P.displayHeight == 480, "800x480 panel");
static_assert(P.display.sclk == 12 && P.display.mosi == 11 && P.display.cs == 13 && P.display.dc == 14 &&
                  P.display.rst == 10 && P.display.busy == 18,
              "display SPI pins");
}  // namespace

#endif
