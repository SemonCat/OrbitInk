// BookOrbit library phase 2 controls (docs/bookorbit-library.md): the tools list, multi-book
// selection, the resumable bulk download, the offline catalog snapshot refresh and the dashboard
// refresh/view. The data flows live in src/util (host-tested); this file is the wiring and UI.
#include <Arduino.h>
#include <BookOrbitCredentialStore.h>
#include <CalendarTime.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <I18n.h>
#include <KOReaderDocumentId.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>

#include "BookOrbitCatalogBrowserActivity.h"
#include "MappedInputManager.h"
#include "activities/reader/GlobalReadingStats.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "CrossPointState.h"
#include "util/BookCacheUtils.h"
#include "util/BookOrbitLocalState.h"
#include "util/BookOrbitStatsSync.h"
#include "util/LowBatteryGuard.h"

namespace {
using BOClient = BookOrbitCatalogClient;

uint32_t nowSeconds() {
  uint32_t minutes = 0;
  if (!halClock.getEpochMinutes(minutes) || minutes < CalendarTime::epochMinutes(2024, 1, 1, 0, 0)) return 0;
  return minutes * 60u;
}

std::string dateText(const uint32_t epochSeconds) {
  if (epochSeconds == 0) return "-";
  int year = 0;
  unsigned month = 0, day = 0;
  CalendarTime::civilFromDays(static_cast<int64_t>(epochSeconds) / 86400, year, month, day);
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d/%02u/%02u", year, month, day);
  return buf;
}

std::string sizeText(const uint64_t bytes) {
  char buf[24];
  if (bytes >= 1024ull * 1024 * 1024) {
    snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
  } else if (bytes >= 1024u * 1024u) {
    snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else {
    snprintf(buf, sizeof(buf), "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
  }
  return buf;
}

bool linkUp() { return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0); }

const char* errorText(const BOClient::Error e) {
  switch (e) {
    case BOClient::NO_CREDENTIALS:
    case BOClient::AUTH_FAILED: return tr(STR_BO_AUTH_ERROR);
    case BOClient::NETWORK_ERROR: return tr(STR_BO_CONNECT_ERROR);
    case BOClient::BAD_REQUEST: return tr(STR_BO_REJECT_ERROR);
    case BOClient::JSON_ERROR: return tr(STR_BO_DATA_ERROR);
    case BOClient::LOW_MEMORY: return tr(STR_BO_MEMORY_ERROR);
    case BOClient::UNSUPPORTED: return tr(STR_BO_UNSUPPORTED_ERROR);
    case BOClient::FILE_ERROR: return tr(STR_BO_FILE_ERROR);
    case BOClient::ABORTED: return tr(STR_BO_CANCEL_ERROR);
    case BOClient::FORBIDDEN: return tr(STR_BO_PERMISSION_ERROR);
    case BOClient::VERIFY_FAILED: return tr(STR_BO_VERIFY_ERROR);
    case BOClient::SERVER_ERROR: return tr(STR_BO_SERVER_ERROR);
    case BOClient::OK: return "";
  }
  return tr(STR_BO_SERVER_ERROR);
}
}  // namespace

// ---- Tools ----------------------------------------------------------------------------------

void BookOrbitCatalogBrowserActivity::buildTools() {
  tools.clear();
  const bool online = !offline && linkUp();
  // The original eight tools keep their positions (and the simulator smoke's indexes); phase 2
  // actions follow them.
  for (const Tool t : {Tool::View, Tool::Search, Tool::Options, Tool::Local, Tool::Locations, Tool::Parent, Tool::Retry,
                       Tool::Exit}) {
    tools.push_back(t);
  }
  if (listKind == ListKind::BOOKS && online) {
    tools.push_back(Tool::SelectMode);
    if (!selectedIds.empty()) {
      tools.push_back(Tool::DownloadSelected);
      tools.push_back(Tool::ClearSelection);
    }
    if (listHasBulkScope()) tools.push_back(Tool::DownloadList);
  }
  if (bulkHasJob()) {
    // Only the summary is kept; the job itself is loaded again when an action needs it.
    if (online && (bulkSummary.pending > 0 || !bulkPlanComplete)) tools.push_back(Tool::ResumeBulk);
    if (online && bulkSummary.attention() > 0) tools.push_back(Tool::RetryBulk);
    tools.push_back(Tool::DiscardBulk);
  }
  tools.push_back(Tool::Dashboard);
  if (online && snapshot) tools.push_back(Tool::Snapshot);
  if (listKind == ListKind::DOWNLOADED && library) tools.push_back(Tool::RebuildIndex);
}

const char* BookOrbitCatalogBrowserActivity::toolLabel(const Tool tool, std::string& scratch) const {
  char buf[96];
  switch (tool) {
    case Tool::View: return view == View::Covers ? tr(STR_BO_TITLE_VIEW) : tr(STR_BO_COVER_VIEW);
    case Tool::Search: return listKind == ListKind::DOWNLOADED ? tr(STR_BO_LOCAL_SEARCH) : tr(STR_BO_SEARCH_LIST);
    case Tool::Options: return tr(STR_BO_OPTIONS);
    case Tool::Local: return tr(STR_BO_LOCAL);
    case Tool::Locations: return tr(STR_BO_LOCATIONS);
    case Tool::Parent: return tr(STR_BO_PARENT);
    case Tool::Retry: return tr(STR_RETRY);
    case Tool::Exit: return tr(STR_BO_EXIT);
    case Tool::SelectMode: return selecting ? tr(STR_BO_SELECT_DONE) : tr(STR_BO_SELECT_MODE);
    case Tool::DownloadSelected:
      snprintf(buf, sizeof(buf), tr(STR_BO_DOWNLOAD_SELECTED), static_cast<unsigned>(selectedIds.size()));
      scratch = buf;
      return nullptr;
    case Tool::ClearSelection: return tr(STR_BO_CLEAR_SELECTION);
    case Tool::DownloadList: return tr(STR_BO_DOWNLOAD_LIST);
    case Tool::ResumeBulk: {
      const auto& s = bulkSummary;
      snprintf(buf, sizeof(buf), tr(STR_BO_RESUME_BULK), static_cast<unsigned>(s.total - s.pending),
               static_cast<unsigned>(s.total));
      scratch = buf;
      return nullptr;
    }
    case Tool::RetryBulk: return tr(STR_BO_BULK_RETRY);
    case Tool::DiscardBulk: return tr(STR_BO_BULK_DISCARD);
    case Tool::Snapshot: {
      if (snapshotStatus.available) {
        snprintf(buf, sizeof(buf), tr(STR_BO_SNAPSHOT_STATUS), dateText(snapshotStatus.savedAt).c_str(),
                 static_cast<unsigned>(snapshotStatus.count));
        scratch = std::string(tr(STR_BO_SNAPSHOT_REFRESH)) + " (" + buf + ")";
      } else {
        scratch = std::string(tr(STR_BO_SNAPSHOT_REFRESH)) + " (" +
                  (snapshotStatus.partial ? tr(STR_BO_SNAPSHOT_PARTIAL) : tr(STR_BO_SNAPSHOT_NONE)) + ")";
      }
      return nullptr;
    }
    case Tool::Dashboard: return tr(STR_BO_DASHBOARD);
    case Tool::RebuildIndex: return tr(STR_BO_REBUILD_INDEX);
  }
  return "";
}

void BookOrbitCatalogBrowserActivity::runTool(const Tool tool) {
  switch (tool) {
    case Tool::View:
      view = view == View::Covers ? View::Titles : View::Covers;
      state = BrowserState::BROWSING;
      browseFocus = -1;
      browseIdleAt = millis();
      break;
    case Tool::Search:
      searchingLocal = listKind == ListKind::DOWNLOADED;
      launchSearch();
      return;
    case Tool::Options:
      choiceIndex = 0;
      state = BrowserState::OPTIONS;
      break;
    case Tool::Local:
    case Tool::Locations:
      navigationHistory.push({listKind, facetKind, currentQuery, currentPage, selectorIndex, location});
      if (tool == Tool::Local) {
        location = tr(STR_BO_LOCAL);
        localSearch.clear();
        reloadLocalOrder();
        loadDownloaded(0);
      } else {
        loadRoot();
      }
      browseFocus = -1;
      break;
    case Tool::Parent:
      navigateBack();
      return;
    case Tool::Retry:
      if (linkUp()) {
        offline = false;
        if (listKind == ListKind::DOWNLOADED) {
          currentQuery = BOClient::BookQuery{};
          currentQuery.sort = "title";
          location = tr(STR_BO_ALL_BOOKS);
          loadBooks(0);
        } else {
          retryRequest();
        }
      } else {
        resumeRequestAfterWifi = true;
        launchWifiSelection();
      }
      return;
    case Tool::Exit:
      goBackOrHome();
      return;
    case Tool::SelectMode:
      selecting = !selecting;
      state = BrowserState::BROWSING;
      browseFocus = -1;
      break;
    case Tool::ClearSelection:
      selectedIds.clear();
      selecting = false;
      state = BrowserState::BROWSING;
      break;
    case Tool::DownloadSelected: {
      BookOrbitBulk::Scope scope;
      scope.kind = BookOrbitBulk::ScopeKind::Selection;
      scope.ids = selectedIds;
      char buf[64];
      snprintf(buf, sizeof(buf), tr(STR_BO_DOWNLOAD_SELECTED), static_cast<unsigned>(selectedIds.size()));
      scope.label = buf;
      requestBulk(scope);
      return;
    }
    case Tool::DownloadList: {
      BookOrbitBulk::Scope scope;
      scope.searchText = currentQuery.searchText;
      scope.readStatus = currentQuery.readStatus;
      scope.label = location;
      if (!currentQuery.seriesId.empty()) {
        scope.kind = BookOrbitBulk::ScopeKind::Series;
        scope.id = currentQuery.seriesId;
      } else if (!currentQuery.collectionId.empty()) {
        scope.kind = BookOrbitBulk::ScopeKind::Collection;
        scope.id = currentQuery.collectionId;
      } else if (!currentQuery.smartScopeId.empty()) {
        scope.kind = BookOrbitBulk::ScopeKind::SmartScope;
        scope.id = currentQuery.smartScopeId;
      } else if (!currentQuery.libraryId.empty()) {
        scope.kind = BookOrbitBulk::ScopeKind::Library;
        scope.id = currentQuery.libraryId;
      } else if (!currentQuery.authorId.empty()) {
        scope.kind = BookOrbitBulk::ScopeKind::Author;
        scope.id = currentQuery.authorId;
      } else {
        scope.kind = BookOrbitBulk::ScopeKind::Search;
      }
      requestBulk(scope);
      return;
    }
    case Tool::ResumeBulk:
      planAndConfirmBulk();
      return;
    case Tool::RetryBulk:
      if (bulkHasJob() && bulkJob->load() && !bulkJob->retryFailed()) {
        listNotice = tr(STR_BO_FILE_ERROR);
        releaseBulk();
        state = BrowserState::BROWSING;
        break;
      }
      planAndConfirmBulk();
      return;
    case Tool::DiscardBulk:
      // App-owned job files only; every downloaded book stays on the card and in the index.
      if (bulkHasJob()) bulkJob->discard();
      releaseBulk();
      bulkJob.reset();
      bulkJobPresent = bulkJobResumable = false;
      bulkLoadTried = true;
      state = BrowserState::BROWSING;
      break;
    case Tool::Snapshot:
      refreshSnapshot();
      return;
    case Tool::Dashboard:
      openDashboard();
      return;
    case Tool::RebuildIndex: {
      state = BrowserState::LOADING;
      statusMessage = tr(STR_LOADING);
      requestUpdate(true);
      const auto stats = library ? library->rebuild() : BookOrbitLibrary::RebuildStats{};
      char buf[96];
      snprintf(buf, sizeof(buf), tr(STR_BO_REBUILT), static_cast<unsigned>(stats.total));
      invalidateLocalOrder();
      loadDownloaded(0);
      listNotice = stats.ok ? std::string(buf) : std::string(tr(STR_BO_FILE_ERROR));
      break;
    }
  }
  requestUpdate();
}

// ---- Device services --------------------------------------------------------------------------

class BookOrbitCatalogBrowserActivity::DevicePorts final : public BookOrbitBulk::Ports,
                                                           public BookOrbitCatalogSnapshot::ManifestSource {
 public:
  explicit DevicePorts(BookOrbitCatalogBrowserActivity& activity) : a_(activity) {}

  BOClient::Error fetchManifest(const BOClient::ManifestQuery& q, BOClient::ManifestPage& page) override {
    BOClient::ManifestQuery query = q;
    query.deviceId = BookOrbitStats::statsDeviceId();  // the cursor is bound to it: always send it
    return a_.catalogSession().fetchManifest(query, page, [this] { return backPressed(); });
  }
  BOClient::Error fetch(const BOClient::ManifestQuery& q, BOClient::ManifestPage& page) override {
    return fetchManifest(q, page);
  }

  BOClient::Error download(const std::string& fileId, const std::string& dest, BOClient::TempVerifier verify,
                           void* context, const bool clearReaderCache) override {
    // One TLS connection at a time on the X3: drop the idle catalog keep-alive first.
    a_.catalogSessionCache.clear();
    Storage.ensureDirectoryExists(BookOrbitLibrary::DOWNLOAD_DIR);
    a_.cancelDownload = false;
    a_.downloadProgress = a_.downloadTotal = 0;
    unsigned long lastUpdate = 0;
    BOClient::Error result = BOClient::OK;
    {
      BOClient::Session session;
      session.setPrepareHeap(&BookOrbitCatalogBrowserActivity::prepareCatalogHeap, &a_);
      result = session.downloadFile(
          fileId, dest,
          [this, &lastUpdate](const size_t done, const size_t total) {
            a_.downloadProgress = done;
            a_.downloadTotal = total;
            if (backPressed()) a_.cancelDownload = true;
            const unsigned long now = millis();
            if (now - lastUpdate >= 3000 || done == total) {
              lastUpdate = now;
              a_.requestUpdate(true);
            }
          },
          &a_.cancelDownload, verify, context);
    }
    // Only ever asked for when no reading state is tied to `dest` (Runner, finding #8).
    if (result == BOClient::OK && clearReaderCache) clearBookCache(dest);
    return result;
  }

  bool localStateAt(const std::string& path) override {
    return BookOrbitLocalState::probe(path, APP_STATE.syncStateNamesPath(path)).any();
  }

  bool freeBytes(uint64_t& out) override {
    uint64_t total = 0;
    return Storage.getSpace(total, out);
  }
  std::string partialMd5(const std::string& path) override {
    return Storage.exists(path.c_str()) ? KOReaderDocumentId::calculate(path) : std::string();
  }
  bool fileSize(const std::string& path, uint64_t& out) override {
    HalFile f;
    if (!Storage.exists(path.c_str()) || !Storage.openFileForRead("BOBulk", path, f)) return false;
    out = f.fileSize();
    return true;
  }
  uint32_t now() override { return nowSeconds(); }
  bool shouldStop() override {
    if (backPressed()) a_.bulkStop = true;
    // The low-battery guard wins over any transfer: stop before the next book, keep the job.
    if (LowBatteryGuard::warning() || LowBatteryGuard::critical()) {
      a_.bulkLowBattery = true;
      return true;
    }
    return a_.bulkStop || !linkUp();
  }

 private:
  bool backPressed() {
    gpio.update();
    if (a_.mappedInput.isPressed(MappedInputManager::Button::Back)) a_.bulkStop = true;
    return a_.bulkStop;
  }
  BookOrbitCatalogBrowserActivity& a_;
};

BookOrbitCatalogBrowserActivity::BookOrbitCatalogBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                                 const EntryMode entryMode, std::string openBookId)
    : Activity("BookOrbitCatalogBrowser", renderer, mappedInput),
      buttonNavigator(),
      entryMode(entryMode),
      pendingBookId(std::move(openBookId)) {}

