#pragma once

#include <string>
#include <memory>
#include <optional>

#include "BookOrbitSyncStateStore.h"
#include "DeferredProgress.h"

class GfxRenderer;
class Epub;

namespace ProgressSyncDeferred {

// Persist a validated raw remote position before any layout-dependent mapping. Returns true when
// the candidate is durable (or an equal/newer candidate for the same book is already durable).
bool stage(const DeferredProgress& candidate);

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
enum class ApplyResult : uint8_t { NotApplied, Applied, SamePosition };
ApplyResult lastApplyResult();

// Put back the configured account's own reading event that another account's pull or reset
// replaced (BookOrbitSyncStateStore::restoreHeld), before that account's sync decides. Run by every
// BookOrbit sync entry while the Epub cache is available and no network session exists.
BookOrbitSyncStateStore::RestoreResult restoreHeldForCurrentAccount(const std::string& cachePath,
                                                                    const std::string& document);

}  // namespace ProgressSyncDeferred
