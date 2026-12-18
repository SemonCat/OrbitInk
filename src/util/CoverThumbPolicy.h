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

// The box a thumbnail was generated for, and how it was fitted to it.
//   * Exact box (thumb_WxH.bmp; Epub/Xtc::generateThumbBmp(w, h), crop=false): letterbox-contained,
//     never larger than the box on either axis.
//   * Cover crop (thumb_H.bmp; Epub/Xtc::generateThumbBmp(h), crop=true, box int(0.6 H) x H): the
//     JPEG/PNG converters scale by the LARGER of the two fit factors, so one axis fills the box and
//     the OTHER overflows it -- either axis: a 1080x1920 cover at H 400 gives 240 x 426, a square one
//     400 x 400. XTC never scales up, so a small page can also stay inside the box. The draw path
//     crops or scales it. Valid: at least one axis within the box (+1 px float rounding), the other
//     at most CROP_OVERFLOW times its box side. Both axes over the box, or a runaway aspect ratio, is
//     not what the generator writes for that box.
struct Box {
  int width = 0;
  int height = 0;
  bool crop = false;
};
constexpr int CROP_OVERFLOW = 8;  // aspect ratios up to ~1:13 (tall) or ~5:1 (wide) at a 0.6:1 box

inline Box exactBox(const int width, const int height) { return Box{width, height, false}; }
// Same box width as Epub::generateThumbBmp(height) / Xtc::generateThumbBmp(height).
inline Box coverCropBox(const int height) { return Box{static_cast<int>(height * 0.6), height, true}; }

inline bool fitsBox(const int width, const int height, const Box& b) {
  if (b.width <= 0 || b.height <= 0) return false;
  if (!b.crop) return width <= b.width && height <= b.height;
  const bool widthFits = width <= b.width + 1, heightFits = height <= b.height + 1;
  if (!widthFits && !heightFits) return false;
  return width <= static_cast<int64_t>(CROP_OVERFLOW) * b.width &&
         height <= static_cast<int64_t>(CROP_OVERFLOW) * b.height;
}

inline State classify(const Facts& f, const Box& box) {
  if (!f.exists) return State::Absent;
  if (f.fileSize == 0) return State::NoCoverMarker;
  if (!f.headersOk || f.width <= 0 || f.height <= 0 || f.rowBytes <= 0) return State::Invalid;
  if (!fitsBox(f.width, f.height, box)) return State::Invalid;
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
