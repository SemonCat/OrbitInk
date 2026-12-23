#include "BookOrbitAutoSync.h"

#include <BookOrbitCredentialStore.h>
#include <BookOrbitSyncClient.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <PositionDifferencePolicy.h>
#include <ProgressPullPolicy.h>
#include <WiFi.h>

#include <cmath>
#include <memory>
#include <optional>

#include "BookOrbitBookmarkSync.h"
#include "BookOrbitResetPolicy.h"
#include "BookOrbitStatsSync.h"
#include "BookOrbitSyncStateStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "Epub.h"
#include "KOReaderAutoSync.h"
#include "KOReaderDocumentId.h"
#include "LowBatteryGuard.h"
#include "ProgressMapper.h"
#include "ProgressSyncDeferred.h"
#include "ProgressSyncRetry.h"
#include "ProgressSyncPosition.h"
#include "ProgressSyncNetwork.h"
#include "WifiCredentialStore.h"
#include "activities/reader/EpubReaderUtils.h"

namespace BookOrbitAutoSync {

namespace {


bool userRequestedAbort() { return ProgressSyncNetwork::inputInterrupted(); }

bool connectToSavedWifi() {
  if (!ProgressSyncNetwork::connect()) return false;

  uint64_t now = 0;
  if (halClock.isAvailable() && !halClock.getEpochSeconds(now)) {
    LOG_INF("BOAuto", "RTC unavailable; recovering time for subsequent reading events");
    if (!halClock.syncFromNTP()) LOG_INF("BOAuto", "RTC recovery failed; preserving unknown progress chronology");
  }
  return true;
}

void disconnectWifi() { ProgressSyncNetwork::disconnect(); }

bool loadEpubForSync(Epub& epub, bool buildIfMissing) {
  if (buildIfMissing) epub.setupCacheDir();
  return epub.load(buildIfMissing, /*skipLoadingCss=*/true);
}

// Always the binary partial MD5: BookOrbitCredentialStore.h's own doc comment notes BookOrbit has
// no document-matching-method setting, unlike KOReaderCredentialStore, so there is no configured
// preference to honour here the way computeDocumentHash() in KOReaderAutoSync.cpp honours one.
// This is an inference from that design, not independently verified against a live server's own
// /syncs/progress route (only its page-stats route has been) -- see
// BookOrbitSyncClient::Session::getProgress's own doc comment for the same caveat.
std::string computeDocumentHash(const std::string& path) { return ProgressSyncNetwork::binaryDocument(path); }

// Book, file AND account: another account's reset is never ACKed, advanced or cleared here.
bool resetMarkerMatches(const std::string& path, const std::string& document, const std::string& owner,
                        bool localOwnedByOwner) {
  return APP_STATE.bookOrbitResetPath == path && APP_STATE.bookOrbitResetDocument == document &&
         ProgressTimestamp::valid(APP_STATE.bookOrbitResetTimestamp) &&
         BookOrbitResetPolicy::markerBelongsTo(APP_STATE.bookOrbitResetOwner, owner, localOwnedByOwner);
}

// Also binds an unattributed (pre-1215) marker to the account that ACKs it; rolled back together.
bool persistResetMarkerAcknowledged(const std::string& owner) {
  const bool before = APP_STATE.bookOrbitResetAcknowledged;
  const std::string beforeOwner = APP_STATE.bookOrbitResetOwner;
  APP_STATE.bookOrbitResetAcknowledged = true;
  if (APP_STATE.bookOrbitResetOwner.empty()) APP_STATE.bookOrbitResetOwner = owner;
  if (APP_STATE.saveToFile()) return true;
  APP_STATE.bookOrbitResetAcknowledged = before;
  APP_STATE.bookOrbitResetOwner = beforeOwner;
  return false;
}

bool clearResetMarker() {
  const std::string oldPath = APP_STATE.bookOrbitResetPath;
  const std::string oldDocument = APP_STATE.bookOrbitResetDocument;
  const uint64_t oldTimestamp = APP_STATE.bookOrbitResetTimestamp;
  const bool oldAcknowledged = APP_STATE.bookOrbitResetAcknowledged;
  const std::string oldOwner = APP_STATE.bookOrbitResetOwner;
  APP_STATE.bookOrbitResetPath.clear();
  APP_STATE.bookOrbitResetDocument.clear();
  APP_STATE.bookOrbitResetTimestamp = 0;
  APP_STATE.bookOrbitResetAcknowledged = false;
  APP_STATE.bookOrbitResetOwner.clear();
  if (APP_STATE.saveToFile()) return true;
  APP_STATE.bookOrbitResetPath = oldPath;
  APP_STATE.bookOrbitResetDocument = oldDocument;
  APP_STATE.bookOrbitResetTimestamp = oldTimestamp;
  APP_STATE.bookOrbitResetAcknowledged = oldAcknowledged;
  APP_STATE.bookOrbitResetOwner = oldOwner;
  return false;
}

// Durable per-book sync state (manual sync screen). Written only for a configured account with
// a local record; reads the stored record only to avoid replaying a push the server already kept
// out (BookOrbitSyncState::suppressRepeatPush). Never changes progress or timestamps.
struct SyncStateNote {
  std::string cachePath;
  std::string owner;
  std::string document;
  BookOrbitSyncState::LocalSnapshot local;
  // The local event was claimed by another account (BookOrbitSyncState::claimFor): it is never
  // uploaded under this account, on any trigger. Pulls of this account's newer remote still run.
  bool foreign = false;
  // For an event older firmware saved: the paragraph-start anchor and percentage it pushed for it
  // (ProgressSyncPosition::legacyParagraphAnchor), computed before any network. Empty otherwise.
  std::string legacyAnchor;
  float legacyPercentage = 0.0f;