BookOrbitCatalogBrowserActivity::~BookOrbitCatalogBrowserActivity() = default;

// ---- Selection and bulk download ----------------------------------------------------------------

bool BookOrbitCatalogBrowserActivity::isSelected(const std::string& id) const {
  return std::find(selectedIds.begin(), selectedIds.end(), id) != selectedIds.end();
}

void BookOrbitCatalogBrowserActivity::toggleSelected(const std::string& id) {
  const auto it = std::find(selectedIds.begin(), selectedIds.end(), id);
  if (it != selectedIds.end()) {
    selectedIds.erase(it);
  } else if (selectedIds.size() < BOClient::MAX_MANIFEST_IDS && !id.empty() &&
             id.find_first_not_of("0123456789") == std::string::npos) {
    selectedIds.push_back(id);
  }
  char buf[64];
  snprintf(buf, sizeof(buf), tr(STR_BO_DOWNLOAD_SELECTED), static_cast<unsigned>(selectedIds.size()));
  listNotice = buf;
  requestUpdate();
}

bool BookOrbitCatalogBrowserActivity::listHasBulkScope() const {
  // A named scope or a search; never the whole catalog by accident.
  return listKind == ListKind::BOOKS &&
         (!currentQuery.seriesId.empty() || !currentQuery.collectionId.empty() || !currentQuery.smartScopeId.empty() ||
          !currentQuery.libraryId.empty() || !currentQuery.authorId.empty() || !currentQuery.searchText.empty());
}

