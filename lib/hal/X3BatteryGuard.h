#pragma once

#include <cstdint>

#include "X3Battery.h"

// X3-only low-battery guard. The policy below is pure and host-tested; the I/O
// functions at the end read the BQ27220 (read-only standard commands) and keep
// one assessment for the gates. See docs/x3-low-battery-guard.md.
namespace X3BatteryGuard {
// TI SLUUBD4: BatteryStatus() 0x0A and OperationStatus() 0x3A bits.
constexpr uint16_t FD = 0x8000;      // full discharge
constexpr uint16_t TDA = 0x0004;     // terminate discharge alarm
constexpr uint16_t SYSDWN = 0x0002;  // system shutdown requested
constexpr uint16_t INITCOMP = 0x0020;
constexpr uint16_t CFGUPDATE = 0x0400;
// Voltage backup for the flags, measured with INITCOMP set. On the reference X3
// TDA showed at 3586 mV and SYSDWN at 3033 mV idle, while 3 % under WiFi load
// read 3217 mV without SYSDWN. Leaving Low needs a complete reading at
// CLEAR_MV; charging current alone never clears it.
constexpr uint16_t CRITICAL_MV = 3100;
constexpr uint16_t LOW_MV = 3450;
constexpr uint16_t CLEAR_MV = 3550;
// A gauge reset with the cell (cold boot) reports a 3700 mV placeholder with
// INITCOMP clear; boot waits at most this long for INITCOMP.
constexpr uint32_t INIT_WAIT_MS = 2000;
constexpr uint32_t INIT_POLL_MS = 100;
constexpr uint8_t READ_ATTEMPTS = 3;
// Awake re-evaluation cadence; faster while the gauge cannot be trusted.
constexpr uint32_t AWAKE_POLL_MS = 15000;
// SYSDWN to FD took 12 s on the reference X3: Low, Critical or untrusted polls fast.
constexpr uint32_t ALERT_POLL_MS = 3000;
// Timer wakes with unreadable flags may keep a healthy cadence this many times in a row.
constexpr uint8_t MAX_BLIND_TIMER_WAKES = 2;

enum class Level : uint8_t { Unknown = 0, Normal = 1, Low = 2, Critical = 3 };

struct Reading {
  X3Battery::Field status, voltage, operation, current;
};

struct Assessment {
  Level level = Level::Unknown;
  bool trusted = false;   // this reading decided the level (see measure())
  bool charging = false;  // Current() into the battery; never a safety signal
};

// Op valid with INITCOMP clear: the gauge restarted with the cell (cold boot)
// and its 3700 mV and flags are placeholders. Nothing in it counts.
inline bool placeholder(const Reading& r) { return r.operation.valid() && !(r.operation.raw & INITCOMP); }

// Complete: initialized, outside CONFIG UPDATE, flags and voltage both read.
inline bool complete(const Reading& r) {
  return r.operation.valid() && (r.operation.raw & INITCOMP) && !(r.operation.raw & CFGUPDATE) &&
         r.status.valid() && r.voltage.valid() && r.voltage.raw != 0;
}

// What this reading alone says. Any real alarm flag or low voltage raises,
// even from a partial read; Normal needs a complete one. Unknown otherwise.
inline Level measure(const Reading& r) {
  if (placeholder(r)) return Level::Unknown;
  const bool flags = r.status.valid();
  const bool volts = r.voltage.valid() && r.voltage.raw != 0;
  if ((flags && (r.status.raw & (FD | SYSDWN))) || (volts && r.voltage.raw <= CRITICAL_MV)) return Level::Critical;
  if ((flags && (r.status.raw & TDA)) || (volts && r.voltage.raw <= LOW_MV)) return Level::Low;
  return complete(r) ? Level::Normal : Level::Unknown;
}

// An Unknown or partial reading never lowers the retained level (a partial one
// can only raise it); a complete one leaves Critical once SYSDWN/FD clear and
// voltage is above CRITICAL_MV, and leaves Low only with voltage back at
// CLEAR_MV. Charging current is not taken as a safe voltage.
inline Assessment assess(const Reading& r, Level retained) {
  const Level measured = measure(r);
  Assessment a;
  a.trusted = measured != Level::Unknown;
  a.charging = complete(r) && r.current.valid() && static_cast<int16_t>(r.current.raw) > 0;
  a.level = measured;
  if (!a.trusted) {
    a.level = retained;
  } else if (!complete(r) && measured < retained) {
    a.level = retained;
  } else if (measured == Level::Normal && retained >= Level::Low && r.voltage.raw < CLEAR_MV) {
    a.level = Level::Low;
  }
  return a;
}

// Automatic WiFi sync, timer wakes and their re-arm: only on a trusted Normal
// reading, which is always complete.
inline bool allowsUnattended(const Assessment& a) { return a.trusted && a.level == Level::Normal; }
// Gauge RAM configuration (capacity load): same rule.
inline bool allowsConfigWrites(const Assessment& a) { return allowsUnattended(a); }
// Go to sleep now, before heavy boot work or UI, charging or not: the charger
// keeps working in deep sleep and the button boots once SYSDWN/FD clear.
// Unknown never blocks, so a healthy device whose gauge is still initializing
// stays usable and is re-checked awake.
inline bool sleepsNow(const Assessment& a) { return a.level == Level::Critical; }
// Show the please-charge prompt and save progress early.
inline bool warns(const Assessment& a) { return a.level >= Level::Low && !a.charging; }
// A timer wake that could not read the gauge keeps a previously healthy cadence, bounded.
inline bool rearmsBlind(const Assessment& a, uint8_t blindWakes) {
  return !a.trusted && a.level == Level::Normal && blindWakes < MAX_BLIND_TIMER_WAKES;
}

// --- I/O (X3 only; other boards are always Normal and never touch the bus) ---
// Awake poll interval for the current assessment.
inline uint32_t pollInterval(const Assessment& a) {
  return a.trusted && a.level == Level::Normal ? AWAKE_POLL_MS : ALERT_POLL_MS;
}

// Main task, before rendering starts or under RenderLock, as X3Battery reads,
// and never while a CapacityLoader is active (its CONFIG UPDATE would read as
// Unknown). boot waits up to INIT_WAIT_MS for INITCOMP and first closes a gauge
// an interrupted load left in CONFIG UPDATE (CapacityLoader::recover(), no
// data), so a stale CONFIG UPDATE can never hold the guard Unknown.
Assessment check(bool boot);
Assessment current();  // last check(), or the retained level before the first
// startDeepSleep()'s timer: requested when allowed, else 0. Counts blind re-arms.
uint64_t gateTimer(uint64_t requestedMicros);
// What check(true)'s CONFIG UPDATE recovery returned this boot (Pending if none
// ran), once: BatteryDiagnostics::begin() logs it. RAM only, never across boots.
X3Battery::CapacityLoader::Outcome takeBootRecovery();
#ifdef X3_BATTERY_GUARD_HOST_TEST
void hostReset(bool powerOn);  // host tests: a new boot, RTC lost on power-on
#endif
}  // namespace X3BatteryGuard
