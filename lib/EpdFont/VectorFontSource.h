#pragma once

// One open TTF/OTF/TTC file streamed to FreeType: the file stays open, its first MiB is cached in
// PSRAM (cmap/loca/hmtx/CFF index sit before the outlines, so each glyph fault costs one SD read
// instead of several), and a collection is narrowed to one face (TtcFaceView.h). X4C only.
#include "VectorFontSupport.h"

#if CROSSPOINT_VECTOR_FONTS

#include <FontPsram.h>
#include <HalStorage.h>

#include <cstdint>
#include <string>

#include "TtcFaceView.h"

class VectorFontSource {
 public:
  VectorFontSource() = default;
  VectorFontSource(const VectorFontSource&) = delete;
  VectorFontSource& operator=(const VectorFontSource&) = delete;

  // Opens path and, for a collection, picks the face whose family name suits zh-TW best (TC, then
  // HK, then any CJK face, else face 0). False when the file cannot be opened or is empty.
  bool open(const std::string& path);
  void close();
  bool isOpen() const { return size_ != 0; }
  unsigned long size() const { return size_; }
  uint32_t faceIndex() const { return faceIndex_; }

  // FtFont::ReadFn over this source (ctx = this).
  static unsigned long read(void* ctx, unsigned long offset, unsigned char* buffer, unsigned long count);

 private:
  unsigned long rawRead(unsigned long offset, unsigned char* buffer, unsigned long count);
  void chooseCollectionFace();

  HalFile file_;
  unsigned long size_ = 0;
  freeink::font::PsramVector<uint8_t> prefix_;
  ttc_face_view::View view_;
  uint32_t faceIndex_ = 0;
};

#endif  // CROSSPOINT_VECTOR_FONTS
