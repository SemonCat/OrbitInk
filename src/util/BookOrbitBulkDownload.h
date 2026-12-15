#pragma once

#include <BookOrbitCatalogClient.h>
#include <BookOrbitOwnerId.h>

#include <cstdint>
#include <string>
#include <vector>

#include "BookOrbitBounded.h"
#include "BookOrbitCatalogSnapshot.h"
#include "BookOrbitLibraryStore.h"

// Resumable, foreground bulk EPUB download for one BookOrbit account (plan.md phase 2, "能帶走整套").
//
// A job is planned from the cursor-paged manifest (selected books, a series, collection, smart
// scope, library, author or search) into an owner-scoped checkpoint on SD, then downloaded one
// book at a time. Every finished book leaves a checkpoint before the next starts, so after power
// loss, Back, a dropped link or a low battery the job resumes at the first unfinished book and a
// book that was finished and verified is never fetched again.
//
// Files under /.crosspoint/bookorbit/lib_<key>/bulk/ (never shared between accounts):
//   job.bin       header (owner, scope, creation time) + one fixed record per planned book, appended
//                 per manifest page (BookOrbitCatalogSnapshot record format)
//   plan.cursor   next manifest cursor and whether planning finished, replaced atomically per page
//   progress.log  append-only 8-byte state records; the newest per book wins
//
// File safety: a download always lands in a temp file, is checked against the manifest's size and
// partial MD5 when the server gave them, and only then replaces anything. An existing file at the
// destination is replaced only when it is this account's own indexed copy AND the new file has a
// hash to verify; any other file there is linked when its hash matches, otherwise left alone and
// reported as needing attention. Nothing here deletes an EPUB.
namespace BookOrbitBulk {

using Client = BookOrbitCatalogClient;

constexpr size_t MAX_JOB_ITEMS = 1024;
// Kept free for progress, stats, bookmark queues and reader caches written during and after the
// run, so a bulk download can never starve sync writes.
constexpr uint64_t SYNC_RESERVE_BYTES = 16ull * 1024 * 1024;
// Planning estimate for a file whose size the server did not report.
constexpr uint64_t UNKNOWN_SIZE_ESTIMATE = 8ull * 1024 * 1024;
constexpr uint8_t MAX_ATTEMPTS = 3;
// Manifest requests per plan() call: enough for MAX_JOB_ITEMS in 20-book pages plus a restart.
constexpr uint32_t MAX_PLAN_PAGES = 2 * (MAX_JOB_ITEMS / 20) + 8;
// Free space is re-read from the card only when the tracked margin drops below this.
constexpr uint64_t REQUERY_MARGIN_BYTES = 64ull * 1024 * 1024;

enum class ItemState : uint8_t {
  Pending = 0,
  Done = 1,          // downloaded, verified as far as the server's evidence allows, indexed
  AlreadyLocal = 2,  // a local copy with matching identity existed (or was linked by hash)
  Failed = 3,        // gave up: verification failed or repeated server errors
  Conflict = 4,      // a file at the destination that may not be replaced without evidence
  Forbidden = 5,     // 403/404 for this account
  NoFile = 6,        // the book lists no EPUB
  LocalState = 7,    // a different file would land where this device keeps reading state: not replaced
};
constexpr uint8_t ITEM_STATE_MAX = static_cast<uint8_t>(ItemState::LocalState);

enum class ScopeKind : uint8_t { Selection, Series, Collection, SmartScope, Library, Author, Search };

struct Scope {
  ScopeKind kind = ScopeKind::Selection;
  std::string id;                // series/collection/scope/library id, or the author name
  std::vector<std::string> ids;  // Selection: numeric book ids (<= Client::MAX_MANIFEST_IDS)
  std::string searchText;        // optional, any kind
  std::string readStatus;        // optional, any kind
  std::string label;             // display only
};
Client::ManifestQuery toQuery(const Scope& scope);

struct Summary {
  size_t total = 0;
  size_t pending = 0, done = 0, alreadyLocal = 0, failed = 0, conflict = 0, forbidden = 0, noFile = 0, localState = 0;
  size_t attention() const { return failed + conflict + forbidden + localState; }
  uint64_t pendingKnownBytes = 0;
  size_t pendingUnknownSizes = 0;
};

class Job {
 public:
  Job(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);
  bool enabled() const { return !owner_.isZero(); }

