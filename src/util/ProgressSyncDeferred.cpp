#include "ProgressSyncDeferred.h"

#include <FsHelpers.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <Epub/Section.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <memory>
#include <optional>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "Epub.h"
#include "ProgressMapper.h"
#include "BookOrbitSyncStateStore.h"
#include "ProgressSyncNetwork.h"
#include "PageStartRecord.h"
#include "ProgressSyncPosition.h"
#include "activities/reader/EpubReaderUtils.h"
#include "components/UITheme.h"

namespace ProgressSyncDeferred {
namespace {
constexpr char SLEEP_FRAME_FILE[] = "/.crosspoint/sleep_frame.bin";

std::optional<ReaderRenderSpec> mappingRenderSpec(GfxRenderer& renderer) {
  const auto previousOrientation = renderer.getOrientation();
  switch (SETTINGS.orientation) {
    case CrossPointSettings::PORTRAIT: renderer.setOrientation(GfxRenderer::Portrait); break;
    case CrossPointSettings::LANDSCAPE_CW: renderer.setOrientation(GfxRenderer::LandscapeClockwise); break;
    case CrossPointSettings::INVERTED: renderer.setOrientation(GfxRenderer::PortraitInverted); break;
    case CrossPointSettings::LANDSCAPE_CCW: renderer.setOrientation(GfxRenderer::LandscapeCounterClockwise); break;
  }
  int top;
  int right;
  int bottom;
  int left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  top += SETTINGS.screenMargin;
  left += SETTINGS.screenMargin;
  right += SETTINGS.screenMargin;
  bottom += std::max(SETTINGS.screenMargin, static_cast<uint8_t>(UITheme::getInstance().getStatusBarHeight()));

  const int viewportWidth = renderer.getScreenWidth() - left - right;
  const int viewportHeight = renderer.getScreenHeight() - top - bottom;
  renderer.setOrientation(previousOrientation);
  if (viewportWidth <= 0 || viewportHeight <= 0 || viewportWidth > UINT16_MAX || viewportHeight > UINT16_MAX) {
    LOG_ERR("SyncDef", "Invalid viewport for deferred progress mapping: %dx%d", viewportWidth, viewportHeight);
    return std::nullopt;
  }
  return SETTINGS.readerRenderSpec(static_cast<uint16_t>(viewportWidth), static_cast<uint16_t>(viewportHeight));
}

bool persistClear(bool disableQuickResume = false, const DeferredProgress* applied = nullptr) {
  const DeferredProgress before = APP_STATE.deferredProgress;
  const bool oldQuickResumeEligible = APP_STATE.quickResumeSkipRenderEligible;
  const std::string oldResetPath = APP_STATE.bookOrbitResetPath;
  const std::string oldResetDocument = APP_STATE.bookOrbitResetDocument;
  const uint64_t oldResetTimestamp = APP_STATE.bookOrbitResetTimestamp;
  const bool oldResetAcknowledged = APP_STATE.bookOrbitResetAcknowledged;
  const std::string oldResetOwner = APP_STATE.bookOrbitResetOwner;
  APP_STATE.deferredProgress.clear();
  if (disableQuickResume) APP_STATE.quickResumeSkipRenderEligible = false;
  if (applied && applied->provider == 2) {
    if (applied->bookOrbitReset) {
      APP_STATE.bookOrbitResetPath = applied->path;
      APP_STATE.bookOrbitResetDocument = applied->document;
      APP_STATE.bookOrbitResetTimestamp = applied->timestamp;
      APP_STATE.bookOrbitResetAcknowledged = false;
      APP_STATE.bookOrbitResetOwner = applied->owner;  // the account whose reset was applied
    } else if (APP_STATE.bookOrbitResetPath == applied->path &&
               APP_STATE.bookOrbitResetDocument == applied->document &&
               (APP_STATE.bookOrbitResetOwner.empty() || APP_STATE.bookOrbitResetOwner == applied->owner)) {
      // This account moved on from its own (or an unattributed) reset; another account's stays.
      APP_STATE.bookOrbitResetPath.clear();
      APP_STATE.bookOrbitResetDocument.clear();
      APP_STATE.bookOrbitResetTimestamp = 0;
      APP_STATE.bookOrbitResetAcknowledged = false;
      APP_STATE.bookOrbitResetOwner.clear();
    }
  }
  if (APP_STATE.saveToFile()) return true;
  APP_STATE.deferredProgress = before;
  APP_STATE.quickResumeSkipRenderEligible = oldQuickResumeEligible;
  APP_STATE.bookOrbitResetPath = oldResetPath;
  APP_STATE.bookOrbitResetDocument = oldResetDocument;
  APP_STATE.bookOrbitResetTimestamp = oldResetTimestamp;
  APP_STATE.bookOrbitResetAcknowledged = oldResetAcknowledged;
  APP_STATE.bookOrbitResetOwner = oldResetOwner;
  LOG_ERR("SyncDef", "Could not clear deferred progress state");
  return false;
}

// A BookOrbit handoff applies only under the account that fetched it. Entries without an owner
// were staged by firmware before 1215 and cannot be attributed: credential changes never cleared
// them, so they may belong to a replaced account. They are kept (state.json) but never applied;
// the current account's next GET re-stages whatever its server holds, so nothing of the right
// account is lost, and a later candidate replaces the legacy entry. KOReader (provider 1) is
// unaffected.
bool ownerMatches(const DeferredProgress& deferred) {
  if (deferred.provider != 2) return true;
  if (deferred.owner.empty()) return false;
  return deferred.owner == BookOrbitSyncStateStore::currentOwner();
}

std::string expectedDocument(const DeferredProgress& deferred) {
  if (deferred.provider == 2) return ProgressSyncNetwork::binaryDocument(deferred.path);
  return {};
}

// --- "When positions differ" ---------------------------------------------------------------------
using PositionDifferencePolicy::Direction;
using PositionDifferencePolicy::Step;

Step positionStep(const DeferredProgress& deferred, const Direction direction) {
  using namespace PositionDifferencePolicy;
  return decide(direction, fromStored(SETTINGS.bookOrbitWhenAhead, true, DEFAULT_AHEAD),
                fromStored(SETTINGS.bookOrbitWhenBehind, true, DEFAULT_BEHIND), deferred.userChoseJump);
}

// Live ManualSyncChoice scopes (manual "Sync now" only).
int manualSyncChoices = 0;

Step manualSyncStep(const DeferredProgress& deferred, const Direction direction) {
  using namespace PositionDifferencePolicy;
  return decideOnManualSync(direction, fromStored(SETTINGS.bookOrbitWhenAhead, true, DEFAULT_AHEAD),
                            fromStored(SETTINGS.bookOrbitWhenBehind, true, DEFAULT_BEHIND), deferred.userChoseJump);
}

const char* directionName(const Direction direction) {
  return direction == Direction::Ahead ? "ahead" : "behind";
}

// The staged event that awaits the reader's answer (in memory: an answer is only ever given on the
// screen that asked, and a reboot asks again).
struct Awaiting {
  bool active = false;
  std::string path;
  // The account and book identity of the staged event the question was asked about: the slot can be
  // replaced by another account's or document's record at the same path, timestamp and xpath.
  std::string owner;
  std::string document;
  uint64_t timestamp = 0;
  std::string xpath;
  std::string cachePath;
  uint64_t localTimestamp = 0;
  bool localLegacy = false;
  PositionChoice choice;
};
Awaiting awaiting;
Direction keptDirection = Direction::Unknown;

// The local place is another known account's reading event (recorded with it or claimed by it):
// not this account's to keep or ask about. Such an event is held for its own account before the
// apply replaces it (holdBeforeReplace), exactly as before this setting existed.
bool localOfAnotherAccount(const std::string& cachePath, const DeferredProgress& deferred, const int spine,
                           const int page, const int pages, const uint64_t timestamp, const bool legacy,
                           const ProgressRecord::Owner& owner) {
  BookOrbitSyncState::LocalSnapshot local;
  local.has = true;
  local.timestamp = timestamp;
  local.legacy = legacy;
  local.spine = static_cast<uint16_t>(spine);
  local.page = static_cast<uint16_t>(page);
  local.pages = static_cast<uint16_t>(pages);
  local.owner = owner;
  const std::string eventOwner = BookOrbitSyncStateStore::eventOwner(cachePath, local);
  return !eventOwner.empty() && eventOwner != deferred.owner;
}

// -1 when the saved page does not fit its count: unknown, never a made-up percentage (the question
// then shows the chapter only).
float localPercentage(const std::shared_ptr<Epub>& epub, const int spine, const int page, const int pages) {
  const auto fraction = ProgressSyncPosition::chapterProgress({spine, page, pages}, epub->getSpineItemsCount());
  return fraction ? epub->calculateProgress(spine, *fraction) : -1.0f;
}

void awaitChoice(const DeferredProgress& deferred, const std::shared_ptr<Epub>& epub, const Direction direction,
                 const int spine, const int page, const int pages, const uint64_t localTimestamp,
                 const bool localLegacy, const int remoteSpine, const bool stayIsTheSetting = false) {
  awaiting.active = true;
  awaiting.path = deferred.path;
  awaiting.owner = deferred.owner;
  awaiting.document = deferred.document;
  awaiting.timestamp = deferred.timestamp;
  awaiting.xpath = deferred.xpath;
  awaiting.cachePath = epub->getCachePath();
  awaiting.localTimestamp = localTimestamp;
  awaiting.localLegacy = localLegacy;
  awaiting.choice.direction = direction;
  awaiting.choice.remotePercentage = deferred.percentage;
  awaiting.choice.localPercentage = localPercentage(epub, spine, page, pages);
  awaiting.choice.localSpine = spine;
  awaiting.choice.remoteSpine = remoteSpine;
  awaiting.choice.stayIsTheSetting = stayIsTheSetting;
  LOG_INF("SyncDef", "BookOrbit's newer position is further %s; held for the reader's choice%s", directionName(direction),
          stayIsTheSetting ? " (manual sync, setting Stay)" : "");
}

// Stay: progress.bin is not touched and nothing is uploaded for this remote; the handoff goes and
// the event is remembered as kept (PositionDifferencePolicy::Kept) for later automatic syncs. A
// kept record that cannot be written only means the next sync decides again.
bool keepStaged(const DeferredProgress& deferred, const std::string& cachePath, const Direction direction,
                const bool answered, const uint64_t localTimestamp, const bool localLegacy) {
  PositionDifferencePolicy::Kept kept;
  kept.remoteTimestamp = deferred.timestamp;
  kept.remoteXpath = deferred.xpath;
  kept.localTimestamp = localTimestamp;
  kept.localLegacy = localLegacy;
  kept.direction = direction;
  kept.answered = answered;
  if (!BookOrbitSyncStateStore::saveKept(cachePath, deferred.owner, deferred.document, kept)) {
    LOG_ERR("SyncDef", "Could not remember the kept BookOrbit position; the next sync decides again");
  }
  BookOrbitSyncState::Record record;
  record.owner = deferred.owner;
  record.document = deferred.document;
  record.state = BookOrbitSyncState::State::Conflict;
  record.reason = BookOrbitSyncState::Reason::KeptLocal;
  record.local = BookOrbitSyncStateStore::readLocal(cachePath);
  record.remoteXpath = deferred.xpath;
  record.remotePercentage = deferred.percentage;
  record.remoteTimestamp = deferred.timestamp;
  BookOrbitSyncStateStore::save(cachePath, record);
  if (!persistClear()) return false;
  awaiting = {};
  keptDirection = direction;
  LOG_INF("SyncDef", "Kept this device's place; BookOrbit's newer position is further %s (%s)",
          directionName(direction), answered ? "answered Stay" : "setting Stay");
  return true;
}
}  // namespace

bool stage(const DeferredProgress& candidate) {
  if (!candidate.valid()) {
    LOG_ERR("SyncDef", "Refusing invalid deferred remote position");
    return false;
  }

  const DeferredProgress before = APP_STATE.deferredProgress;
  // A retired provider's clock must not outrank the current BookOrbit account.
  // This replacement is persisted and rolled back with the rest of the handoff below.
  if (candidate.provider == 2 && APP_STATE.deferredProgress.provider == 1) APP_STATE.deferredProgress.clear();
  // Likewise another (or an unattributed legacy) account's handoff never outranks or covers the
  // current account's; the newest candidate of this account takes the single slot.
  if (candidate.provider == 2 && APP_STATE.deferredProgress.owner != candidate.owner) {
    APP_STATE.deferredProgress.clear();
  }
  if (!APP_STATE.deferredProgress.consider(candidate)) {
    return APP_STATE.deferredProgress.covers(candidate);
  }

  // The slot now holds another record: a question asked about the one it replaced is withdrawn (an
  // answer can only be given about the very record that was on screen).
  if (awaiting.active) awaiting = {};

  // The Quick Resume frame and its skip-render flag belong to the open book (the one the next
  // resume shows). A candidate for another book (a timer retry of a closed book) leaves them.
  const bool openBook = candidate.path == APP_STATE.openEpubPath;
  const bool oldQuickResumeEligible = APP_STATE.quickResumeSkipRenderEligible;
  if (openBook) APP_STATE.quickResumeSkipRenderEligible = false;
  if (!APP_STATE.saveToFile()) {
    APP_STATE.deferredProgress = before;
    APP_STATE.quickResumeSkipRenderEligible = oldQuickResumeEligible;
    LOG_ERR("SyncDef", "Could not persist deferred remote position");
    return false;
  }

  // The retained pixels represent the old progress. Removing the file prevents even a transient
  // stale-page restore on the next X3 wake; the normal boot/render path remains the fallback.
  if (openBook) Storage.remove(SLEEP_FRAME_FILE);
  return true;
}

bool wouldEvictOpenBook(const DeferredProgress& candidate) {
  const auto& slot = APP_STATE.deferredProgress;
  return slot.valid() && !APP_STATE.openEpubPath.empty() && slot.path == APP_STATE.openEpubPath &&
         candidate.path != slot.path;
}

bool pendingForBook(const std::string& path, DeferredProgress& out) {
  const auto& deferred = APP_STATE.deferredProgress;
  if (deferred.provider != 2 || !deferred.forBook(path) || !ownerMatches(deferred)) return false;
  out = deferred;
  return true;
}

std::optional<int> readerSpine(const std::shared_ptr<Epub>& epub) {
  const auto& deferred = APP_STATE.deferredProgress;
  if (deferred.provider != 2 || !deferred.forBook(epub->getPath())) return std::nullopt;
  if (expectedDocument(deferred) != deferred.document) {
    persistClear();
    return std::nullopt;
  }
  if (!ownerMatches(deferred)) return std::nullopt;  // another or unknown account: keep, never apply
  awaiting = {};  // decided afresh below with the current settings and local place
  int spine = 0, page = 0, pages = 0;
  uint64_t timestamp = 0;
  bool legacy = false;
  ProgressRecord::Owner localOwner;
  const bool hadLocal =
      EpubReaderUtils::loadProgress(epub->getCachePath(), spine, page, pages, timestamp, legacy, localOwner);
  if (hadLocal) {
    if (timestamp > deferred.timestamp) {
      persistClear();
      return std::nullopt;
    }
    if (timestamp == 0 && !legacy) return std::nullopt;
  }
  const int target = deferred.hasRichPosition && deferred.richSpineIndex < epub->getSpineItemsCount()
                         ? deferred.richSpineIndex
                         : ProgressMapper::targetSpine(epub, {deferred.xpath, deferred.percentage});
  // Decided before the reader moves anywhere: another chapter is decided here; the same chapter
  // (Unknown) is laid out first and decided by page in applyForBook().
  const bool hasLocal = hadLocal && spine >= 0 && spine < epub->getSpineItemsCount() && page >= 0;
  if (deferred.provider == 2 &&
      PositionDifferencePolicy::applies(hasLocal, deferred.bookOrbitReset, legacy, timestamp, deferred.timestamp) &&
      !localOfAnotherAccount(epub->getCachePath(), deferred, spine, page, pages, timestamp, legacy, localOwner)) {
    const Direction direction = PositionDifferencePolicy::byChapter(spine, target);
    switch (positionStep(deferred, direction)) {
      case Step::Keep:
        keepStaged(deferred, epub->getCachePath(), direction, /*answered=*/false, timestamp, legacy);
        return std::nullopt;
      case Step::AwaitChoice:
        awaitChoice(deferred, epub, direction, spine, page, pages, timestamp, legacy, target);
        return std::nullopt;
      case Step::Apply:
      case Step::NeedLayout:
        break;
    }
  }
  return target;
}

namespace {
ApplyResult lastApply = ApplyResult::NotApplied;
PendingLayout lastPending = PendingLayout::None;
bool lastCountUnusable = false;
bool applyForBookImpl(const std::string& path, GfxRenderer& renderer);
}  // namespace

ApplyResult lastApplyResult() { return lastApply; }

PendingLayout lastPendingLayout() { return lastPending; }

bool lastPendingCountUnusable() { return lastCountUnusable; }

PositionDifferencePolicy::Direction lastKeptDirection() { return keptDirection; }

ManualSyncChoice::ManualSyncChoice() { ++manualSyncChoices; }
ManualSyncChoice::~ManualSyncChoice() { --manualSyncChoices; }

namespace {
// The question is still the one asked: same staged event, and the local event it was compared
// with is still the one in progress.bin (a page turned since is a newer local event: no question,
// no answer -- it is pushed normally and the next apply drops the older staged remote).
bool stillAwaiting(const std::string& path) {
  const DeferredProgress& deferred = APP_STATE.deferredProgress;
  if (!awaiting.active || awaiting.path != path || deferred.provider != 2 || !deferred.forBook(path) ||
      !ownerMatches(deferred) || deferred.owner != awaiting.owner || deferred.document != awaiting.document ||
      deferred.timestamp != awaiting.timestamp || deferred.xpath != awaiting.xpath || deferred.userChoseJump ||
      expectedDocument(deferred) != awaiting.document) {
    // The slot, the account or the book file is no longer the one asked about: that question is gone.
    if (awaiting.active && awaiting.path == path) awaiting = {};
    return false;
  }
  int spine = 0, page = 0, pages = 0;
  uint64_t timestamp = 0;
  bool legacy = false;
  if (!EpubReaderUtils::loadProgress(awaiting.cachePath, spine, page, pages, timestamp, legacy) ||
      timestamp != awaiting.localTimestamp || legacy != awaiting.localLegacy) {
    awaiting = {};
    return false;
  }
  return true;
}
}  // namespace

bool pendingChoice(const std::string& path, PositionChoice& out) {
  if (!stillAwaiting(path)) return false;
  out = awaiting.choice;
  return true;
}

AnswerResult answer(const std::string& path, const bool jump) {
  if (!stillAwaiting(path)) return AnswerResult::NotAwaiting;
  if (!jump) {
    return keepStaged(APP_STATE.deferredProgress, awaiting.cachePath, awaiting.choice.direction, /*answered=*/true,
                      awaiting.localTimestamp, awaiting.localLegacy)
               ? AnswerResult::Saved
               : AnswerResult::NotSaved;
  }
  // Remembered with the event in memory at once (the reader applies it this session); persisted so
  // a later apply after a reboot does not ask again.
  APP_STATE.deferredProgress.userChoseJump = true;
  awaiting = {};
  LOG_INF("SyncDef", "Reader chose to jump to BookOrbit's position");
  if (APP_STATE.saveToFile()) return AnswerResult::Saved;
  LOG_ERR("SyncDef", "Could not persist the Jump answer; it applies this session only");
  return AnswerResult::NotSaved;
}

BookOrbitSyncStateStore::RestoreResult restoreHeldForCurrentAccount(const std::string& cachePath,
                                                                    const std::string& document) {
  const std::string owner = BookOrbitSyncStateStore::currentOwner();
  if (owner.empty()) return BookOrbitSyncStateStore::RestoreResult::None;
  const auto result =
      BookOrbitSyncStateStore::restoreHeld(cachePath, owner, document, BookOrbitSyncStateStore::readLocal(cachePath));
  if (result == BookOrbitSyncStateStore::RestoreResult::Restored) {
    LOG_INF("SyncDef", "Restored this account's reading event held while another account was configured");
    // Same as an applied pull: the remembered sleep frame and quick resume show the old page --
    // of the open book only. A timer retry of a closed book leaves the open book's frame alone.
    if (!APP_STATE.openEpubPath.empty() &&
        Epub(APP_STATE.openEpubPath, "/.crosspoint").getCachePath() == cachePath) {
      if (APP_STATE.quickResumeSkipRenderEligible) {
        APP_STATE.quickResumeSkipRenderEligible = false;
        APP_STATE.saveToFile();
      }
      Storage.remove(SLEEP_FRAME_FILE);
    }
  }
  return result;
}

bool applyForBook(const std::string& path, GfxRenderer& renderer) {
  lastApply = ApplyResult::NotApplied;
  lastPending = PendingLayout::None;
  lastCountUnusable = false;
  const bool applied = applyForBookImpl(path, renderer);
  if (applied) lastApply = ApplyResult::Applied;
  return applied;
}

namespace {
bool applyForBookImpl(const std::string& path, GfxRenderer& renderer) {
  const DeferredProgress deferred = APP_STATE.deferredProgress;
  if (deferred.provider != 2 || !deferred.forBook(path) || !FsHelpers::hasEpubExtension(path)) return false;

  const std::string document = expectedDocument(deferred);
  if (document.empty() || document != deferred.document) {
    LOG_ERR("SyncDef", "Discarding deferred progress after book/provider identity changed");
    persistClear();
    return false;
  }
  if (!ownerMatches(deferred)) {
    LOG_INF("SyncDef", "Keeping deferred progress of another or unknown BookOrbit account unapplied");
    return false;
  }
  // A question from an earlier call is only still open if this call asks it again (current
  // settings, current local place); a call that cannot decide yet never leaves a stale one.
  awaiting = {};

  // Headless timer pulls only stage raw progress and never reach this function. Once a renderer is
  // initialized, release retained glyph transients before EPUB/layout work; every caller has
  // already destroyed its network Session, so TLS and the bounded layout sample never coexist.
  if (auto* fcm = renderer.getFontCacheManager()) fcm->forceReleaseTransientCaches();

  auto epub = std::make_shared<Epub>(path, "/.crosspoint");
  epub->setupCacheDir();
  if (!epub->load(/*buildIfMissing=*/true, /*skipLoadingCss=*/SETTINGS.embeddedStyle == 0)) {
    LOG_ERR("SyncDef", "Could not load EPUB to apply deferred progress");
    return false;
  }
  if (epub->getSpineItemsCount() <= 0 || epub->getBookSize() == 0) {
    LOG_ERR("SyncDef", "Deferred EPUB has no usable spine/content");
    return false;
  }

  int localSpine = 0;
  int localPage = 0;
  int localPages = 0;
  uint64_t localTimestamp = 0;
  bool localLegacy = false;
  ProgressRecord::Owner localOwner;
  bool hasLocal = EpubReaderUtils::loadProgress(epub->getCachePath(), localSpine, localPage, localPages,
                                                localTimestamp, localLegacy, localOwner);
  const bool hadLocalRecord = hasLocal;
  // readerSpine()'s test of the same record: chapter and page only. A page count that does not fit
  // (page 3 of 0, page 3 of 3) is unusable here but still a local place there, where the settings
  // decide at open; such a stop is not reported as WillApply below.
  const bool readerSeesLocal =
      hasLocal && localSpine >= 0 && localSpine < epub->getSpineItemsCount() && localPage >= 0;
  hasLocal = hasLocal && localSpine >= 0 && localSpine < epub->getSpineItemsCount() && localPage >= 0 &&
             ((localPages > 0 && localPage < localPages) || (localPages == 0 && localPage == 0));
  // The same chronology guards as readerSpine(), on the raw record: a saved page that does not fit
  // its count (a footnote exit can save page 3 of 0) is still this device's event and its time, so
  // an older remote never replaces it before any layout or chapter-start mapping below.
  if (hadLocalRecord && localTimestamp == 0 && !localLegacy) {
    LOG_INF("SyncDef", "Holding deferred progress because chronology is ambiguous");
    lastApply = ApplyResult::ChronologyHeld;
    return false;
  }
  if (hadLocalRecord && localTimestamp > deferred.timestamp) {
    LOG_INF("SyncDef", "Local reading event is newer than the staged remote; kept");
    persistClear();
    lastApply = ApplyResult::LocalNewer;
    return false;
  }

  std::optional<CrossPointPosition> mapped;
  const std::optional<ReaderRenderSpec> renderSpec = mappingRenderSpec(renderer);
  const SavedProgressPosition saved{deferred.xpath, deferred.percentage};
  const int target = deferred.hasRichPosition && deferred.richSpineIndex < epub->getSpineItemsCount()
                         ? deferred.richSpineIndex
                         : ProgressMapper::targetSpine(epub, saved);

  // "When positions differ": another chapter is decided before any layout work; the same chapter
  // once the page is mapped (below). No local position, a web reset or the same event: as before.
  const bool positionPolicy =
      deferred.provider == 2 &&
      PositionDifferencePolicy::applies(hasLocal, deferred.bookOrbitReset, localLegacy, localTimestamp,
                                        deferred.timestamp) &&
      !localOfAnotherAccount(epub->getCachePath(), deferred, localSpine, localPage, localPages, localTimestamp,
                             localLegacy, localOwner);
  const auto settle = [&](const Direction direction, const int remoteSpine) {
    // A manual sync asks where the setting would keep (ManualSyncChoice); every other trigger keeps.
    const Step automatic = positionStep(deferred, direction);
    switch (manualSyncChoices > 0 ? manualSyncStep(deferred, direction) : automatic) {
      case Step::Keep:
        if (keepStaged(deferred, epub->getCachePath(), direction, /*answered=*/false, localTimestamp, localLegacy)) {
          lastApply = ApplyResult::Kept;
        }
        return true;
      case Step::AwaitChoice:
        awaitChoice(deferred, epub, direction, localSpine, localPage, localPages, localTimestamp, localLegacy,
                    remoteSpine, /*stayIsTheSetting=*/automatic == Step::Keep);
        lastApply = ApplyResult::AwaitingChoice;
        return true;
      case Step::Apply:
      case Step::NeedLayout:
        return false;
    }
    return false;
  };
  const Direction chapterDirection = PositionDifferencePolicy::byChapter(localSpine, target);
  if (positionPolicy && settle(chapterDirection, target)) return false;
  const bool chapterStart = !deferred.xpath.empty() && ProgressMapper::isChapterStart(epub, saved) &&
                            (!deferred.hasRichPosition || deferred.richPageNumber == 0) &&
                            target == ProgressMapper::targetSpine(epub, saved);
  // An interior anchor requires a verified complete denominator. The reader owns missing
  // pagination and drives it through its budgeted loop; retain the raw handoff meanwhile.
  if (!chapterStart) {
    Section section(epub, target, renderer);
    if (!renderSpec || !section.loadSectionFile(*renderSpec) || section.isPartial()) {
      // Reached only past settle(): another chapter was decided as Apply here; the same chapter
      // (Unknown) waits for the page. Without the policy the record is simply applied at open,
      // unless only this function found the local place unusable (readerSeesLocal): the open may still
      // decide by the settings then, so it is reported as undecided (a web reset is applied anyway).
      const bool decided = positionPolicy ? chapterDirection != Direction::Unknown
                                          : hasLocal || !readerSeesLocal || deferred.bookOrbitReset;
      lastPending = decided ? PendingLayout::WillApply : PendingLayout::Undecided;
      lastCountUnusable = !decided && !positionPolicy && readerSeesLocal && !hasLocal;
      return false;
    }
  }
  // A local place readerSpine() uses although its page count does not fit (page 3 of 0): its chapter
  // is known, so a remote in ANOTHER chapter that can be applied right now (a chapter start, or its
  // chapter laid out) follows the setting for that side, as the open would (Stay keeps; a manual
  // sync asks with Stay preselected). An unlaid one stopped above (Undecided). The same chapter is
  // not estimated: as before.
  const bool countUnusablePolicy =
      !positionPolicy && readerSeesLocal && !hasLocal && deferred.provider == 2 &&
      chapterDirection != Direction::Unknown &&
      PositionDifferencePolicy::applies(true, deferred.bookOrbitReset, localLegacy, localTimestamp,
                                        deferred.timestamp) &&
      !localOfAnotherAccount(epub->getCachePath(), deferred, localSpine, localPage, localPages, localTimestamp,
                             localLegacy, localOwner);
  if (countUnusablePolicy && settle(chapterDirection, target)) return false;
  if (chapterStart) {
    mapped = ProgressMapper::toCrossPoint(epub, saved, renderer, -1, 0, 0,
                                          renderSpec ? &*renderSpec : nullptr);
  } else if (deferred.provider == 1 && deferred.hasRichPosition) {
    KOReaderRichPosition rich;
    rich.pctQ = deferred.richPctQ;
    rich.spineIndex = deferred.richSpineIndex;
    rich.pageNumber = deferred.richPageNumber;
    rich.totalPages = deferred.richTotalPages;
    if (deferred.richHasParagraphIndex) rich.paragraphIndex = deferred.richParagraphIndex;
    rich.xpath = deferred.xpath;
    mapped = ProgressMapper::fromRichPosition(epub, rich, renderer);
  }
  if (!mapped.has_value() && !deferred.xpath.empty()) {
    mapped = ProgressMapper::toCrossPoint(epub, SavedProgressPosition{deferred.xpath, deferred.percentage}, renderer,
                                          /*currentSpineIndex=*/-1, /*totalPagesInCurrentSpine=*/0,
                                          /*fallbackTotalPages=*/0, renderSpec ? &*renderSpec : nullptr);
  }
  if (!mapped.has_value() || mapped->spineIndex < 0 || mapped->spineIndex >= epub->getSpineItemsCount() ||
      (!chapterStart && mapped->totalPages <= 0) || mapped->pageNumber < 0 ||
      (mapped->totalPages > 0 && mapped->pageNumber >= mapped->totalPages)) {
    LOG_ERR("SyncDef", "Deferred remote position could not be mapped safely");
    return false;
  }

  if (positionPolicy && chapterDirection == Direction::Unknown) {
    // The local page in the layout the remote was just mapped into. A saved count that differs
    // (an estimate saved while the chapter was still being laid out, or an older layout) is
    // resolved through the page start the reader recorded for this very event, which does not
    // depend on layout; the chapter fraction is only the last resort.
    int localPageNow = localPage;
    int localPagesNow = localPages;
    if (mapped->spineIndex == localSpine && mapped->totalPages > 0 && localPages != mapped->totalPages) {
      const auto start = PageStartRecord::loadPageStart(epub->getCachePath(), static_cast<uint16_t>(localSpine),
                                                        static_cast<uint16_t>(localPage),
                                                        static_cast<uint16_t>(localPages), localTimestamp);
      if (start && (*start & PageStartRecord::NO_TEXT_FLAG) == 0 && renderSpec) {
        Section localSection(epub, localSpine, renderer);
        if (localSection.loadSectionFile(*renderSpec) && !localSection.isPartial()) {
          if (const auto page = localSection.getPageForVisibleTextOffset(*start)) {
            localPageNow = *page;
            localPagesNow = mapped->totalPages;
          }
        }
      }
    }
    if (settle(PositionDifferencePolicy::byPage(localSpine, localPageNow, localPagesNow, mapped->spineIndex,
                                                mapped->pageNumber, mapped->totalPages),
               mapped->spineIndex)) {
      return false;
    }
  }

  if (hasLocal && localTimestamp == deferred.timestamp) {
    if (mapped->spineIndex == localSpine && mapped->pageNumber == localPage) {
      // Same event, same page, another anchor format (an old push of ours, or a record this
      // device pulled earlier): remember it as this event's equivalent so the next sync does not
      // stage it again. Nothing is rewritten in progress.bin.
      if (deferred.provider == 2) {
        BookOrbitSyncState::LocalSnapshot local;
        local.has = true;
        local.timestamp = localTimestamp;
        local.legacy = localLegacy;
        local.spine = static_cast<uint16_t>(localSpine);
        local.page = static_cast<uint16_t>(localPage);
        local.pages = static_cast<uint16_t>(localPages);
        BookOrbitSyncStateStore::recordEquivalent(epub->getCachePath(), deferred.owner, deferred.document, local,
                                                  deferred.xpath, deferred.timestamp);
      }
      persistClear(/*disableQuickResume=*/false, &deferred);
      lastApply = ApplyResult::SamePosition;
      return false;
    }
    // Seconds-granularity tie: the fetched server position is canonical. Applying it once and
    // preserving the same timestamp prevents a local push/pull oscillation on the next GET.
  }

  // Another account's reading event is about to be replaced (B's pull or web reset over A's
  // offline reading, on any trigger: reader, open/close/sleep, headless handoff, manual sync).
  // Hold it in A's private partition first; when that cannot be made durable, keep both the
  // event and the handoff rather than lose A's reading (review 810e8e7 #5).
  if (hadLocalRecord) {
    BookOrbitSyncState::LocalSnapshot replaced;
    replaced.has = true;
    replaced.timestamp = localTimestamp;
    replaced.legacy = localLegacy;
    replaced.spine = static_cast<uint16_t>(localSpine);
    replaced.page = static_cast<uint16_t>(localPage);
    replaced.pages = static_cast<uint16_t>(localPages);
    replaced.owner = localOwner;
    if (!BookOrbitSyncStateStore::holdBeforeReplace(epub->getCachePath(), deferred.document, replaced,
                                                    deferred.owner)) {
      return false;
    }
  }

  // The applied position is the fetching account's record: save it with that account, so it is
  // never mistaken for another account's reading (BookOrbit only; KOReader records no owner).
  const ProgressRecord::Owner owner =
      deferred.provider == 2 ? BookOrbitSyncState::ownerFromHex(deferred.owner) : ProgressRecord::Owner{};
  if (!EpubReaderUtils::saveProgress(*epub, mapped->spineIndex, mapped->pageNumber, mapped->totalPages,
                                     deferred.timestamp, /*preserveLegacy=*/false, owner)) {
    LOG_ERR("SyncDef", "Failed to save deferred remote progress");
    return false;
  }
  LOG_INF("SyncDef", "Applied deferred provider=%u progress %.4f to spine=%d page=%d/%d", deferred.provider,
          deferred.percentage, mapped->spineIndex, mapped->pageNumber, mapped->totalPages);
  // The new local event IS the server's record (its anchor and origin time): remember the remote as
  // its equivalent, so no later sync treats it as an upload still owed (a Smart retry included).
  // A web reset is not: its start record still runs its acknowledgement handshake.
  if (deferred.provider == 2 && !deferred.bookOrbitReset) {
    const auto applied = BookOrbitSyncStateStore::readLocal(epub->getCachePath());
    if (!applied.has || applied.timestamp != deferred.timestamp ||
        !BookOrbitSyncStateStore::recordEquivalent(epub->getCachePath(), deferred.owner, deferred.document, applied,
                                                   deferred.xpath, deferred.timestamp)) {
      LOG_ERR("SyncDef", "Could not remember the applied position as BookOrbit's record");
    }
  }
  persistClear(/*disableQuickResume=*/true, &deferred);
  Storage.remove(SLEEP_FRAME_FILE);
  return true;
}
}  // namespace

}  // namespace ProgressSyncDeferred
