#pragma once

#include <cstdint>

// X3-only, read-only BQ27220 telemetry. Kept in the application HAL so the
// pinned SDK and its other battery backends are unchanged.
namespace X3Battery {
enum Error : uint8_t { Ok = 0, ShortRead = 6, InvalidSoc = 7, BusUnavailable = 8 };
struct Field {
  uint16_t raw = 0;
  uint8_t error = BusUnavailable;  // 1..5 are Wire endTransmission() errors
  bool valid() const { return error == Ok; }
};
struct Sample {
  Field soc, voltage, current, remaining, full, status, operation, design;
};

inline Field checkedSoc(Field field) {
  if (field.valid() && field.raw > 100) field.error = InvalidSoc;
  return field;
}

enum Event : uint16_t {
  Boot = 1, Periodic = 2, Jump = 4, SocError = 8, SocRecovered = 16, UsbChange = 32, Sleep = 64, Capacity = 128
};

struct State {
  bool known = false;
  uint16_t accepted = 0;
  uint8_t previousError = BusUnavailable;
  bool observed = false;

  uint16_t observe(Field soc) {
    soc = checkedSoc(soc);
    uint16_t events = 0;
    if (soc.valid() && soc.raw <= 100) {
      const int delta = static_cast<int>(soc.raw) - accepted;
      if (known && (delta >= 20 || delta <= -20)) events |= Jump;
      if (observed && previousError != Ok) events |= SocRecovered;
      accepted = soc.raw;  // A valid 90 -> 4 must remain 4, including zero.
      known = true;
    } else if (!observed || previousError != soc.error) {
      events |= SocError;
    }
    previousError = soc.error;
    observed = true;
    return events;
  }
};

// Only main/setup may call these, while holding RenderLock once rendering is
// running. Wire's repeated-start lock ends at requestFrom(), before buffer
// consumption; excluding the renderer also excludes its RTC/USB Wire users.
Field readSoc();
void readDetails(Sample& sample);
Field readRegister(uint8_t reg);  // one standard read command (register pointer only)
void publish(const State& state);
uint16_t percentage();  // Atomic cache only: safe in render contexts, no I/O.

// The X3's only gauge writes. Loads the 650 mAh cell into BQ27220 RAM Data
// Memory (Learned FCC and Design Capacity only) when Design Capacity reads TI's
// 3000 mAh default, or when FullChargeCapacity() reads more than a quarter above
// 650; other values, including a learned 522, are left alone. Same caller rules
// as above. step() does one short step per call and returns Pending until
// finished. Every Loaded, from step(), close() or recover(), means two agreeing
// readbacks of 650 mAh design and a sane FCC, each sealed and out of CONFIG
// UPDATE. A load that leaves design 650 with FCC still too high (a missed
// Learned FCC or reinit) is retried in the same boot, exiting with reinit; an
// FCC that reads sane during the retry gap is re-verified, never trusted from
// one read. Loads and re-verifications together are at most MAX_ATTEMPTS.
class CapacityLoader {
 public:
  enum Outcome : uint8_t { Pending, Unchanged, Loaded, Failed };
  static constexpr uint8_t MAX_ATTEMPTS = 3;
  static constexpr uint32_t RETRY_GAP_MS = 5000;
  // writesAllowed false (low battery): no load starts, and one in progress
  // closes before writing any Data Memory.
  Outcome step(uint32_t now, bool writesAllowed = true);
  // Before deep sleep: leaves CONFIG UPDATE, then seals, bounded to about 7 s.
  // No I/O unless active(), so it never starts a load.
  Outcome close();
  // Boot, including timer wakes: only exits and seals a gauge an interrupted
  // load left in CONFIG UPDATE or FULL ACCESS (Design Capacity 3000 or 650); no
  // I/O beyond two reads otherwise, UNSEALED included. Never sends keys or data.
  // Pending when
  // there was nothing to recover,
  // Unchanged when closed but 650 mAh not yet loaded (step() then retries).
  Outcome recover();
  bool active() const { return at_ > Check && at_ < Verify; }
  // A load was made and its sealed readback is under way or waiting to retry:
  // closed and sealed, but no outcome yet (sleep reports it as interrupted).
  bool verifying() const { return at_ == Verify || (at_ == Check && attempts_ > 0); }
  uint8_t attempts() const { return attempts_; }  // loads plus gap re-verifications

 private:
  enum Stage : uint8_t {
    Check = 0, Keys = 1, LearnedFcc = 6, Design = 7, Exit = 8, Seal = 9, Verify = 10, Done = 11
  };
  void next(uint8_t stage, uint32_t now, uint32_t gap);
  Outcome closeStep(uint32_t now);
  Outcome settle();
  Outcome drain();
  Outcome verifyStep(uint32_t now);
  Outcome finish(Outcome outcome);
  uint8_t at_ = Check;  // Keys..Keys+4 send unseal, full access and ENTER_CFG_UPDATE
  bool wrote_ = false;
  bool staleFcc_ = false;     // design already 650, FCC too high: exit with reinit
  bool unconfirmed_ = false;  // ENTER_CFG_UPDATE sent, CFGUPDATE not yet seen set
  uint8_t tries_ = 0;
  uint8_t attempts_ = 0;
  uint16_t agreed_ = 0;  // FCC of the previous good readback
  uint32_t due_ = 0;
  uint32_t since_ = 0;
  Outcome outcome_ = Pending;
};
}  // namespace X3Battery
