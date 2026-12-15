#include "BookOrbitBulkDownload.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>

#include "AtomicFileReplace.h"
#include "BookOrbitRankSort.h"

namespace BookOrbitBulk {

namespace {
constexpr char MODULE[] = "BOBulk";
constexpr uint8_t JOB_MAGIC[4] = {'B', 'O', 'B', 'J'};
constexpr uint8_t SCOPE_MAGIC[4] = {'B', 'O', 'B', 'S'};
constexpr uint8_t CURSOR_MAGIC[4] = {'B', 'O', 'J', 'C'};
constexpr size_t JOB_HEADER_BYTES = 128;
constexpr size_t LABEL_BYTES = 96;
constexpr size_t LOG_ENTRY_BYTES = 8;
constexpr size_t REC = BookOrbitCatalogSnapshot::RECORD_BYTES;
constexpr uint64_t UNKNOWN = UINT64_MAX;

void putU32(uint8_t* p, const uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t getU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}
uint8_t logCheck(const uint8_t* e) {
  uint8_t s = 0xA5;
  for (int i = 0; i < 7; i++) s = static_cast<uint8_t>((s << 1 | s >> 7) ^ e[i]);
  return s;
}
void appendFramed(std::string& out, const std::string& v) {
  out.push_back(static_cast<char>(v.size() & 0xFF));
  out.push_back(static_cast<char>((v.size() >> 8) & 0xFF));
  out += v;
}
bool readFramed(const std::string& in, size_t& at, std::string& out) {
  if (at + 2 > in.size()) return false;
  const size_t n = static_cast<uint8_t>(in[at]) | static_cast<size_t>(static_cast<uint8_t>(in[at + 1])) << 8;
  at += 2;
  if (at + n > in.size()) return false;
  out = in.substr(at, n);
  at += n;
  return true;
}
bool writeAtomic(const std::string& path, const std::string& bytes) {
  if (!AtomicFileReplace::recover(MODULE, path)) return false;
  const std::string tmp = AtomicFileReplace::tmpPath(path);
  Storage.remove(tmp.c_str());
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, tmp, out)) return false;
    const bool ok = out.write(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()) == bytes.size();
    if (!out.close() || !ok) {
      Storage.remove(tmp.c_str());
      return false;
    }
  }
  return AtomicFileReplace::verifyTmp(MODULE, path, bytes.size()) && AtomicFileReplace::promote(MODULE, path);
}
bool readAll(const std::string& path, std::string& out, const size_t cap) {
  out.clear();
  if (!AtomicFileReplace::recover(MODULE, path)) return false;
  HalFile f;
  if (!Storage.exists(path.c_str()) || !Storage.openFileForRead(MODULE, path, f)) return false;
  const size_t size = f.fileSize();
  if (size > cap) return false;
  out.resize(size);
  return size == 0 || f.read(&out[0], size) == static_cast<int>(size);
}
std::string ownerPrefix(const uint8_t (&magic)[4], const BookOrbitOwnerId& owner) {
  std::string s(reinterpret_cast<const char*>(magic), 4);
  s.push_back(1);
  s.append(reinterpret_cast<const char*>(owner.bytes), BookOrbitOwnerId::BYTES);
  return s;
}
bool insertSeen(std::vector<uint64_t>& seen, const std::string& bookId) {
  const uint64_t h = BookOrbitRank::fnv64(bookId);
  const auto it = std::lower_bound(seen.begin(), seen.end(), h);
  if (it != seen.end() && *it == h) return false;
  seen.insert(it, h);
  return true;
}
// Prefers the original EPUB with a hash (full verification), then any original, then the first.
const Client::ManifestFile* chooseFile(const Client::ManifestBook& book) {
  for (const auto& f : book.files) if (f.original && !f.fileHash.empty()) return &f;
  for (const auto& f : book.files) if (f.original) return &f;
  return book.files.empty() ? nullptr : &book.files.front();
}
}  // namespace

