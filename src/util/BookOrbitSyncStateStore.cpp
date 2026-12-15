#include "BookOrbitSyncStateStore.h"

#include <HalStorage.h>
#include <Logging.h>

#include "AtomicFileReplace.h"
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
}  // namespace

namespace {
bool readRecord(const std::string& path, BookOrbitSyncState::Record& out) {
  if (path.empty() || !AtomicFileReplace::recover("BOState", path)) return false;
  HalFile file;
  if (!Storage.openFileForRead("BOState", path, file) || file.size() > 4096) return false;
  std::string json(file.size(), '\0');
  if (file.read(json.data(), json.size()) != static_cast<int>(json.size())) return false;
  return BookOrbitSyncState::decode(json, out);
}

bool writeRecord(const std::string& path, const BookOrbitSyncState::Record& record) {
  const std::string json = BookOrbitSyncState::encode(record);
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
}  // namespace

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
  return writeRecord(path, record);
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
