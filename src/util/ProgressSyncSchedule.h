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