  bool usable() const { return !cachePath.empty() && !owner.empty() && local.has; }
  void save(const BookOrbitSyncState::Record& record) const {
    if (usable()) BookOrbitSyncStateStore::save(cachePath, record);
  }
  void state(BookOrbitSyncState::State state, BookOrbitSyncState::Reason reason = BookOrbitSyncState::Reason::None,
             const BookOrbitProgress* remote = nullptr) const {
    BookOrbitSyncState::Record r;
    r.owner = owner;
    r.document = document;
    r.state = state;
    r.reason = reason;
    r.local = local;
    if (remote && !remote->progress.empty()) {
      r.remoteXpath = remote->progress;
      r.remotePercentage = remote->percentage;
      r.remoteTimestamp = static_cast<uint64_t>(remote->timestamp);
    }
    save(r);
  }
  // Returns the classified record's state for the caller's result reporting.
  BookOrbitSyncState::Record pushed(BookOrbitSyncClient::Error error, const BookOrbitProgress& selected) const {
    using BookOrbitSyncState::PushResult;
    const PushResult result = error == BookOrbitSyncClient::OK                       ? PushResult::Confirmed
                              : error == BookOrbitSyncClient::PROGRESS_NOT_CONFIRMED ? PushResult::NotConfirmed
                                                                                     : PushResult::Failed;
    const auto record = BookOrbitSyncState::afterPush(owner, document, local, result, selected.progress,
                                                      selected.percentage, static_cast<uint64_t>(selected.timestamp));
    save(record);
    return record;
  }
  // The pull policy's "local is the remote's position" input (BookOrbitSyncState::sameAsRemote):
  // equal anchors, our own push of this very event (after an anchor-format upgrade the strings
  // differ), or a record already found on this event's own page. Never for a web reset, whose
  // stage/mark/acknowledge handshake must run even at the same anchor. The stored record is read
  // only when the cheap checks do not already decide.
  bool sameAsRemote(const bool hasLocal, const bool validRemote, const std::string& localXpath,
                    const BookOrbitProgress& remote) const {
    if (!hasLocal || !validRemote) return false;
    const uint64_t remoteTimestamp = static_cast<uint64_t>(remote.timestamp);
    const bool anchorsEqual = localXpath == remote.progress;
    const bool ownEvent = BookOrbitSyncState::remoteIsOwnEvent(local, remote.deviceId, remoteTimestamp,
                                                                BookOrbitStats::statsDeviceId());
    bool knownEquivalent = false;
    if (!anchorsEqual && !ownEvent && !remote.isWebReset() && usable() && remoteTimestamp >= local.timestamp) {
      BookOrbitSyncState::Record stored;
      knownEquivalent = BookOrbitSyncStateStore::load(cachePath, owner, document, stored) &&
                        BookOrbitSyncState::remoteKnownEquivalent(&stored, owner, document, local, remote.progress,
                                                                  remoteTimestamp);
    }
    // 3.11's shared web echo of the paragraph-start push older firmware made for this very event
    // (review 4ed173d #3): this account's own event, not a pull. Remembered as its equivalent.
    if (!anchorsEqual && !ownEvent && !knownEquivalent && !foreign &&
        sharedEchoOfOldPush(document, legacyAnchor, legacyPercentage, local.timestamp, remote)) {
      LOG_INF("BOAuto", "Sync: server keeps the shared echo of this event's pre-upgrade push; already synced");
      knownEquivalent = true;
      if (usable()) {
        BookOrbitSyncStateStore::recordEquivalent(cachePath, owner, document, local, remote.progress, remoteTimestamp);
      }
    }
    return BookOrbitSyncState::sameAsRemote(anchorsEqual, remote.isWebReset(), ownEvent, knownEquivalent);
  }
  // Before any network: may this event still need an upload (BookOrbitSyncState::uploadOutstanding)?
  bool uploadOutstanding() const {
    if (!usable()) return false;
    BookOrbitSyncState::Record stored;
    const bool hasStored = BookOrbitSyncStateStore::load(cachePath, owner, document, stored);
    return BookOrbitSyncState::uploadOutstanding(hasStored ? &stored : nullptr, owner, document, local, foreign);
  }
  bool repeatSuppressed(const BookOrbitProgress& remote) const {
    if (!usable()) return false;
    BookOrbitSyncState::Record stored;
    return BookOrbitSyncStateStore::load(cachePath, owner, document, stored) &&
           BookOrbitSyncState::suppressRepeatPush(&stored, owner, document, local, remote.progress,
                                                  static_cast<uint64_t>(remote.timestamp));
  }
};

// The parts of a loaded event that say which firmware saved it.
BookOrbitSyncState::LocalSnapshot snapshotOf(const uint64_t timestamp, const bool legacy,
                                            const ProgressRecord::Owner& owner) {
  BookOrbitSyncState::LocalSnapshot local;
  local.has = true;
  local.timestamp = timestamp;
  local.legacy = legacy;
  local.owner = owner;
  return local;
}

SyncStateNote makeNote(const Epub& epub, const std::string& document, bool hasLocal, int spine, int page, int pages,
                       uint64_t timestamp, bool legacy, const std::string& xpath,
                       const ProgressRecord::Owner& recordedOwner) {
  SyncStateNote note;
  note.cachePath = epub.getCachePath();
  note.owner = BookOrbitSyncStateStore::currentOwner();
  note.document = document;
  note.local.has = hasLocal;
  note.local.timestamp = timestamp;
  note.local.legacy = legacy;
  note.local.spine = static_cast<uint16_t>(spine);
  note.local.page = static_cast<uint16_t>(page);
  note.local.pages = static_cast<uint16_t>(pages);
  note.local.xpath = xpath;
  note.local.owner = recordedOwner;
  if (note.usable()) {
    // The account recorded with the save decides (A read offline, then switched to B before any
    // transaction); events from older firmware fall back to the first-transaction claim.
    note.foreign = BookOrbitSyncStateStore::ownership(note.cachePath, note.owner, note.local) ==
                   BookOrbitSyncState::ClaimDecision::Foreign;
    // Recorded before any network so an offline attempt cannot later show it as merely pending.
    if (note.foreign) note.state(BookOrbitSyncState::State::Conflict, BookOrbitSyncState::Reason::AccountChanged);
  }
  return note;
}

enum class StandingResetResult { NotApplicable, Completed, HoldUnknown, AccountHeld, RequestFailed, PersistenceFailed };

// BookOrbit represents one outstanding web reset as a fresh-timestamp start record on every GET.
// Once we have durably applied that start, handle the server's two-step convergence handshake
// explicitly so its synthetic timestamp can never masquerade as another reading event.
StandingResetResult handleStandingReset(BookOrbitSyncClient::Session& session, const BookOrbitProgress& remote,
                                        const std::string& path, const std::string& document, bool hasLocal,
                                        uint64_t localTimestamp, const SavedProgressPosition& local,
                                        BookOrbitSyncClient::Error& error, bool& pushedLocal,
                                        const std::string& owner, bool mayPushLocal) {
  error = BookOrbitSyncClient::OK;
  pushedLocal = false;
  // mayPushLocal == the local event is this account's: decides before any ACK is sent.
  const bool marked = resetMarkerMatches(path, document, owner, mayPushLocal);
  if (!remote.isWebReset()) {
    if (marked && !clearResetMarker()) return StandingResetResult::PersistenceFailed;
    return StandingResetResult::NotApplicable;
  }
  const bool localIsStart = hasLocal && local.xpath == "/body/DocFragment[1]/body";
  const auto decision = BookOrbitResetPolicy::decide(remote.isWebReset(), marked, APP_STATE.bookOrbitResetAcknowledged,
                                                     hasLocal, localIsStart, ProgressTimestamp::valid(localTimestamp));
  if (!decision.standingReset) return StandingResetResult::NotApplicable;

  const auto makeProgress = [&](const std::string& xpath, float percentage, uint64_t timestamp) {
    BookOrbitProgress progress;
    progress.document = document;
    progress.progress = xpath;
    progress.percentage = percentage;
    progress.device = SETTINGS.getEffectiveDeviceName();
    progress.deviceId = BookOrbitStats::statsDeviceId();
    progress.timestamp = static_cast<int64_t>(timestamp);
    return progress;
  };

  if (decision.acknowledgeStart) {
    BookOrbitProgress ack = makeProgress("/body/DocFragment[1]/body", 0.0f, APP_STATE.bookOrbitResetTimestamp);
    error = session.updateProgress(ack, userRequestedAbort);
    if (error != BookOrbitSyncClient::OK) return StandingResetResult::RequestFailed;
    if (!persistResetMarkerAcknowledged(owner)) return StandingResetResult::PersistenceFailed;
  }

  if (decision.holdUnknown || local.xpath.empty()) return StandingResetResult::HoldUnknown;
  if (!decision.pushAdvance) return StandingResetResult::Completed;
  if (!mayPushLocal) return StandingResetResult::AccountHeld;  // another account's reading event

  BookOrbitProgress advance = makeProgress(local.xpath, local.percentage, localTimestamp);
  error = session.updateProgressAndVerify(advance, userRequestedAbort);
  if (error != BookOrbitSyncClient::OK) return StandingResetResult::RequestFailed;
  pushedLocal = true;
  if (!clearResetMarker()) return StandingResetResult::PersistenceFailed;
  return StandingResetResult::Completed;
}

// What runs on the progress session after the progress decision. Full: stats + bookmarks (open,
// close, sleep, manual). StatsOnly: periodic timer wake -- stats only; bookmarks and the catalog
// never run there (docs/periodic-progress-sync.md). None: the resume compare, which keeps the
// reader waiting as briefly as possible; queued stats and bookmarks stay on the card for the next
// close or sleep. Either way this happens at most once per window, on the session that is already
// open, before the caller's single disconnectWifi().
enum class AfterProgress : uint8_t { Full, StatsOnly, None };

// Stats phase bounds per window (see BookOrbitStats::drainWindow()): other books' non-empty
// queues after the current book, and one deadline for the whole phase.
constexpr size_t OTHER_STATS_BOOKS_PER_WINDOW = 3;
constexpr uint32_t STATS_PHASE_BUDGET_MS = 15000;

// Drains the queued BookOrbit stats AND (Full only) runs a bookmark exchange round, both on the
// SAME session/connection as the progress request that just ran -- unlike KOReaderAutoSync.cpp's
// uploadBookOrbitStats(), which must open a second session because its own session is a
// different client type. Each half is independently idempotent/gated when it has nothing to do
// (e.g. a device with KOSync also configured, whose own window already drained the stats queue
// this wake; or a server that hasn't confirmed hasBookmarkSync), so calling both unconditionally
// here costs nothing extra in that case. The stats phase (current book, then up to
// OTHER_STATS_BOOKS_PER_WINDOW other owner-matching queued books, fairly rotated) runs once under
// one deadline and stops at the first failure that would only repeat -- see drainWindow().
void drainStats(BookOrbitSyncClient::Session& session, const std::string& epubPath, const AfterProgress after) {
  if (after == AfterProgress::None) return;
  const std::string statsHash = ProgressSyncNetwork::binaryDocument(epubPath);
  if (BookOrbitStats::drainPossible() && !statsHash.empty()) {
    BookOrbitStats::WindowLimits limits;
    limits.budgetMs = STATS_PHASE_BUDGET_MS;
    limits.maxOtherBooks = OTHER_STATS_BOOKS_PER_WINDOW;
    const auto window = BookOrbitStats::drainWindow(session, statsHash, limits, userRequestedAbort);
    LOG_DBG("BOAuto", "Stats window: current=%u others=%u scanned=%u stopped=%d", static_cast<unsigned>(window.current),
            static_cast<unsigned>(window.otherAttempted), static_cast<unsigned>(window.scannedEntries),
            window.stopped ? 1 : 0);
  }
  if (after == AfterProgress::Full && !statsHash.empty()) {
    BookOrbitBookmarkSync::sync(session, epubPath, statsHash, userRequestedAbort);
  }
}

// "When positions differ": BookOrbit still serves the very event this device kept its own place
// over (PositionDifferencePolicy::keptStillHolds), and the local event is still the one compared.
// `readerLocal` / `rawOtherAccount`: the raw record when no usable local place exists (a saved page
// outside its count), see PositionDifferencePolicy::keptLocalEvent(). It is never uploadable here.
bool keptStillHolds(const SyncStateNote& note, const bool hasLocal, const bool readerLocal,
                    const bool rawOtherAccount, const uint64_t localTimestamp, const bool localLegacy,
                    const BookOrbitProgress& remote, const bool bookOpen) {
  if (remote.isWebReset() || note.cachePath.empty() || note.owner.empty()) return false;
  if (!PositionDifferencePolicy::keptLocalEvent(hasLocal && note.local.has, readerLocal, rawOtherAccount,
                                                localLegacy || ProgressTimestamp::valid(localTimestamp))) {
    return false;
  }
  PositionDifferencePolicy::Kept kept;
  if (!BookOrbitSyncStateStore::loadKept(note.cachePath, note.owner, note.document, kept)) return false;
  using namespace PositionDifferencePolicy;
  return PositionDifferencePolicy::keptStillHolds(
      kept, static_cast<uint64_t>(remote.timestamp), remote.progress, localTimestamp, localLegacy,
      fromStored(SETTINGS.bookOrbitWhenAhead, true, DEFAULT_AHEAD),
      fromStored(SETTINGS.bookOrbitWhenBehind, true, DEFAULT_BEHIND), bookOpen);
}

// `bookOpen`: the foreground open of this book (an answered Stay is asked again there).
ProgressSyncRetry::Outcome synchronizeProgress(const std::string& epubPath, GfxRenderer* renderer, bool buildIfMissing,
                                               AfterProgress after, const bool bookOpen = false) {
  using ProgressPullPolicy::RemoteState;
  using ProgressPullPolicy::SyncAction;
  using ProgressSyncRetry::Outcome;
  // Whether a failure leaves a local position to upload: decided from the stored record before
  // the network, then from the comparison itself once it was made (only a push leaves one).
  ProgressSyncRetry::Upload upload;
  const auto finish = [&epubPath, &upload](Outcome outcome) {
    ProgressSyncRetry::record(ProgressSyncRetry::Provider::BookOrbit, epubPath, outcome, upload);
    return outcome;
  };
  // Low battery: no EPUB/hash work, radio or retry bookkeeping (the timer is not re-armed either).
  if (!LowBatteryGuard::unattendedAllowed()) {
    LOG_DBG("BOAuto", "Sync: gated out -- low battery");
    return Outcome::NoRetry;
  }
  if (!BOOKORBIT_STORE.hasCredentials()) {
    LOG_DBG("BOAuto", "Sync: gated out -- no BookOrbit credentials configured");
    return finish(Outcome::NoRetry);
  }
  if (epubPath.empty() || !FsHelpers::hasEpubExtension(epubPath)) {
    LOG_DBG("BOAuto", "Sync: gated out -- no EPUB target (path='%s')", epubPath.c_str());
    return finish(Outcome::NoRetry);
  }
  if (WIFI_STORE.getCredentialCount() == 0) {
    LOG_DBG("BOAuto", "Sync: gated out -- no saved WiFi network");
    return finish(Outcome::NoRetry);
  }

  const std::string hash = computeDocumentHash(epubPath);
  LOG_DBG("BOAuto", "Sync: doc='%s' hash=%s", epubPath.c_str(), hash.empty() ? "(empty)" : hash.c_str());
  if (hash.empty()) {
    LOG_DBG("BOAuto", "Sync: gated out -- empty document hash");
    return finish(Outcome::NoRetry);
  }

  if (renderer) {
    if (auto* fcm = renderer->getFontCacheManager()) fcm->forceReleaseTransientCaches();
  }

  auto epub = std::make_shared<Epub>(epubPath, "/.crosspoint");
  if (!loadEpubForSync(*epub, buildIfMissing)) {
    LOG_DBG("BOAuto", "Sync: could not load EPUB%s, skipping", buildIfMissing ? "/build cache" : " from cache");
    return finish(Outcome::NoRetry);
  }

  int spineIndex = 0;
  int pageNumber = 0;
  int pageCount = 0;
  uint64_t localTimestamp = 0;
  bool localLegacy = false;
  // This account's own event that another account's pull replaced comes back before deciding
  // (review 810e8e7 #5); a failure leaves progress.bin as it was and the sync goes on with it.
  ProgressSyncDeferred::restoreHeldForCurrentAccount(epub->getCachePath(), hash);
  ProgressRecord::Owner localOwner;
  bool hasLocal = EpubReaderUtils::loadProgress(epub->getCachePath(), spineIndex, pageNumber, pageCount, localTimestamp,
                                                localLegacy, localOwner);
  const bool rawLocal = hasLocal;  // the record as saved, before the page-count check below
  const auto chapterProgress = hasLocal ? ProgressSyncPosition::chapterProgress(
                                             {spineIndex, pageNumber, pageCount}, epub->getSpineItemsCount())
                                       : std::nullopt;
  hasLocal = chapterProgress.has_value();
  // An event older firmware saved may have been pushed in its paragraph-start format; prove what
  // it pushed from that firmware's own files before resolve() below can rewrite them (review #3).
  std::optional<ProgressSyncPosition::LegacyPush> legacyPush;
  if (hasLocal && BookOrbitSyncState::savedByOlderFirmware(snapshotOf(localTimestamp, localLegacy, localOwner))) {
    legacyPush = ProgressSyncPosition::provenLegacyPush(epub, {spineIndex, pageNumber, pageCount}, hash, localTimestamp);
  }
  float localPercentage = 0.0f;
  SavedProgressPosition saved;
  if (hasLocal) {
    localPercentage = epub->calculateProgress(spineIndex, *chapterProgress);
    saved = ProgressSyncPosition::resolve(epub, CrossPointPosition{spineIndex, pageNumber, pageCount}, hash,
                                          localTimestamp);
    if (!std::isfinite(localPercentage) || localPercentage < 0.0f || localPercentage > 1.0f || saved.xpath.empty()) {
      LOG_ERR("BOAuto", "Sync: invalid local progress; treating it as absent");
      hasLocal = false;
      localPercentage = 0.0f;
      saved = {};
    }
  }

  DeferredProgress deferred;
  const bool hasDeferred = ProgressSyncDeferred::pendingForBook(epubPath, deferred);
  using BookOrbitSyncState::Reason;
  using BookOrbitSyncState::State;
  SyncStateNote draft =
      makeNote(*epub, hash, hasLocal, spineIndex, pageNumber, pageCount, localTimestamp, localLegacy, saved.xpath,
               localOwner);
  draft.legacyAnchor = legacyPush ? legacyPush->xpath : std::string();
  draft.legacyPercentage = legacyPush ? legacyPush->percentage : 0.0f;
  const SyncStateNote note = std::move(draft);
  upload.event = localTimestamp;
  upload.pending = note.uploadOutstanding();
  // The raw record the reader uses (chapter and page, count unchecked) when no usable place exists,
  // and whether it is another account's (recorded owner, else the claim), as the apply decides it:
  // a Stay the apply kept against it still holds on the next automatic sync (keptStillHolds()).
  // Read before the network. Upload eligibility (note, upload) is unchanged.
  const bool readerLocal =
      !hasLocal && rawLocal && spineIndex >= 0 && spineIndex < epub->getSpineItemsCount() && pageNumber >= 0;
  bool rawOtherAccount = false;
  if (readerLocal) {
    BookOrbitSyncState::LocalSnapshot raw = snapshotOf(localTimestamp, localLegacy, localOwner);
    raw.spine = static_cast<uint16_t>(spineIndex);
    raw.page = static_cast<uint16_t>(pageNumber);
    raw.pages = static_cast<uint16_t>(pageCount);
    const std::string rawOwner = BookOrbitSyncStateStore::eventOwner(epub->getCachePath(), raw);
    rawOtherAccount = !rawOwner.empty() && rawOwner != note.owner;
  }
  epub.reset();
  if (renderer) {
    if (auto* fcm = renderer->getFontCacheManager()) fcm->forceReleaseTransientCaches();
  }

  if (!connectToSavedWifi()) {
    LOG_DBG("BOAuto", "Sync: WiFi connect failed or timed out");
    disconnectWifi();
    note.state(State::Pending, Reason::Offline);
    return finish(Outcome::Retry);
  }
  LOG_DBG("BOAuto", "Sync: WiFi connected (%s)", WiFi.SSID().c_str());

  BookOrbitSyncClient::Session session;

  // Gate progress GET/PUT on a confirmed BookOrbit server, same as stats/bookmark sync already
  // are -- otherwise a server that merely speaks the shared KOSync auth dialect but never
  // confirmed BookOrbit (e.g. a plain KOSync endpoint reachable at the same credentials) could
  // read or receive a progress push. After the first confirmation this is a cache hit with no
  // network cost, so only the very first sync after setup pays this extra round trip -- the same
  // cost already accepted for stats capture.
  BookOrbitSyncClient::Capabilities caps;
  const auto capsResult = BookOrbitStats::ensureCapabilitiesConfirmed(session, caps, userRequestedAbort);
  if (capsResult != BookOrbitSyncClient::OK) {
    LOG_DBG("BOAuto", "Sync: gated out -- server not yet confirmed BookOrbit");
    disconnectWifi();
    note.state(State::Pending, Reason::Offline);
    return finish(ProgressSyncRetry::classify<BookOrbitSyncClient>(capsResult, session.lastHttpCode()));
  }

  BookOrbitProgress remote;
  const BookOrbitSyncClient::Error getResult = session.getProgress(hash, remote, userRequestedAbort);
  LOG_DBG("BOAuto", "Sync: remote fetch -> %s (http=%d)", BookOrbitSyncClient::errorString(getResult),
          session.lastHttpCode());
  if (getResult != BookOrbitSyncClient::OK && getResult != BookOrbitSyncClient::NOT_FOUND) {
    disconnectWifi();
    note.state(State::Pending, Reason::Offline);
    return finish(ProgressSyncRetry::classify<BookOrbitSyncClient>(getResult, session.lastHttpCode()));
  }

  if (renderer) {
    if (auto* fcm = renderer->getFontCacheManager()) fcm->forceReleaseTransientCaches();
  }

  const bool validRemote = getResult == BookOrbitSyncClient::OK && std::isfinite(remote.percentage) &&
                           remote.percentage >= 0.0f && remote.percentage <= 1.0f && !remote.progress.empty();
  if (getResult == BookOrbitSyncClient::OK && !validRemote) {
    LOG_ERR("BOAuto", "Sync: rejecting invalid/empty remote progress");
    disconnectWifi();
    return finish(Outcome::Retry);
  }

  if (validRemote) {
    BookOrbitSyncClient::Error resetError = BookOrbitSyncClient::OK;
    bool pushedAfterReset = false;
    const StandingResetResult resetResult = handleStandingReset(session, remote, epubPath, hash, hasLocal,
                                                                localTimestamp, saved, resetError, pushedAfterReset,
                                                                note.owner, !note.foreign);
    if (resetResult != StandingResetResult::NotApplicable) {
      drainStats(session, epubPath, after);
      disconnectWifi();
      if (resetResult == StandingResetResult::Completed) {
        if (pushedAfterReset) note.state(State::Verified);
        return finish(Outcome::Confirmed);
      }
      if (resetResult == StandingResetResult::HoldUnknown) {
        note.state(State::Conflict, Reason::ChronologyUnknown, &remote);
        return finish(Outcome::NoRetry);
      }
      if (resetResult == StandingResetResult::AccountHeld) return finish(Outcome::NoRetry);
      if (resetResult == StandingResetResult::RequestFailed) {
        return finish(ProgressSyncRetry::classify<BookOrbitSyncClient>(resetError, session.lastHttpCode()));
      }
      return finish(Outcome::Retry);
    }
  }

  const RemoteState remoteState =
      getResult == BookOrbitSyncClient::NOT_FOUND ? RemoteState::Missing : RemoteState::Found;
  DeferredProgress remoteCandidate;
  if (validRemote) {
    remoteCandidate.provider = static_cast<uint8_t>(ProgressSyncRetry::Provider::BookOrbit);
    remoteCandidate.path = epubPath;
    remoteCandidate.document = hash;
    remoteCandidate.xpath = remote.progress;
    remoteCandidate.percentage = remote.percentage;
    remoteCandidate.timestamp = static_cast<uint64_t>(remote.timestamp);
    remoteCandidate.bookOrbitReset = remote.isWebReset();
    remoteCandidate.owner = note.owner;
  }
  const bool localSameRemote = note.sameAsRemote(hasLocal, validRemote, saved.xpath, remote);
  const bool localSameDeferred = hasLocal && hasDeferred && !deferred.xpath.empty() && saved.xpath == deferred.xpath;
  const bool remoteSameDeferred = validRemote && hasDeferred && deferred.samePositionAs(remoteCandidate);
  const SyncAction action =
      hasLocal && localLegacy
          ? ProgressPullPolicy::decideLegacy(remoteState, hasDeferred)
          : ProgressPullPolicy::decide({hasLocal, localTimestamp, remoteState,
                                        validRemote ? static_cast<uint64_t>(remote.timestamp) : 0, localSameRemote,
                                        hasDeferred, hasDeferred ? deferred.timestamp : 0, localSameDeferred,
                                        remoteSameDeferred});
  LOG_DBG("BOAuto", "Sync: local=%s%.4f@%llu remote=%s%.4f@%lld deferred=%s%.4f@%llu action=%u",
          hasLocal ? "" : "none ", localPercentage, static_cast<unsigned long long>(localTimestamp),
          remoteState == RemoteState::Found ? "" : "none ", validRemote ? remote.percentage : 0.0f,
          static_cast<long long>(remote.timestamp), hasDeferred ? "" : "none ",
          hasDeferred ? deferred.percentage : 0.0f,
          static_cast<unsigned long long>(hasDeferred ? deferred.timestamp : 0), static_cast<unsigned>(action));
  // The comparison was made: only a push still to be confirmed leaves an upload behind.
  upload.pending = action == SyncAction::PushLocal && !note.foreign;

  if (action == SyncAction::PullRemote &&
      keptStillHolds(note, hasLocal, readerLocal, rawOtherAccount, localTimestamp, localLegacy, remote, bookOpen)) {
    // Neither staged again (no handoff, no sleep-frame or quick-resume churn) nor pushed over:
    // BookOrbit's record is newer, and only a newer local event (a page turn) is uploaded.
    LOG_INF("BOAuto", "Sync: BookOrbit's newer position was kept out on this device; not moving, not uploading");
    note.state(State::Conflict, Reason::KeptLocal, &remote);
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::Confirmed);
  }

