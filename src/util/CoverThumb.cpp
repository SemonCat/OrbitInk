#include "CoverThumb.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>

namespace cover_thumb {

State probe(const std::string& path, const int maxWidth, const int maxHeight) {
  Facts f;
  HalFile file;
  if (path.empty() || !Storage.exists(path.c_str())) return classify(f, maxWidth, maxHeight);
  f.exists = true;
  if (!Storage.openFileForRead("COVER", path, file) || !file) {
    f.fileSize = 1;  // present but unreadable: never "no cover", never drawable
    return classify(f, maxWidth, maxHeight);
  }
  f.fileSize = file.fileSize();
  if (f.fileSize > 0) {
    Bitmap bitmap(file);
    f.headersOk = bitmap.parseHeaders() == BmpReaderError::Ok;
    if (f.headersOk) {
      f.width = bitmap.getWidth();
      f.height = bitmap.getHeight();
      f.rowBytes = bitmap.getRowBytes();
      f.pixelDataOffset = bitmap.getPixelDataOffset();
    }
  }
  file.close();
  return classify(f, maxWidth, maxHeight);
}

State prepare(const std::string& path, const int maxWidth, const int maxHeight) {
  const State s = probe(path, maxWidth, maxHeight);
  if (!removeFirst(s)) return s;
  LOG_INF("COVER", "Rebuilding invalid thumbnail %s", path.c_str());
  return Storage.remove(path.c_str()) ? State::Absent : State::Invalid;
}

std::string epubThumbPath(const std::string& epubPath, const int width, const int height, const bool exactBox) {
  if (!FsHelpers::hasEpubExtension(epubPath)) return {};
  const Epub epub(epubPath, "/.crosspoint");
  return exactBox ? epub.getThumbBmpPath(width, height) : epub.getThumbBmpPath(height);
}

Result ensureEpub(const std::string& epubPath, const int width, const int height, const bool exactBox) {
  if (width <= 0 || height <= 0 || !FsHelpers::hasEpubExtension(epubPath) || !Storage.exists(epubPath.c_str())) {
    return Result::Failed;
  }
  Epub epub(epubPath, "/.crosspoint");
  const std::string thumb = exactBox ? epub.getThumbBmpPath(width, height) : epub.getThumbBmpPath(height);
  const int maxWidth = exactBox ? width : 0;  // thumb_H is cover-cropped and may overflow 0.6 * H
  switch (prepare(thumb, maxWidth, height)) {
    case State::Valid: return Result::Ready;
    case State::NoCoverMarker: return Result::NoCover;
    case State::Invalid: return Result::Failed;  // could not remove it: leave it, retry next visit
    case State::Absent: break;
  }
  const bool bookCache = epub.load(/*buildIfMissing=*/false, /*skipLoadingCss=*/true);
  const bool opfOnly = !bookCache && epub.loadMetadataOnly();
  if (metadataSource(bookCache, opfOnly) == MetadataSource::None) return Result::Failed;
  epub.setupCacheDir();  // an OPF-only (never opened) book has no cache directory yet
  const bool built = exactBox ? epub.generateThumbBmp(width, height) : epub.generateThumbBmp(height);
  const State after = probe(thumb, maxWidth, height);
  if (built && after == State::Valid) return Result::Built;
  if (after == State::NoCoverMarker) return Result::NoCover;
  if (after == State::Invalid) Storage.remove(thumb.c_str());  // never leave a broken file to draw
  return Result::Failed;
}

}  // namespace cover_thumb
