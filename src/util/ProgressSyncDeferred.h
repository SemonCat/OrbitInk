#pragma once

#include <string>
#include <memory>
#include <optional>

#include <PositionDifferencePolicy.h>

#include "BookOrbitSyncStateStore.h"
#include "DeferredProgress.h"

class GfxRenderer;
class Epub;

namespace ProgressSyncDeferred {

// Persist a validated raw remote position before any layout-dependent mapping. Returns true when
// the candidate is durable (or an equal/newer candidate for the same book is already durable).
bool stage(const DeferredProgress& candidate);

// Staging `candidate` would replace the open book's staged remote with another book's (the single
// slot). A timer retry of a closed book must not: the open book's newer position would be lost
// until its next sync. Open, close, sleep and manual syncs may (the reader is switching books).
bool wouldEvictOpenBook(const DeferredProgress& candidate);

// Return the durable remote candidate for this book, if any. Callers feed its origin timestamp
// and position identity into ProgressPullPolicy; percentage is never used as freshness.
bool pendingForBook(const std::string& path, DeferredProgress& out);

// Validate the durable handoff and choose the chapter for budgeted reader pagination.
std::optional<int> readerSpine(const std::shared_ptr<Epub>& epub);

// Map and atomically save the staged remote with initialized fonts/layout. Returns true only when
// progress.bin changed. Invalid provider/book/hash identity is discarded; transient local layout
// failures keep the handoff for a later normal boot.
bool applyForBook(const std::string& path, GfxRenderer& renderer);

// What the last applyForBook() call did. SamePosition: the staged remote is this local event on
// its own page (equal event time); progress.bin is unchanged, the handoff cleared, and the remote
// is remembered as this event's equivalent so it is not staged again (review 810e8e7 #2). For a
// manual sync that is a success, not a load failure.
//
// "When positions differ" (PositionDifferencePolicy, SETTINGS.bookOrbitWhenAhead/-Behind) is applied
// here and in readerSpine(), the only places a staged BookOrbit remote reaches progress.bin or the
// reader, so every trigger (open, close, sleep, timer handoff, boot resume, manual sync) obeys it:
//   Kept: Stay -- progress.bin unchanged, the handoff cleared and the event remembered as kept
//         (BookOrbitSyncStateStore::saveKept), so it is neither staged again nor pushed over.
//   AwaitingChoice: Ask -- nothing changes and the handoff stays staged. No trigger shows UI; the
//         reader (or the manual sync screen) puts pendingChoice() on screen and calls answer().
//   LocalNewer: this device's own saved event is newer than the staged remote (readerSpine()'s
//         guard, on the raw record: also a page that does not fit its count). The handoff is
//         cleared and progress.bin is untouched.
//   ChronologyHeld: this device's event has no usable time (not legacy): the handoff stays staged,
//         progress.bin is untouched, nothing is decided.
enum class ApplyResult : uint8_t { NotApplied, Applied, SamePosition, Kept, AwaitingChoice, LocalNewer, ChronologyHeld };
ApplyResult lastApplyResult();

// Whether the last applyForBook() call stopped because the staged position's chapter is not laid
// out here, and if so what was already decided (reset on every call):
//   WillApply: nothing left to decide; the reader lays the chapter out at open and applies it (a
//     known direction whose setting is Jump, an answered Jump, or a record the setting does not
//     govern: no local place, a web reset, another account's local place).
//   Undecided: BookOrbit's place is in this device's chapter; its side is known only once that
//     chapter is laid out, so the setting decides at open.
enum class PendingLayout : uint8_t { None, WillApply, Undecided };
PendingLayout lastPendingLayout();
// With Undecided: the local record is a place readerSpine() uses but its page count does not fit
// (page 3 of 0, page 3 of 3), so the policy could not run here. What the open does then depends on
// more than the two settings (the chapter side, the account of that place); the screen promises
// nothing specific. Reset on every applyForBook() call.
bool lastPendingCountUnusable();

// The question for the reader after AwaitingChoice. True only while that same staged event still
// awaits an answer for this book.
struct PositionChoice {
  PositionDifferencePolicy::Direction direction = PositionDifferencePolicy::Direction::Unknown;
  float remotePercentage = 0.0f;  // BookOrbit's own percentage
  float localPercentage = 0.0f;   // this device's place, in its own layout; < 0: unknown (bad count)
  int remoteSpine = -1;           // chapter (spine index) of each place in this device's book
  int localSpine = -1;
  // The setting for this direction is Stay: the question is only on screen because the reader
  // asked for a manual sync (ManualSyncChoice). Back or Stay keeps the place as the setting would.
  bool stayIsTheSetting = false;
};
bool pendingChoice(const std::string& path, PositionChoice& out);

// While one is alive (BookOrbitAutoSync::syncNow() only, around its last apply), a Stay setting
// asks instead of keeping (PositionDifferencePolicy::decideOnManualSync()): the sync screen shows
// the question and only the reader's Jump answer moves to BookOrbit's position, through the same
// staged handoff, validation and account checks as any apply. No other trigger ever creates one.
class ManualSyncChoice {
 public:
  ManualSyncChoice();
  ~ManualSyncChoice();
  ManualSyncChoice(const ManualSyncChoice&) = delete;
  ManualSyncChoice& operator=(const ManualSyncChoice&) = delete;
};

// The reader's answer to pendingChoice(). Jump: remembered with the staged event, which the next
// apply then moves to (once its chapter is laid out). Stay: kept as above, answered.
//   NotAwaiting: nothing awaits an answer for this book any more (nothing changed).
//   NotSaved: Jump is remembered for this session only (state.json not written); Stay changed
//             nothing (the handoff stays staged and the question is still open).
enum class AnswerResult : uint8_t { NotAwaiting, Saved, NotSaved };
AnswerResult answer(const std::string& path, bool jump);

// Direction of the last Kept result (for the manual sync message).
PositionDifferencePolicy::Direction lastKeptDirection();

// Put back the configured account's own reading event that another account's pull or reset
// replaced (BookOrbitSyncStateStore::restoreHeld), before that account's sync decides. Run by every
// BookOrbit sync entry while the Epub cache is available and no network session exists.
BookOrbitSyncStateStore::RestoreResult restoreHeldForCurrentAccount(const std::string& cachePath,
                                                                    const std::string& document);

}  // namespace ProgressSyncDeferred
