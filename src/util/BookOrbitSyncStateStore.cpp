#include "BookOrbitSyncStateStore.h"

#include <BookOrbitCredentialStore.h>
#include <BookOrbitOwnerId.h>
#include <HalStorage.h>
#include <Logging.h>

#include "AtomicFileReplace.h"
#include "activities/reader/EpubReaderUtils.h"

namespace BookOrbitSyncStateStore {
namespace {
std::string pathFor(const std::string& cachePath) { return cachePath + "/bookorbit_sync.json"; }
}  // namespace

std::string currentOwner() {
  if (!BOOKORBIT_STORE.hasCredentials()) return {};
  return BookOrbitOwnerId::derive(BOOKORBIT_STORE.getBaseUrl(), BOOKORBIT_STORE.getUsername()).toHex();
}

bool load(const std::string& cachePath, BookOrbitSyncState::Record& out) {
  const std::string path = pathFor(cachePath);
  if (!AtomicFileReplace::recover("BOState", path)) return false;
  HalFile file;
  if (!Storage.openFileForRead("BOState", path, file) || file.size() > 4096) return false;
  std::string json(file.size(), '\0');
  const int read = file.read(json.data(), json.size());
  if (read != static_cast<int>(json.size())) return false;
  return BookOrbitSyncState::decode(json, out);
}

bool save(const std::string& cachePath, const BookOrbitSyncState::Record& record) {
  BookOrbitSyncState::Record existing;
  const bool hasExisting = load(cachePath, existing);
  if (!BookOrbitSyncState::shouldReplace(hasExisting ? &existing : nullptr, record)) return true;
  const std::string path = pathFor(cachePath);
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
  BookOrbitSyncState::Record record;
  const bool has = load(cachePath, record);
  return BookOrbitSyncState::effective(has ? &record : nullptr, currentOwner(), document, readLocal(cachePath));
}
}  // namespace BookOrbitSyncStateStore
