#pragma once

#include <string>

#include "CoverThumbPolicy.h"

// SD side of CoverThumbPolicy.h. Main task only; every call is bounded (one header read, or one
// book's OPF parse and cover decode) and none touches the network.
namespace cover_thumb {

// Reads the file's size and BMP header once; `box` is what the thumbnail was generated for
// (exactBox() for thumb_WxH, coverCropBox() for thumb_H -- see CoverThumbPolicy.h).
State probe(const std::string& path, const Box& box);

// probe(), and removes an Invalid file so the next build starts clean (returns Absent then).
State prepare(const std::string& path, const Box& box);

enum class Result : uint8_t {
  Ready,    // a valid thumbnail was already there
  Built,    // generated now
  NoCover,  // the book has no usable cover image (marker file present)
  Failed,   // not an EPUB on the card, metadata unreadable, or the decode failed (retried next visit)
};

// A local EPUB's thumbnail. exactBox: thumb_WxH.bmp, letterboxed inside the box (Journal, lists);
// otherwise thumb_H.bmp, cover-cropped at 0.6:1 (BookOrbit hero, legacy Home). Metadata comes from
// book.bin, else an OPF-only parse; never a full cache build. The file must exist first.
Result ensureEpub(const std::string& epubPath, int width, int height, bool exactBox);

// The thumbnail path ensureEpub() writes, without any I/O ("" for a non-EPUB path).
std::string epubThumbPath(const std::string& epubPath, int width, int height, bool exactBox);

}  // namespace cover_thumb