  // Stages the new job beside the old one and switches only when every new file is written, so a
  // failure leaves any previous job exactly as it was (review finding #4). Callers ask the user
  // before replacing a job that still has work (resumable()).
  bool create(const Scope& scope, uint32_t now);
  // Pending books, an unfinished plan, or books needing attention.
  bool resumable() const;
  bool load();                                    // header + items + progress replay
  bool exists();
  void discard();  // app-owned job files only

  const std::string& label() const { return label_; }
  ScopeKind kind() const { return kind_; }
  uint32_t createdAt() const { return createdAt_; }
  bool planComplete() const { return planComplete_; }
  bool planTruncated() const { return planTruncated_; }
  const std::string& cursor() const { return cursor_; }
  Client::ManifestQuery query() const;  // the stored scope, for the next manifest page

  // OK, FILE_ERROR (card) or LOW_MEMORY (RAM for the per-book state); the page is then not
  // recorded and the cursor does not move.
  Client::Error appendPlanPage(const Client::ManifestPage& page);
  // Frees the per-book arrays (summary(), state() and friends then read as an empty job until
  // load() runs again).
  void releaseMemory();
  bool restartPlan();  // cursor reset; already planned books are kept and not duplicated

  size_t size() const { return states_.size(); }
  bool item(size_t index, BookOrbitCatalogSnapshot::Item& out);
  ItemState state(size_t index) const { return static_cast<ItemState>(states_[index]); }
  uint8_t attempts(size_t index) const { return attempts_[index]; }
  bool setState(size_t index, ItemState state, uint8_t attempts);
  bool retryFailed();  // Failed/Conflict/Forbidden back to Pending
  Summary summary() const;

  const std::string& directory() const { return dir_; }
  // Paths of the active job (after exists()/load()/create() resolved which one that is).
  const std::string& jobPath() const { return jobPath_; }
  const std::string& logPath() const { return logPath_; }
  // Exposed for tests: the commit marker and the two generation slots ('a', 'b').
  const std::string& markerPath() const { return markerPath_; }
  std::string slotDirectory(char slot) const { return dir_ + "/" + slot; }
  char activeSlot() const { return slot_; }  // 'a', 'b', or 0 for the legacy flat layout / no job

 private:
  // Which job is live. A job is written whole into the slot directory the marker does NOT name;
  // only then is the marker replaced (AtomicFileReplace), which is the single commit point. The
  // flat layout of earlier builds (files directly in bulk/) is the job while no marker exists.
  enum class Resolve : uint8_t { None, Legacy, Slot, Unreadable };
  Resolve resolve();
  void usePaths(const std::string& base);
  bool writeMarker(char slot, uint32_t generation);
  void removeJobFiles(const std::string& base);  // the four files and their .tmp/.bak/.new
  void recoverLegacySwitch();                    // finishes an interrupted pre-slot switch
  bool saveCursor(const std::string& path);
  bool writeScopeFile(const std::string& path, const Scope& scope);
  bool trackSeen(const std::string& bookId);  // false on OOM

