// X4C only: defer OTA image confirmation from Arduino's initArduino() to the end of a successful
// setup().
//
// Arduino core 3.3.x (cores/esp32/esp32-hal-misc.c), with CONFIG_APP_ROLLBACK_ENABLE (set in the
// prebuilt S3 libraries): initArduino() runs before setup() and, unless the weak
// verifyRollbackLater() returns true, calls verifyOta() (weak, default true) and immediately
// esp_ota_mark_app_valid_cancel_rollback() for a PENDING_VERIFY image. A new image that then
// crashes or hangs in setup() would already be confirmed, and a rollback-aware bootloader could
// never revert it. setup() (src/main.cpp) already confirms only a PENDING_VERIFY slot, and only
// when this boot is not reporting a panic; this strong definition makes that the only confirmation.
//
// State machine (ESP-IDF bootloader_utility.c, only when the bootloader on the device was built
// with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE): OtaBootSwitch::switchTo() writes the new slot as
// ESP_OTA_IMG_NEW -> next boot the bootloader marks it PENDING_VERIFY and boots it -> setup()
// confirms it VALID; if it is still PENDING_VERIFY at the next reset (crash, watchdog, deep sleep
// before setup() finished), the bootloader marks it ABORTED and boots the previous slot. A
// bootloader without rollback leaves the slot NEW and this hook changes nothing. Nothing here
// writes the bootloader, the partition table or eFuses.
//
// The weak default is a C symbol, so the override needs C linkage. The X3 image keeps the Arduino
// default (see docs/x4c-zh-tw-custom.md); scripts/release_x4c_zh_tw.py requires this symbol to be
// a strong text symbol in the X4C ELF.
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C

extern "C" bool verifyRollbackLater() { return true; }

#endif
