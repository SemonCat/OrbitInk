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
constexpr uint32_t UNKNOWN = UINT32_MAX;
constexpr char STAGED[] = ".new";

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
  markerPath_ = dir_ + "/active";
  usePaths(dir_);
}

void Job::usePaths(const std::string& base) {
  jobPath_ = base + "/job.bin";
  cursorPath_ = base + "/plan.cursor";
  logPath_ = base + "/progress.log";
  scopePath_ = base + "/scope.bin";
}

// ---- Generations and the commit marker ----------------------------------------------------------
//
// bulk/active   "BOBA", version 1, owner (16), slot 'a'|'b', generation (u32 LE), checksum: 27 bytes
// bulk/a/, bulk/b/  one complete job each (job.bin, progress.log, scope.bin, plan.cursor)
//
// create() writes the new job whole into the slot the marker does not name, then replaces the
// marker through AtomicFileReplace (tmp -> verify -> live->bak -> tmp->live -> drop bak, with
// recovery before every read). That replacement is the only commit point: at every instant the
// marker names a complete job, the old one or the new one, and nothing of the live job is touched
// before it. Earlier builds kept the job directly in bulk/; with no marker that flat job is live.

namespace {
constexpr uint8_t MARKER_MAGIC[4] = {'B', 'O', 'B', 'A'};
constexpr size_t MARKER_BYTES = 4 + 1 + BookOrbitOwnerId::BYTES + 1 + 4 + 1;
const char* const JOB_FILES[] = {"/job.bin", "/progress.log", "/scope.bin", "/plan.cursor"};
uint8_t markerCheck(const std::string& bytes, const size_t n) {
  uint8_t sum = 0x6B;
  for (size_t i = 0; i < n; ++i) sum = static_cast<uint8_t>((sum << 1 | sum >> 7) ^ static_cast<uint8_t>(bytes[i]));
  return sum;
}
}  // namespace

bool Job::writeMarker(const char slot, const uint32_t generation) {
  std::string bytes = ownerPrefix(MARKER_MAGIC, owner_);
  bytes.push_back(slot);
  for (int i = 0; i < 4; i++) bytes.push_back(static_cast<char>((generation >> (8 * i)) & 0xFF));
  bytes.push_back(static_cast<char>(markerCheck(bytes, bytes.size())));
  return bytes.size() == MARKER_BYTES && writeAtomic(markerPath_, bytes);
}

void Job::removeJobFiles(const std::string& base) {
  for (const char* name : JOB_FILES) {
    const std::string path = base + name;
    for (const std::string& p : {path, path + STAGED}) {
      Storage.remove(p.c_str());
      Storage.remove(AtomicFileReplace::tmpPath(p).c_str());
      Storage.remove(AtomicFileReplace::bakPath(p).c_str());
    }
  }
}

// An earlier build (aa0d06e) switched jobs in place: it removed the old cursor, then renamed each
// staged <name>.new over its live file, the cursor last. If that was interrupted after the old
// cursor was gone, the staged job is the only complete one, so the switch is finished here.
// Staged files beside a live cursor are an interrupted staging and are dropped (the old job wins).
void Job::recoverLegacySwitch() {
  const std::string cursor = dir_ + "/plan.cursor";
  const std::string cursorNew = cursor + STAGED;
  const bool haveCursor = Storage.exists(cursor.c_str());
  if (!haveCursor && Storage.exists(cursorNew.c_str())) {
    for (const char* name : {"/job.bin", "/progress.log", "/scope.bin"}) {
      const std::string live = dir_ + name;
      const std::string staged = live + STAGED;
      if (!Storage.exists(staged.c_str())) continue;  // already renamed before the interruption
      Storage.remove(live.c_str());
      if (!Storage.rename(staged.c_str(), live.c_str())) return;  // retried on the next resolve
    }
    if (Storage.rename(cursorNew.c_str(), cursor.c_str())) LOG_INF(MODULE, "Finished an interrupted job switch");
    return;
  }
  if (haveCursor) {
    for (const char* name : JOB_FILES) {
      const std::string staged = dir_ + name + STAGED;
      Storage.remove(staged.c_str());
      Storage.remove(AtomicFileReplace::tmpPath(staged).c_str());
      Storage.remove(AtomicFileReplace::bakPath(staged).c_str());
    }
  }
}

