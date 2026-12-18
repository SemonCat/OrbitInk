#pragma once
#include <BookOrbitCatalogClient.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/BookOrbitBulkDownload.h"
#include "util/BookOrbitCatalogBrowserPolicy.h"
#include "util/BookOrbitCatalogCache.h"
#include "util/BookOrbitCatalogSnapshot.h"
#include "util/BookOrbitDashboardCache.h"
#include "util/BookOrbitLibraryStore.h"
#include "util/BookOrbitCoverCache.h"
#include "util/ButtonNavigator.h"

/**
 * The single BookOrbit library (docs/bookorbit-home-library.md): BookOrbit's catalog -- root
 * sections, paged book listings with search/facet filters, book detail with read-status/rating
 * edits -- plus this account's downloaded books as the 已下載 section of that same library.
 * Button-driven cover/title library (docs/bookorbit-cover-library.md), no touch gestures.
 *
 * Books carry their availability: downloaded (open the local copy, offline too), downloadable,
 * or failed this session. Downloads land at an owner-scoped stable path and are indexed in the
 * owner-scoped BookOrbitLibrary::Store; a pre-existing file at the legacy author/title path is
 * linked only when the server's fileHash matches it. With no network the library opens offline:
 * 已下載 plus the last cached root/first pages, never a dead-end error.
 *
 * Exits while WiFi is up still reboot to defragment the heap (as before), but now to where the
 * user was going: the reader for 開啟閱讀, Home's 書庫 tile for Back.
 *
 * Phase 2 (docs/bookorbit-library.md): the downloaded view browses, sorts and searches the
 * owner-scoped SD index offline; an optional catalog snapshot lists 僅有書目 books offline; books
 * can be selected (or a whole series/collection/smart scope/list taken) for a resumable foreground
 * bulk download with a storage preflight; and the Journal Home's dashboard cache is refreshed
 * only when the reader opens 閱讀動態 from the tools, never while browsing. Highlights/annotations
 * are out of scope.
 */
class BookOrbitCatalogBrowserActivity final : public Activity {
 public:
  enum class BrowserState { CHECK_WIFI, WIFI_SELECTION, LOADING, BROWSING, DETAIL, DOWNLOADING, ERROR, SEARCH_INPUT,
                            OPTIONS, READ_STATUS, RATING, TOOLS, BULK_CONFIRM, BULK_RUN, BULK_SUMMARY, DASHBOARD,
                            BULK_REPLACE };
  // Settings: the original BookOrbit settings action (Back returns there). Home / HomeSearch: the
  // BookOrbit Home's library entry points (Back returns to Home's 書庫 tile).
  enum class EntryMode { Settings, Home, HomeSearch };