// Loads this account's job once to learn what the tools list should offer, keeps only that
// summary, and frees the per-book arrays again unless a run is active (review finding #2).
bool BookOrbitCatalogBrowserActivity::bulkHasJob() {
  if (!bulkLoadTried) {
    bulkLoadTried = true;
    bulkJobPresent = bulkJobResumable = bulkPlanComplete = false;
    const BookOrbitOwnerId owner = BookOrbitStats::currentOwner();
    if (!owner.isZero() && !bulkJob) bulkJob = makeUniqueNoThrow<BookOrbitBulk::Job>(owner, bookOrbitFirmwareSha256());
    if (bulkJob && bulkJob->exists() && bulkJob->load()) {
      bulkJobPresent = true;
      bulkSummary = bulkJob->summary();
      bulkPlanComplete = bulkJob->planComplete();
      bulkJobResumable = bulkJob->resumable();
    } else if (bulkJob && bulkJob->exists()) {
      bulkJobPresent = true;  // on the card but not loadable now (e.g. no memory): never replaced silently
      bulkJobResumable = true;
    }
    if (bulkJob && !bulkRunner) bulkJob->releaseMemory();
  }
  return bulkJobPresent && bulkJob != nullptr;
}

void BookOrbitCatalogBrowserActivity::releaseBulk() {
  bulkRunner.reset();
  bulkPorts.reset();
  if (bulkJob) {
    if (bulkJob->size() > 0 || bulkJob->planComplete()) {
      bulkSummary = bulkJob->summary();
      bulkPlanComplete = bulkJob->planComplete();
      bulkJobResumable = bulkJob->resumable();
    }
    bulkJob->releaseMemory();
  }
}