  // A saved local event that decide() could not use (unusable page count) still orders by its own
  // time: an older remote is not staged over it, and an unknown time stages nothing.
  const auto unusable = action == SyncAction::PullRemote
                            ? ProgressPullPolicy::unusableLocal(rawLocal, hasLocal, localLegacy, localTimestamp,
                                                               static_cast<uint64_t>(remote.timestamp),
                                                               remoteCandidate.bookOrbitReset)
                            : ProgressPullPolicy::UnusableLocal::None;
  if (unusable == ProgressPullPolicy::UnusableLocal::Unknown) {
    LOG_INF("BOAuto", "Sync: local event has no usable time; nothing staged");
    note.state(State::Conflict, Reason::ChronologyUnknown, &remote);
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::NoRetry);
  }
  if (unusable == ProgressPullPolicy::UnusableLocal::LocalNewer) {
    LOG_INF("BOAuto", "Sync: local event is newer than BookOrbit's; not staged, nothing uploaded");
    note.state(State::Pending, Reason::LocalChanged);
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::NoRetry);
  }

  if (action == SyncAction::PullRemote) {
    // A headless retry of a closed book never evicts the open book's staged remote: not staged now,
    // and nothing is owed (upload.pending is false), so the chain ends; the book's next sync pulls it.
    const bool evicts = renderer == nullptr && ProgressSyncDeferred::wouldEvictOpenBook(remoteCandidate);
    if (evicts) LOG_INF("BOAuto", "Sync: newer remote kept on the server; the open book's staged position stays");
    const bool staged = !evicts && ProgressSyncDeferred::stage(remoteCandidate);
    if (staged) note.state(State::Pending, Reason::RemoteNewerStaged, &remote);
    drainStats(session, epubPath, after);
    disconnectWifi();
    if (!staged) return finish(Outcome::Retry);
    return finish(Outcome::Confirmed);
  }

  if (action == SyncAction::HoldUnknown || action == SyncAction::Abort) {
    note.state(State::Conflict, Reason::ChronologyUnknown, validRemote ? &remote : nullptr);
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::NoRetry);
  }

  if (action == SyncAction::AlreadySynced) note.state(State::Verified);
  if (action == SyncAction::HoldDeferred) note.state(State::Pending, Reason::RemoteNewerStaged);
  if (action != SyncAction::PushLocal) {
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::Confirmed);
  }

  // Never upload another account's reading event with these credentials, and never re-arm a
  // retry for it: only a new reading event (claimed by this account) is pushed.
  if (note.foreign) {
    LOG_INF("BOAuto", "Sync: local position belongs to a previous BookOrbit account; not uploading");
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::NoRetry);
  }

  // Fresh remote state was just fetched: if it is the very record the server kept against this
  // same local event last time, replaying the push would only be dropped again (3.11).
  if (validRemote && note.repeatSuppressed(remote)) {
    LOG_INF("BOAuto", "Sync: server still keeps another position for this local event; holding");
    drainStats(session, epubPath, after);
    disconnectWifi();
    return finish(Outcome::NoRetry);
  }

  if (renderer) {
    if (auto* fcm = renderer->getFontCacheManager()) fcm->forceReleaseTransientCaches();
  }

  BookOrbitProgress toPush;
  toPush.document = hash;
  toPush.progress = saved.xpath;
  toPush.percentage = saved.percentage;
  toPush.device = SETTINGS.getEffectiveDeviceName();
  toPush.deviceId = BookOrbitStats::statsDeviceId();
  toPush.timestamp = static_cast<int64_t>(localTimestamp);

  LOG_DBG("BOAuto", "Push: sending document=%s device=%s percentage=%.4f xpath=%s", toPush.document.c_str(),
          toPush.device.c_str(), toPush.percentage, toPush.progress.c_str());

  BookOrbitProgress selected;
  const BookOrbitSyncClient::Error putResult = session.updateProgressAndVerify(toPush, userRequestedAbort, &selected);
  note.pushed(putResult, selected);
  LOG_DBG("BOAuto", "Push result: %s (http=%d, local=%.4f)", BookOrbitSyncClient::errorString(putResult),
          session.lastHttpCode(), localPercentage);
  const auto outcome = finish(ProgressSyncRetry::classify<BookOrbitSyncClient>(putResult, session.lastHttpCode()));
  if (putResult == BookOrbitSyncClient::OK) drainStats(session, epubPath, after);
  disconnectWifi();
  return outcome;
}

}  // namespace