Job::Resolve Job::resolve() {
  slot_ = 0;
  generation_ = 0;
  usePaths(dir_);
  if (!enabled()) return resolved_ = Resolve::None;
  // A marker that cannot be recovered or read is never guessed around: nothing loads, and
  // nothing is replaced, until the user discards the batch.
  if (!AtomicFileReplace::recover(MODULE, markerPath_)) return resolved_ = Resolve::Unreadable;
  const HalStorage::PathStatus status = Storage.probePath(markerPath_.c_str());
  if (status == HalStorage::PathStatus::Error) return resolved_ = Resolve::Unreadable;
  if (status == HalStorage::PathStatus::Present) {
    std::string bytes;
    const std::string prefix = ownerPrefix(MARKER_MAGIC, owner_);
    if (!readAll(markerPath_, bytes, 64) || bytes.size() != MARKER_BYTES ||
        bytes.compare(0, prefix.size(), prefix) != 0 ||
        static_cast<uint8_t>(bytes[MARKER_BYTES - 1]) != markerCheck(bytes, MARKER_BYTES - 1)) {
      return resolved_ = Resolve::Unreadable;
    }
    const char slot = bytes[prefix.size()];
    if (slot != 'a' && slot != 'b') return resolved_ = Resolve::Unreadable;
    slot_ = slot;
    for (int i = 0; i < 4; i++) {
      generation_ |= static_cast<uint32_t>(static_cast<uint8_t>(bytes[prefix.size() + 1 + i])) << (8 * i);
    }
    usePaths(slotDirectory(slot));
    return resolved_ = Resolve::Slot;
  }
  recoverLegacySwitch();
  const bool legacy = Storage.exists(cursorPath_.c_str()) && Storage.exists(jobPath_.c_str());
  return resolved_ = legacy ? Resolve::Legacy : Resolve::None;
}

Client::ManifestQuery Job::query() const {
  Client::ManifestQuery q = toQuery(scope_);
  q.cursor = cursor_;
  return q;
}

void Job::releaseMemory() {
  states_.release();
  attempts_.release();
  sizes_.release();
  seen_.release();
}

// Explicit discard. The flat job goes first (so it can never come back as the live job once the
// marker is gone), then the marker, then both slots.
void Job::discard() {
  if (enabled()) {
    removeJobFiles(dir_);
    Storage.remove(markerPath_.c_str());
    Storage.remove(AtomicFileReplace::tmpPath(markerPath_).c_str());
    Storage.remove(AtomicFileReplace::bakPath(markerPath_).c_str());
    removeJobFiles(slotDirectory('a'));
    removeJobFiles(slotDirectory('b'));
  }
  slot_ = 0;
  generation_ = 0;
  usePaths(dir_);
  resolved_ = Resolve::None;
  releaseMemory();
  cursor_.clear();
  planComplete_ = planTruncated_ = false;
}

bool Job::trackSeen(const std::string& bookId) {
  const uint64_t h = BookOrbitRank::fnv64(bookId);
  uint64_t* begin = seen_.begin();
  uint64_t* end = seen_.end();
  uint64_t* at = std::lower_bound(begin, end, h);
  if (at != end && *at == h) return true;
  const size_t pos = static_cast<size_t>(at - begin);
  if (!seen_.push(h, MAX_JOB_ITEMS)) return false;
  // push() may have moved the buffer; rotate the new value into its sorted slot.
  std::rotate(seen_.begin() + pos, seen_.end() - 1, seen_.end());
  return true;
}

bool Job::resumable() const {
  const Summary s = summary();
  return !planComplete_ || s.pending > 0 || s.attention() > 0;
}

bool Job::writeScopeFile(const std::string& path, const Scope& scope) {
  std::string bytes = ownerPrefix(SCOPE_MAGIC, owner_);
  bytes.push_back(static_cast<char>(scope.kind));
  appendFramed(bytes, scope.id);
  appendFramed(bytes, scope.searchText);
  appendFramed(bytes, scope.readStatus);
  std::string ids;
  for (const auto& id : scope.ids) ids += (ids.empty() ? "" : ",") + id;
  appendFramed(bytes, ids);
  return writeAtomic(path, bytes);
}

