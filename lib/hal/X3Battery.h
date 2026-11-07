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
  Boot = 1, Periodic = 2, Jump = 4, SocError = 8, SocRecovered = 16, UsbChange = 32, Sleep = 64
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
void publish(const State& state);
uint16_t percentage();  // Atomic cache only: safe in render contexts, no I/O.
}  // namespace X3Battery