void BookOrbitCatalogBrowserActivity::consumeBackIfHeld() {
  // The last gpio.update() (often inside a transfer callback) decides: a Back still down is
  // swallowed when it is released; one already released was consumed with that update.
  consumeBack = mappedInput.isPressed(MappedInputManager::Button::Back);
}

// A new batch replaces this account's job; when that job still has work, ask first.
void BookOrbitCatalogBrowserActivity::requestBulk(const BookOrbitBulk::Scope& scope) {
  bulkHasJob();
  if (bulkJobPresent && bulkJobResumable) {
    pendingScope = scope;
    state = BrowserState::BULK_REPLACE;
    requestUpdate();
    return;
  }
  startBulk(scope);
}

void BookOrbitCatalogBrowserActivity::startBulk(const BookOrbitBulk::Scope& scope) {
  const BookOrbitOwnerId owner = BookOrbitStats::currentOwner();
  if (!library || owner.isZero()) return;
  bulkLoadTried = true;
  if (!bulkJob) bulkJob = makeUniqueNoThrow<BookOrbitBulk::Job>(owner, bookOrbitFirmwareSha256());
  // create() stages the new job and switches only when it is complete: on failure the previous
  // job (if any) is still there and still resumable.
  if (!bulkJob || !bulkJob->create(scope, nowSeconds())) {
    listNotice = tr(STR_BO_FILE_ERROR);
    state = BrowserState::BROWSING;
    requestUpdate();
    return;
  }
  bulkJobPresent = true;
  selecting = false;
  selectedIds.clear();
  planAndConfirmBulk();
}

