#pragma once

#include <cstdint>
#include <string>

#include "BookOrbitAutoSync.h"

class GfxRenderer;

// The Smart/Aggressive resume compare (ProgressSyncSchedule::resumeCompareDue). setup() arms it
// for a power-button resume into the same EPUB after a sleep known to have lasted 15 minutes or
// more; nothing runs before the reader's first page. The reader then runs it once, from its own
// loop, when the page has been on screen with no input for IDLE_MS. Any press before that cancels
// it for this wake (the reader is being read; the next close or sleep syncs as in every mode), and
// a press during it stops it at the next poll. It is dropped when it cannot start within
// DEADLINE_MS, without Wi-Fi/account/battery, or while the Bluetooth page turner holds the radio.
namespace ReadingResumeSync {

constexpr uint32_t IDLE_MS = 1500;
constexpr uint32_t DEADLINE_MS = 45000;

// The state machine, host-testable (no I/O).
class Gate {
  std::string path;
  uint32_t armedAtMs = 0;
  uint32_t readySinceMs = 0;
  bool readySeen = false;

 public:
  bool armed() const { return !path.empty(); }
  void arm(const std::string& book, uint32_t nowMs) {
    path = book;
    armedAtMs = nowMs;
    readySeen = false;
  }
  void cancel() { path.clear(); }
  // `ready`: the reader shows its first page in its base view (no build, menu, choice or pending
  // move) and no render is in flight. True once that has held for IDLE_MS; never after the deadline.
  bool due(const std::string& book, uint32_t nowMs, bool ready) {
    if (path.empty() || book != path) return false;
    if (nowMs - armedAtMs > DEADLINE_MS) {
      cancel();
      return false;
    }
    if (!ready) {
      readySeen = false;
      return false;
    }
    if (!readySeen) {
      readySeen = true;
      readySinceMs = nowMs;
    }
    return nowMs - readySinceMs >= IDLE_MS;
  }
};

// setup(): arm for this book.
void arm(const std::string& path);
// Main loop, for every press, touch, tilt or remote turn: the user is reading; cancel.
void noteInput();
bool armed();
// Reader loop: true when the compare should run now (also checks network, battery and Bluetooth).
bool due(const std::string& path, bool readerReady);
// ProgressSyncSchedule::bookIdentity() of this file on the card (its size read from SD); 0 when it
// cannot be opened. Stored in RTC memory at the user's sleep and compared at the next wake.
uint64_t bookIdentity(const std::string& path);
// Runs it once (disarming first) under the caller's render lock. A press that stops it and was a
// page turn is handed back to the reader as one (MappedInputManager::injectRemotePageTurn). The
// input is polled once more after the last request, so a press made while a request blocked (no
// poll ran) also counts: the result is then `interrupted` and the reader adopts nothing.
BookOrbitAutoSync::ResumeResult run(const std::string& path, GfxRenderer& renderer);

}  // namespace ReadingResumeSync
