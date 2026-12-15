#pragma once

#include <BookOrbitCatalogClient.h>
#include <BookOrbitOwnerId.h>

#include <cstdint>
#include <string>
#include <vector>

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

enum class ItemState : uint8_t {
  Pending = 0,
  Done = 1,          // downloaded, verified as far as the server's evidence allows, indexed
  AlreadyLocal = 2,  // a local copy with matching identity existed (or was linked by hash)
  Failed = 3,        // gave up: verification failed or repeated server errors
  Conflict = 4,      // a file at the destination that may not be replaced without evidence
  Forbidden = 5,     // 403/404 for this account
  NoFile = 6,        // the book lists no EPUB
};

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
  size_t pending = 0, done = 0, alreadyLocal = 0, failed = 0, conflict = 0, forbidden = 0, noFile = 0;
  uint64_t pendingKnownBytes = 0;
  size_t pendingUnknownSizes = 0;
};

class Job {
 public:
  Job(const BookOrbitOwnerId& owner, BookOrbitSha256Fn sha256);
  bool enabled() const { return !owner_.isZero(); }

  bool create(const Scope& scope, uint32_t now);  // replaces any previous job of this account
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

  bool appendPlanPage(const Client::ManifestPage& page);
  bool restartPlan();  // cursor reset; already planned books are kept and not duplicated

  size_t size() const { return states_.size(); }
  bool item(size_t index, BookOrbitCatalogSnapshot::Item& out);
  ItemState state(size_t index) const { return static_cast<ItemState>(states_[index]); }
  uint8_t attempts(size_t index) const { return attempts_[index]; }
  bool setState(size_t index, ItemState state, uint8_t attempts);
  bool retryFailed();  // Failed/Conflict/Forbidden back to Pending
  Summary summary() const;

  const std::string& directory() const { return dir_; }
  const std::string& jobPath() const { return jobPath_; }
  const std::string& logPath() const { return logPath_; }

 private:
  bool saveCursor();
  bool writeScopeFile(const Scope& scope);

  BookOrbitOwnerId owner_;
  std::string dir_, jobPath_, cursorPath_, logPath_, scopePath_;
  std::string label_, cursor_;
  ScopeKind kind_ = ScopeKind::Selection;
  uint32_t createdAt_ = 0;
  bool planComplete_ = false;
  bool planTruncated_ = false;
  Scope scope_;
  std::vector<uint8_t> states_;
  std::vector<uint8_t> attempts_;
  std::vector<uint64_t> seen_;  // sorted bookId hashes of planned books
  std::vector<uint64_t> sizes_;  // planned size per book, UINT64_MAX when unknown
  uint8_t record_[BookOrbitCatalogSnapshot::RECORD_BYTES] = {};
};

// Device services the runner needs, injected so the whole state machine is host-testable.
class Ports {
 public:
  virtual ~Ports() = default;
  virtual Client::Error fetchManifest(const Client::ManifestQuery& query, Client::ManifestPage& page) = 0;
  // Downloads to `dest` through BookOrbitCatalogClient::Session::downloadFile's temp transaction,
  // running `verify` on the temp before anything at `dest` is moved.
  virtual Client::Error download(const std::string& fileId, const std::string& dest, Client::TempVerifier verify,
                                 void* verifyContext) = 0;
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

 private:
  bool spaceFor(uint64_t bytes);
  StepResult resolveWithoutTransfer(size_t index, const BookOrbitCatalogSnapshot::Item& item,
                                    const std::string& dest, bool& needsTransfer, bool& mayReplace);

  Job& job_;
  BookOrbitLibrary::Store& library_;
  Ports& ports_;
  BookOrbitOwnerId owner_;
  BookOrbitSha256Fn sha256_;
  bool haveFree_ = false;
  uint64_t lastFree_ = 0;
  uint64_t consumedSinceFree_ = 0;
};

}  // namespace BookOrbitBulk