void BookOrbitCatalogBrowserActivity::planAndConfirmBulk() {
  if (!library || !bulkHasJob()) return;
  if (bulkJob->size() == 0 && !bulkJob->load() && bulkJob->exists()) {
    finishBulk(tr(STR_BO_MEMORY_ERROR));
    return;
  }
  state = BrowserState::LOADING;
  statusMessage = tr(STR_BO_BULK_PLANNING);
  requestUpdate(true);
  bulkStop = bulkLowBattery = false;
  DevicePorts ports(*this);
  if (!bulkJob->planComplete()) {
    const auto r = BookOrbitBulk::plan(*bulkJob, ports);
    if (r.status != BookOrbitBulk::PlanStatus::Complete) {
      // The planned part stays on the card; 繼續下載 continues from its cursor.
      const bool byBack = bulkStop;
      finishBulk(bulkLowBattery ? tr(STR_BO_LOW_BATTERY) : r.error == BOClient::OK ? tr(STR_BO_BULK_PAUSED)
                                                                                 : errorText(r.error));
      if (byBack) consumeBackIfHeld();
      return;
    }
  }
  bulkPreflight = BookOrbitBulk::preflight(*bulkJob, *library, ports);
  bulkSummary = bulkPreflight.summary;
  catalogSessionCache.clear();
  state = BrowserState::BULK_CONFIRM;
  requestUpdate();
}

void BookOrbitCatalogBrowserActivity::finishBulk(const std::string& message) {
  bulkMessage = message;
  if (bulkJob && bulkJob->size() > 0) bulkSummary = bulkJob->summary();
  releaseBulk();
  localBookCount = library ? library->count() : 0;
  invalidateLocalOrder();  // the index changed: the downloaded view re-sorts
  markDownloadedBooks();
  state = BrowserState::BULK_SUMMARY;
  requestUpdate();
}

void BookOrbitCatalogBrowserActivity::bulkStepOnce() {
  if (!bulkHasJob() || !library) {
    finishBulk("");
    return;
  }
  if (!bulkRunner && bulkJob->size() == 0 && !bulkJob->load()) {
    finishBulk(tr(STR_BO_MEMORY_ERROR));
    return;
  }
  if (!bulkPorts) bulkPorts = makeUniqueNoThrow<DevicePorts>(*this);
  if (bulkPorts && !bulkRunner) {
    bulkRunner = makeUniqueNoThrow<BookOrbitBulk::Runner>(*bulkJob, *library, *bulkPorts, BookOrbitStats::currentOwner(),
                                                         bookOrbitFirmwareSha256());
  }
  if (!bulkRunner) {
    finishBulk(tr(STR_BO_MEMORY_ERROR));
    return;
  }
  const size_t next = bulkRunner->nextPending();
  if (next != SIZE_MAX) {
    BookOrbitCatalogSnapshot::Item item;
    bulkCurrentTitle = bulkJob->item(next, item) ? item.title : std::string();
    downloadProgress = downloadTotal = 0;
    requestUpdate(true);
  }
  const auto r = bulkRunner->step();
  bulkSummary = bulkJob->summary();
  char buf[128];
  switch (r.status) {
    case BookOrbitBulk::StepStatus::Downloaded:
    case BookOrbitBulk::StepStatus::Skipped:
      requestUpdate();
      return;  // the next book on the next loop turn, so input and rendering keep their turn
    case BookOrbitBulk::StepStatus::Finished:
      snprintf(buf, sizeof(buf), tr(STR_BO_BULK_DONE), static_cast<unsigned>(bulkSummary.done),
               static_cast<unsigned>(bulkSummary.alreadyLocal));
      finishBulk(buf);
      return;
    case BookOrbitBulk::StepStatus::NoSpace:
      finishBulk(tr(STR_BO_BULK_NO_SPACE));
      return;
    case BookOrbitBulk::StepStatus::IndexFull:
      finishBulk(tr(STR_BO_BULK_INDEX_FULL));
      return;
    case BookOrbitBulk::StepStatus::AuthFailed:
      finishBulk(tr(STR_BO_AUTH_ERROR));  // never presented as an offline pause
      return;
    case BookOrbitBulk::StepStatus::Paused:
      if (bulkLowBattery) {
        finishBulk(tr(STR_BO_LOW_BATTERY));
      } else if (r.error == BOClient::ABORTED || r.error == BOClient::OK) {
        finishBulk(tr(STR_BO_BULK_PAUSED));
      } else {
        finishBulk(std::string(errorText(r.error)) + " / " + tr(STR_BO_BULK_PAUSED));
      }
      if (bulkStop) consumeBackIfHeld();  // the Back that paused the run is not also "leave this screen"
      return;
  }
}

