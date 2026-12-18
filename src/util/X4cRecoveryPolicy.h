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
// them). Unknown = the read failed (no otadata entry -- e.g. a USB flash with blank otadata --, a
// factory partition, a read error) or a value ESP-IDF does not define.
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

// What the partition table and otadata say, read once by main.cpp before anything is shown.
struct Slots {
  bool runningKnown = false;        // esp_ota_get_running_partition() != nullptr
  bool distinctUpdateSlot = false;  // a next OTA app slot exists and is not the running one
  SlotState running = SlotState::Unknown;
};

enum class Plan : uint8_t {
  Install,             // VALID: a confirmed image; installing replaces the other slot
  InstallNoRollback,   // NEW / UNDEFINED: a loader without rollback; replaces the other slot, no way back
  RestartMayRollBack,  // PENDING_VERIFY: never write; a restart may (not will) return to the other slot
  Refuse,              // anything not positively known: restart only, no SD access, no flash write
};

// Fail closed: only a known running slot, a distinct update slot and a recognised, healthy otadata
// state may install. PENDING_VERIFY (first boot of an unconfirmed image under a rollback-capable
// bootloader) never installs, because the other slot is the rollback target; it is offered a plain
// restart and nothing is promised about that slot's contents. INVALID / ABORTED running, unreadable
// or unrecognised state, no running slot, or no distinct update slot: no write at all.
inline Plan planFor(const Slots& s) {
  if (!s.runningKnown) return Plan::Refuse;
  switch (s.running) {
    case SlotState::PendingVerify: return Plan::RestartMayRollBack;
    case SlotState::Valid: return s.distinctUpdateSlot ? Plan::Install : Plan::Refuse;
    case SlotState::New:
    case SlotState::Undefined: return s.distinctUpdateSlot ? Plan::InstallNoRollback : Plan::Refuse;
    case SlotState::Invalid:
    case SlotState::Aborted:
    case SlotState::Unknown: break;
  }
  return Plan::Refuse;
}

inline bool installs(const Plan plan) { return plan == Plan::Install || plan == Plan::InstallNoRollback; }

// The card is mounted only for an install (no SD access at all otherwise).
inline bool mountsCard(const Plan plan) { return installs(plan); }

enum class Screen : uint8_t { Install, InstallNoRollback, PendingRestart, Refused, NoCard };

inline Screen screenFor(const Plan plan, const bool cardMounted) {
  switch (plan) {
    case Plan::RestartMayRollBack: return Screen::PendingRestart;
    case Plan::Refuse: return Screen::Refused;
    case Plan::Install: return cardMounted ? Screen::Install : Screen::NoCard;
    case Plan::InstallNoRollback: return cardMounted ? Screen::InstallNoRollback : Screen::NoCard;
  }
  return Screen::Refused;
}

// Only these two screens can open the SD picker (and so ever reach a flash write).
inline bool screenInstalls(const Screen screen) {
  return screen == Screen::Install || screen == Screen::InstallNoRollback;
}

// Recovery's bounded idle sleep, across its own screen and everything stacked on it (picker,
// validation error, confirmation). Only a real input edge, a busy activity (validating/writing) or
// a pass long enough to have been synchronous work re-bases the idle clock; a key that stays held
// -- a jammed DOWN -- produces no edges and so cannot keep the device awake. Sleep is never due
// while a render is pending or running, nor while POWER is held (the SDK waits for its release
// before arming the POWER wake, and recovery would sit unresponsive in that wait).
constexpr uint32_t IDLE_SLEEP_MS = 2u * 60u * 1000u;
constexpr uint32_t LONG_PASS_MS = 500;

class IdleSleep {
 public:
  struct Pass {
    uint32_t startMs = 0;    // millis() before this pass's gpio.update()
    uint32_t endMs = 0;      // millis() after its activityManager.loop()
    bool inputEdge = false;  // any press or release edge this pass
    bool busy = false;       // the activity prevents sleep (image validation or flash write)
    bool settled = false;    // no screen change or render pending or running
    bool powerHeld = false;
  };

  explicit IdleSleep(const uint32_t nowMs) : lastActivityMs_(nowMs) {}

  bool due(const Pass& p) {
    if (p.inputEdge || p.busy || static_cast<uint32_t>(p.endMs - p.startMs) >= LONG_PASS_MS) {
      lastActivityMs_ = p.endMs;
      return false;
    }
    if (!p.settled || p.powerHeld) return false;  // deferred, not re-based
    return static_cast<uint32_t>(p.endMs - lastActivityMs_) >= IDLE_SLEEP_MS;
  }

 private:
  uint32_t lastActivityMs_;
};

enum class Action : uint8_t { None, OpenPicker, Restart };

// The recovery screen's input rule. Nothing acts until every key has been seen released (the boot
// hold, or the key that closed the picker, never doubles as a choice). Then Confirm opens the SD
// picker only on an install screen; on every other screen Confirm, like Back, restarts. The only
// other exit is IdleSleep: no Home, no timer.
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
    if (confirmReleased) return screenInstalls(screen_) ? Action::OpenPicker : Action::Restart;
    if (backReleased) return Action::Restart;
    return Action::None;
  }

 private:
  Screen screen_;
  bool armed_ = false;
};

}  // namespace x4c_recovery