bool Job::saveCursor(const std::string& path) {
  std::string bytes = ownerPrefix(CURSOR_MAGIC, owner_);
  bytes.push_back(planComplete_ ? 1 : 0);
  bytes.push_back(planTruncated_ ? 1 : 0);
  appendFramed(bytes, cursor_);
  return writeAtomic(path, bytes);
}

bool Job::create(const Scope& scope, const uint32_t now) {
  if (!enabled() || (scope.kind == ScopeKind::Selection && (scope.ids.empty() || scope.ids.size() > Client::MAX_MANIFEST_IDS))) {
    return false;
  }
  const Resolve current = resolve();
  if (current == Resolve::Unreadable) {
    LOG_ERR(MODULE, "The current bulk job cannot be read; not replacing it");
    return false;
  }
  const char oldSlot = slot_;
  const uint32_t oldGeneration = generation_;
  const char target = oldSlot == 'a' ? 'b' : 'a';
  const std::string base = slotDirectory(target);
  Storage.ensureDirectoryExists("/.crosspoint/bookorbit");
  Storage.ensureDirectoryExists(dir_.substr(0, dir_.rfind('/')).c_str());
  Storage.ensureDirectoryExists(dir_.c_str());
  Storage.ensureDirectoryExists(base.c_str());
  // 1. The target slot is never the live job: clear what an abandoned attempt left there, then
  //    write the whole new job into it. The live job (a slot or the flat layout) is not touched.
  removeJobFiles(base);
  std::string label = scope.label;
  uint8_t header[JOB_HEADER_BYTES] = {};
  const std::string prefix = ownerPrefix(JOB_MAGIC, owner_);
  memcpy(header, prefix.data(), prefix.size());
  header[21] = static_cast<uint8_t>(scope.kind);
  putU32(header + 22, now);
  const size_t n = label.size() < LABEL_BYTES
                       ? label.size()
                       : static_cast<size_t>(utf8SafeTruncateBuffer(label.data(), static_cast<int>(LABEL_BYTES - 1)));
  memcpy(header + 26, label.data(), n);
  const std::string savedCursor = cursor_;
  const bool savedComplete = planComplete_, savedTruncated = planTruncated_;
  cursor_.clear();
  planComplete_ = planTruncated_ = false;
  bool ok = false;
  {
    HalFile out;
    if (Storage.openFileForWrite(MODULE, base + "/job.bin", out)) {
      ok = out.write(header, sizeof(header)) == sizeof(header);
      ok = out.close() && ok;
    }
  }
  if (ok) {
    HalFile log;
    ok = Storage.openFileForWrite(MODULE, base + "/progress.log", log) && log.close();
  }
  ok = ok && writeScopeFile(base + "/scope.bin", scope) && saveCursor(base + "/plan.cursor");
  // 2. Commit: the marker names the new slot. This is the only switch point.
  if (ok && !writeMarker(target, oldGeneration + 1)) {
    ok = false;
    LOG_ERR(MODULE, "Could not commit the new bulk job; keeping the current one");
  }
  if (!ok) {
    cursor_ = savedCursor;
    planComplete_ = savedComplete;
    planTruncated_ = savedTruncated;
    // Drop the staged slot only when the marker on the card really does not name it.
    if (resolve() != Resolve::Slot || slot_ != target) removeJobFiles(base);
    resolve();
    return false;
  }
  slot_ = target;
  generation_ = oldGeneration + 1;
  resolved_ = Resolve::Slot;
  usePaths(base);
  // 3. Best effort: the replaced generation is no longer reachable. An interruption here only
  //    leaves files that the next create() into that slot clears first.
  removeJobFiles(oldSlot == 0 ? dir_ : slotDirectory(oldSlot));
  scope_ = scope;
  kind_ = scope.kind;
  label_ = std::string(label, 0, n);
  createdAt_ = now;
  releaseMemory();
  return true;
}

bool Job::exists() {
  const Resolve r = resolve();
  if (r == Resolve::Unreadable) return true;  // something is there: never treated as "no job"
  if (r == Resolve::None) return false;
  return Storage.exists(cursorPath_.c_str()) && Storage.exists(jobPath_.c_str());
}