void BookOrbitCatalogBrowserActivity::renderBulk() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int x = metrics.contentSidePadding;
  const int width = pageWidth - 2 * x;
  const char* title = state == BrowserState::BULK_RUN       ? tr(STR_BO_DOWNLOADING)
                      : state == BrowserState::BULK_REPLACE ? tr(STR_BO_BULK_REPLACE_TITLE)
                                                            : tr(STR_BO_BULK_CONFIRM);
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, title);
  std::vector<std::string> lines;
  char buf[160];
  const auto& s = bulkSummary;
  if (state != BrowserState::BULK_REPLACE && bulkJob && !bulkJob->label().empty()) lines.push_back(bulkJob->label());
  if (state == BrowserState::BULK_REPLACE) {
    // What the confirmation would give up: the unfinished batch's position, never its books.
    if (bulkJob && !bulkJob->label().empty()) lines.push_back(bulkJob->label());
    snprintf(buf, sizeof(buf), tr(STR_BO_RESUME_BULK), static_cast<unsigned>(s.total - s.pending),
             static_cast<unsigned>(s.total));
    lines.push_back(buf);
    lines.push_back(tr(STR_BO_BULK_REPLACE_INFO));
    if (!pendingScope.label.empty()) lines.push_back(pendingScope.label);
  } else if (state == BrowserState::BULK_CONFIRM) {
    const auto& p = bulkPreflight;
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_BOOKS), static_cast<unsigned>(s.total),
             static_cast<unsigned>(p.toDownload));
    lines.push_back(buf);
    // Already here: finished or linked earlier, plus pending books whose indexed copy matches.
    // Books needing attention or without an EPUB are counted on their own line, not here.
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_LOCAL), static_cast<unsigned>(s.done + s.alreadyLocal + p.localMatches));
    lines.push_back(buf);
    if (p.replacements > 0) {
      snprintf(buf, sizeof(buf), tr(STR_BO_BULK_REPLACES), static_cast<unsigned>(p.replacements));
      lines.push_back(buf);
    }
    if (p.keptForState > 0) {
      snprintf(buf, sizeof(buf), tr(STR_BO_BULK_KEPT_STATE), static_cast<unsigned>(p.keptForState));
      lines.push_back(buf);
    }
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_SIZE), sizeText(s.pendingKnownBytes).c_str(),
             static_cast<unsigned>(s.pendingUnknownSizes));
    lines.push_back(buf);
    if (p.freeKnown) {
      snprintf(buf, sizeof(buf), tr(STR_BO_BULK_FREE), sizeText(p.freeBytes).c_str(),
               sizeText(BookOrbitBulk::SYNC_RESERVE_BYTES).c_str());
      lines.push_back(buf);
    } else {
      lines.push_back(tr(STR_BO_BULK_FREE_UNKNOWN));
    }
    if (bulkJob && bulkJob->planTruncated()) {
      snprintf(buf, sizeof(buf), tr(STR_BO_BULK_TRUNCATED), static_cast<unsigned>(BookOrbitBulk::MAX_JOB_ITEMS));
      lines.push_back(buf);
    }
    if (!p.spaceOk) lines.push_back(tr(STR_BO_BULK_NO_SPACE));
    if (!p.indexOk) lines.push_back(tr(STR_BO_BULK_INDEX_FULL));
  } else if (state == BrowserState::BULK_RUN) {
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_RUNNING), static_cast<unsigned>(s.total - s.pending + 1),
             static_cast<unsigned>(s.total));
    lines.push_back(buf);
    if (!bulkCurrentTitle.empty()) lines.push_back(bulkCurrentTitle);
  } else {
    if (!bulkMessage.empty()) lines.push_back(bulkMessage);
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_DONE), static_cast<unsigned>(s.done),
             static_cast<unsigned>(s.alreadyLocal));
    lines.push_back(buf);
  }
  const size_t attention = s.attention();
  if (state != BrowserState::BULK_RUN && state != BrowserState::BULK_REPLACE && attention > 0) {
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_ATTENTION), static_cast<unsigned>(attention));
    lines.push_back(buf);
  }
  int y = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing + 10;
  const int line = renderer.getLineHeight(UI_10_FONT_ID) + 6;
  for (const auto& text : lines) {
    const auto wrapped = renderer.wrappedText(UI_10_FONT_ID, text.c_str(), width, 2);
    for (const auto& w : wrapped) {
      renderer.drawText(UI_10_FONT_ID, x, y, w.c_str(), true);
      y += line;
    }
  }
  if (state == BrowserState::BULK_RUN && downloadTotal > 0) {
    GUI.drawProgressBar(renderer, Rect{x, y + 20, width, 20}, downloadProgress, downloadTotal);
  }
  const bool canStart = state == BrowserState::BULK_CONFIRM && bulkPreflight.spaceOk && bulkPreflight.indexOk &&
                        bulkPreflight.toDownload + bulkPreflight.summary.pending > 0;
  const char* confirm = state == BrowserState::BULK_RUN       ? ""
                        : state == BrowserState::BULK_REPLACE ? tr(STR_BO_BULK_REPLACE)
                        : canStart                            ? tr(STR_BO_BULK_START)
                                                              : tr(STR_DONE);
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirm, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