Client::ManifestQuery toQuery(const Scope& scope) {
  Client::ManifestQuery q;
  q.searchText = scope.searchText;
  q.readStatus = scope.readStatus;
  switch (scope.kind) {
    case ScopeKind::Selection: q.ids = scope.ids; break;
    case ScopeKind::Series: q.seriesId = scope.id; break;
    case ScopeKind::Collection: q.collectionId = scope.id; break;
    case ScopeKind::SmartScope: q.smartScopeId = scope.id; break;
    case ScopeKind::Library: q.libraryId = scope.id; break;
    case ScopeKind::Author: q.author = scope.id; break;
    case ScopeKind::Search: break;
  }
  return q;
}

Job::Job(const BookOrbitOwnerId& owner, const BookOrbitSha256Fn sha256) : owner_(owner) {
  if (owner_.isZero()) return;
  dir_ = BookOrbitLibrary::ownerDirectory(owner_, sha256) + "/bulk";
  jobPath_ = dir_ + "/job.bin";
  cursorPath_ = dir_ + "/plan.cursor";
  logPath_ = dir_ + "/progress.log";
  scopePath_ = dir_ + "/scope.bin";
}

Client::ManifestQuery Job::query() const {
  Client::ManifestQuery q = toQuery(scope_);
  q.cursor = cursor_;
  return q;
}

void Job::discard() {
  for (const std::string* p : {&jobPath_, &cursorPath_, &logPath_, &scopePath_}) {
    Storage.remove(p->c_str());
    Storage.remove(AtomicFileReplace::tmpPath(*p).c_str());
    Storage.remove(AtomicFileReplace::bakPath(*p).c_str());
  }
  states_.clear();
  attempts_.clear();
  seen_.clear();
  sizes_.clear();
  cursor_.clear();
  planComplete_ = planTruncated_ = false;
}

bool Job::writeScopeFile(const Scope& scope) {
  std::string bytes = ownerPrefix(SCOPE_MAGIC, owner_);
  bytes.push_back(static_cast<char>(scope.kind));
  appendFramed(bytes, scope.id);
  appendFramed(bytes, scope.searchText);
  appendFramed(bytes, scope.readStatus);
  std::string ids;
  for (const auto& id : scope.ids) ids += (ids.empty() ? "" : ",") + id;
  appendFramed(bytes, ids);
  return writeAtomic(scopePath_, bytes);
}

bool Job::saveCursor() {
  std::string bytes = ownerPrefix(CURSOR_MAGIC, owner_);
  bytes.push_back(planComplete_ ? 1 : 0);
  bytes.push_back(planTruncated_ ? 1 : 0);
  appendFramed(bytes, cursor_);
  return writeAtomic(cursorPath_, bytes);
}

bool Job::create(const Scope& scope, const uint32_t now) {
  if (!enabled() || (scope.kind == ScopeKind::Selection && (scope.ids.empty() || scope.ids.size() > Client::MAX_MANIFEST_IDS))) {
    return false;
  }
  discard();
  Storage.ensureDirectoryExists("/.crosspoint/bookorbit");
  Storage.ensureDirectoryExists(dir_.substr(0, dir_.rfind('/')).c_str());
  Storage.ensureDirectoryExists(dir_.c_str());
  scope_ = scope;
  kind_ = scope.kind;
  label_ = scope.label;
  createdAt_ = now;
  uint8_t header[JOB_HEADER_BYTES] = {};
  const std::string prefix = ownerPrefix(JOB_MAGIC, owner_);
  memcpy(header, prefix.data(), prefix.size());
  header[21] = static_cast<uint8_t>(scope.kind);
  putU32(header + 22, now);
  const size_t n = label_.size() < LABEL_BYTES
                       ? label_.size()
                       : static_cast<size_t>(utf8SafeTruncateBuffer(label_.data(), static_cast<int>(LABEL_BYTES - 1)));
  memcpy(header + 26, label_.data(), n);
  {
    HalFile out;
    if (!Storage.openFileForWrite(MODULE, jobPath_, out)) return false;
    const bool ok = out.write(header, sizeof(header)) == sizeof(header);
    if (!out.close() || !ok) {
      discard();
      return false;
    }
  }
  {
    HalFile log;
    if (!Storage.openFileForWrite(MODULE, logPath_, log) || !log.close()) {
      discard();
      return false;
    }
  }
  // The cursor file is written last: a job without one never loads (and is simply re-created).
  if (!writeScopeFile(scope) || !saveCursor()) {
    discard();
    return false;
  }
  return true;
}

