#pragma once

#include <X3Battery.h>

#include <cinttypes>
#include <cstdio>

namespace BatteryDiagnostics {
constexpr size_t MAX_FILE_BYTES = 32 * 1024;
constexpr size_t LINE_BYTES = 768;
constexpr uint32_t POLL_MS = 1500;
constexpr uint32_t PERIOD_MS = 30000;
constexpr uint32_t WRITE_MS = 5000;
constexpr uint32_t RETRY_MS = 30000;
constexpr char CURRENT_PATH[] = "/.crosspoint/battery.log";
constexpr char PREVIOUS_PATH[] = "/.crosspoint/battery.1.log";

inline bool elapsed(uint32_t now, uint32_t previous, uint32_t interval) {
  return static_cast<uint32_t>(now - previous) >= interval;
}
inline bool needsRotation(size_t size, size_t length) {
  return size > MAX_FILE_BYTES || length > MAX_FILE_BYTES - size;
}

struct Record {
  X3Battery::Sample sample;
  uint16_t events = 0;
  int accepted = -1;
  int previous = -1;
  uint32_t boot = 0;
  uint32_t cycle = 0;
  int reset = 0;
  int wake = 0;
  uint64_t uptimeMs = 0;
  uint64_t epochSeconds = 0;
  bool timeKnown = false;
  uint32_t lost = 0;
  uint16_t lostEvents = 0;
  char firmware[32] = {};
};

inline int value(const X3Battery::Field& field) {
  // Preserve malformed raw SOC for forensics; failed transfers have no raw value.
  return field.valid() || field.error == X3Battery::InvalidSoc ? field.raw : -1;
}

inline size_t format(const Record& r, char* line, size_t size) {
  const auto& s = r.sample;
  const int current = s.current.valid() ? static_cast<int16_t>(s.current.raw) : 0;
  const int length = snprintf(
      line, size,
      "\nv=1 fw=%.31s boot=%08" PRIx32 " cycle=%" PRIu32 " reset=%d wake=%d up_ms=%" PRIu64
      " time_ok=%d epoch_s=%" PRIu64 " events=%u soc_raw=%d soc_err=%u accepted=%d prev=%d"
      " mv=%d mv_err=%u ma=%d ma_err=%u rm_mah=%d rm_err=%u fcc_mah=%d fcc_err=%u"
      " status=%d status_err=%u op=%d op_err=%u design_mah=%d design_err=%u"
      " usb_known=0 usb=-1 charge_inferred=%d lost=%" PRIu32 " lost_events=%u\n",
      r.firmware, r.boot, r.cycle, r.reset, r.wake, r.uptimeMs, r.timeKnown, r.epochSeconds, r.events,
      value(s.soc), s.soc.error, r.accepted, r.previous, value(s.voltage), s.voltage.error,
      current, s.current.error, value(s.remaining), s.remaining.error, value(s.full), s.full.error,
      value(s.status), s.status.error, value(s.operation), s.operation.error, value(s.design), s.design.error,
      s.current.valid() ? (current > 0 ? 1 : 0) : -1, r.lost, r.lostEvents);
  return length > 0 && static_cast<size_t>(length) < size ? static_cast<size_t>(length) : 0;
}

// One pending snapshot; critical evidence replaces routine context. Equal
// priority retains the first snapshot. Suppressed event bits/counts survive
// replacement; a later Sleep can never overwrite a Jump or SOC failure.
struct Pending {
  Record record;
  bool ready = false;
  static int priority(uint16_t events) {
    if (events & X3Battery::Jump) return 4;
    if (events & X3Battery::SocError) return 3;
    if (events & (X3Battery::SocRecovered | X3Battery::UsbChange | X3Battery::Capacity)) return 2;
    if (events & (X3Battery::Boot | X3Battery::Sleep)) return 1;
    return 0;
  }
  void offer(const Record& next) {
    if (!ready) {
      record = next;
      ready = true;
      return;
    }
    const uint32_t lost = record.lost == UINT32_MAX ? UINT32_MAX : record.lost + 1;
    uint16_t lostEvents = record.lostEvents;
    if (priority(next.events) > priority(record.events)) {
      lostEvents |= record.events;
      record = next;
    } else {
      lostEvents |= next.events;
    }
    record.lost = lost;
    record.lostEvents = lostEvents;
  }
};
}  // namespace BatteryDiagnostics