  // `openBookId`: Home's dashboard shelf asks for one book's detail once the library is ready.
  // Defined beside DevicePorts (BookOrbitLibraryPhase2.cpp), which members hold by unique_ptr.
  explicit BookOrbitCatalogBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           EntryMode entryMode = EntryMode::Settings, std::string openBookId = {});

  ~BookOrbitCatalogBrowserActivity() override;  // defined beside DevicePorts (BookOrbitLibraryPhase2.cpp)
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class ListKind { ROOT, BOOKS, FACETS, DOWNLOADED };
  enum class FacetKind { NONE, AUTHOR, SERIES, LIBRARY, COLLECTION, SMART_SCOPE };
  // Why the activity is leaving, so onExit()'s WiFi heap-defrag reboot lands in the right place.
  enum class ExitTarget { Caller, Reader, HomeLibrary };

  struct NavFrame {
    ListKind listKind = ListKind::ROOT;
    FacetKind facetKind = FacetKind::NONE;
    BookOrbitCatalogClient::BookQuery query;
    int page = 0;
    int selectorIndex = 0;
    std::string location;
  };

  // One selectable row of the DETAIL screen, built by buildDetailRows() from the book's state.
  enum class DetailRowKind { OPEN_LOCAL, DOWNLOAD, OFFLINE_UNAVAILABLE, READ_STATUS, RATING };
  struct DetailRow {
    DetailRowKind kind;
    int fileIndex = -1;  // DOWNLOAD only
  };

  ButtonNavigator buttonNavigator;
  EntryMode entryMode;
  std::string pendingBookId;  // open this book's detail once the first list is ready
  BrowserState state = BrowserState::LOADING;
  ListKind listKind = ListKind::ROOT;
  FacetKind facetKind = FacetKind::NONE;
  std::vector<BookOrbitCatalogClient::Section> sections;
  std::vector<BookOrbitCatalogClient::BookSummary> books;
  std::vector<uint8_t> booksDownloaded;  // parallel to `books`: 1 when a local copy is indexed
  std::vector<BookOrbitCatalogClient::FacetEntry> facets;
  std::vector<BookOrbitLibrary::Entry> downloaded;  // one page of the 已下載 section
  BookOrbitCatalogBrowserPolicy::SingleServerSessionCache<BookOrbitCatalogClient::Session> catalogSessionCache;
  BookOrbitCatalogBrowserPolicy::NavigationHistory<NavFrame> navigationHistory;
  BookOrbitCatalogClient::BookQuery currentQuery;
  int currentPage = 0;
  int requestedPage = 0;
  bool resumeRequestAfterWifi = false;
  bool currentPageHasNext = false;
  int selectorIndex = 0;
  enum class View { Covers, Titles };
  View view = View::Covers;
  int browseFocus = -1;  // -1 books, 0..3 fixed tabs, 4 tools rail
  bool enteringLibrary = true;
  std::vector<uint8_t> coverAttempts;
  // Parallel to the shown list (books or downloaded): a downloaded book's own EPUB cover thumbnail
  // once deriveVisibleLocalCover() found or built it, and whether that was tried (once per list).
  static constexpr int LOCAL_COVER_W = 112, LOCAL_COVER_H = 166;  // the catalog thumbnail box
  std::vector<std::string> localCoverThumbs;
  std::vector<uint8_t> localCoverAttempts;
  void resetLocalCovers(size_t count);
  bool deriveVisibleLocalCover();  // true when it used this turn's one optional parse/decode
  // Before the shown rows (books, downloaded, facets, sections) or the list fields render() reads
  // with them are replaced or erased: waits out a render drawing them and leaves BROWSING for
  // LOADING. The caller sets BROWSING (or ERROR) again; never called with the RenderLock held.
  void beginRowChange();

  // Catalog thumbnail validity for the visible page only (at most six bytes), so a selection
  // redraw does not re-read every cached BMP. Written and read only under the RenderLock: the
  // render task holds it while drawing, the loop task takes it briefly. Reset whenever the rows or
  // the visible page change; a successful fetch marks its own slot.
  static constexpr int MAX_VISIBLE = 6;
  enum : uint8_t { COVER_UNKNOWN = 0, COVER_CATALOG = 1, COVER_NONE = 2 };
  std::array<uint8_t, MAX_VISIBLE> coverMemo{};
  int coverMemoFirst = -1;
  bool catalogCoverLocked(int index, int first, const std::string& id);  // caller holds the RenderLock
  bool catalogCover(int index, int first, const std::string& id);        // takes the RenderLock

  // Optional cover work is batched: covers that arrive during one idle stretch are shown with
  // one repaint when the visible page has nothing left to try, or after COVER_FLUSH_MS on a slow
  // link. Any input ends the stretch; its own redraw shows what has arrived.
  bool coverPaintPending = false;
  unsigned long coverBatchAt = 0;
  bool optionalInterrupted = false;  // a key edge was read inside optional work: handle it now
  bool optionalWorkAllowed() const;
  bool fetchVisibleCover();
  bool visibleCoverWorkLeft() const;
  void optionalCoverStep();
  void repaint();  // a navigation redraw; it also shows any batched cover

  bool confirmReleasePending = true;  // a Confirm still held from the previous activity is not ours
  // The mapped Confirm's own press, seen by the book browse: a long press is measured from this
  // edge, never from the aggregate GPIO held time (which another key can start). Cleared on its
  // release, on entry, whenever another browse key acts, and whenever the book browse is not the
  // current screen, so a release whose press was not seen here does nothing.
  bool confirmDown = false;
  unsigned long confirmDownAt = 0;
  void handleBrowseInput();
  void moveBrowseFocus(int direction);
  void backFromBrowse();
  unsigned long browseIdleAt = 0;
  uint32_t totalBooks = 0;
  uint32_t localBookCount = 0;
  std::string location;
  std::string listNotice;
  bool paging = false;
  bool detailChanged = false;
  bool retryDetail = false;
  BookOrbitCatalogClient::BookSummary retryBook;
  int choiceIndex = 0;
  bool consumeConfirm = false;
  bool consumeBack = false;
  bool backReleasePending = true;  // a Back still held from the previous activity is not ours
  std::string errorMessage;
  std::string statusMessage;
  size_t downloadProgress = 0;
  size_t downloadTotal = 0;
  bool cancelDownload = false;

  // Offline: no network this session (WiFi unavailable/declined, or a transport-level failure).
  bool offline = false;
  // Non-empty while the shown list came from the offline cache: "YYYY/MM/DD" of when it was saved.
  std::string offlineSavedDate;
  bool pendingSearch = false;  // HomeSearch: open search once the root is ready

  // ---- Phase 2 -------------------------------------------------------------------------------
  enum class Tool : uint8_t {
    View, Search, Options, Local, Locations, Parent, Retry, Exit, SelectMode, DownloadSelected, ClearSelection,
    DownloadList, ResumeBulk, RetryBulk, DiscardBulk, Snapshot, Dashboard, RebuildIndex
  };
  std::vector<Tool> tools;  // rebuilt by openTools() for the current list
  void buildTools();
  const char* toolLabel(Tool tool, std::string& scratch) const;
  void runTool(Tool tool);

  // Downloaded view: offline sort/search over the SD index (ordinals, at most 8 KiB).
  BookOrbitLibrary::Sort localSort = BookOrbitLibrary::Sort::Recent;
  std::string localSearch;
  BookOrbitBounded::OrdinalList localOrder;  // freed when another list is shown
  bool localOrderStale = true;  // any index change invalidates ordinals (a replacement moves records)
  std::vector<uint8_t> downloadedPresent;  // parallel to `downloaded`: the file is on the card
  bool searchingLocal = false;
  void reloadLocalOrder();
  void invalidateLocalOrder();

  // Offline catalog snapshot.
  std::unique_ptr<BookOrbitCatalogSnapshot::Store> snapshot;
  BookOrbitCatalogSnapshot::Status snapshotStatus;
  BookOrbitBounded::OrdinalList snapshotOrder;
  std::string snapshotOrderKey;  // search text snapshotOrder was built for
  bool fromSnapshot = false;
  bool loadSnapshotPage(const BookOrbitCatalogClient::BookQuery& request, BookOrbitCatalogClient::BookPage& out);
  void refreshSnapshot();

  // Selection and bulk download.
  bool selecting = false;
  std::vector<std::string> selectedIds;
  bool isSelected(const std::string& id) const;
  void toggleSelected(const std::string& id);
  bool listHasBulkScope() const;
  std::unique_ptr<BookOrbitBulk::Job> bulkJob;
  BookOrbitBulk::Preflight bulkPreflight;
  BookOrbitBulk::Summary bulkSummary;
  std::string bulkMessage;
  std::string bulkCurrentTitle;
  bool bulkStop = false;
  bool bulkLowBattery = false;
  bool bulkLoadTried = false;
  // What the tools list shows about this account's job without keeping it loaded (finding #2).
  bool bulkJobPresent = false;
  bool bulkJobResumable = false;
  bool bulkPlanComplete = false;
  BookOrbitBulk::Scope pendingScope;  // the new batch awaiting 取代 confirmation (finding #4)
  void requestBulk(const BookOrbitBulk::Scope& scope);
  void releaseBulk();  // frees the loaded job and runner when no run is active
  // After an action stopped by Back: swallow that Back's release only if it has not happened yet.
  void consumeBackIfHeld();
  // Device services for the bulk runner and the snapshot refresh (network, SD, battery, Back).
  class DevicePorts;
  std::unique_ptr<DevicePorts> bulkPorts;
  std::unique_ptr<BookOrbitBulk::Runner> bulkRunner;
  bool bulkHasJob();
  void startBulk(const BookOrbitBulk::Scope& scope);
  void planAndConfirmBulk();
  void bulkStepOnce();
  void finishBulk(const std::string& message);
  void renderBulk();

  // Dashboard: refreshed only by the explicit 閱讀動態 tool, when the cached rows are stale.
  std::unique_ptr<BookOrbitDashboard::Cache> dashboardCache;
  BookOrbitDashboard::Data dashboardData;
  struct DashboardRow {
    std::string label;
    std::string value;
    int row = -1;  // BookOrbitDashboard::Row, or -1 for a summary line
    size_t index = 0;
  };
  std::vector<DashboardRow> dashboardRows;
  void refreshDashboard();
  void openDashboard();
  void openDashboardBook(const BookOrbitCatalogClient::DashboardBook& book);

  // Owner-scoped stores, created on entry when BookOrbit credentials exist (null otherwise).
  std::unique_ptr<BookOrbitLibrary::Store> library;
  std::unique_ptr<BookOrbitCatalogCache::Cache> catalogCache;
  std::unique_ptr<BookOrbitCoverCache> coverCache;

  // Populated while state == DETAIL.
  BookOrbitCatalogClient::BookDetail detail;
  std::string detailLocalPath;  // indexed, existing local copy; empty when none
  std::string detailError;      // last download failure for this book, shown on the detail screen
  std::vector<DetailRow> detailRows;
  int detailSelectorIndex = 0;

  ExitTarget exitTarget = ExitTarget::Caller;
  std::string exitReaderPath;

  size_t itemCount() const;
  size_t displayCount() const;
  size_t toItemIndex(size_t displayIndex) const;
  int listPageItems() const;
  int contextLineHeight() const;
  int listTop() const;
  int rowHeight() const;
  void moveSelection(int delta);
  bool isBookBrowse() const;
  void pageBrowse(int direction);
  void changeTab(int tab);
  void openTools();
  void renderLibrary();
  void renderCover(const std::string& bookId, const std::string& title, const std::string& localThumb, bool catalog,
                   int x, int y, int width, int height);
  void applyChoice();
  void returnFromDetail();

  void checkAndConnectWifi();
  void launchWifiSelection();
  void onWifiSelectionComplete(bool connected);
  void enterOffline();
  void retryNetworkIfLinkUp();
  void retryRequest();
  BookOrbitCatalogClient::Session& catalogSession();
  // Session::PrepareHeapFn for every catalog request: drops the rebuildable SD-font page arenas
  // the status screen rendered with, under the RenderLock, right before the TLS heap gate.
  static void prepareCatalogHeap(void* activity);
  void loadRoot();
  void loadBooks(int page);
  void loadFacets(int page);
  void loadDownloaded(int page);
  void markDownloadedBooks();
  void activateSelected();
  void openBookDetail(const BookOrbitCatalogClient::BookSummary& book);
  void openDownloadedDetail(const BookOrbitLibrary::Entry& entry);
  void resolveLocalCopy();
  void buildDetailRows();
  void navigateBack();
  void goBackOrHome();
  void downloadFile(int fileIndex);
  void openLocalBook(const std::string& path);
  void setReadStatus(int index);
  void setRating(int index);
  void launchSearch();
  void performSearch(const std::string& query);
  void reportSessionError(BookOrbitCatalogClient::Error error);
  void renderDetail(int pageWidth, int pageHeight);
  // Also covers planning, BULK_RUN and the snapshot refresh (review finding #6): the
  // low-battery guard, not the inactivity timer, ends a long run.
  bool preventAutoSleep() override { return true; }
  bool pendingPrepare = false;  // finding #3: migration/rebuild runs after its status is drawn
  unsigned long pendingPrepareAt = 0;
  void runPendingPrepare();
  // Finding #8: true (with detailError set) when downloading `file` to `dest` could lose or
  // mis-apply local reading state; `keepState` when identical bytes may keep it.
  bool readingStateBlocks(const BookOrbitCatalogClient::BookFile& file, const std::string& dest, bool& keepState);
};