SyncNowResult syncNow(const std::string& epubPath, GfxRenderer& renderer, std::string& errorDetail) {
  errorDetail.clear();
  if (!BOOKORBIT_STORE.hasCredentials()) {
    LOG_DBG("BOAuto", "SyncNow: gated out -- no BookOrbit credentials configured");
    return SyncNowResult::NO_CREDENTIALS;
  }
  if (epubPath.empty() || !FsHelpers::hasEpubExtension(epubPath)) {
    LOG_DBG("BOAuto", "SyncNow: gated out -- no open EPUB (path='%s')", epubPath.c_str());
    return SyncNowResult::NO_OPEN_BOOK;
  }

  const std::string hash = computeDocumentHash(epubPath);
  if (hash.empty()) {
    LOG_DBG("BOAuto", "SyncNow: gated out -- empty document hash");
    return SyncNowResult::NO_OPEN_BOOK;
  }

  // Consume any earlier headless handoff before calculating the local side. There is no provider
  // session yet, so Section/layout work cannot overlap retained TLS buffers.
  if (!ProgressSyncNetwork::active()) ProgressSyncDeferred::applyForBook(epubPath, renderer);
  if (auto* fcm = renderer.getFontCacheManager()) fcm->forceReleaseTransientCaches();

  // Prepare and release the local EPUB before connecting. This makes manual sync use the same
  // validated timestamp ordering as automatic sync and preserves heap for TLS.
  auto epub = std::make_shared<Epub>(epubPath, "/.crosspoint");
  if (!loadEpubForSync(*epub, /*buildIfMissing=*/true)) {
    LOG_DBG("BOAuto", "SyncNow: could not load/build epub, giving up");
    return SyncNowResult::LOCAL_LOAD_FAILED;
  }

  int spineIndex = 0;
  int pageNumber = 0;
  int pageCount = 0;
  uint64_t localTimestamp = 0;
  bool localLegacy = false;
  // This account's own event that another account's pull replaced comes back before deciding
  // (review 810e8e7 #5); a failure leaves progress.bin as it was and the sync goes on with it.
  ProgressSyncDeferred::restoreHeldForCurrentAccount(epub->getCachePath(), hash);
  ProgressRecord::Owner localOwner;
  bool hasLocal = EpubReaderUtils::loadProgress(epub->getCachePath(), spineIndex, pageNumber, pageCount, localTimestamp,
                                                localLegacy, localOwner);
  const bool rawLocal = hasLocal;  // the record as saved, before the page-count check below
  const auto chapterProgress = hasLocal ? ProgressSyncPosition::chapterProgress(
                                             {spineIndex, pageNumber, pageCount}, epub->getSpineItemsCount())
                                       : std::nullopt;
  hasLocal = chapterProgress.has_value();
  // An event older firmware saved may have been pushed in its paragraph-start format; prove what
  // it pushed from that firmware's own files before resolve() below can rewrite them (review #3).
  std::optional<ProgressSyncPosition::LegacyPush> legacyPush;
  if (hasLocal && BookOrbitSyncState::savedByOlderFirmware(snapshotOf(localTimestamp, localLegacy, localOwner))) {
    legacyPush = ProgressSyncPosition::provenLegacyPush(epub, {spineIndex, pageNumber, pageCount}, hash, localTimestamp);
  }
  float localPercentage = 0.0f;
  SavedProgressPosition saved;
  if (hasLocal) {
    localPercentage = epub->calculateProgress(spineIndex, *chapterProgress);
    saved = ProgressSyncPosition::resolve(epub, CrossPointPosition{spineIndex, pageNumber, pageCount}, hash,
                                          localTimestamp);
    if (!std::isfinite(localPercentage) || localPercentage < 0.0f || localPercentage > 1.0f || saved.xpath.empty()) {
      hasLocal = false;
      localPercentage = 0.0f;
      saved = {};
    }
  }
  using BookOrbitSyncState::Reason;
  using BookOrbitSyncState::State;
  SyncStateNote draft =
      makeNote(*epub, hash, hasLocal, spineIndex, pageNumber, pageCount, localTimestamp, localLegacy, saved.xpath,
               localOwner);
  draft.legacyAnchor = legacyPush ? legacyPush->xpath : std::string();
  draft.legacyPercentage = legacyPush ? legacyPush->percentage : 0.0f;
  const SyncStateNote note = std::move(draft);
  epub.reset();
  if (auto* fcm = renderer.getFontCacheManager()) fcm->forceReleaseTransientCaches();

  if (!connectToSavedWifi()) {
    LOG_DBG("BOAuto", "SyncNow: WiFi connect failed or timed out, giving up");
    disconnectWifi();
    note.state(State::Pending, Reason::Offline);
    return SyncNowResult::NO_WIFI;
  }
  LOG_DBG("BOAuto", "SyncNow: WiFi connected (%s)", WiFi.SSID().c_str());

  SyncNowResult result = SyncNowResult::ALREADY_SYNCED;
  bool applyDeferred = false;
  {
    BookOrbitSyncClient::Session session;
    BookOrbitSyncClient::Capabilities caps;
    const BookOrbitSyncClient::Error capsResult =
        BookOrbitStats::ensureCapabilitiesConfirmed(session, caps, userRequestedAbort);
    if (capsResult != BookOrbitSyncClient::OK) {
      LOG_DBG("BOAuto", "SyncNow: gated out -- server not yet confirmed BookOrbit");
      disconnectWifi();
      errorDetail = BookOrbitSyncClient::errorString(capsResult);
      note.state(State::Pending, Reason::Offline);
      return SyncNowResult::NETWORK_ERROR;
    }

    BookOrbitProgress remote;
    const BookOrbitSyncClient::Error getResult = session.getProgress(hash, remote, userRequestedAbort);
    if (getResult != BookOrbitSyncClient::OK && getResult != BookOrbitSyncClient::NOT_FOUND) {
      LOG_DBG("BOAuto", "SyncNow: remote fetch failed (%d), giving up", getResult);
      disconnectWifi();
      errorDetail = BookOrbitSyncClient::errorString(getResult);
      note.state(State::Pending, Reason::Offline);
      return SyncNowResult::NETWORK_ERROR;
    }
    const bool validRemote = getResult == BookOrbitSyncClient::OK && std::isfinite(remote.percentage) &&
                             remote.percentage >= 0.0f && remote.percentage <= 1.0f && !remote.progress.empty();
    if (getResult == BookOrbitSyncClient::OK && !validRemote) {
      disconnectWifi();
      errorDetail = BookOrbitSyncClient::errorString(BookOrbitSyncClient::JSON_ERROR);
      return SyncNowResult::NETWORK_ERROR;
    }

    if (validRemote) {
      BookOrbitSyncClient::Error resetError = BookOrbitSyncClient::OK;
      bool pushedAfterReset = false;
      const StandingResetResult resetResult = handleStandingReset(session, remote, epubPath, hash, hasLocal,
                                                                  localTimestamp, saved, resetError, pushedAfterReset,
                                                                note.owner, !note.foreign);
      if (resetResult != StandingResetResult::NotApplicable) {
        if (resetResult == StandingResetResult::RequestFailed) {
          disconnectWifi();
          errorDetail = BookOrbitSyncClient::errorString(resetError);
          return SyncNowResult::NETWORK_ERROR;
        }
        if (resetResult == StandingResetResult::PersistenceFailed) {
          disconnectWifi();
          return SyncNowResult::LOCAL_LOAD_FAILED;
        }
        if (resetResult == StandingResetResult::HoldUnknown) {
          note.state(State::Conflict, Reason::ChronologyUnknown, &remote);
          disconnectWifi();
          errorDetail = "Progress timestamp unavailable; local position was preserved";
          return SyncNowResult::CHRONOLOGY_UNAVAILABLE;
        }
        if (resetResult == StandingResetResult::AccountHeld) {
          disconnectWifi();
          return SyncNowResult::ACCOUNT_HELD;
        }
        if (pushedAfterReset) note.state(State::Verified);
        ProgressSyncRetry::confirm(ProgressSyncRetry::Provider::BookOrbit, epubPath);
        drainStats(session, epubPath, AfterProgress::Full);
        disconnectWifi();
        KOReaderAutoSync::recordProviderSuccess(true);
        return pushedAfterReset ? SyncNowResult::PUSHED : SyncNowResult::ALREADY_SYNCED;
      }
    }

    DeferredProgress deferred;
    const bool hasDeferred = ProgressSyncDeferred::pendingForBook(epubPath, deferred);
    const auto remoteState = getResult == BookOrbitSyncClient::NOT_FOUND ? ProgressPullPolicy::RemoteState::Missing
                                                                         : ProgressPullPolicy::RemoteState::Found;
    DeferredProgress remoteCandidate;
    if (validRemote) {
      remoteCandidate.provider = static_cast<uint8_t>(ProgressSyncRetry::Provider::BookOrbit);
      remoteCandidate.path = epubPath;
      remoteCandidate.document = hash;
      remoteCandidate.xpath = remote.progress;
      remoteCandidate.percentage = remote.percentage;
      remoteCandidate.timestamp = static_cast<uint64_t>(remote.timestamp);
      remoteCandidate.bookOrbitReset = remote.isWebReset();
      remoteCandidate.owner = note.owner;
    }
    const auto action =
        hasLocal && localLegacy
            ? ProgressPullPolicy::decideLegacy(remoteState, hasDeferred)
            : ProgressPullPolicy::decide(
                  {hasLocal, localTimestamp, remoteState, validRemote ? static_cast<uint64_t>(remote.timestamp) : 0,
                   note.sameAsRemote(hasLocal, validRemote, saved.xpath, remote), hasDeferred,
                   hasDeferred ? deferred.timestamp : 0,
                   hasLocal && hasDeferred && !deferred.xpath.empty() && saved.xpath == deferred.xpath,
                   validRemote && hasDeferred && deferred.samePositionAs(remoteCandidate)});

    // As in synchronizeProgress(): a saved local event with an unusable page count still orders by
    // its own time before anything is staged.
    const auto unusable = action == ProgressPullPolicy::SyncAction::PullRemote
                              ? ProgressPullPolicy::unusableLocal(rawLocal, hasLocal, localLegacy, localTimestamp,
                                                                 static_cast<uint64_t>(remote.timestamp),
                                                                 remoteCandidate.bookOrbitReset)
                              : ProgressPullPolicy::UnusableLocal::None;
    if (unusable == ProgressPullPolicy::UnusableLocal::Unknown) {
      note.state(State::Conflict, Reason::ChronologyUnknown, &remote);
      drainStats(session, epubPath, AfterProgress::Full);
      disconnectWifi();
      errorDetail = "Progress timestamp unavailable; local position was preserved";
      return SyncNowResult::CHRONOLOGY_UNAVAILABLE;
    }
    if (unusable == ProgressPullPolicy::UnusableLocal::LocalNewer) {
      note.state(State::Pending, Reason::LocalChanged);
      drainStats(session, epubPath, AfterProgress::Full);
      disconnectWifi();
      return SyncNowResult::CONFLICT;
    }
    if (action == ProgressPullPolicy::SyncAction::PullRemote) {
      if (!validRemote || !ProgressSyncDeferred::stage(remoteCandidate)) {
        disconnectWifi();
        return SyncNowResult::LOCAL_LOAD_FAILED;
      }
      note.state(State::Pending, Reason::RemoteNewerStaged, &remote);
      result = SyncNowResult::PULLED;
      applyDeferred = true;
    } else if (action == ProgressPullPolicy::SyncAction::PushLocal && note.foreign) {
      drainStats(session, epubPath, AfterProgress::Full);
      disconnectWifi();
      return SyncNowResult::ACCOUNT_HELD;
    } else if (action == ProgressPullPolicy::SyncAction::PushLocal && validRemote && note.repeatSuppressed(remote)) {
      // Fresh remote is the same record the server kept against this local event last time.
      drainStats(session, epubPath, AfterProgress::Full);
      disconnectWifi();
      return SyncNowResult::CONFLICT;
    } else if (action == ProgressPullPolicy::SyncAction::PushLocal) {
      BookOrbitProgress toPush;
      toPush.document = hash;
      toPush.progress = saved.xpath;
      toPush.percentage = saved.percentage;
      toPush.device = SETTINGS.getEffectiveDeviceName();
      toPush.deviceId = BookOrbitStats::statsDeviceId();
      toPush.timestamp = static_cast<int64_t>(localTimestamp);
      BookOrbitProgress selected;
      const BookOrbitSyncClient::Error putResult = session.updateProgressAndVerify(toPush, userRequestedAbort, &selected);
      const auto classified = note.pushed(putResult, selected);
      if (putResult != BookOrbitSyncClient::OK) {
        disconnectWifi();
        errorDetail = BookOrbitSyncClient::errorString(putResult);
        return classified.state == State::Conflict ? SyncNowResult::CONFLICT : SyncNowResult::NETWORK_ERROR;
      }
      result = SyncNowResult::PUSHED;
    } else if (action == ProgressPullPolicy::SyncAction::HoldDeferred) {
      applyDeferred = true;
    } else if (action == ProgressPullPolicy::SyncAction::HoldUnknown ||
               action == ProgressPullPolicy::SyncAction::Abort) {
      note.state(State::Conflict, Reason::ChronologyUnknown, validRemote ? &remote : nullptr);
      disconnectWifi();
      errorDetail = "Progress timestamp unavailable; local position was preserved";
      return SyncNowResult::CHRONOLOGY_UNAVAILABLE;
    }

    ProgressSyncRetry::confirm(ProgressSyncRetry::Provider::BookOrbit, epubPath);
    drainStats(session, epubPath, AfterProgress::Full);
    disconnectWifi();
  }

  // The scoped Session (including its SecureHttpClient transport) is destroyed before mapping.
  // "When positions differ" decides here as on every trigger, except that this screen, which the
  // reader opened to sync, asks for Stay as it does for Ask (BookOrbitManualSyncActivity): Stay
  // stays preselected and only an explicit Jump answer moves. It never jumps past the settings.
  const ProgressSyncDeferred::ManualSyncChoice manualSyncChoice;
  if (applyDeferred && !ProgressSyncDeferred::applyForBook(epubPath, renderer)) {
    using ProgressSyncDeferred::ApplyResult;
    const ApplyResult applied = ProgressSyncDeferred::lastApplyResult();
    if (applied == ApplyResult::Kept || applied == ApplyResult::AwaitingChoice) {
      KOReaderAutoSync::recordProviderSuccess(true);
      return applied == ApplyResult::Kept ? SyncNowResult::KEPT_LOCAL : SyncNowResult::CHOICE_NEEDED;
    }
    // The staged record was this event on its own page: nothing moved, and the record is now
    // remembered as equivalent. A success with nothing to change, never a load failure.
    if (applied == ApplyResult::SamePosition) {
      KOReaderAutoSync::recordProviderSuccess(true);
      return SyncNowResult::ALREADY_SYNCED;
    }
    // This device's saved event is newer than the remote that was pulled (its page did not fit its
    // count, so it was not compared above): kept, nothing uploaded for it. Reading on saves a
    // usable newer event that syncs normally.
    if (applied == ApplyResult::LocalNewer) {
      note.state(State::Pending, Reason::LocalChanged);
      return SyncNowResult::CONFLICT;
    }
    // This device's event has no usable time: held (the handoff stays staged), never guessed.
    if (applied == ApplyResult::ChronologyHeld) {
      errorDetail = "Progress timestamp unavailable; local position was preserved";
      return SyncNowResult::CHRONOLOGY_UNAVAILABLE;
    }
    // Still staged and unapplied (its chapter is not laid out here): never reported as applied.
    DeferredProgress pending;
    if (!ProgressSyncDeferred::pendingForBook(epubPath, pending)) return SyncNowResult::LOCAL_LOAD_FAILED;
    KOReaderAutoSync::recordProviderSuccess(true);
    return SyncNowResult::PULL_PENDING;
  }
  if (applyDeferred) {
    result = SyncNowResult::PULLED;
    DeferredProgress pending;
    if (!ProgressSyncDeferred::pendingForBook(epubPath, pending)) {
      // Applied: the new local record IS the server's selected record (origin time preserved).
      SyncStateNote appliedNote = note;
      appliedNote.local = BookOrbitSyncStateStore::readLocal(note.cachePath);
      appliedNote.state(State::Verified);
    }
  } else if (result == SyncNowResult::ALREADY_SYNCED) {
    note.state(State::Verified);
  }
  KOReaderAutoSync::recordProviderSuccess(true);
  return result;
}

