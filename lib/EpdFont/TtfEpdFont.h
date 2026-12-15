#pragma once

// OrbitInk <- FreeInkFont adapter: one TTF/OTF/TTC file rendered as an EpdFontFamily at any point
// size, with regular/bold/italic/bold-italic derived from the one source (variable wght/ital axes
// where the font has them, else FreeType embolden and oblique shear). X4C only; see
// VectorFontSupport.h for the build and runtime PSRAM gates.
//
// Ported from CrossPoint 2.0.0 lib/EpdFont/TtfEpdFont (MIT, Copyright (c) 2025 CrossPoint Reader
// organization) with these changes for OrbitInk:
//   - One source file per family (a TTC face is chosen by VectorFontSource, not here).
//   - Every cache grows in PSRAM only; a growth PSRAM cannot fund is an uncached glyph, never an
//     internal-RAM allocation and never an abort.
//   - No MemoryManager eviction (the pinned X4C SDK's MemoryManager is not linked here).
//
// Lifetime: the read source is BORROWED and must outlive this object, which must outlive its
// GfxRenderer registration.

#include "VectorFontSupport.h"

#if CROSSPOINT_VECTOR_FONTS

#include <FontPsram.h>
#include <FtFont.h>

#include <cstddef>
#include <cstdint>

#include "EpdFont.h"
#include "EpdFontData.h"
#include "EpdFontFamily.h"

class TtfEpdFont {
 public:
  // Point size at this DPI, matching fontconvert_sdcard.py, so a TTF face sits at the same size as
  // its .cpfont rendition.
  static constexpr uint16_t RASTER_DPI = 150;

  void setStreamSource(freeink::font::FtFont::ReadFn read, void* ctx, unsigned long fileSize);
  // Builds the family at pointSize. False when the source is unparseable or PSRAM is short.
  bool load(uint16_t pointSize, size_t glyphCacheBytes, uint16_t maxGlyphs);
  EpdFontFamily family() const;
  uint16_t pointSize() const { return pointSize_; }
  bool loaded() const { return loaded_; }
  // Frees every glyph cache and the lazy bold/italic faces; the regular face stays for coverage.
  void releaseResidentCaches();

 private:
  struct Face {
    TtfEpdFont* owner = nullptr;
    freeink::font::FtFont ft;
    freeink::font::PsramVector<uint8_t> bmp;
    size_t used = 0;
    size_t cap = 0;
    uint16_t maxGlyphs = 0;
    uint16_t sizePx = 0;
    int weight = 400;
    bool wantItalic = false;
    bool inited = false;
    bool ready = false;
    uint32_t ligGid[5] = {0, 0, 0, 0, 0};
    EpdLigaturePair ligPairs[5] = {};
    uint8_t ligPairCount = 0;
    freeink::font::PsramVector<EpdGlyph> glyphs;
    freeink::font::PsramVector<uint32_t> cps;
    freeink::font::PsramVector<uint16_t> slot;
    freeink::font::PsramVector<uint64_t> kernKeys;
    freeink::font::PsramVector<int8_t> kernVals;
    EpdFontData data{};
    EpdFont font{&data};
  };

  static const EpdGlyph* missThunk(void* ctx, uint32_t codepoint);
  static const uint8_t* bitmapThunk(void* ctx, const EpdGlyph* glyph);
  static bool coverageThunk(void* ctx, uint32_t codepoint);
  static int8_t kernThunk(void* ctx, uint32_t leftCp, uint32_t rightCp);

  void initFace(Face& f);
  void setupFace(Face& f);
  void resolveLigatures(Face& f);
  const EpdGlyph* faultGlyph(Face& f, uint32_t codepoint);
  int8_t faultKern(Face& f, uint32_t leftCp, uint32_t rightCp);
  static void flushFace(Face& f);

  freeink::font::FtFont::ReadFn read_ = nullptr;
  void* readCtx_ = nullptr;
  unsigned long fileSize_ = 0;
  Face faces_[4];
  uint32_t size26_6_ = 0;
  uint16_t pointSize_ = 0;
  bool loaded_ = false;
};

#endif  // CROSSPOINT_VECTOR_FONTS
