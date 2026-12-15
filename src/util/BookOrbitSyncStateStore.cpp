#include "BookOrbitSyncStateStore.h"

#include <HalStorage.h>
#include <Logging.h>

#include "AtomicFileReplace.h"
#include "PageStartRecord.h"
#include "activities/reader/EpubReaderUtils.h"

namespace BookOrbitSyncStateStore {
namespace {
// Exactly `n` lower-case hex digits: the only shape an owner fingerprint (BookOrbitOwnerId::toHex)
// or a binary document hash takes, so nothing else can reach a file name.
bool isHexId(const std::string& id, size_t n) {
  if (id.size() != n) return false;
  for (const char c : id) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

// One file per (account, document) inside the book's cache directory (itself named from a hash of
// the book path): switching account or replacing the file with another edition never overwrites
// the other partition's hold or recoverable remote position.
std::string pathFor(const std::string& cachePath, const std::string& owner, const std::string& document) {
  if (cachePath.empty() || !isHexId(owner, 32) || !isHexId(document, 32)) return {};
  return cachePath + "/bosync_" + owner + "_" + document + ".json";
}

std::string keptPathFor(const std::string& cachePath, const std::string& owner, const std::string& document) {
  if (cachePath.empty() || !isHexId(owner, 32) || !isHexId(document, 32)) return {};
  return cachePath + "/bosync_kept_" + owner + "_" + document + ".json";
}

std::string heldPathFor(const std::string& cachePath, const std::string& owner, const std::string& document) {
  if (cachePath.empty() || !isHexId(owner, 32) || !isHexId(document, 32)) return {};
  return cachePath + "/bosync_held_" + owner + "_" + document + ".json";
}
}  // namespace

namespace {
bool readJson(const std::string& path, std::string& json) {
  if (path.empty() || !AtomicFileReplace::recover("BOState", path)) return false;
  HalFile file;
  if (!Storage.openFileForRead("BOState", path, file) || file.size() > 4096) return false;
  json.assign(file.size(), '\0');
  return file.read(json.data(), json.size()) == static_cast<int>(json.size());
}

bool writeJson(const std::string& path, const std::string& json) {
  if (path.empty() || !AtomicFileReplace::recover("BOState", path)) return false;
  HalFile file;
  if (!Storage.openFileForWrite("BOState", AtomicFileReplace::tmpPath(path), file)) return false;
  const bool written = file.write(reinterpret_cast<const uint8_t*>(json.data()), json.size()) == json.size();
  const bool closed = file.close();
  if (!written || !closed || !AtomicFileReplace::verifyTmp("BOState", path, json.size())) {
    LOG_ERR("BOState", "Could not persist sync state");
    return false;
  }
  return AtomicFileReplace::promote("BOState", path);
}

bool readRecord(const std::string& path, BookOrbitSyncState::Record& out) {
  std::string json;
  return readJson(path, json) && BookOrbitSyncState::decode(json, out);
}

bool writeRecord(const std::string& path, const BookOrbitSyncState::Record& record) {
  return writeJson(path, BookOrbitSyncState::encode(record));
}
}  // namespace

bool saveKept(const std::string& cachePath, const std::string& owner, const std::string& document,
              const PositionDifferencePolicy::Kept& kept) {
  const std::string path = keptPathFor(cachePath, owner, document);
  const std::string json = BookOrbitSyncState::encodeKept(kept);
  if (path.empty()) return false;
  std::string existing;
  if (readJson(path, existing) && existing == json) return true;  // already recorded: no SD write
  return writeJson(path, json);
}

bool loadKept(const std::string& cachePath, const std::string& owner, const std::string& document,
              PositionDifferencePolicy::Kept& out) {
  std::string json;
  return readJson(keptPathFor(cachePath, owner, document), json) && BookOrbitSyncState::decodeKept(json, out);
}

BookOrbitSyncState::ClaimDecision claimLocal(const std::string& cachePath, const std::string& owner,
                                             const BookOrbitSyncState::LocalSnapshot& local) {
  using BookOrbitSyncState::ClaimDecision;
  if (!local.has || !isHexId(owner, 32) || cachePath.empty()) return ClaimDecision::Own;
  const std::string path = cachePath + "/bosync_claim.json";
  BookOrbitSyncState::Record claim;
  const bool has = readRecord(path, claim) && isHexId(claim.owner, 32);
  const ClaimDecision decision = BookOrbitSyncState::claimFor(has ? &claim : nullptr, owner, local);
  if (decision == ClaimDecision::Take) {
    BookOrbitSyncState::Record next;
    next.owner = owner;
    next.local = BookOrbitSyncState::eventIdentity(local);
    // Unrecorded ownership could let a later account upload this event as its own: hold it
    // until a claim (or a new, owner-recorded reading event) is durable.
    if (!writeRecord(path, next)) return ClaimDecision::Foreign;
  }
  return decision;
}

BookOrbitSyncState::ClaimDecision ownership(const std::string& cachePath, const std::string& owner,
                                            const BookOrbitSyncState::LocalSnapshot& local) {
  // Damaged/unreadable owner bytes: no account may upload this event (no claim is written either).
  if (local.has && local.owner.damaged) return BookOrbitSyncState::ClaimDecision::Foreign;
  if (local.has && BookOrbitSyncState::hasRecordedOwner(local)) {
    return isHexId(owner, 32) ? BookOrbitSyncState::recordedOwnership(local, owner)
                              : BookOrbitSyncState::ClaimDecision::Own;
  }
  return claimLocal(cachePath, owner, local);
}

bool load(const std::string& cachePath, const std::string& owner, const std::string& document,
          BookOrbitSyncState::Record& out) {
  // A record is only ever valid in its own partition (a copied or damaged file is ignored).
  return readRecord(pathFor(cachePath, owner, document), out) && out.owner == owner && out.document == document;
}

bool save(const std::string& cachePath, const BookOrbitSyncState::Record& record) {
  const std::string path = pathFor(cachePath, record.owner, record.document);
  if (path.empty()) return false;  // no configured account or no valid document identity
  BookOrbitSyncState::Record existing;
  const bool hasExisting = load(cachePath, record.owner, record.document, existing);
  if (!BookOrbitSyncState::shouldReplace(hasExisting ? &existing : nullptr, record)) return true;
  // A remembered equivalent remote belongs to the reading EVENT, not to one state record: a later
  // save of the same event (Verified after recordEquivalent, Pending/Offline, a re-save with a new
  // page-count estimate) keeps it; a new event (another origin time) does not (review cc4751f).
  BookOrbitSyncState::Record next = record;
  if (hasExisting && next.equivalentXpath.empty() && !existing.equivalentXpath.empty() &&
      BookOrbitSyncState::sameLocal(BookOrbitSyncState::eventIdentity(existing.local),
                                    BookOrbitSyncState::eventIdentity(next.local))) {
    next.equivalentXpath = existing.equivalentXpath;
    next.equivalentTimestamp = existing.equivalentTimestamp;
  }
  // The same record again (every failed attempt notes Pending/Offline): no SD write.
  if (hasExisting && BookOrbitSyncState::encode(existing) == BookOrbitSyncState::encode(next)) return true;
  return writeRecord(path, next);
}

bool recordEquivalent(const std::string& cachePath, const std::string& owner, const std::string& document,
                      const BookOrbitSyncState::LocalSnapshot& local, const std::string& remoteXpath,
                      const uint64_t remoteTimestamp) {
  const std::string path = pathFor(cachePath, owner, document);
  if (path.empty() || remoteXpath.empty() || !local.has) return false;
  BookOrbitSyncState::Record record;
  record.owner = owner;
  record.document = document;
  record.state = BookOrbitSyncState::State::Verified;
  record.local = local;
  record.local.owner = {};
  record.equivalentXpath = remoteXpath;
  record.equivalentTimestamp = remoteTimestamp;
  BookOrbitSyncState::Record existing;
  if (load(cachePath, owner, document, existing) && existing.state == record.state &&
      existing.equivalentXpath == remoteXpath && existing.equivalentTimestamp == remoteTimestamp &&
      BookOrbitSyncState::sameLocal(BookOrbitSyncState::eventIdentity(existing.local),
                                    BookOrbitSyncState::eventIdentity(local))) {
    return true;  // already recorded: no SD write
  }
  return writeRecord(path, record);
}

std::string eventOwner(const std::string& cachePath, const BookOrbitSyncState::LocalSnapshot& local) {
  if (!local.has || local.owner.damaged) return {};
  if (BookOrbitSyncState::hasRecordedOwner(local)) return BookOrbitSyncState::ownerHexOf(local.owner);
  if (local.owner.known) return {};  // recorded as "no account configured"
  BookOrbitSyncState::Record claim;
  if (cachePath.empty() || !readRecord(cachePath + "/bosync_claim.json", claim) || !isHexId(claim.owner, 32) ||
      !BookOrbitSyncState::sameLocal(claim.local, BookOrbitSyncState::eventIdentity(local))) {
    return {};
  }
  return claim.owner;
}

bool loadHeld(const std::string& cachePath, const std::string& owner, const std::string& document,
              BookOrbitSyncState::LocalSnapshot& out, std::optional<uint32_t>* pageStart) {
  BookOrbitSyncState::Record record;
  if (!readRecord(heldPathFor(cachePath, owner, document), record) || record.owner != owner ||
      record.document != document || !record.local.has) {
    return false;
  }
  if (pageStart) *pageStart = record.hasPageStart ? std::optional<uint32_t>(record.pageStart) : std::nullopt;
  out = record.local;
  out.owner = BookOrbitSyncState::ownerFromHex(owner);
  return true;
}

bool holdBeforeReplace(const std::string& cachePath, const std::string& document,
                       const BookOrbitSyncState::LocalSnapshot& local, const std::string& replacingOwner) {
  const std::string owner = eventOwner(cachePath, local);
  if (owner.empty() || owner == replacingOwner) return true;  // nothing of another account to lose
  const std::string path = heldPathFor(cachePath, owner, document);
  if (path.empty()) return false;
  BookOrbitSyncState::LocalSnapshot existing;
  if (loadHeld(cachePath, owner, document, existing)) {
    if (BookOrbitSyncState::sameLocal(BookOrbitSyncState::eventIdentity(existing),
                                      BookOrbitSyncState::eventIdentity(local)) ||
        existing.timestamp > local.timestamp) {
      return true;  // already held, or a newer event of that account is
    }
  }
  BookOrbitSyncState::Record record;
  record.owner = owner;
  record.document = document;
  record.state = BookOrbitSyncState::State::Pending;
  record.reason = BookOrbitSyncState::Reason::AccountChanged;
  record.local = local;
  record.local.owner = {};
  // The page start recorded for THIS event (same spine, page, count and time), if any: it is
  // about to be overwritten by the replacing account's own pages.
  if (const auto start = PageStartRecord::loadPageStart(cachePath, local.spine, local.page, local.pages,
                                                        local.timestamp)) {
    record.hasPageStart = true;
    record.pageStart = *start;
  }
  if (!writeRecord(path, record)) {
    LOG_ERR("BOState", "Could not hold another account's reading event; not replacing it");
    return false;
  }
  return true;
}

bool prepareReaderReplace(const std::string& cachePath, const std::string& document,
                          const BookOrbitSyncState::LocalSnapshot& persisted, const ProgressRecord::Owner& nextOwner) {
  if (!persisted.has) return true;
  // Equal recorded owners (including both "no account"): the same account's next page. Only an
  // owner change can replace another account's event, so only then is the claim/hold consulted.
  if (BookOrbitSyncState::sameRecordedOwner(persisted.owner, nextOwner)) return true;
  return holdBeforeReplace(cachePath, document, persisted, BookOrbitSyncState::ownerHexOf(nextOwner));
}

RestoreResult restoreHeld(const std::string& cachePath, const std::string& owner, const std::string& document,
                          const BookOrbitSyncState::LocalSnapshot& current) {
  BookOrbitSyncState::LocalSnapshot held;
  std::optional<uint32_t> heldStart;
  if (!isHexId(owner, 32) || !loadHeld(cachePath, owner, document, held, &heldStart)) return RestoreResult::None;
  const std::string path = heldPathFor(cachePath, owner, document);
  if (current.has) {
    const std::string currentOwner = eventOwner(cachePath, current);
    if (currentOwner == owner) {
      // This account's own event is back in progress.bin. Once it is the held one or newer, the
      // held copy is superseded and goes; an older own event leaves it for a later restore.
      if (current.timestamp >= held.timestamp) Storage.remove(path.c_str());
      return RestoreResult::None;
    }
    // Only over another known account's event: an unattributed event stays (the first account
    // transaction claims it).
    if (currentOwner.empty()) return RestoreResult::None;
    if (!holdBeforeReplace(cachePath, document, current, owner)) return RestoreResult::Failed;
  }
  if (!EpubReaderUtils::saveProgressAt(cachePath, held.spine, held.page, held.pages, held.timestamp, held.legacy,
                                       held.owner)) {
    LOG_ERR("BOState", "Could not restore this account's held reading event");
    return RestoreResult::Failed;
  }
  // Rebind the event's own page start (written after progress.bin: a cut in between leaves the
  // other account's record, which no longer matches the restored event, so nothing wrong is used).
  if (heldStart) {
    PageStartRecord::PageStart start;
    start.spine = held.spine;
    start.page = held.page;
    start.pages = held.pages;
    start.timestamp = held.timestamp;
    start.visibleOffset = *heldStart;
    if (!PageStartRecord::savePageStart(cachePath, start)) LOG_INF("BOState", "Held page start not rebound");
  }
  // The held copy stays until this account's sync sees the event (or a newer own one) in
  // progress.bin: an open reader that re-saves the other account's event before then cannot lose
  // this one.
  return RestoreResult::Restored;
}

BookOrbitSyncState::LocalSnapshot readLocal(const std::string& cachePath) {
  BookOrbitSyncState::LocalSnapshot local;
  int spine = 0, page = 0, pages = 0;
  uint64_t timestamp = 0;
  bool legacy = false;
  if (!EpubReaderUtils::loadProgress(cachePath, spine, page, pages, timestamp, legacy, local.owner)) return local;
  local.has = true;
  local.timestamp = timestamp;
  local.legacy = legacy;
  local.spine = static_cast<uint16_t>(spine);
  local.page = static_cast<uint16_t>(page);
  local.pages = static_cast<uint16_t>(pages);
  return local;
}

BookOrbitSyncState::State current(const std::string& cachePath, const std::string& document) {
  const std::string owner = currentOwner();
  BookOrbitSyncState::Record record;
  const bool has = load(cachePath, owner, document, record);
  return BookOrbitSyncState::effective(has ? &record : nullptr, owner, document, readLocal(cachePath));
}
}  // namespace BookOrbitSyncStateStore
