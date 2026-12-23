#pragma once

#include <Arduino.h>
#include <InputManager.h>

// Display SPI pins (custom pins for XteinkX4, not hardware SPI defaults)
#define EPD_SCLK 8   // SPI Clock
#define EPD_MOSI 10  // SPI MOSI (Master Out Slave In)
#define EPD_CS 21    // Chip Select
#define EPD_DC 4     // Data/Command
#define EPD_RST 5    // Reset
#define EPD_BUSY 6   // Busy

#define SPI_MISO 7  // SPI MISO, shared between SD card and display (Master In Slave Out)

#define BAT_GPIO0 0  // Battery voltage

#define UART0_RXD 20  // Used for USB connection detection

// Xteink X3 Hardware
#define X3_I2C_SDA 20
#define X3_I2C_SCL 0
#define X3_I2C_FREQ 400000

// TI BQ27220 Fuel gauge I2C
#define I2C_ADDR_BQ27220 0x55  // Fuel gauge I2C address
#define BQ27220_SOC_REG 0x2C   // StateOfCharge() command code (%)
#define BQ27220_CUR_REG 0x0C   // Current() command code (signed mA)
#define BQ27220_VOLT_REG 0x08  // Voltage() command code (mV)

// Analog DS3231 RTC I2C
#define I2C_ADDR_DS3231 0x68  // RTC I2C address
#define DS3231_SEC_REG 0x00   // Seconds command code (BCD)

// QST QMI8658 IMU I2C
#define I2C_ADDR_QMI8658 0x6B        // IMU I2C address
#define I2C_ADDR_QMI8658_ALT 0x6A    // IMU I2C fallback address
#define QMI8658_WHO_AM_I_REG 0x00    // WHO_AM_I command code
#define QMI8658_WHO_AM_I_VALUE 0x05  // WHO_AM_I expected value

class HalGPIO {
#if CROSSPOINT_EMULATED == 0
  InputManager inputMgr;
#endif

  bool lastUsbConnected = false;
  bool usbStateChanged = false;

 public:
  enum class DeviceType : uint8_t { X4, X3 };

 private:
  DeviceType _deviceType = DeviceType::X4;

 public:
  HalGPIO() = default;

  // Inline device type helpers for cleaner downstream checks.
  // X4C build: the X3 is not a possible runtime device, so every X3-only path (BQ27220 gauge
  // reads/writes, low-battery guard, capacity loader, timer re-arm) folds away at compile time.
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  static constexpr bool deviceIsX3() { return false; }
  static constexpr bool deviceIsX4() { return false; }
#else
  inline bool deviceIsX3() const { return _deviceType == DeviceType::X3; }
  inline bool deviceIsX4() const { return _deviceType == DeviceType::X4; }
#endif
  // App code uses src/util/DeviceTarget.h (the simulator's HalGPIO has none of the X4C members).
  bool isXteinkDevice() const;

  // Start button GPIO and setup SPI for screen and SD card
  void begin();

  // Button input methods
  void update();
  bool isPressed(uint8_t buttonIndex) const;
  bool wasPressed(uint8_t buttonIndex) const;
  bool wasAnyPressed() const;
  bool wasReleased(uint8_t buttonIndex) const;
  bool wasAnyReleased() const;
  // True while a raw button-state change is still inside the debounce window (has not yet
  // committed to currentState). Lets a caller polling at a slow idle cadence re-poll quickly
  // instead of missing a press shorter than the poll period -- see main.cpp's idle-power loop.
  bool isDebouncePending() const;
  unsigned long getHeldTime() const;
  unsigned long getPowerButtonHeldTime() const;
  bool hasTouch() const;
  bool wasTouchTap(float& nx, float& ny) const;
  bool wasTouchDown(float& nx, float& ny) const;
  bool isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const;
  bool isTouchHeldAt(float& nx, float& ny) const;
  unsigned long lastTouchHeldMs() const;
  bool wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const;
  bool wasTouchActivity() const;
  void setSharedConfirmPowerShortPressEmitsPower(bool enabled);

  // Verify power button was held long enough after wakeup.
  // Returns true if verification succeeded, false if device should return to sleep.
  // Should only be called when wakeup reason is PowerButton.
  bool verifyPowerButtonWakeup(uint16_t requiredDurationMs, bool shortPressAllowed);

  // Check if USB is connected
  bool isUsbConnected() const;

  // Returns true once per edge (plug or unplug) since the last update()
  bool wasUsbStateChanged() const;

  enum class WakeupReason { PowerButton, AfterFlash, AfterUSBPower, Other, Timer };

  WakeupReason getWakeupReason() const;
  // True only for a power-button wake from this firmware's own deep sleep (reset DEEPSLEEP, GPIO or
  // EXT1 wake; wakeup_policy::deepSleepButtonWake()). A cold power-on, flash, USB, timer or unknown
  // reset is false. Raw reset/wake reads, no I/O.
  bool isDeepSleepButtonWake() const;

  // The boot keys as the hardware reads them right now, before any debounce: both Xteink ADC ladder
  // readings (InputManager::readButtonAdc(), -1 when unavailable) and the power pin. C3 Xteink
  // ADC-ladder boards only (the X3 boot-key settle, src/util/WakeChordSettle.h); false elsewhere,
  // with the fields left at -1 / false.
  struct BootKeyRaw {
    int ladder1 = -1;    // Back / Confirm / Left / Right
    int ladder2 = -1;    // Up / Down
    bool power = false;  // the power pin at its active level
  };
  bool readBootKeyRaw(BootKeyRaw& out);
  // update(), with the SDK's own sample bracketed by readBootKeyRaw() just before and just after it
  // (before the USB check), so a boot key down at that sample is in at least one raw reading. Returns
  // readBootKeyRaw()'s result (both readings).
  bool updateBracketed(BootKeyRaw& before, BootKeyRaw& after);

  // Button indices
  static constexpr uint8_t BTN_BACK = 0;
  static constexpr uint8_t BTN_CONFIRM = 1;
  static constexpr uint8_t BTN_LEFT = 2;
  static constexpr uint8_t BTN_RIGHT = 3;
  static constexpr uint8_t BTN_UP = 4;
  static constexpr uint8_t BTN_DOWN = 5;
  static constexpr uint8_t BTN_POWER = 6;
};

extern HalGPIO gpio;
