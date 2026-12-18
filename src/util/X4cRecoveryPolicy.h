#pragma once

#include <cstdint>

// X4C early SD firmware recovery: the pure decisions behind main.cpp's x4cRecoveryHeld() /
// runX4cRecovery() and X4cRecoveryActivity. No Arduino, SD, settings or font dependency, so the
// production rules run unchanged in the host tests (test/x4c_recovery). See docs/x4c-sd-recovery.md.
namespace x4c_recovery {

// How this boot started (HalGPIO::WakeupReason, mapped by main.cpp).
enum class Wake : uint8_t { PowerButton, UsbPower, AfterFlash, Reset, Timer };

// A timer wake is the headless sync path and never shows UI. A deep-sleep button wake needs POWER
// and DOWN held together (a brief POWER tap with something pressing DOWN is not a request). Every
// reset or power-on -- USB plug, USB-JTAG/software/watchdog/panic/brown-out reset, battery
// connect -- needs DOWN alone, so a device stuck in a reset loop can still be caught. Never GPIO0
// (BTN_UP on the X4C): it is the ESP32-S3 download-mode strap.
inline bool wakeMayEnter(const Wake wake) { return wake != Wake::Timer; }
inline bool powerMustBeHeld(const Wake wake) { return wake == Wake::PowerButton; }

// The keys must stay held, continuously, this long from the first settled sample.
constexpr uint32_t HOLD_MS = 1000;

// Fed one debounced sample at a time. Normal as soon as a required key is not held (a normal boot
// pays one sample), Enter after HOLD_MS of continuous hold. The verdict is final once reached.
class HoldDetector {
 public:
  enum class Verdict : uint8_t { Pending, Enter, Normal };

  explicit HoldDetector(const Wake wake) : wake_(wake) {}

  Verdict feed(const uint32_t nowMs, const bool downHeld, const bool powerHeld) {
    if (verdict_ != Verdict::Pending) return verdict_;
    const bool held = downHeld && (!powerMustBeHeld(wake_) || powerHeld);
    if (!wakeMayEnter(wake_) || !held) return verdict_ = Verdict::Normal;
    if (!started_) {
      started_ = true;
      startMs_ = nowMs;
    }
    if (static_cast<uint32_t>(nowMs - startMs_) >= HOLD_MS) verdict_ = Verdict::Enter;
    return verdict_;
  }

 private:
  Wake wake_;
  Verdict verdict_ = Verdict::Pending;
  bool started_ = false;
  uint32_t startMs_ = 0;
};

// esp_ota_img_states_t of the running slot. The raw values are ESP-IDF's (main.cpp static_asserts
// them); Unknown = no otadata entry or a read error (a USB-flashed device has blank otadata).
enum class SlotState : uint8_t { Unknown, New, PendingVerify, Valid, Invalid, Aborted, Undefined };
constexpr uint32_t OTA_IMG_NEW = 0x0;
constexpr uint32_t OTA_IMG_PENDING_VERIFY = 0x1;
constexpr uint32_t OTA_IMG_VALID = 0x2;
constexpr uint32_t OTA_IMG_INVALID = 0x3;
constexpr uint32_t OTA_IMG_ABORTED = 0x4;
constexpr uint32_t OTA_IMG_UNDEFINED = 0xFFFFFFFFu;

inline SlotState slotStateFrom(const bool readOk, const uint32_t raw) {
  if (!readOk) return SlotState::Unknown;
  switch (raw) {
    case OTA_IMG_NEW: return SlotState::New;
    case OTA_IMG_PENDING_VERIFY: return SlotState::PendingVerify;
    case OTA_IMG_VALID: return SlotState::Valid;
    case OTA_IMG_INVALID: return SlotState::Invalid;
    case OTA_IMG_ABORTED: return SlotState::Aborted;
    case OTA_IMG_UNDEFINED: return SlotState::Undefined;
    default: return SlotState::Unknown;
  }
}

enum class Plan : uint8_t { InstallFromSd, RestartToRollBack, NoUpdateSlot };

// PENDING_VERIFY exists only under a rollback-capable bootloader, on the first boot of a new image:
// the update slot then holds the previous, known-good image -- the rollback target. Installing
// would erase it, so the only offer is a restart, which (with the slot still unconfirmed) makes the
// bootloader mark this image ABORTED and boot the previous one. Every other state installs into
// the next slot: a bootloader without rollback leaves a new image NEW and would never return to
// the previous slot on its own.
inline Plan planFor(const SlotState running, const bool hasUpdateSlot) {
  if (running == SlotState::PendingVerify) return Plan::RestartToRollBack;
  if (!hasUpdateSlot) return Plan::NoUpdateSlot;
  return Plan::InstallFromSd;
}

// The card is mounted only for an install (no SD access at all otherwise).
inline bool mountsCard(const Plan plan) { return plan == Plan::InstallFromSd; }

enum class Screen : uint8_t { Install, RollBack, NoUpdateSlot, NoCard };

inline Screen screenFor(const Plan plan, const bool cardMounted) {
  switch (plan) {
    case Plan::RestartToRollBack: return Screen::RollBack;
    case Plan::NoUpdateSlot: return Screen::NoUpdateSlot;
    case Plan::InstallFromSd: break;
  }
  return cardMounted ? Screen::Install : Screen::NoCard;
}

enum class Action : uint8_t { None, OpenPicker, Restart };

// The recovery screen's input rule. Nothing acts until every key has been seen released (the boot
// hold, or the key that closed the picker, never doubles as a choice). Then Confirm opens the SD
// picker only on the Install screen; on every other screen Confirm, like Back, restarts. There is
// no other exit: no Home, no sleep, no timer.
class Gate {
 public:
  explicit Gate(const Screen screen) : screen_(screen) {}

  Screen screen() const { return screen_; }

  // Back from the picker (cancelled, failed or declined -- never flashed): require a full release.
  void disarm() { armed_ = false; }

  Action step(const bool anyHeld, const bool confirmReleased, const bool backReleased) {
    if (!armed_) {
      if (!anyHeld) armed_ = true;
      return Action::None;  // the arming pass's own release edges are the old hold's
    }
    if (confirmReleased) return screen_ == Screen::Install ? Action::OpenPicker : Action::Restart;
    if (backReleased) return Action::Restart;
    return Action::None;
  }

 private:
  Screen screen_;
  bool armed_ = false;
};

}  // namespace x4c_recovery
