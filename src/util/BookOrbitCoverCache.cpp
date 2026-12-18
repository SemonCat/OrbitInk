#include "BookOrbitCoverCache.h"

#include <Bitmap.h>
#include <HalStorage.h>
#include <JpegToBmpConverter.h>
#include <PngToBmpConverter.h>

#include <algorithm>

#include "AtomicFileReplace.h"
#include "BookOrbitCoverImage.h"
#include "BookOrbitLibraryStore.h"

namespace {
constexpr char MODULE[] = "BOCover";
constexpr int WIDTH = 112;
constexpr int HEIGHT = 166;
constexpr size_t MAX_FILES = 48;

bool numericId(const std::string& id) {
  return !id.empty() && id.size() <= 20 && id.find_first_not_of("0123456789") == std::string::npos;
}

std::string directoryFor(const BookOrbitOwnerId& owner) {
  return "/.crosspoint/bookorbit/lib_" + BookOrbitLibrary::ownerKey(owner, bookOrbitFirmwareSha256()) + "/covers";
}

bool validBitmap(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForRead(MODULE, path, file) || file.size() > 3000) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok || !bitmap.is1Bit() ||
      bitmap.getWidth() > WIDTH || bitmap.getHeight() > HEIGHT) return false;
  // Require all rows, not just a plausible header after a torn SD write.
  uint8_t pixels[WIDTH] = {}, row[16] = {};
  for (int y = 0; y < bitmap.getHeight(); ++y)
    if (bitmap.readNextRow(pixels, row) != BmpReaderError::Ok) return false;
  return true;
}

}  // namespace

BookOrbitCoverCache::BookOrbitCoverCache(const BookOrbitOwnerId& owner) {
  if (owner.isZero()) return;
  directory = directoryFor(owner);
  auto dir = Storage.open(directory.c_str());
  if (!dir || !dir.isDirectory()) return;
  // Recover before a render can read the cache. Never mutate a live temp from render().
  size_t scanned = 0;
  bool ok = true;
  for (auto f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (++scanned > 4 * MAX_FILES) { ok = false; break; }
    char name[40] = {};
    if (f.isDirectory() || !f.getName(name, sizeof(name))) continue;
    f.close();
    std::string n(name);
    if (n == "download.tmp") { ok = Storage.remove((directory + "/" + n).c_str()) && ok; continue; }
    if (n.size() < 9) continue;
    const auto suffix = n.substr(n.size() - 8);
    if (suffix != ".bmp.tmp" && suffix != ".bmp.bak") continue;
    if (!numericId(n.substr(0, n.size() - 8))) continue;
    n.resize(n.size() - 4);
    ok = AtomicFileReplace::recover(MODULE, directory + "/" + n) && ok;
  }
  if (!ok || dir.getError()) directory.clear();  // unresolved SD state: optional placeholders
}

std::string BookOrbitCoverCache::pathFor(const std::string& bookId) const {
  return directory.empty() || !numericId(bookId) ? "" : directory + "/" + bookId + ".bmp";
}

std::string BookOrbitCoverCache::cachedPath(const BookOrbitOwnerId& owner, const std::string& bookId) {
  if (owner.isZero() || !numericId(bookId)) return {};
  const std::string path = directoryFor(owner) + "/" + bookId + ".bmp";
  return Storage.exists(path.c_str()) && validBitmap(path) ? path : std::string();
}

bool BookOrbitCoverCache::available(const std::string& bookId) const {
  const auto path = pathFor(bookId);
  return !path.empty() && validBitmap(path);
}

bool BookOrbitCoverCache::makeRoom(const std::vector<std::string>& visibleIds) {
  auto dir = Storage.open(directory.c_str());
  if (!dir || !dir.isDirectory()) return false;
  size_t count = 0;
  std::string victim;
  for (auto f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[32] = {};
    if (f.isDirectory() || !f.getName(name, sizeof(name))) continue;
    const std::string n(name);
    if (n.size() < 5 || n.substr(n.size() - 4) != ".bmp" || !numericId(n.substr(0, n.size() - 4))) continue;
    ++count;
    const std::string path = directory + "/" + n;
    const std::string id = n.substr(0, n.size() - 4);
    if (std::find(visibleIds.begin(), visibleIds.end(), id) == visibleIds.end() && victim.empty()) victim = path;
    if (count >= MAX_FILES) break;
  }
  if (dir.getError()) return false;
  dir.close();
  return count < MAX_FILES || (!victim.empty() && Storage.remove(victim.c_str()));
}

bool BookOrbitCoverCache::fetch(BookOrbitCatalogClient::Session& session, const std::string& bookId,
                               const BookOrbitCatalogClient::AbortCallback& abort,
                               const std::vector<std::string>& visibleIds, const bool x3Device) {
  const auto path = pathFor(bookId);
  if (path.empty() || !Storage.ensureDirectoryExists(directory.c_str()) ||
      !AtomicFileReplace::recover(MODULE, path)) return false;
  if (available(bookId)) return true;
  if (!makeRoom(visibleIds)) return false;
  const std::string raw = directory + "/download.tmp";
  const auto error =
      session.fetchThumbnail(bookId, raw, abort, BookOrbitCatalogClient::Session::maxThumbnailBytes(x3Device));
  if (error != BookOrbitCatalogClient::OK) return false;
  HalFile input, output;
  bool png = false;
  // JPEG MCU scratch stays <= 8 KiB (progressive decodes a 1/8 grid); PNG scanlines <= 2 KiB each.
  bool ok = Storage.openFileForRead(MODULE, raw, input) && bookOrbitCoverImageSupported(input, png, x3Device);
  if (ok) ok = Storage.openFileForWrite(MODULE, AtomicFileReplace::tmpPath(path), output);
  if (ok) {
    ok = png ? PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(input, output, WIDTH, HEIGHT, false) :
               JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(input, output, WIDTH, HEIGHT, false);
  }
  if (output) ok = output.close() && ok;
  input.close();
  Storage.remove(raw.c_str());
  const std::string tmp = AtomicFileReplace::tmpPath(path);
  if (!ok || !validBitmap(tmp)) { Storage.remove(tmp.c_str()); return false; }
  return AtomicFileReplace::promote(MODULE, path);
}