bool Job::load() {
  releaseMemory();
  if (!enabled()) return false;
  const Resolve r = resolve();
  if (r == Resolve::None || r == Resolve::Unreadable) return false;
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
  // Sized once from the record count, without exceptions: no memory means "cannot load", never an
  // abort, and the job stays on the card (review finding #2).
  if (!states_.reserve(records) || !attempts_.reserve(records) || !sizes_.reserve(records) ||
      (!planComplete_ && !seen_.reserve(records))) {
    LOG_ERR(MODULE, "No memory for a %u-book job", static_cast<unsigned>(records));
    releaseMemory();
    return false;
  }
  BookOrbitCatalogSnapshot::Item item;
  for (size_t i = 0; i < records; ++i) {
    bool ok = f.read(record_, REC) == static_cast<int>(REC) && BookOrbitCatalogSnapshot::decode(record_, item);
    // A torn or corrupt planned record keeps its slot (so log indexes stay aligned) but fails.
    ItemState state = ok ? (item.fileId.empty() ? ItemState::NoFile : ItemState::Pending) : ItemState::Failed;
    states_.push(static_cast<uint8_t>(state), MAX_JOB_ITEMS);
    attempts_.push(0, MAX_JOB_ITEMS);
    sizes_.push(ok && item.sizeKnown ? item.sizeBytes : UNKNOWN, MAX_JOB_ITEMS);
    if (ok && !planComplete_) trackSeen(item.bookId);  // reserved above: cannot fail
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
        if (logCheck(e) != e[7] || index >= states_.size() || e[2] > ITEM_STATE_MAX) continue;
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

Client::Error Job::appendPlanPage(const Client::ManifestPage& page) {
  Client::Error result = Client::OK;
  {
    HalFile out = Storage.open(jobPath_.c_str(), O_WRONLY | O_CREAT | O_APPEND);
    if (!out) return Client::FILE_ERROR;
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
        item.sizeKnown = f->sizeKnown && f->sizeBytes < UNKNOWN;
        item.sizeBytes = item.sizeKnown ? static_cast<uint32_t>(f->sizeBytes) : 0;
      }
      if (!BookOrbitCatalogSnapshot::encode(item, record_)) continue;
      // RAM first, so a book is never on the card without its slot.
      const ItemState state = item.fileId.empty() ? ItemState::NoFile : ItemState::Pending;
      if (!states_.push(static_cast<uint8_t>(state), MAX_JOB_ITEMS) || !attempts_.push(0, MAX_JOB_ITEMS) ||
          !sizes_.push(item.sizeKnown ? item.sizeBytes : UNKNOWN, MAX_JOB_ITEMS) || !trackSeen(item.bookId)) {
        result = Client::LOW_MEMORY;
        break;
      }
      if (out.write(record_, REC) != REC) {
        result = Client::FILE_ERROR;
        break;
      }
    }
    if (!out.close() && result == Client::OK) result = Client::FILE_ERROR;
  }
  if (result != Client::OK) {
    // The cursor stays where it was; load() realigns a torn append and the page is fetched again.
    releaseMemory();
    return result;
  }
  // NoFile is decided from the planned record itself on every load, so it needs no checkpoint.
  // The cursor moves only after its page's books are on the card (a crash refetches the page;
  // books already planned are skipped by bookId).
  cursor_ = page.hasNext ? page.nextCursor : std::string();
  planComplete_ = !page.hasNext || planTruncated_;
  if (!saveCursor(cursorPath_)) return Client::FILE_ERROR;
  if (planComplete_) seen_.release();  // only planning needs it
  return Client::OK;
}

bool Job::restartPlan() {
  cursor_.clear();
  planComplete_ = false;
  if (seen_.empty() && states_.size() > 0) {
    // Planning was complete, so seen_ was dropped: rebuild it from the planned records.
    if (!seen_.reserve(states_.size())) return false;
    BookOrbitCatalogSnapshot::Item item;
    for (size_t i = 0; i < states_.size(); ++i) {
      if (this->item(i, item)) trackSeen(item.bookId);
    }
  }
  return saveCursor(cursorPath_);
}