// ---- Catalog snapshot ---------------------------------------------------------------------------

void BookOrbitCatalogBrowserActivity::refreshSnapshot() {
  if (!snapshot) return;
  bulkStop = bulkLowBattery = false;
  DevicePorts ports(*this);
  BookOrbitCatalogSnapshot::RefreshResult r;
  // A few pages per call so the screen can show progress; each call resumes the part's cursor.
  // Bounded overall: refresh() itself caps its requests, and so does this loop.
  constexpr uint32_t CHUNK = 5;
  for (uint32_t calls = 0; calls < BookOrbitCatalogSnapshot::MAX_REFRESH_PAGES / CHUNK + 2; ++calls) {
    char buf[96];
    snprintf(buf, sizeof(buf), tr(STR_BO_BULK_PLANNED), static_cast<unsigned>(snapshot->partCount()));
    state = BrowserState::LOADING;
    statusMessage = std::string(tr(STR_BO_SNAPSHOT_REFRESH)) + " / " + buf;
    requestUpdate(true);
    r = BookOrbitCatalogSnapshot::refresh(*snapshot, ports, BookOrbitStats::statsDeviceId(), nowSeconds(), CHUNK);
    if (!r.stopped || r.pages == 0 || bulkStop || bulkLowBattery || !linkUp()) break;
  }
  snapshotStatus = snapshot->status();
  snapshotOrderKey.clear();
  snapshotOrder.release();
  char buf[96];
  if (r.complete || (r.error == BOClient::OK && !r.stopped && snapshotStatus.available)) {
    snprintf(buf, sizeof(buf), tr(STR_BO_SNAPSHOT_STATUS), dateText(snapshotStatus.savedAt).c_str(),
             static_cast<unsigned>(snapshotStatus.count));
    listNotice = buf;
    if (snapshotStatus.truncated) listNotice += std::string(" / ") + tr(STR_BO_SNAPSHOT_PARTIAL);
  } else if (r.error != BOClient::OK) {
    listNotice = errorText(r.error);  // an auth failure is said as such, never as offline
  } else {
    listNotice = bulkLowBattery ? tr(STR_BO_LOW_BATTERY) : tr(STR_BO_SNAPSHOT_PARTIAL);
  }
  if (bulkStop) consumeBackIfHeld();
  state = BrowserState::BROWSING;
  requestUpdate();
}

// ---- Dashboard ----------------------------------------------------------------------------------

// Only from the explicit 閱讀動態 tool, never while browsing: the cached rows (also the Journal
// Home's) are refreshed when they are stale or came from a failed sign-in. Offline, or on any
// failure or key press, the cached rows -- or, without any, the local reading totals -- are shown.
void BookOrbitCatalogBrowserActivity::refreshDashboard() {
  if (!dashboardCache) return;
  if (dashboardData.savedAt == 0 && dashboardData.attemptAt == 0) dashboardCache->load(dashboardData);
  constexpr uint32_t MAX_AGE_SECONDS = 15 * 60;
  if (offline || !linkUp() ||
      (!BookOrbitDashboard::stale(dashboardData, nowSeconds(), MAX_AGE_SECONDS) && !dashboardData.authFailed())) {
    return;
  }
  state = BrowserState::LOADING;
  statusMessage = tr(STR_LOADING);
  requestUpdate(true);
  // Bounded single-row requests; a NEW key press ends the refresh at once and keeps the old rows.
  // This runs inside the frame of the Confirm release that chose the tool, and an input backend may
  // keep that frame's edges latched across gpio.update() (the simulator does). So release edges
  // never stop it, and a press edge counts only while its key is still held: the opening Confirm
  // (released) and a same-frame press+release Confirm (remapped, synthesized) are both up by now.
  class Source final : public BookOrbitDashboard::Source {
   public:
    explicit Source(BookOrbitCatalogBrowserActivity& a) : a_(a) {}
    BOClient::Error widgets(BOClient::DashboardWidgets& out) override {
      return a_.catalogSession().fetchDashboardWidgets(out, [this] { return pressed(); });
    }
    BOClient::Error section(const char* type, std::vector<BOClient::DashboardBook>& out) override {
      return a_.catalogSession().fetchDashboardSection(type, out, [this] { return pressed(); });
    }
    bool shouldStop() override { return pressed(); }
    bool stopped = false;

   private:
    bool pressed() {
      if (stopped) return true;  // keep the edge that stopped it for the dashboard screen
      gpio.update();
      using B = MappedInputManager::Button;
      for (const B b : {B::Back, B::Confirm, B::Left, B::Right, B::Up, B::Down}) {
        if (a_.mappedInput.wasPressed(b) && a_.mappedInput.isPressed(b)) {
          stopped = true;
          break;
        }
      }
      return stopped;
    }
    BookOrbitCatalogBrowserActivity& a_;
  } source(*this);
  const BOClient::Error e = BookOrbitDashboard::refresh(*dashboardCache, source, nowSeconds(), dashboardData);
  if (e == BOClient::NETWORK_ERROR) catalogSessionCache.clear();
  // A new Confirm press that stopped the refresh must not also pick a row when it is released. The
  // opening Confirm is already up, so it never sets this.
  if (source.stopped) consumeConfirm = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  LOG_INF("BOCatalog", "Dashboard refresh: %s", BOClient::errorString(e));
}

