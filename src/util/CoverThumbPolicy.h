#pragma once

#include <cstddef>
#include <cstdint>

// Cover thumbnails (1-bit BMPs under a book's /.crosspoint cache directory, or BookOrbit catalog
// covers): the pure decisions shared by every cover pass -- BookOrbit/Journal Home, the legacy Home
// and the BookOrbit library lists. No SD, Bitmap or Epub dependency, so the production rules run
// unchanged in the host tests (test/cover_thumbs). I/O lives in CoverThumb.cpp.
namespace cover_thumb {

// What one thumbnail file is, from facts read once (CoverThumb.cpp probe()).
enum class State : uint8_t {
  Absent,         // no file: build it
  NoCoverMarker,  // an empty file Epub writes for "this book has no usable cover image": skip
  Valid,          // a complete BMP that fits its box: draw it
  Invalid,        // a header that does not parse, a torn write (rows past EOF), or the wrong size
};

struct Facts {
  bool exists = false;
  size_t fileSize = 0;
  bool headersOk = false;  // Bitmap::parseHeaders() == Ok
  int width = 0;
  int height = 0;
  int rowBytes = 0;
  uint32_t pixelDataOffset = 0;
};

// maxWidth / maxHeight: the box the thumbnail was generated for (0 = unbounded on that axis -- the
// height-template thumbnails are cover-cropped and may overflow their nominal width).
inline State classify(const Facts& f, const int maxWidth, const int maxHeight) {
  if (!f.exists) return State::Absent;
  if (f.fileSize == 0) return State::NoCoverMarker;
  if (!f.headersOk || f.width <= 0 || f.height <= 0 || f.rowBytes <= 0) return State::Invalid;
  if ((maxWidth > 0 && f.width > maxWidth) || (maxHeight > 0 && f.height > maxHeight)) return State::Invalid;
  // Every row must be on the card: a write cut short keeps a parsable header over missing rows.
  const uint64_t needed = static_cast<uint64_t>(f.pixelDataOffset) +
                          static_cast<uint64_t>(f.rowBytes) * static_cast<uint64_t>(f.height);
  return f.fileSize >= needed ? State::Valid : State::Invalid;
}

// Build (or rebuild after removing it) only what is missing or broken; a valid thumbnail and the
// "no cover" marker are left alone, so a book without art is not re-extracted on every visit.
inline bool needsBuild(const State s) { return s == State::Absent || s == State::Invalid; }
inline bool removeFirst(const State s) { return s == State::Invalid; }

// Where a local EPUB's cover href comes from for a thumbnail: the cached book.bin when it exists,
// else an OPF-only parse straight from the EPUB (CrossPoint 2.1 generateThumbBmpFromSource()).
// Never a full book.bin build (spine + TOC) on a Home or list pass.
enum class MetadataSource : uint8_t { BookCache, OpfOnly, None };
inline MetadataSource metadataSource(const bool bookCacheLoaded, const bool opfOnlyLoaded) {
  if (bookCacheLoaded) return MetadataSource::BookCache;
  return opfOnlyLoaded ? MetadataSource::OpfOnly : MetadataSource::None;
}

// Which picture a BookOrbit row or Journal slot shows. A downloaded book's own EPUB cover is used
// when the catalog thumbnail was never fetched (or the list is offline); a book whose EPUB has no
// usable art still shows an already-cached catalog cover. Neither ever starts a download.
enum class Source : uint8_t { Catalog, LocalEpub, None };
inline Source pick(const bool catalogValid, const bool localValid, const bool preferLocal) {
  if (preferLocal && localValid) return Source::LocalEpub;
  if (catalogValid) return Source::Catalog;
  return localValid ? Source::LocalEpub : Source::None;
}

}  // namespace cover_thumb