BookOrbitSyncState::State bookState(const std::string& epubPath) {
  if (epubPath.empty() || !FsHelpers::hasEpubExtension(epubPath)) return BookOrbitSyncState::State::Local;
  Epub epub(epubPath, "/.crosspoint");
  return BookOrbitSyncStateStore::current(epub.getCachePath(), computeDocumentHash(epubPath));
}

void syncOnSleep(GfxRenderer& renderer) {
  if (!APP_STATE.lastSleepFromReader) {
    LOG_DBG("BOAuto", "Sync: gated out -- last sleep wasn't from the reader");
    return;
  }
  const std::string path = APP_STATE.openEpubPath;
  if (synchronizeProgress(path, &renderer, /*buildIfMissing=*/false, AfterProgress::Full) ==
      ProgressSyncRetry::Outcome::Confirmed) {
    KOReaderAutoSync::recordProviderSuccess(false);
  }
  // synchronizeProgress's Session and TLS transport have been destroyed before layout work.
  if (!ProgressSyncNetwork::active()) ProgressSyncDeferred::applyForBook(path, renderer);
}

ResumeResult syncOnResume(const std::string& epubPath, GfxRenderer& renderer) {
  const auto outcome = synchronizeProgress(epubPath, &renderer, /*buildIfMissing=*/false, AfterProgress::None);
  if (outcome == ProgressSyncRetry::Outcome::Confirmed) KOReaderAutoSync::recordProviderSuccess(false);
  ResumeResult result;
  result.interrupted = ProgressSyncNetwork::interrupted();
  DeferredProgress staged;
  result.remoteStaged = ProgressSyncDeferred::pendingForBook(epubPath, staged);
  return result;
}