void BookOrbitCatalogBrowserActivity::openDashboardBook(const BOClient::DashboardBook& book) {
  if (library) {
    BookOrbitLibrary::Entry e;
    if (library->find(book.id, e) && Storage.exists(e.path.c_str())) {
      openLocalBook(e.path);
      return;
    }
  }
  BOClient::BookSummary summary;
  summary.id = book.id;
  summary.title = book.title;
  summary.authors = book.authors;
  summary.seriesName = book.seriesName;
  summary.seriesIndex = book.seriesIndex;
  summary.readStatus = book.readStatus;
  summary.progressPercent = book.progressPercent;
  summary.hasCover = book.hasCover;
  openBookDetail(summary);
}

void BookOrbitCatalogBrowserActivity::openDashboard() {
  refreshDashboard();
  if (dashboardCache && dashboardData.savedAt == 0 && dashboardData.attemptAt == 0) dashboardCache->load(dashboardData);
  dashboardRows.clear();
  char buf[96];
  const auto add = [this](std::string label, std::string value, int row = -1, size_t index = 0) {
    dashboardRows.push_back({std::move(label), std::move(value), row, index});
  };
  // Local first: this device's own reading totals need no server at all.
  const GlobalReadingStats local = GlobalReadingStats::load();
  if (local.totalReadingSeconds >= 3600) {
    snprintf(buf, sizeof(buf), tr(STR_BO_READ_HOURS), static_cast<int>(local.totalReadingSeconds / 3600));
  } else {
    snprintf(buf, sizeof(buf), tr(STR_BO_READ_MINUTES), static_cast<int>(local.totalReadingSeconds / 60));
  }
  add(buf, "");
  const auto& w = dashboardData.widgets;
  if (dashboardData.hasWidgets && w.hasGoal && w.goalBooks > 0) {
    snprintf(buf, sizeof(buf), tr(STR_BO_GOAL), w.completedBooks, w.goalBooks);
    add(buf, "");
  }
  if (dashboardData.hasWidgets && w.hasStreak) {
    snprintf(buf, sizeof(buf), tr(STR_BO_STREAK), w.currentStreak);
    add(buf, "");
  }
  if (dashboardData.authFailed()) {
    add(tr(STR_BO_DASH_AUTH), "");
  } else if (dashboardData.savedAt != 0) {
    snprintf(buf, sizeof(buf), tr(STR_BO_DASH_UPDATED), dateText(dashboardData.savedAt).c_str());
    add(buf, "");
  }
  static constexpr StrId ROW_TITLES[BookOrbitDashboard::ROW_COUNT] = {
      StrId::STR_BO_ROW_CONTINUE, StrId::STR_BO_ROW_UP_NEXT, StrId::STR_BO_RECENT, StrId::STR_BO_WANT};
  static constexpr BookOrbitDashboard::Row ORDER[] = {BookOrbitDashboard::CONTINUE, BookOrbitDashboard::UP_NEXT,
                                                      BookOrbitDashboard::WANT_TO_READ,
                                                      BookOrbitDashboard::RECENTLY_ADDED};
  int firstBook = -1;
  for (const auto row : ORDER) {
    const auto& books = dashboardData.rows[row];
    if (books.empty()) continue;
    add(std::string(I18N.get(ROW_TITLES[row])) + ":", "");
    for (size_t i = 0; i < books.size(); ++i) {
      if (firstBook < 0) firstBook = static_cast<int>(dashboardRows.size());
      std::string value;
      if (books[i].progressPercent >= 0) value = std::to_string(static_cast<int>(books[i].progressPercent + 0.5f)) + "%";
      add(books[i].title, value, row, i);
    }
  }
  choiceIndex = std::max(0, firstBook);
  state = BrowserState::DASHBOARD;
  requestUpdate();
}
