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

bool load(const std::string& cachePath, const std::string& owner, const std::string& document,
          BookOrbitSyncState::Record& out) {
  const std::string path = pathFor(cachePath, owner, document);
  if (path.empty() || !AtomicFileReplace::recover("BOState", path)) return false;
  HalFile file;
  if (!Storage.openFileForRead("BOState", path, file) || file.size() > 4096) return false;
  std::string json(file.size(), '\0');
  const int read = file.read(json.data(), json.size());
  if (read != static_cast<int>(json.size())) return false;
  // A record is only ever valid in its own partition (a copied or damaged file is ignored).
  return BookOrbitSyncState::decode(json, out) && out.owner == owner && out.document == document;
}

bool save(const std::string& cachePath, const BookOrbitSyncState::Record& record) {
  const std::string path = pathFor(cachePath, record.owner, record.document);
  if (path.empty()) return false;  // no configured account or no valid document identity
  BookOrbitSyncState::Record existing;
  const bool hasExisting = load(cachePath, record.owner, record.document, existing);
  if (!BookOrbitSyncState::shouldReplace(hasExisting ? &existing : nullptr, record)) return true;
  const std::string json = BookOrbitSyncState::encode(record);
  if (!AtomicFileReplace::recover("BOState", path)) return false;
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

BookOrbitSyncState::LocalSnapshot readLocal(const std::string& cachePath) {
  BookOrbitSyncState::LocalSnapshot local;
  int spine = 0, page = 0, pages = 0;
  uint64_t timestamp = 0;
  bool legacy = false;
  if (!EpubReaderUtils::loadProgress(cachePath, spine, page, pages, timestamp, legacy)) return local;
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