  BookOrbitOwnerId owner_;
  std::string dir_, jobPath_, cursorPath_, logPath_, scopePath_, markerPath_;
  char slot_ = 0;
  uint32_t generation_ = 0;
  Resolve resolved_ = Resolve::None;
  bool resolvedOnce_ = false;
  std::string label_, cursor_;
  ScopeKind kind_ = ScopeKind::Selection;
  uint32_t createdAt_ = 0;
  bool planComplete_ = false;
  bool planTruncated_ = false;
  Scope scope_;
  // Per planned book, nothrow-allocated and capped at MAX_JOB_ITEMS (6 KiB at the cap).
  BookOrbitBounded::Array<uint8_t> states_;
  BookOrbitBounded::Array<uint8_t> attempts_;
  BookOrbitBounded::Array<uint32_t> sizes_;  // planned size, UINT32_MAX when unknown
  // Sorted bookId hashes, held only while planning is incomplete (8 KiB at the cap).
  BookOrbitBounded::Array<uint64_t> seen_;
  uint8_t record_[BookOrbitCatalogSnapshot::RECORD_BYTES] = {};
};

// Device services the runner needs, injected so the whole state machine is host-testable.
class Ports {
 public:
  virtual ~Ports() = default;
  virtual Client::Error fetchManifest(const Client::ManifestQuery& query, Client::ManifestPage& page) = 0;
  // Downloads to `dest` through BookOrbitCatalogClient::Session::downloadFile's temp transaction,
  // running `verify` on the temp before anything at `dest` is moved.
  // `clearReaderCache`: after a successful download, clear the reader cache for `dest` (only ever
  // requested when localStateAt(dest) was false, or the bytes are proved identical and it is not).
  virtual Client::Error download(const std::string& fileId, const std::string& dest, Client::TempVerifier verify,
                                 void* verifyContext, bool clearReaderCache) = 0;
  // True when progress, stats, sync position, bookmarks or a pending progress upload are tied to
  // `path` on this device, or when that cannot be determined (BookOrbitLocalState::probe).
  virtual bool localStateAt(const std::string& path) = 0;
  virtual bool freeBytes(uint64_t& out) = 0;                      // false: unknown
  virtual std::string partialMd5(const std::string& path) = 0;    // "" when unreadable
  virtual bool fileSize(const std::string& path, uint64_t& out) = 0;
  virtual uint32_t now() = 0;
  virtual bool shouldStop() { return false; }  // Back, low battery, link loss
};

enum class PlanStatus : uint8_t { Complete, Stopped, Error };
struct PlanResult {
  PlanStatus status = PlanStatus::Error;
  Client::Error error = Client::OK;
  bool restarted = false;
};
// Fetches manifest pages from the job's cursor until planning is complete (or MAX_JOB_ITEMS).
PlanResult plan(Job& job, Ports& ports);

struct Preflight {
  Summary summary;
  size_t toDownload = 0;        // pending books that need a transfer
  size_t newIndexEntries = 0;   // ... that are not in the library index yet
  size_t localMatches = 0;      // pending books whose indexed copy already matches
  size_t replacements = 0;      // ... of toDownload: indexed copies of an older server version
  size_t keptForState = 0;      // older copies NOT replaced because local reading state is tied to them
  uint64_t neededBytes = 0;     // known sizes + estimates for unknown ones + SYNC_RESERVE_BYTES
  bool freeKnown = false;
  uint64_t freeBytes = 0;
  bool spaceOk = false;   // free space covers neededBytes (true when free space is unknown)
  bool indexOk = false;   // the library index has room for every new book
};
Preflight preflight(Job& job, BookOrbitLibrary::Store& library, Ports& ports);

enum class StepStatus : uint8_t {
  Downloaded,    // one book finished (Done)
  Skipped,       // one book resolved without a transfer (AlreadyLocal / Conflict / NoFile / Forbidden / Failed)
  Finished,      // nothing pending
  NoSpace,       // paused: free space below this book + reserve
  IndexFull,     // paused: the library index cannot take another book
  AuthFailed,    // stopped: credentials rejected; never reported as offline
  Paused,        // stopped by transport/abort/memory/storage; the book stays pending
};
struct StepResult {
  StepStatus status = StepStatus::Finished;
  size_t index = 0;
  Client::Error error = Client::OK;
};

class Runner {
 public:
  Runner(Job& job, BookOrbitLibrary::Store& library, Ports& ports, const BookOrbitOwnerId& owner,
         BookOrbitSha256Fn sha256)
      : job_(job), library_(library), ports_(ports), owner_(owner), sha256_(sha256) {}
  StepResult step();
  size_t nextPending() const;
  uint32_t freeQueries() const { return freeQueries_; }

 private:
  enum class Transfer : uint8_t { None, Fresh, Replace, KeepState };
  bool spaceFor(uint64_t bytes);
  bool mark(StepResult& r, ItemState state, uint8_t attempts, StepStatus onSuccess);
  bool indexed(BookOrbitLibrary::Upsert result, StepResult& r, uint8_t attempts);
  StepResult resolveWithoutTransfer(size_t index, const BookOrbitCatalogSnapshot::Item& item, const std::string& dest,
                                    Transfer& transfer);

  Job& job_;
  BookOrbitLibrary::Store& library_;
  Ports& ports_;
  BookOrbitOwnerId owner_;
  BookOrbitSha256Fn sha256_;
  bool haveFree_ = false;
  uint64_t lastFree_ = 0;
  uint64_t consumedSinceFree_ = 0;
  bool freeUnknown_ = false;
  uint32_t freeQueries_ = 0;
};

}  // namespace BookOrbitBulk
