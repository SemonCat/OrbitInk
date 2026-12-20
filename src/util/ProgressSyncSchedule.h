#pragma once

#include <cstdint>

namespace ProgressSyncSchedule {

enum Interval : uint8_t {
  Off = 0,
  Minutes30 = 1,
  Hour1 = 2,
  Hours3 = 3,
  Hours6 = 4,
  Hours12 = 5,
  Hours24 = 6,
  IntervalCount
};

constexpr uint8_t DEFAULT_INTERVAL = Hour1;
constexpr uint64_t MICROS_PER_MINUTE = 60ULL * 1000ULL * 1000ULL;

// `present=false` is the upgrade path for settings written before this field existed. Invalid
// values, including values larger than uint8_t, deliberately recover to the communicated 1-hour
// default rather than clamping to a different valid choice.
constexpr uint8_t normalizeStored(uint64_t raw, bool present = true) {
  return present && raw < IntervalCount ? static_cast<uint8_t>(raw) : DEFAULT_INTERVAL;
}

constexpr uint64_t intervalMicros(uint8_t interval) {
  switch (interval) {
    case Off:
      return 0;
    case Minutes30:
      return 30ULL * MICROS_PER_MINUTE;
    case Hour1:
      return 60ULL * MICROS_PER_MINUTE;
    case Hours3:
      return 3ULL * 60ULL * MICROS_PER_MINUTE;
    case Hours6:
      return 6ULL * 60ULL * MICROS_PER_MINUTE;
    case Hours12:
      return 12ULL * 60ULL * MICROS_PER_MINUTE;
    case Hours24:
      return 24ULL * 60ULL * MICROS_PER_MINUTE;
    default:
      return 60ULL * MICROS_PER_MINUTE;
  }
}

// Provider bits match ProgressSyncRetry::Provider. BookOrbit (2) is the only provider this product
// schedules; bit 1 is the retired independent KOSync provider, never enabled, so a retry state an
// older build left behind for it is pruned instead of keeping the timer armed.
constexpr uint8_t enabledProviders(bool hasSavedWifi, bool hasTargetEpub, bool hasBookOrbitCredentials) {
  if (!hasSavedWifi || !hasTargetEpub) return 0;
  return hasBookOrbitCredentials ? 2 : 0;
}

// The Aggressive mode's cadence alone (one timer per sleep, whatever else is pending).
constexpr uint64_t sleepDelayMicros(uint8_t interval, uint8_t providers) {
  return providers == 0 ? 0 : intervalMicros(normalizeStored(interval));
}

static_assert(intervalMicros(Hours24) == 86400000000ULL, "24-hour interval must use uint64_t microseconds");

// --- Reading sync mode (Settings > System > 閱讀進度同步模式) ------------------------------------
// Every mode keeps the open, close and sleep-from-reader syncs and the manual "Sync Now"; reading
// itself stays offline. What differs is what may wake or connect beyond those events:
//   Saver      nothing: no timer, no network on a button resume.
//   Smart      a bounded retry (30 min, 2 h, 6 h) only while a local position failed to upload,
//              and one compare after the first page of a resume from a sleep of 15 minutes or more.
//   Aggressive Smart's resume compare plus the user's periodic cadence (one timer per sleep).
enum Mode : uint8_t { Saver = 0, Smart = 1, Aggressive = 2, ModeCount };
constexpr uint8_t DEFAULT_MODE = Smart;

// The Aggressive cadence offers only the positive intervals; "Off" is the Saver mode now.
constexpr uint8_t CADENCE_CHOICES = Hours24;  // Minutes30..Hours24
constexpr bool validCadence(uint64_t raw) { return raw >= Minutes30 && raw <= Hours24; }
constexpr uint8_t normalizeCadence(uint64_t raw) { return validCadence(raw) ? static_cast<uint8_t>(raw) : Hour1; }
// Settings list index (0..CADENCE_CHOICES-1) <-> stored Interval, so no UI or web index can be Off.
constexpr uint8_t cadenceChoice(uint8_t stored) { return static_cast<uint8_t>(normalizeCadence(stored) - Minutes30); }
constexpr uint8_t cadenceFromChoice(uint8_t choice) {
  return choice < CADENCE_CHOICES ? static_cast<uint8_t>(choice + Minutes30) : Hour1;
}

// One JSON number as fromJson() saw it. Values larger than uint8_t are kept whole so they cannot
// wrap into another valid option.
struct StoredNumber {
  bool present = false;
  bool numeric = false;
  uint64_t raw = 0;
};

struct StoredSync {
  uint8_t mode = DEFAULT_MODE;
  uint8_t cadence = Hour1;
  bool resave = false;
};

// `mode` is "readingSyncMode", `cadence` is "aggressiveSyncInterval" and `legacy` is the
// "periodicSyncInterval" key every older firmware reads and writes. A file without a mode is the
// upgrade path: Off becomes Saver, a positive interval becomes Smart and is kept as the Aggressive
// cadence. A missing or invalid mode reads as Smart; a missing or invalid cadence as one hour.
constexpr StoredSync migrate(const StoredNumber mode, const StoredNumber cadence, const StoredNumber legacy) {
  StoredSync out;
  if (mode.present && mode.numeric && mode.raw < ModeCount) {
    out.mode = static_cast<uint8_t>(mode.raw);
  } else {
    out.resave = true;
    if (!mode.present && legacy.present && legacy.numeric && legacy.raw == Off) out.mode = Saver;
  }
  if (cadence.present && cadence.numeric && validCadence(cadence.raw)) {
    out.cadence = static_cast<uint8_t>(cadence.raw);
  } else {
    out.resave = true;
    if (legacy.present && legacy.numeric && validCadence(legacy.raw)) out.cadence = static_cast<uint8_t>(legacy.raw);
  }
  return out;
}

// "aggressiveQuietHours": on only for the number 1. Missing (a file from before the switch),
// a string, a boolean, a negative or any other number reads as off.
constexpr uint8_t storedQuietHours(const StoredNumber quiet) {
  return quiet.present && quiet.numeric && quiet.raw == 1 ? 1 : 0;
}
constexpr bool quietHoursNeedResave(const StoredNumber quiet) {
  return quiet.present && !(quiet.numeric && quiet.raw <= 1);
}

// What "periodicSyncInterval" holds for an older firmware after a downgrade: Off for Saver,
// otherwise the cadence (an older firmware has no Smart; its own default was periodic).
constexpr uint8_t legacyInterval(uint8_t mode, uint8_t cadence) {
  return mode == Saver ? static_cast<uint8_t>(Off) : normalizeCadence(cadence);
}

// --- Smart's bounded retry of a failed upload ----------------------------------------------------
constexpr uint8_t MAX_RETRY_ATTEMPTS = 3;
// Relative to each return to sleep: the first retry 30 minutes after the failure, then 2 h, then
// 6 h. `attempts` counts the timer retries already made for this local event.
constexpr uint64_t retryDelayMicros(uint8_t attempts) {
  switch (attempts) {
    case 0:
      return 30ULL * MICROS_PER_MINUTE;
    case 1:
      return 2ULL * 60ULL * MICROS_PER_MINUTE;
    case 2:
      return 6ULL * 60ULL * MICROS_PER_MINUTE;
    default:
      return 0;
  }
}

struct Pending {
  bool upload = false;   // a local position of the target book failed to upload
  uint8_t attempts = 0;  // timer retries already made for it
};

// The timer the coming sleep arms. One timer at most: Aggressive keeps its cadence even while an
// upload is pending (the periodic wake retries it), Smart arms only the retry, Saver nothing.
constexpr uint64_t sleepDelayMicros(uint8_t mode, uint8_t cadence, uint8_t providers, const Pending pending) {
  if (providers == 0) return 0;
  switch (mode) {
    case Aggressive:
      return intervalMicros(normalizeCadence(cadence));
    case Smart:
      return pending.upload ? retryDelayMicros(pending.attempts) : 0;
    default:
      return 0;
  }
}

// What a timer wake does. A timer can outlive the reason it was armed (a settings change, an
// upload that succeeded on another event): it then syncs nothing and goes back to sleep.
enum class TimerWork : uint8_t { None, PendingUpload, Cadence };
constexpr TimerWork timerWork(uint8_t mode, uint8_t providers, const Pending pending) {
  if (providers == 0) return TimerWork::None;
  if (mode == Aggressive) return pending.upload ? TimerWork::PendingUpload : TimerWork::Cadence;
  if (mode == Smart && pending.upload && pending.attempts < MAX_RETRY_ATTEMPTS) return TimerWork::PendingUpload;
  return TimerWork::None;
}

// --- What RTC memory knows of a Smart retry chain (RTC_RETRY) ---------------------------------
// A wake that cannot read the card still has to count its attempt, and a later wake has to know
// it, so RTC memory keeps the chain's attempts next to a tag of the chain (its book and local
// event): {tag, used, retryArmed}. 0 means "nothing known". `used` is the number of timer attempts
// made for that chain as RTC memory saw them; `retryArmed`: the timer the last sleep requested is a
// Smart retry (not a cadence). Every sleep rewrites it; it is only ever folded in with max(), and a
// tag that names another chain (book changed, read on, account changed) is ignored.
struct RetryRecord {
  bool valid = false;
  uint32_t tag = 0;
  uint8_t used = 0;
  bool retryArmed = false;
};
constexpr uint64_t RETRY_RECORD_VALID = 1ULL << 15;
constexpr uint64_t RETRY_RECORD_ARMED = 1ULL << 8;
constexpr uint64_t encodeRetry(const uint32_t tag, const uint8_t used, const bool retryArmed) {
  return (static_cast<uint64_t>(tag) << 32) | RETRY_RECORD_VALID | (retryArmed ? RETRY_RECORD_ARMED : 0) |
         (used > MAX_RETRY_ATTEMPTS ? MAX_RETRY_ATTEMPTS : used);
}
constexpr RetryRecord decodeRetry(const uint64_t word) {
  RetryRecord r;
  r.valid = (word & RETRY_RECORD_VALID) != 0 && (word & 0xFF) <= MAX_RETRY_ATTEMPTS && (word >> 32) != 0;
  if (!r.valid) return RetryRecord{};
  r.tag = static_cast<uint32_t>(word >> 32);
  r.used = static_cast<uint8_t>(word & 0xFF);
  r.retryArmed = (word & RETRY_RECORD_ARMED) != 0;
  return r;
}

// Tag of a chain: FNV-1a 32 over the pending book's path and its local event time. Never 0.
inline uint32_t chainTag(const char* path, const uint64_t event) {
  uint32_t h = 2166136261u;
  const auto mix = [&h](const uint8_t b) {
    h ^= b;
    h *= 16777619u;
  };
  for (const char* p = path; p && *p; ++p) mix(static_cast<uint8_t>(*p));
  mix(0);
  for (int i = 0; i < 8; ++i) mix(static_cast<uint8_t>(event >> (8 * i)));
  return h == 0 ? 1 : h;
}

// The card's attempt count with what RTC memory saw for the same chain (skipped wakes count).
constexpr uint8_t reconcileAttempts(const uint8_t storedAttempts, const uint64_t word, const uint32_t tag) {
  const RetryRecord r = decodeRetry(word);
  if (!r.valid || r.tag != tag) return storedAttempts;
  return storedAttempts > r.used ? storedAttempts : r.used;
}

// A timer wake that does no work: its stores cannot be read, or the battery is low or cannot be
// trusted (checked before the card, so only RTC memory is known). A cadence timer is re-armed as
// before; a Smart retry counts this wake as used, advances to the next delay and, after the last,
// keeps "all used" in RTC memory with no timer, so neither a broken card nor a blind gauge keeps a
// chain alive or lets the next sleep start it over. No timer was armed (an empty or consumed RTC
// copy): nothing to continue, and nothing is made up.
struct Fallback {
  uint64_t delayMicros = 0;
  uint64_t word = 0;
};
constexpr Fallback skippedWakeFallback(const uint64_t retainedDelayMicros, const uint64_t word) {
  if (retainedDelayMicros == 0) return {0, word};
  const RetryRecord r = decodeRetry(word);
  if (!r.valid || !r.retryArmed) return {retainedDelayMicros, word};
  const uint8_t used = static_cast<uint8_t>(r.used + 1);
  if (used >= MAX_RETRY_ATTEMPTS) return {0, encodeRetry(r.tag, MAX_RETRY_ATTEMPTS, false)};
  return {retryDelayMicros(used), encodeRetry(r.tag, used, true)};
}

// --- Aggressive quiet hours (02:00-08:00 device-local, opt-in) ---------------------------------
// "aggressiveQuietHours": no timer wake starts a BookOrbit sync in [02:00, 08:00) of the time the
// status bar clock shows (the RTC's UTC plus clockUtcOffsetQ, quarter hours included); one that
// started before 02:00 is not interrupted. Only the Aggressive mode with the switch on: Saver,
// Smart and Aggressive with it off never get here.
// Open, close, sleep, manual sync and the resume compare are not timers and are never held back.
//   At a sleep   the next timer lands where it always would, unless that is inside the window:
//                then it lands at 08:00 instead (later, never earlier). One wake, then the cadence.
//   At a wake    checked again before any retry bookkeeping or radio. Inside the window (the RTC
//                timer ran early, or the clock was unknown when it was armed) or with no usable
//                clock: nothing is synced or counted and the next timer is armed (see below).
constexpr uint32_t SECONDS_PER_DAY = 24U * 60U * 60U;
constexpr uint32_t QUIET_START_SECOND = 2U * 60U * 60U;  // 02:00:00, inside the window
constexpr uint32_t QUIET_END_SECOND = 8U * 60U * 60U;    // 08:00:00, outside it
constexpr uint64_t MICROS_PER_SECOND = 1000000ULL;
constexpr uint8_t MAX_CLOCK_OFFSET_Q = 104;  // UTC+14:00, the clamp HalClock::formatTime() applies

constexpr bool quietHoursApply(const uint8_t mode, const uint8_t quietHours) {
  return mode == Aggressive && quietHours == 1;
}

// What the device knows of the time: `trusted` only for a present RTC that reports a running
// oscillator and a valid 2024-2099 date (HalClock::getEpochSeconds()).
struct LocalClock {
  bool trusted = false;
  uint64_t utcSeconds = 0;
  uint8_t offsetQ = 48;  // CrossPointSettings::clockUtcOffsetQ: quarter hours, 48 = UTC+0
};

constexpr int32_t clockOffsetSeconds(const uint8_t offsetQ) {
  return (static_cast<int32_t>(offsetQ > MAX_CLOCK_OFFSET_Q ? MAX_CLOCK_OFFSET_Q : offsetQ) - 48) * 15 * 60;
}

// Seconds since local midnight, the same arithmetic as the status bar clock.
constexpr uint32_t localSecondOfDay(const uint64_t utcSeconds, const uint8_t offsetQ) {
  const int64_t day = SECONDS_PER_DAY;
  const int64_t local = static_cast<int64_t>(utcSeconds % SECONDS_PER_DAY) + clockOffsetSeconds(offsetQ);
  return static_cast<uint32_t>(((local % day) + day) % day);
}

constexpr bool inQuietWindow(const uint32_t secondOfDay) {
  return secondOfDay >= QUIET_START_SECOND && secondOfDay < QUIET_END_SECOND;
}

// The timer a sleep arms. `delayMicros` is what the mode would arm (ProgressSyncSchedule /
// ProgressSyncRetry::sleepDelayMicros()). Without a trusted clock nothing is moved: the wake
// itself then refuses the network and re-arms the same cadence, which is the next safe check.
constexpr uint64_t quietSleepDelayMicros(const uint8_t mode, const uint8_t quietHours, const uint64_t delayMicros,
                                         const LocalClock clock) {
  if (!quietHoursApply(mode, quietHours) || delayMicros == 0 || !clock.trusted) return delayMicros;
  constexpr uint64_t dayMicros = static_cast<uint64_t>(SECONDS_PER_DAY) * MICROS_PER_SECOND;
  const uint64_t now = static_cast<uint64_t>(localSecondOfDay(clock.utcSeconds, clock.offsetQ)) * MICROS_PER_SECOND;
  const uint64_t wake = (now + delayMicros % dayMicros) % dayMicros;
  constexpr uint64_t start = static_cast<uint64_t>(QUIET_START_SECOND) * MICROS_PER_SECOND;
  constexpr uint64_t end = static_cast<uint64_t>(QUIET_END_SECOND) * MICROS_PER_SECOND;
  return wake >= start && wake < end ? delayMicros + (end - wake) : delayMicros;
}

enum class QuietWake : uint8_t {
  Run,         // not applicable, or outside the window with a trusted clock: as before
  InsideHours, // trusted clock inside [02:00, 08:00)
  NoClock,     // the switch is on but the time cannot be trusted
};

constexpr QuietWake quietTimerWake(const uint8_t mode, const uint8_t quietHours, const LocalClock clock) {
  if (!quietHoursApply(mode, quietHours)) return QuietWake::Run;
  if (!clock.trusted) return QuietWake::NoClock;
  return inQuietWindow(localSecondOfDay(clock.utcSeconds, clock.offsetQ)) ? QuietWake::InsideHours : QuietWake::Run;
}

// The deep-sleep timer runs on the ESP32's RTC slow clock, which can run fast. A wake it brings in
// early re-arms for the rest of the window plus 1/16 of it and one minute, so a timer up to about
// 10 % fast reaches 08:00 within two more wakes. On an accurate timer that costs at most
// 6 h / 16 + 1 min (23.5 min) after 08:00, and only after such a wake. 0 outside the window.
constexpr uint64_t QUIET_DRIFT_FLOOR_MICROS = 60ULL * MICROS_PER_SECOND;
constexpr uint64_t quietEndWithDriftMicros(const uint32_t secondOfDay) {
  if (!inQuietWindow(secondOfDay)) return 0;
  const uint64_t rest = static_cast<uint64_t>(QUIET_END_SECOND - secondOfDay) * MICROS_PER_SECOND;
  return rest + rest / 16 + QUIET_DRIFT_FLOOR_MICROS;
}

// In-window wakes in a row that may re-arm for 08:00 with the drift margin. Past that (a timer far
// faster than expected, or an RTC stuck inside the window) a skipped wake backs off to the cadence,
// still without radio, until a wake outside the window or an interactive sleep resets the count.
constexpr uint8_t QUIET_MAX_EARLY_REARMS = 2;

// The timer a skipped wake arms, from the one clock sample its classification used. `delayMicros`
// is what the mode would arm now (0 stays 0: nothing left to sync). No clock: that same cadence,
// unmoved. Inside the window: 08:00 with the drift margin above, or the plain cadence if that already
// lands after 08:00 and sooner; after QUIET_MAX_EARLY_REARMS such wakes in a row, the cadence. A
// sample that does not support InsideHours (untrusted, or outside the window) never reaches the
// subtraction: it gets the ordinary sleep delay, which is never shorter than the cadence and at
// most the cadence plus six hours.
constexpr uint64_t quietSkippedWakeDelayMicros(const QuietWake wake, const uint8_t mode, const uint8_t quietHours,
                                               const uint64_t delayMicros, const LocalClock clock,
                                               const uint8_t earlyRearms) {
  if (delayMicros == 0 || wake == QuietWake::NoClock) return delayMicros;
  const uint64_t normal = quietSleepDelayMicros(mode, quietHours, delayMicros, clock);
  if (wake != QuietWake::InsideHours || !clock.trusted) return normal;
  const uint32_t now = localSecondOfDay(clock.utcSeconds, clock.offsetQ);
  if (!inQuietWindow(now) || earlyRearms >= QUIET_MAX_EARLY_REARMS) return normal;
  const uint64_t rest = static_cast<uint64_t>(QUIET_END_SECOND - now) * MICROS_PER_SECOND;
  const uint64_t end = quietEndWithDriftMicros(now);
  // `normal == rest`: the cadence would land inside and was moved to exactly 08:00; use the margin.
  return normal > rest && normal < end ? normal : end;
}

// What RTC memory keeps for the quiet hours (RTC_QUIET), written by every sleep that has its
// settings: 0 unless they apply and a timer is requested; otherwise {the unmoved cadence, the
// in-window early re-arms in a row}. Seconds in the high half (a cadence is at most 24 h).
struct QuietRecord {
  bool valid = false;
  uint64_t cadenceMicros = 0;
  uint8_t earlyRearms = 0;
};
constexpr uint64_t QUIET_RECORD_VALID = 1ULL << 15;
constexpr uint64_t encodeQuiet(const uint64_t cadenceMicros, const uint8_t earlyRearms) {
  const uint64_t seconds = cadenceMicros / MICROS_PER_SECOND;
  if (seconds == 0 || seconds > 0xFFFFFFFFULL) return 0;
  return (seconds << 32) | QUIET_RECORD_VALID | earlyRearms;
}
constexpr QuietRecord decodeQuiet(const uint64_t word) {
  QuietRecord r;
  if ((word & QUIET_RECORD_VALID) == 0 || (word >> 32) == 0 || (word & 0x7F00ULL) != 0 ||
      (word & 0xFFFF0000ULL) != 0) {
    return r;
  }
  r.valid = true;
  r.cadenceMicros = (word >> 32) * MICROS_PER_SECOND;
  r.earlyRearms = static_cast<uint8_t>(word & 0xFF);
  return r;
}
constexpr uint8_t nextEarlyRearms(const uint8_t earlyRearms) {
  return earlyRearms == 0xFF ? earlyRearms : static_cast<uint8_t>(earlyRearms + 1);
}

// A wake that cannot read its card or trust its gauge knows only RTC memory: it re-arms what the
// last sleep armed (0 stays 0), except that after the quiet hours moved or shortened that timer it
// re-arms their unmoved cadence, so neither a deferral to 08:00 nor a drift re-arm is repeated blind.
constexpr uint64_t blindRearmDelay(const uint64_t retainedDelayMicros, const uint64_t quietWord) {
  if (retainedDelayMicros == 0) return 0;
  const QuietRecord r = decodeQuiet(quietWord);
  return r.valid ? r.cadenceMicros : retainedDelayMicros;
}

static_assert(localSecondOfDay(0, 48) == 0 && localSecondOfDay(0, 80) == 8U * 3600U &&
                  localSecondOfDay(0, 0) == 12U * 3600U && localSecondOfDay(0, 255) == 14U * 3600U,
              "the clock's offset arithmetic, clamped like HalClock::formatTime()");

// --- Resume compare -----------------------------------------------------------------------------
constexpr uint64_t LONG_SLEEP_MICROS = 15ULL * MICROS_PER_MINUTE;

// Smart and Aggressive compare once with BookOrbit after the first page of a power-button resume
// into the same EPUB, when the sleep is known to have lasted 15 minutes or more. Unknown sleep time
// (cold boot, RTC memory lost, silent restart) is never treated as long.
// `sameBook`: the book being resumed has the identity the user's sleep left (RTC_SLEEP_BOOK).
constexpr bool resumeCompareDue(uint8_t mode, bool powerButtonWake, bool sleptKnown, uint64_t sleptMicros,
                                bool resumingReader, bool epub, bool sameBook) {
  return (mode == Smart || mode == Aggressive) && powerButtonWake && sleptKnown &&
         sleptMicros >= LONG_SLEEP_MICROS && resumingReader && epub && sameBook;
}

// The identity check itself: a book was recorded at the sleep and it is this one.
constexpr bool sameSleepBook(const uint64_t retained, const uint64_t current) {
  return retained != 0 && current != 0 && retained == current;
}

// RTC words (HalPowerManager::retainedWord) this schedule owns. All read 0 after any reset that
// is not a deep-sleep wake.
constexpr uint8_t RTC_SLEEP_ANCHOR = 0;  // RTC clock at the user's sleep + 1; 0 = none
constexpr uint8_t RTC_RETRY = 1;         // encodeRetry() of the pending Smart chain; 0 = none
constexpr uint8_t RTC_SLEEP_BOOK = 2;    // bookIdentity() of the book the user slept in; 0 = none
constexpr uint8_t RTC_QUIET = 3;         // encodeQuiet() of the Aggressive quiet hours; 0 = none

// Which book the user slept in, without keeping its path: FNV-1a 64 over the path and the file's
// size. Never 0 (0 means "none"); a missing file has no identity. A card swapped, a state.json
// naming another book, or another file at the same path no longer matches.
inline uint64_t bookIdentity(const char* path, const uint64_t size) {
  uint64_t h = 1469598103934665603ULL;
  const auto mix = [&h](const uint8_t b) {
    h ^= b;
    h *= 1099511628211ULL;
  };
  for (const char* p = path; p && *p; ++p) mix(static_cast<uint8_t>(*p));
  mix(0);
  for (int i = 0; i < 8; ++i) mix(static_cast<uint8_t>(size >> (8 * i)));
  return h == 0 ? 1 : h;
}

// Sleep length from the anchor the user's sleep left. False without an anchor or when the RTC
// clock went backwards (it restarts at power-on): never an invented duration.
constexpr bool sleptSince(uint64_t anchorPlusOne, uint64_t nowMicros, uint64_t& sleptMicros) {
  if (anchorPlusOne == 0 || nowMicros + 1 < anchorPlusOne) return false;
  sleptMicros = nowMicros + 1 - anchorPlusOne;
  return true;
}

static_assert(retryDelayMicros(0) == 1800000000ULL && retryDelayMicros(2) == 21600000000ULL, "retry delays");
static_assert(cadenceFromChoice(cadenceChoice(Hours24)) == Hours24 && cadenceChoice(Off) == cadenceChoice(Hour1),
              "cadence choices never reach Off");

}  // namespace ProgressSyncSchedule