bool Job::exists() { return enabled() && Storage.exists(cursorPath_.c_str()) && Storage.exists(jobPath_.c_str()); }

bool Job::load() {
  states_.clear();
  attempts_.clear();
  seen_.clear();
  sizes_.clear();
  if (!enabled()) return false;
  // Scope and cursor first: both must name this owner, or the job is not ours to resume.
  std::string bytes;
  const std::string scopePrefix = ownerPrefix(SCOPE_MAGIC, owner_);
  if (!readAll(scopePath_, bytes, 4096) || bytes.compare(0, scopePrefix.size(), scopePrefix) != 0 ||
      bytes.size() < scopePrefix.size() + 1) {
    return false;
  }
  Scope scope;
  scope.kind = static_cast<ScopeKind>(static_cast<uint8_t>(bytes[scopePrefix.size()]));
  size_t at = scopePrefix.size() + 1;
  std::string ids;
  if (!readFramed(bytes, at, scope.id) || !readFramed(bytes, at, scope.searchText) ||
      !readFramed(bytes, at, scope.readStatus) || !readFramed(bytes, at, ids)) {
    return false;
  }
  for (size_t start = 0; !ids.empty() && start <= ids.size();) {
    const size_t comma = ids.find(',', start);
    scope.ids.push_back(ids.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  const std::string cursorPrefix = ownerPrefix(CURSOR_MAGIC, owner_);
  if (!readAll(cursorPath_, bytes, 1024) || bytes.compare(0, cursorPrefix.size(), cursorPrefix) != 0 ||
      bytes.size() < cursorPrefix.size() + 2) {
    return false;
  }
  planComplete_ = bytes[cursorPrefix.size()] != 0;
  planTruncated_ = bytes[cursorPrefix.size() + 1] != 0;
  at = cursorPrefix.size() + 2;
  if (!readFramed(bytes, at, cursor_)) return false;
  if (!AtomicFileReplace::recover(MODULE, jobPath_) || !AtomicFileReplace::recover(MODULE, logPath_)) return false;
  HalFile f;
  uint8_t header[JOB_HEADER_BYTES];
  const std::string jobPrefix = ownerPrefix(JOB_MAGIC, owner_);
  if (!Storage.openFileForRead(MODULE, jobPath_, f) || f.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) ||
      memcmp(header, jobPrefix.data(), jobPrefix.size()) != 0) {
    return false;
  }
  scope.label = std::string(reinterpret_cast<const char*>(header + 26), strnlen(reinterpret_cast<const char*>(header + 26), LABEL_BYTES - 1));
  scope_ = scope;
  kind_ = scope.kind;
  label_ = scope.label;
  createdAt_ = getU32(header + 22);
  const size_t jobSize = f.fileSize();
  const size_t records = std::min((jobSize - JOB_HEADER_BYTES) / REC, MAX_JOB_ITEMS);
  if ((jobSize - JOB_HEADER_BYTES) % REC != 0) {
    // A planning append was cut short: keep the whole records so the next append is aligned.
    f.close();
    const std::string tmp = AtomicFileReplace::tmpPath(jobPath_);
    Storage.remove(tmp.c_str());
    bool ok = false;
    {
      HalFile in, out;
      if (Storage.openFileForRead(MODULE, jobPath_, in) && Storage.openFileForWrite(MODULE, tmp, out)) {
        ok = out.write(header, sizeof(header)) == sizeof(header) && in.seekSet(JOB_HEADER_BYTES);
        for (size_t i = 0; ok && i < records; ++i) {
          ok = in.read(record_, REC) == static_cast<int>(REC) && out.write(record_, REC) == REC;
        }
        ok = out.close() && ok;
      }
    }
    if (!ok || !AtomicFileReplace::verifyTmp(MODULE, jobPath_, JOB_HEADER_BYTES + records * REC) ||
        !AtomicFileReplace::promote(MODULE, jobPath_) || !Storage.openFileForRead(MODULE, jobPath_, f) ||
        !f.seekSet(JOB_HEADER_BYTES)) {
      return false;
    }
  }
  BookOrbitCatalogSnapshot::Item item;
  for (size_t i = 0; i < records; ++i) {
    bool ok = f.read(record_, REC) == static_cast<int>(REC) && BookOrbitCatalogSnapshot::decode(record_, item);
    // A torn or corrupt planned record keeps its slot (so log indexes stay aligned) but fails.
    states_.push_back(static_cast<uint8_t>(ok ? ItemState::Pending : ItemState::Failed));
    attempts_.push_back(0);
    sizes_.push_back(ok && item.sizeKnown ? item.sizeBytes : UNKNOWN);
    if (ok) insertSeen(seen_, item.bookId);
    if (ok && item.fileId.empty()) states_.back() = static_cast<uint8_t>(ItemState::NoFile);
  }
  f.close();
  bool torn = false;
  {
    HalFile log;
    if (Storage.openFileForRead(MODULE, logPath_, log)) {
      torn = log.fileSize() % LOG_ENTRY_BYTES != 0;
      uint8_t e[LOG_ENTRY_BYTES];
      while (log.read(e, sizeof(e)) == static_cast<int>(sizeof(e))) {
        const size_t index = static_cast<size_t>(e[0]) | static_cast<size_t>(e[1]) << 8;
        if (logCheck(e) != e[7] || index >= states_.size() || e[2] > static_cast<uint8_t>(ItemState::NoFile)) continue;
        states_[index] = e[2];
        attempts_[index] = e[3];
      }
    }
  }
  if (torn) {
    // Power lost mid-checkpoint: rewrite the log from the replayed states so the next append is
    // aligned again. The torn entry's book simply reads as its previous state.
    std::string bytes;
    for (size_t i = 0; i < states_.size(); ++i) {
      if (states_[i] == static_cast<uint8_t>(ItemState::Pending) && attempts_[i] == 0) continue;
      uint8_t e[LOG_ENTRY_BYTES] = {static_cast<uint8_t>(i), static_cast<uint8_t>(i >> 8), states_[i], attempts_[i],
                                    0, 0, 0, 0};
      e[7] = logCheck(e);
      bytes.append(reinterpret_cast<const char*>(e), sizeof(e));
    }
    if (!writeAtomic(logPath_, bytes)) return false;
  }
  return true;
}

bool Job::item(const size_t index, BookOrbitCatalogSnapshot::Item& out) {
  HalFile f;
  if (index >= states_.size() || !Storage.openFileForRead(MODULE, jobPath_, f) ||
      !f.seekSet(JOB_HEADER_BYTES + index * REC)) {
    return false;
  }
  return f.read(record_, REC) == static_cast<int>(REC) && BookOrbitCatalogSnapshot::decode(record_, out);
}

bool Job::setState(const size_t index, const ItemState state, const uint8_t attempts) {
  if (index >= states_.size()) return false;
  uint8_t e[LOG_ENTRY_BYTES] = {static_cast<uint8_t>(index), static_cast<uint8_t>(index >> 8),
                                static_cast<uint8_t>(state), attempts, 0, 0, 0, 0};
  e[7] = logCheck(e);
  bool ok = false;
  {
    HalFile log = Storage.open(logPath_.c_str(), O_WRONLY | O_CREAT | O_APPEND);
    if (log) {
      ok = log.write(e, sizeof(e)) == sizeof(e);
      ok = log.close() && ok;
    }
  }
  // A torn checkpoint is skipped on replay: the book reads as its previous state and is redone.
  if (!ok) return false;
  states_[index] = static_cast<uint8_t>(state);
  attempts_[index] = attempts;
  return true;
}

bool Job::appendPlanPage(const Client::ManifestPage& page) {
  std::vector<size_t> noFile;
  bool ok = true;
  {
    HalFile out = Storage.open(jobPath_.c_str(), O_WRONLY | O_CREAT | O_APPEND);
    if (!out) return false;
    for (const auto& book : page.items) {
      if (states_.size() >= MAX_JOB_ITEMS) {
        planTruncated_ = true;
        break;
      }
      if (std::binary_search(seen_.begin(), seen_.end(), BookOrbitRank::fnv64(book.id))) continue;
      BookOrbitCatalogSnapshot::Item item = BookOrbitCatalogSnapshot::fromManifest(book);
      if (const Client::ManifestFile* f = chooseFile(book)) {
        item.fileId = f->id;
        item.fileHash = f->fileHash;
        item.contentVersion = f->contentVersion;
        item.sizeKnown = f->sizeKnown && f->sizeBytes <= 0xFFFFFFFFull;
        item.sizeBytes = item.sizeKnown ? static_cast<uint32_t>(f->sizeBytes) : 0;
      }
      if (!BookOrbitCatalogSnapshot::encode(item, record_)) continue;
      ok = out.write(record_, REC) == REC;
      if (!ok) break;
      insertSeen(seen_, item.bookId);
      states_.push_back(static_cast<uint8_t>(item.fileId.empty() ? ItemState::NoFile : ItemState::Pending));
      attempts_.push_back(0);
      sizes_.push_back(item.sizeKnown ? item.sizeBytes : UNKNOWN);
      if (item.fileId.empty()) noFile.push_back(states_.size() - 1);
    }
    ok = out.close() && ok;
  }
  if (!ok) return false;
  for (const size_t i : noFile) setState(i, ItemState::NoFile, 0);
  // The cursor moves only after its page's books are on the card (a crash refetches the page;
  // books already planned are skipped by bookId).
  cursor_ = page.hasNext ? page.nextCursor : std::string();
  planComplete_ = !page.hasNext || planTruncated_;
  return saveCursor();
}

bool Job::restartPlan() {
  cursor_.clear();
  planComplete_ = false;
  return saveCursor();
}

bool Job::retryFailed() {
  bool ok = true;
  for (size_t i = 0; i < states_.size(); ++i) {
    const auto s = static_cast<ItemState>(states_[i]);
    if (s == ItemState::Failed || s == ItemState::Conflict || s == ItemState::Forbidden) {
      ok = setState(i, ItemState::Pending, 0) && ok;
    }
  }
  return ok;
}

Summary Job::summary() const {
  Summary s;
  s.total = states_.size();
  for (size_t i = 0; i < states_.size(); ++i) {
    switch (static_cast<ItemState>(states_[i])) {
      case ItemState::Pending:
        s.pending++;
        if (sizes_[i] == UNKNOWN) s.pendingUnknownSizes++;
        else s.pendingKnownBytes += sizes_[i];
        break;
      case ItemState::Done: s.done++; break;
      case ItemState::AlreadyLocal: s.alreadyLocal++; break;
      case ItemState::Failed: s.failed++; break;
      case ItemState::Conflict: s.conflict++; break;
      case ItemState::Forbidden: s.forbidden++; break;
      case ItemState::NoFile: s.noFile++; break;
    }
  }
  return s;
}

PlanResult plan(Job& job, Ports& ports) {
  PlanResult r;
  while (!job.planComplete()) {
    if (ports.shouldStop()) {
      r.status = PlanStatus::Stopped;
      return r;
    }
    Client::ManifestPage page;
    const Client::Error e = ports.fetchManifest(job.query(), page);
    // The cursor no longer fits (400) or its contract changed: enumerate again from the start.
    // Books already planned keep their slots and checkpoints and are not added twice.
    if ((e == Client::BAD_REQUEST && !job.cursor().empty()) || (e == Client::OK && page.restartRequired)) {
      if (r.restarted || !job.restartPlan()) {
        r.error = e == Client::OK ? Client::SERVER_ERROR : e;
        return r;
      }
      r.restarted = true;
      continue;
    }
    if (e != Client::OK) {
      r.error = e;
      const bool transient = e == Client::NETWORK_ERROR || e == Client::ABORTED || e == Client::LOW_MEMORY;
      r.status = transient ? PlanStatus::Stopped : PlanStatus::Error;
      return r;
    }
    if (!job.appendPlanPage(page)) {
      r.error = Client::FILE_ERROR;
      return r;
    }
  }
  r.status = PlanStatus::Complete;
  return r;
}

namespace {
bool sameEvidence(const BookOrbitLibrary::Entry& local, const BookOrbitCatalogSnapshot::Item& item) {
  if (local.fileId != item.fileId) return false;
  if (!item.fileHash.empty()) return local.fileHash == item.fileHash;
  return !item.contentVersion.empty() && local.contentVersion == item.contentVersion;
}
}  // namespace

Preflight preflight(Job& job, BookOrbitLibrary::Store& library, Ports& ports) {
  Preflight p;
  p.summary = job.summary();
  constexpr size_t BATCH = 32;
  std::vector<size_t> indexes;
  std::vector<std::string> ids;
  std::vector<BookOrbitCatalogSnapshot::Item> items;
  std::vector<BookOrbitLibrary::Entry> found(BATCH);
  uint8_t hit[BATCH];
  const auto flush = [&]() {
    library.findMany(ids.data(), ids.size(), found.data(), hit);
    for (size_t k = 0; k < ids.size(); ++k) {
      // Estimate only: the run itself re-checks the file on the card before deciding.
      if (hit[k] && sameEvidence(found[k], items[k])) continue;
      p.toDownload++;
      if (!hit[k]) p.newIndexEntries++;
      p.neededBytes += items[k].sizeKnown ? items[k].sizeBytes : UNKNOWN_SIZE_ESTIMATE;
    }
    indexes.clear();
    ids.clear();
    items.clear();
  };
  BookOrbitCatalogSnapshot::Item item;
  for (size_t i = 0; i < job.size(); ++i) {
    if (job.state(i) != ItemState::Pending || !job.item(i, item)) continue;
    indexes.push_back(i);
    ids.push_back(item.bookId);
    items.push_back(item);
    if (ids.size() == BATCH) flush();
  }
  if (!ids.empty()) flush();
  p.neededBytes += SYNC_RESERVE_BYTES;
  p.freeKnown = ports.freeBytes(p.freeBytes);
  p.spaceOk = !p.freeKnown || p.freeBytes >= p.neededBytes;
  p.indexOk = library.count() + p.newIndexEntries <= BookOrbitLibrary::MAX_ENTRIES;
  return p;
}

namespace {
struct VerifyContext {
  Ports* ports;
  const BookOrbitCatalogSnapshot::Item* item;
  uint64_t size = 0;
};

// Runs on the complete temp file before it may replace anything (see Session::downloadFile).
bool verifyTemp(void* context, const std::string& tmpPath) {
  auto* v = static_cast<VerifyContext*>(context);
  uint64_t size = 0;
  if (!v->ports->fileSize(tmpPath, size) || size == 0) return false;
  if (v->item->sizeKnown && size != v->item->sizeBytes) {
    LOG_ERR(MODULE, "Downloaded size differs from the manifest; not promoting");
    return false;
  }
  if (!v->item->fileHash.empty() && v->ports->partialMd5(tmpPath) != v->item->fileHash) {
    LOG_ERR(MODULE, "Downloaded hash differs from the manifest (the file changed since planning?)");
    return false;
  }
  v->size = size;
  return true;
}

BookOrbitLibrary::Entry entryFor(const BookOrbitCatalogSnapshot::Item& item, const std::string& path,
                                 const uint32_t now, const bool hashVerified, const bool sizeVerified) {
  BookOrbitLibrary::Entry e;
  e.bookId = item.bookId;
  e.fileId = item.fileId;
  e.fileHash = item.fileHash;
  e.contentVersion = item.contentVersion;
  e.path = path;
  e.title = item.title;
  e.authors = item.authors;
  e.series = item.series;
  e.seriesIndex = item.seriesIndex;
  e.sizeBytes = item.sizeBytes;
  e.downloadedAt = now;
  e.hashVerified = hashVerified;
  e.sizeVerified = sizeVerified;
  return e;
}
}  // namespace

size_t Runner::nextPending() const {
  for (size_t i = 0; i < job_.size(); ++i) {
    if (job_.state(i) == ItemState::Pending) return i;
  }
  return SIZE_MAX;
}

bool Runner::spaceFor(const uint64_t bytes) {
  uint64_t free = 0;
  if (!ports_.freeBytes(free)) return true;  // unknown: a failed write pauses the run instead
  // The card's free count is cached for a while; count what this run wrote since it last changed.
  if (!haveFree_ || free != lastFree_) {
    haveFree_ = true;
    lastFree_ = free;
    consumedSinceFree_ = 0;
  }
  const uint64_t effective = free > consumedSinceFree_ ? free - consumedSinceFree_ : 0;
  return effective >= bytes + SYNC_RESERVE_BYTES;
}

StepResult Runner::resolveWithoutTransfer(const size_t index, const BookOrbitCatalogSnapshot::Item& item,
                                          const std::string& dest, bool& needsTransfer, bool& mayReplace) {
  StepResult r;
  r.index = index;
  r.status = StepStatus::Skipped;
  needsTransfer = false;
  mayReplace = false;
  BookOrbitLibrary::Entry local;
  const bool inIndex = library_.find(item.bookId, local);
  uint64_t size = 0;
  // 1. This account's indexed copy of the same file, with matching evidence: nothing to fetch.
  if (inIndex && local.fileId == item.fileId && ports_.fileSize(local.path, size) &&
      (!item.sizeKnown || size == item.sizeBytes)) {
    bool same = false;
    if (!item.fileHash.empty()) {
      same = local.fileHash == item.fileHash && local.hashVerified;
      if (!same) same = ports_.partialMd5(local.path) == item.fileHash;
    } else {
      same = !item.contentVersion.empty() && local.contentVersion == item.contentVersion;
    }
    if (same) {
      job_.setState(index, ItemState::AlreadyLocal, job_.attempts(index));
      return r;
    }
  }
  // 2. Nothing at the destination: a plain download.
  uint64_t destSize = 0;
  if (!ports_.fileSize(dest, destSize)) {
    needsTransfer = true;
    return r;
  }
  // 3. Something is there. The right bytes (e.g. the index was lost) are linked, never refetched.
  if (!item.fileHash.empty() && (!item.sizeKnown || destSize == item.sizeBytes) &&
      ports_.partialMd5(dest) == item.fileHash) {
    const auto e = entryFor(item, dest, ports_.now(), true, item.sizeKnown);
    if (library_.upsert(e) != BookOrbitLibrary::Upsert::Ok) {
      r.status = StepStatus::Paused;
      r.error = Client::FILE_ERROR;
      return r;
    }
    job_.setState(index, ItemState::AlreadyLocal, job_.attempts(index));
    return r;
  }
  // 4. Our own copy of an OLDER server version may be replaced, and only by a download that can be
  // verified by hash. A copy whose recorded identity already matches but whose bytes differ was
  // changed on the card; it is left alone and reported.
  const bool serverChanged = local.fileHash != item.fileHash &&
                             (local.contentVersion.empty() || local.contentVersion != item.contentVersion);
  if (inIndex && local.path == dest && !item.fileHash.empty() && serverChanged) {
    needsTransfer = true;
    mayReplace = true;
    return r;
  }
  // 5. Anything else stays exactly as it is.
  job_.setState(index, ItemState::Conflict, job_.attempts(index));
  return r;
}

StepResult Runner::step() {
  StepResult r;
  const size_t i = nextPending();
  if (i == SIZE_MAX) return r;  // Finished
  r.index = i;
  if (ports_.shouldStop()) {
    r.status = StepStatus::Paused;
    r.error = Client::ABORTED;
    return r;
  }
  const uint8_t attempts = job_.attempts(i);
  BookOrbitCatalogSnapshot::Item item;
  if (!job_.item(i, item)) {
    job_.setState(i, ItemState::Failed, attempts);
    r.status = StepStatus::Skipped;
    return r;
  }
  if (item.fileId.empty()) {
    job_.setState(i, ItemState::NoFile, attempts);
    r.status = StepStatus::Skipped;
    return r;
  }
  const std::string dest = BookOrbitLibrary::downloadPath(owner_, item.bookId, item.fileId, item.title, sha256_);
  bool needsTransfer = false;
  bool mayReplace = false;
  const StepResult resolved = resolveWithoutTransfer(i, item, dest, needsTransfer, mayReplace);
  if (!needsTransfer) return resolved;
  BookOrbitLibrary::Entry local;
  if (!library_.find(item.bookId, local) && library_.full()) {
    r.status = StepStatus::IndexFull;
    return r;
  }
  if (!spaceFor(item.sizeKnown ? item.sizeBytes : UNKNOWN_SIZE_ESTIMATE)) {
    r.status = StepStatus::NoSpace;
    return r;
  }
  VerifyContext verify{&ports_, &item};
  const Client::Error e = ports_.download(item.fileId, dest, &verifyTemp, &verify);
  r.error = e;
  const auto retryLater = [&]() {
    const uint8_t next = static_cast<uint8_t>(attempts + 1);
    if (next >= MAX_ATTEMPTS) {
      job_.setState(i, ItemState::Failed, next);
      r.status = StepStatus::Skipped;
    } else {
      job_.setState(i, ItemState::Pending, next);
      r.status = StepStatus::Paused;
    }
  };
  switch (e) {
    case Client::OK: {
      consumedSinceFree_ += verify.size;
      const auto entry = entryFor(item, dest, ports_.now(), !item.fileHash.empty(), item.sizeKnown);
      if (library_.upsert(entry) != BookOrbitLibrary::Upsert::Ok) {
        // The verified file is on the card; the next step links it by hash (or reports it).
        r.status = StepStatus::Paused;
        r.error = Client::FILE_ERROR;
        return r;
      }
      job_.setState(i, ItemState::Done, attempts);
      r.status = StepStatus::Downloaded;
      return r;
    }
    case Client::VERIFY_FAILED:
    case Client::BAD_REQUEST:
      job_.setState(i, ItemState::Failed, static_cast<uint8_t>(attempts + 1));
      r.status = StepStatus::Skipped;
      return r;
    case Client::FORBIDDEN:
    case Client::UNSUPPORTED:
      job_.setState(i, ItemState::Forbidden, attempts);
      r.status = StepStatus::Skipped;
      return r;
    case Client::AUTH_FAILED:
    case Client::NO_CREDENTIALS:
      r.status = StepStatus::AuthFailed;
      return r;
    case Client::NETWORK_ERROR:
    case Client::LOW_MEMORY:
    case Client::ABORTED:
      r.status = StepStatus::Paused;
      return r;
    case Client::FILE_ERROR:
    case Client::SERVER_ERROR:
    case Client::JSON_ERROR:
      retryLater();
      return r;
  }
  retryLater();
  (void)mayReplace;  // the replacement itself is downloadFile's verified temp transaction
  return r;
}

}  // namespace BookOrbitBulk