bool Job::retryFailed() {
  for (size_t i = 0; i < states_.size(); ++i) {
    const auto s = static_cast<ItemState>(states_[i]);
    if (s == ItemState::Failed || s == ItemState::Conflict || s == ItemState::Forbidden || s == ItemState::LocalState) {
      if (!setState(i, ItemState::Pending, 0)) return false;  // stop at the first failed write
    }
  }
  return true;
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
      case ItemState::LocalState: s.localState++; break;
    }
  }
  return s;
}

PlanResult plan(Job& job, Ports& ports) {
  PlanResult r;
  // A server that keeps saying hasNext (or hands back the same cursor) cannot hold the planner:
  // at most MAX_PLAN_PAGES requests per call, and a repeated cursor is an error.
  uint32_t pages = 0;
  while (!job.planComplete()) {
    if (ports.shouldStop()) {
      r.status = PlanStatus::Stopped;
      return r;
    }
    if (pages++ >= MAX_PLAN_PAGES) {
      r.error = Client::SERVER_ERROR;
      return r;
    }
    const std::string cursorBefore = job.cursor();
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
    if (page.hasNext && page.nextCursor == cursorBefore) {
      r.error = Client::SERVER_ERROR;  // no progress: never ask for the same page forever
      return r;
    }
    const Client::Error appended = job.appendPlanPage(page);
    if (appended != Client::OK) {
      r.error = appended;  // the card or RAM; the job stays resumable from its saved cursor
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
  // No hash (a server-built variant): the same file id with no conflicting version is kept.
  return local.contentVersion.empty() || item.contentVersion.empty() || local.contentVersion == item.contentVersion;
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
      if (hit[k] && sameEvidence(found[k], items[k])) {
        p.localMatches++;
        continue;
      }
      if (hit[k] && found[k].fileId == items[k].fileId) {
        // An indexed copy of an older server version: replaced only when no reading state is tied
        // to it (otherwise the run reports it and keeps the original).
        if (ports.localStateAt(found[k].path)) {
          p.keptForState++;
          continue;
        }
        p.replacements++;
      }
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

bool Runner::spaceFor(const uint64_t bytes) {
  // One free-cluster count per run, then this run's own writes are subtracted. The card is asked
  // again only when the remaining margin is down to a few books' worth (review finding #7); the
  // SDK caches its count for 20 seconds anyway. The sync reserve is never part of the margin.
  const uint64_t need = bytes + SYNC_RESERVE_BYTES;
  const auto effective = [this]() { return lastFree_ > consumedSinceFree_ ? lastFree_ - consumedSinceFree_ : 0; };
  if (haveFree_ && effective() >= need + REQUERY_MARGIN_BYTES) return true;
  uint64_t free = 0;
  if (!ports_.freeBytes(free)) {
    freeUnknown_ = true;
    return true;  // unknown: a failed write pauses the run instead
  }
  freeQueries_++;
  if (!haveFree_ || free != lastFree_) {
    haveFree_ = true;
    lastFree_ = free;
    consumedSinceFree_ = 0;  // a fresh count already includes what this run wrote
  }
  return effective() >= need;
}

namespace {
// True when `local` is this account's copy of the same server file, as far as the evidence goes.
// With a hash, the hash decides. Without one (a server-built variant), the same file id and a size
// that is unknown or equal, with no conflicting recorded version, keeps the copy: this never
// replaces anything, so the worst case is keeping an older variant (review: below-threshold item).
bool sameWithoutHash(const BookOrbitLibrary::Entry& local, const BookOrbitCatalogSnapshot::Item& item,
                     const uint64_t size) {
  if (local.fileId != item.fileId) return false;
  if (item.sizeKnown && size != item.sizeBytes) return false;
  return local.contentVersion.empty() || item.contentVersion.empty() || local.contentVersion == item.contentVersion;
}
}  // namespace

// Records `state` for book `index`; a checkpoint that cannot be written pauses the run instead of
// leaving the book Pending in RAM to be fetched again on the next step (review finding #1).
bool Runner::mark(StepResult& r, const ItemState state, const uint8_t attempts, const StepStatus onSuccess) {
  if (!job_.setState(r.index, state, attempts)) {
    r.status = StepStatus::Paused;
    r.error = Client::FILE_ERROR;
    return false;
  }
  r.status = onSuccess;
  return true;
}

// An index upsert's outcome as this step's result. Full is the index-full pause (the book stays
// pending, nothing counted, the UI says the index is full), never a file error that a resume
// would hit again on the same book; Invalid (an identifier that cannot be stored) fails only this
// book; I/O failure and a disabled store pause on the card.
bool Runner::indexed(const BookOrbitLibrary::Upsert result, StepResult& r, const uint8_t attempts) {
  switch (result) {
    case BookOrbitLibrary::Upsert::Ok:
      return true;
    case BookOrbitLibrary::Upsert::Full:
      r.status = StepStatus::IndexFull;
      r.error = Client::OK;
      return false;
    case BookOrbitLibrary::Upsert::Invalid:
      mark(r, ItemState::Failed, attempts, StepStatus::Skipped);
      return false;
    case BookOrbitLibrary::Upsert::IoError:
    case BookOrbitLibrary::Upsert::Disabled:
      break;
  }
  r.status = StepStatus::Paused;
  r.error = Client::FILE_ERROR;
  return false;
}

StepResult Runner::resolveWithoutTransfer(const size_t index, const BookOrbitCatalogSnapshot::Item& item,
                                          const std::string& dest, Transfer& transfer) {
  StepResult r;
  r.index = index;
  transfer = Transfer::None;
  const uint8_t attempts = job_.attempts(index);
  BookOrbitLibrary::Entry local;
  const BookOrbitLibrary::Lookup lookup = library_.lookup(item.bookId, local);
  if (lookup == BookOrbitLibrary::Lookup::IoError) {
    r.status = StepStatus::Paused;
    r.error = Client::FILE_ERROR;
    return r;
  }
  const bool inIndex = lookup == BookOrbitLibrary::Lookup::Found;
  uint64_t size = 0;
  // 1. This account's indexed copy of the same file, with matching evidence: nothing to fetch.
  if (inIndex && local.fileId == item.fileId && ports_.fileSize(local.path, size) &&
      (!item.sizeKnown || size == item.sizeBytes)) {
    bool same = false;
    if (!item.fileHash.empty()) {
      same = local.fileHash == item.fileHash && local.hashVerified;
      if (!same) same = ports_.partialMd5(local.path) == item.fileHash;
    } else {
      same = sameWithoutHash(local, item, size);
    }
    if (same) {
      mark(r, ItemState::AlreadyLocal, attempts, StepStatus::Skipped);
      return r;
    }
  }
  const bool state = ports_.localStateAt(dest);
  // 2. Nothing at the destination.
  uint64_t destSize = 0;
  if (!ports_.fileSize(dest, destSize)) {
    if (!state) {
      transfer = Transfer::Fresh;
      return r;
    }
    // Reading state outlived its file. Only the same bytes (proved by hash) may inherit it.
    if (inIndex && local.path == dest && !item.fileHash.empty() && local.fileHash == item.fileHash) {
      transfer = Transfer::KeepState;
      return r;
    }
    mark(r, ItemState::LocalState, attempts, StepStatus::Skipped);
    return r;
  }
  // 3. Something is there. The right bytes (e.g. the index was lost) are linked, never refetched.
  if (!item.fileHash.empty() && (!item.sizeKnown || destSize == item.sizeBytes) &&
      ports_.partialMd5(dest) == item.fileHash) {
    const auto e = entryFor(item, dest, ports_.now(), true, item.sizeKnown);
    if (!indexed(library_.upsert(e), r, attempts)) return r;
    mark(r, ItemState::AlreadyLocal, attempts, StepStatus::Skipped);
    return r;
  }
  // 4. Our own copy of an OLDER server version may be replaced, only by a download verified by
  // hash, and never over local reading state (review finding #8): replacing would clear the
  // book's cache (progress, stats, sync position) or leave bookmarks pointing into other text.
  const bool serverChanged = local.fileHash != item.fileHash &&
                             (local.contentVersion.empty() || local.contentVersion != item.contentVersion);
  if (inIndex && local.path == dest && !item.fileHash.empty() && serverChanged) {
    if (state) {
      mark(r, ItemState::LocalState, attempts, StepStatus::Skipped);
      return r;
    }
    transfer = Transfer::Replace;
    return r;
  }
  // 5. Anything else stays exactly as it is.
  mark(r, ItemState::Conflict, attempts, StepStatus::Skipped);
  return r;
}

size_t Runner::nextPending() const {
  // Fewest attempts first, so a book that just hit a server error waits behind the others.
  size_t best = SIZE_MAX;
  uint8_t bestAttempts = 0xFF;
  for (size_t i = 0; i < job_.size(); ++i) {
    if (job_.state(i) != ItemState::Pending) continue;
    if (best == SIZE_MAX || job_.attempts(i) < bestAttempts) {
      best = i;
      bestAttempts = job_.attempts(i);
      if (bestAttempts == 0) break;
    }
  }
  return best;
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
    mark(r, ItemState::Failed, attempts, StepStatus::Skipped);  // unreadable planned record
    return r;
  }
  if (item.fileId.empty()) {
    mark(r, ItemState::NoFile, attempts, StepStatus::Skipped);
    return r;
  }
  const std::string dest = BookOrbitLibrary::downloadPath(owner_, item.bookId, item.fileId, item.title, sha256_);
  Transfer transfer = Transfer::None;
  const StepResult resolved = resolveWithoutTransfer(i, item, dest, transfer);
  if (transfer == Transfer::None) return resolved;
  BookOrbitLibrary::Entry local;
  const BookOrbitLibrary::Lookup lookup = library_.lookup(item.bookId, local);
  if (lookup == BookOrbitLibrary::Lookup::IoError) {
    r.status = StepStatus::Paused;
    r.error = Client::FILE_ERROR;
    return r;
  }
  if (lookup == BookOrbitLibrary::Lookup::NotFound && library_.full()) {
    r.status = StepStatus::IndexFull;
    return r;
  }
  if (!spaceFor(item.sizeKnown ? item.sizeBytes : UNKNOWN_SIZE_ESTIMATE)) {
    r.status = StepStatus::NoSpace;
    return r;
  }
  VerifyContext verify{&ports_, &item};
  // The reader cache is cleared only where no reading state exists (fresh/replace without state);
  // KeepState keeps it because the verified bytes are the ones it was built from.
  const Client::Error e =
      ports_.download(item.fileId, dest, &verifyTemp, &verify, /*clearReaderCache=*/transfer != Transfer::KeepState);
  r.error = e;
  const uint8_t nextAttempts = static_cast<uint8_t>(attempts + 1);
  switch (e) {
    case Client::OK: {
      consumedSinceFree_ += verify.size;
      const auto entry = entryFor(item, dest, ports_.now(), !item.fileHash.empty(), item.sizeKnown);
      // The verified file is on the card; if it cannot be indexed now, the next run links it by
      // hash (or reports it).
      if (!indexed(library_.upsert(entry), r, attempts)) return r;
      mark(r, ItemState::Done, attempts, StepStatus::Downloaded);
      return r;
    }
    case Client::VERIFY_FAILED:
    case Client::BAD_REQUEST:
      mark(r, ItemState::Failed, nextAttempts, StepStatus::Skipped);
      return r;
    case Client::FORBIDDEN:
    case Client::UNSUPPORTED:
      mark(r, ItemState::Forbidden, attempts, StepStatus::Skipped);
      return r;
    case Client::AUTH_FAILED:
    case Client::NO_CREDENTIALS:
      r.status = StepStatus::AuthFailed;
      return r;
    case Client::NETWORK_ERROR:
    case Client::LOW_MEMORY:
    case Client::ABORTED:
    case Client::FILE_ERROR:  // the card, not the book: pause with nothing counted against it
      r.status = StepStatus::Paused;
      return r;
    case Client::SERVER_ERROR:
    case Client::JSON_ERROR:
      // One server error does not stop the run: the book goes behind the others and is retried,
      // up to MAX_ATTEMPTS, after them.
      mark(r, nextAttempts >= MAX_ATTEMPTS ? ItemState::Failed : ItemState::Pending, nextAttempts,
           StepStatus::Skipped);
      return r;
  }
  r.status = StepStatus::Paused;
  return r;
}

}  // namespace BookOrbitBulk
