#pragma once
#include <BookOrbitSyncState.h>

#include <string>

class GfxRenderer;

// Independent bidirectional BookOrbit progress sync and stats/bookmark drain. Automatic paired
// events share a saved-network interval via ProgressSyncNetwork::Batch. Standalone calls still
// own their radio lifecycle and remain independent of KOReader credentials or availability.
//
// A no-op (no radio, no delay) unless BookOrbitCredentialStore has credentials configured --
// independent of KOReaderCredentialStore's own state. When only KOSync is configured (no
// BookOrbit), every function below returns immediately with zero network activity: that device's
// stats already drain opportunistically inside KOReaderAutoSync's own window (see its
// uploadBookOrbitStats()), and there is no BookOrbit progress endpoint to sync against.
//
// Provider composition: each transaction re-reads on-disk local progress and honors any durable
// remote handoff left by the other provider. Sequential transactions therefore converge on the
// furthest of local, KOSync, and BookOrbit without uploading a stale local position.
//
// Successful transactions here feed the SAME shared "last synced" timestamp and success notice as
// KOReaderAutoSync's own (see KOReaderAutoSync::recordProviderSuccess()), so the Home-screen
// status readout reflects the most recent successful sync from either provider.
namespace BookOrbitAutoSync {

// Sleep/close/open wrappers use the same GET/compare/pull-or-push transaction. Remote mapping runs
// only after the network session and TLS transport have been destroyed.
void syncOnSleep(GfxRenderer& renderer);

// Timer-wake transaction. Safe before renderer/display initialization: remote-ahead
// positions are persisted for later layout-aware application and no stats/bookmark work runs.
void syncHeadlessly(const std::string& epubPath);

// Smart/Aggressive resume compare: once, after the first page of a resume from a long sleep, while
// the reader stays open (src/util/ReadingResumeSync.h). Progress only (no stats or bookmarks), and
// it never applies a remote: a newer BookOrbit position is staged for the reader to adopt through
// its own "When positions differ" path. The caller holds the render lock and a Batch without a
// renderer (whose destructor would apply under the open reader).
struct ResumeResult {
  bool interrupted = false;   // a button press stopped it
  bool remoteStaged = false;  // a BookOrbit position for this book now awaits the reader
  bool refused = false;       // not started: too little heap with the reader open (no network)
};
ResumeResult syncOnResume(const std::string& epubPath, GfxRenderer& renderer);

// Call once the reader activity has been destroyed.
void syncOnClose(GfxRenderer& renderer);

// Synchronize a freshly opened EPUB before constructing its reader activity.
void syncOnOpen(const std::string& epubPath, GfxRenderer& renderer);

// Outcome of an interactive manual sync (syncNow() below), for a settings-screen UI to report.
// Unlike the silent push/pull triggers above, a manual action needs to tell the user which of
// three things happened: nothing to do, a position was pulled in, or one was pushed out.
enum class SyncNowResult {
  NO_CREDENTIALS,   // BookOrbitCredentialStore has no username/password/server URL configured.
  NO_OPEN_BOOK,     // APP_STATE.openEpubPath is empty or not an EPUB.
  NO_WIFI,          // No saved WiFi network, or the connect attempt failed/timed out/was aborted.
  NETWORK_ERROR,    // Transport, auth, server, JSON, or heap failure -- see errorDetail.
  ALREADY_SYNCED,   // Remote and local already agree; nothing to pull or push.
  PULLED,           // BookOrbit's newer position was applied to this device (progress.bin changed).
  PUSHED,           // Local was further ahead; remote was updated from it.
  CHRONOLOGY_UNAVAILABLE,  // No safe timestamp comparison was possible; progress was preserved.
  CONFLICT,         // Server kept a different position for this local event; both were preserved.
  ACCOUNT_HELD,     // Local position was first synced under another BookOrbit account; not uploaded.
  KEPT_LOCAL,       // BookOrbit is newer elsewhere in the book; "When positions differ" says Stay.
  CHOICE_NEEDED,    // ... and says Ask: ProgressSyncDeferred::pendingChoice() awaits the answer.
  PULL_PENDING,     // A newer BookOrbit position is staged but NOT applied: its chapter is not laid
                    // out here; the reader applies or decides it (per the settings) when the book opens.
  CHOICE_SAVE_FAILED,  // The answer to the question could not be saved; nothing was changed by it.
  LOCAL_LOAD_FAILED  // Could not load/build the EPUB cache needed to compare positions.
};

// Interactive, single-direction-resolving sync for a settings-screen "Sync Now" action: one WiFi
// connect, one GET, a single comparison against the CURRENTLY on-disk local position, then either
// a pull (apply remote to local) or a push (upload local to remote) -- never both, since after
// either one the two sides already agree. Drains queued stats on the same session regardless of
// which direction fired. On any failure returning NETWORK_ERROR, `errorDetail` (out-param) is set
// to a human-readable string from BookOrbitSyncClient::errorString(); left empty otherwise.
SyncNowResult syncNow(const std::string& epubPath, GfxRenderer& renderer, std::string& errorDetail);

// Durable sync state of this book for the configured account (manual sync screen).
BookOrbitSyncState::State bookState(const std::string& epubPath);

}  // namespace BookOrbitAutoSync
