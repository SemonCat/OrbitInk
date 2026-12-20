#pragma once

#include <cstdint>
#include <string>

// Failed transactions retain lightweight state. `providers` is diagnostic only. The upload fields
// drive the Smart mode's bounded retry (ProgressSyncSchedule): they name the one book and local
// reading event whose upload failed, and how many timer retries were made for it. Wall-clock time
// is irrelevant: the ESP sleep timer counts each delay from the return to sleep.
namespace ProgressSyncRetry {
enum class Provider : uint8_t { KOSync = 1, BookOrbit = 2 };
enum class Outcome { Confirmed, Retry, NoRetry };

// What a transaction knew about the local position when it ended.
struct Upload {
  // The local reading event still has to reach the server: a push failed, or the network failed
  // before the comparison while no record confirms this event. False when the comparison was made
  // and nothing had to be uploaded (unchanged, a pull, a held conflict).
  bool pending = false;
  uint64_t event = 0;     // the local event's origin timestamp (its identity with the book path)
};

struct State {
  std::string path;
  uint8_t providers = 0;

  std::string uploadPath;
  uint64_t uploadEvent = 0;
  uint8_t uploadAttempts = 0;

  bool pending(Provider provider) const { return (providers & static_cast<uint8_t>(provider)) != 0; }
  bool uploadPending() const { return !uploadPath.empty(); }

  void observe(Provider provider, const std::string& book, Outcome outcome) {
    if (path != book) {
      providers = 0;
      path = book;
    }
    const auto bit = static_cast<uint8_t>(provider);
    if (outcome == Outcome::Retry && !book.empty()) {
      providers |= bit;
    } else {
      providers &= ~bit;
    }
    if (providers == 0) path.clear();
  }

  void clearUpload() {
    uploadPath.clear();
    uploadEvent = 0;
    uploadAttempts = 0;
  }

  // Ends on success, a permanent failure or a transaction that found nothing to upload for this
  // book. A failed upload of another event (read on since) starts a new chain; the same event keeps
  // its count, so neither a user's sleep nor a timer can extend one chain past MAX attempts.
  // Another book's transaction never touches it (one pending book at a time: a newer failure
  // replaces it; the older book's position stays on the device and is uploaded when next synced).
  // Attempts are counted when a timer wake starts its retry (consumeAttempt()), never here.
  void observeUpload(const std::string& book, Outcome outcome, const Upload& upload) {
    if (book.empty()) return;
    if (outcome != Outcome::Retry || !upload.pending || upload.event == 0) {
      if (book == uploadPath) clearUpload();
      return;
    }
    if (book != uploadPath || upload.event != uploadEvent) {
      uploadPath = book;
      uploadEvent = upload.event;
      uploadAttempts = 0;
    }
  }

  // A timer wake begins a retry of the pending upload: that wake is one of the chain's attempts,
  // whatever happens next (it may fail, find nothing to do, or be cut short).
  void consumeAttempt(uint8_t maxAttempts) {
    if (uploadPending() && uploadAttempts < maxAttempts) ++uploadAttempts;
  }

  // Diagnostic provider bits only follow the open book. The pending upload does not: it names
  // its own book and is judged on that (pruneUpload), so opening a TXT, or no book, keeps it.
  void prune(const std::string& currentBook, uint8_t enabledProviders) {
    providers &= enabledProviders & 3;
    if (path.empty() || path != currentBook) providers = 0;
    if (providers == 0) path.clear();
  }

  // `possible`: saved Wi-Fi, a BookOrbit account, and the pending book is an EPUB still on the
  // card. Otherwise nothing could ever upload it: the chain ends (the position stays local).
  void pruneUpload(bool possible) {
    if (!possible) clearUpload();
  }
};

// Both clients expose the same named error categories, but different enum values.
// Their progress APIs collapse many HTTP failures into SERVER_ERROR; inspect the
// status too so bad requests/auth/configuration never become an hourly loop.
// NOT_FOUND is handled by the caller's GET comparison, never an upload success.
template <typename Client>
Outcome classify(typename Client::Error error, int httpCode) {
  if (error == Client::OK) return Outcome::Confirmed;
  // Client JSON errors can be truncated network responses (including HTTP 200).
  // Deterministic local EPUB/progress parsing never enters this classifier.
  if (error == Client::NETWORK_ERROR || error == Client::LOW_MEMORY || error == Client::JSON_ERROR) {
    return Outcome::Retry;
  }
  if (error == Client::SERVER_ERROR &&
      (httpCode == 408 || httpCode == 429 || (httpCode >= 500 && httpCode <= 599 && httpCode != 501))) {
    return Outcome::Retry;
  }
  return Outcome::NoRetry;
}

// Persistence adapter; the State and result policy above are host-testable.
void record(Provider provider, const std::string& path, Outcome outcome, const Upload& upload = {});
void confirm(Provider provider, const std::string& path);
// The timer for the coming sleep (0: none), from the reading sync mode and the pending upload.
// Also stores what RTC memory must know of a Smart chain (ProgressSyncSchedule::encodeRetry) for a
// wake that cannot read the card.
uint64_t sleepDelayMicros();
// The book a timer wake synchronizes, empty for none (see ProgressSyncSchedule::timerWork). A retry
// of a pending upload counts its attempt here, durably on the card and in RTC memory, before any
// network.
std::string timerWakeTarget();
// Interactive boot: fold the attempts RTC memory saw (skipped timer wakes) into the card's count
// for the same chain, so a press of the power button never restarts a chain.
void absorbRetainedAttempts();
}  // namespace ProgressSyncRetry