void syncHeadlessly(const std::string& epubPath) {
  if (synchronizeProgress(epubPath, nullptr, /*buildIfMissing=*/false, AfterProgress::StatsOnly) ==
      ProgressSyncRetry::Outcome::Confirmed) {
    KOReaderAutoSync::recordProviderSuccess(false);
  }
}

void syncOnClose(GfxRenderer& renderer) {
  const std::string path = APP_STATE.openEpubPath;
  if (synchronizeProgress(path, &renderer, /*buildIfMissing=*/false, AfterProgress::Full) ==
      ProgressSyncRetry::Outcome::Confirmed) {
    KOReaderAutoSync::recordProviderSuccess(true);
  }
  if (!ProgressSyncNetwork::active()) ProgressSyncDeferred::applyForBook(path, renderer);
}

void syncOnOpen(const std::string& epubPath, GfxRenderer& renderer) {
  if (synchronizeProgress(epubPath, &renderer, /*buildIfMissing=*/true, AfterProgress::Full, /*bookOpen=*/true) ==
      ProgressSyncRetry::Outcome::Confirmed) {
    KOReaderAutoSync::recordProviderSuccess(true);
  }
  if (!ProgressSyncNetwork::active()) ProgressSyncDeferred::applyForBook(epubPath, renderer);
}

}  // namespace BookOrbitAutoSync
