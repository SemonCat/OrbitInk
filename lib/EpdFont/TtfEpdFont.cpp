// Ported from CrossPoint 2.0.0 lib/EpdFont/TtfEpdFont.cpp (MIT, Copyright (c) 2025 CrossPoint
// Reader organization); see TtfEpdFont.h for what changed.
#include "TtfEpdFont.h"

#if CROSSPOINT_VECTOR_FONTS

#include <Logging.h>
#include <Utf8.h>
#include <esp_heap_caps.h>

#include <algorithm>

namespace {

// FreeType and FtFont scratch buffers: PSRAM only. A FreeType allocation PSRAM cannot satisfy fails
// the face init (the caller falls back to .cpfont), instead of eating the internal heap the reader,
// Wi-Fi and BLE share.
void* psramAlloc(void*, const size_t size) { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM); }
void psramFree(void*, void* block) { heap_caps_free(block); }
void* psramRealloc(void*, void* block, size_t, const size_t newSize) {
  return heap_caps_realloc(block, newSize, MALLOC_CAP_SPIRAM);
}

void configurePsramOnlyFreeType() {
  static bool configured = false;
  if (configured) return;
  configured = true;
  static const freeink::font::FtFont::MemoryCallbacks callbacks{nullptr, psramAlloc, psramFree, psramRealloc};
  if (!freeink::font::FtFont::configureMemory(&callbacks)) {
    LOG_ERR("TTF", "FreeType allocator already started; PSRAM-only allocation not configured");
  }
}

// Cache growth: PsramAlloc aborts when it cannot allocate and falls back to internal RAM when
// PSRAM is short, so every growth is checked against PSRAM first and refused otherwise.
bool psramCanGrow(const size_t bytes) { return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= bytes + 4096; }

template <typename V>
bool reserveChecked(V& v, const size_t need, const size_t step, const size_t ceil) {
  if (v.capacity() >= need) return true;
  size_t newCap = ((need + step - 1) / step) * step;
  if (newCap > ceil) newCap = ceil;
  if (newCap < need) newCap = need;
  if (!psramCanGrow(newCap * sizeof(typename V::value_type))) return false;
  v.reserve(newCap);
  return true;
}

}  // namespace

namespace vector_fonts {
bool vectorFontsUsable() {
  return psramSuffices(heap_caps_get_total_size(MALLOC_CAP_SPIRAM), heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

// Font access is already serialized by its callers (render lock); a plain counter, trace use only.
static uint32_t glyphRasterizations = 0;
uint32_t rasterizedGlyphs() { return glyphRasterizations; }
}  // namespace vector_fonts

void TtfEpdFont::setStreamSource(const freeink::font::FtFont::ReadFn read, void* ctx, const unsigned long fileSize) {
  read_ = read;
  readCtx_ = ctx;
  fileSize_ = fileSize;
}

bool TtfEpdFont::load(const uint16_t pointSize, const size_t glyphCacheBytes, const uint16_t maxGlyphs) {
  loaded_ = false;
  if (read_ == nullptr || fileSize_ == 0 || !vector_fonts::vectorFontsUsable()) return false;
  configurePsramOnlyFreeType();
  pointSize_ = pointSize;
  // ppem = pointSize * 150 / 72, kept in 26.6 so glyphs raster and advance at the exact ppem.
  size26_6_ = (static_cast<uint32_t>(pointSize) * RASTER_DPI * 64u + 36u) / 72u;
  const uint16_t sizePx = static_cast<uint16_t>((size26_6_ + 32u) >> 6);
  // Styles from the one source: bold by weight (wght axis or embolden), italic by axis or shear.
  static constexpr int kWeight[4] = {400, 700, 400, 700};
  static constexpr bool kItalic[4] = {false, false, true, true};
  for (int i = 0; i < 4; ++i) {
    Face& f = faces_[i];
    if (f.inited) f.ft.deinit();
    f.owner = this;
    f.sizePx = sizePx;
    f.cap = glyphCacheBytes;
    f.maxGlyphs = maxGlyphs;
    f.weight = kWeight[i];
    f.wantItalic = kItalic[i];
    f.inited = false;
    f.ready = false;
    flushFace(f);
    f.ligPairCount = 0;
    for (uint32_t& g : f.ligGid) g = 0;
  }
  initFace(faces_[0]);
  if (!faces_[0].ready) {
    LOG_ERR("TTF", "FreeType could not open the face (init failure %u, error %d)",
            static_cast<unsigned>(faces_[0].ft.lastInitFailure()), faces_[0].ft.lastInitError());
    return false;
  }
  for (int i = 1; i < 4; ++i) setupFace(faces_[i]);
  loaded_ = true;
  return true;
}

void TtfEpdFont::initFace(Face& f) {
  if (f.inited) return;
  f.inited = true;
  f.ready = f.ft.initStream(read_, readCtx_, fileSize_, f.sizePx, f.weight, f.wantItalic);
  if (f.ready) {
    // Auto hinting + stem darkening pair with the ink-threshold quantizer below: unhinted thin CJK
    // strokes straddling pixel columns otherwise break up on BW page turns.
    freeink::font::FtFont::RenderOptions ro;
    ro.hinting = freeink::font::FtFont::HintingMode::Auto;
    ro.stemDarkening = true;
    if (!f.ft.setRenderOptions(ro)) LOG_ERR("TTF", "Auto hinting unavailable");
    // Streamed faces skip GPOS (an owned table copy for Latin pair kerning CJK barely uses).
    f.ft.setGposByteBudget(0);
    resolveLigatures(f);
  }
  setupFace(f);
}

void TtfEpdFont::resolveLigatures(Face& f) {
  static constexpr uint32_t kComps[5][3] = {
      {'f', 'f', 0}, {'f', 'i', 0}, {'f', 'l', 0}, {'f', 'f', 'i'}, {'f', 'f', 'l'}};
  f.ft.setGsubByteBudget(48 * 1024);
  for (int i = 0; i < 5; ++i) f.ligGid[i] = f.ft.ligatureGlyphId(kComps[i], kComps[i][2] ? 3 : 2);
  f.ft.releaseLigatureTable();
  auto avail = [&f](const int i) { return f.ligGid[i] != 0 || f.ft.hasGlyph(0xFB00u + i); };
  f.ligPairCount = 0;
  auto add = [&f](const uint32_t left, const uint32_t right, const uint32_t out) {
    f.ligPairs[f.ligPairCount++] = EpdLigaturePair{(left << 16) | right, out};
  };
  if (avail(0)) add('f', 'f', 0xFB00);
  if (avail(1)) add('f', 'i', 0xFB01);
  if (avail(2)) add('f', 'l', 0xFB02);
  if (avail(0)) {
    if (avail(3)) add(0xFB00, 'i', 0xFB03);
    if (avail(4)) add(0xFB00, 'l', 0xFB04);
  }
}

void TtfEpdFont::setupFace(Face& f) {
  freeink::font::FtFont& src = f.ready ? f.ft : faces_[0].ft;
  freeink::font::FtFont::LineMetrics lm;
  int ascent, lineHeight;
  if (src.lineMetrics26_6(size26_6_, lm)) {
    ascent = static_cast<int>((lm.ascender26_6 + 32) >> 6);
    lineHeight = static_cast<int>((lm.height26_6 + 32) >> 6);
  } else {
    ascent = src.ascent(f.sizePx);
    lineHeight = src.lineHeight(f.sizePx);
  }
  f.data = EpdFontData{};
  f.data.advanceY = static_cast<uint8_t>(std::clamp(lineHeight, 0, 255));
  f.data.ascender = ascent;
  f.data.descender = lineHeight - ascent > 0 ? lineHeight - ascent : 0;
  f.data.is2Bit = true;
  f.data.glyphMissHandler = &TtfEpdFont::missThunk;
  f.data.glyphMissCtx = &f;
  f.data.coverageHandler = &TtfEpdFont::coverageThunk;
  f.data.vectorBitmapHandler = &TtfEpdFont::bitmapThunk;
  f.data.kernHandler = &TtfEpdFont::kernThunk;
  f.data.ligaturePairs = f.ligPairCount ? f.ligPairs : nullptr;
  f.data.ligaturePairCount = f.ligPairCount;
}

void TtfEpdFont::flushFace(Face& f) {
  f.glyphs.clear();
  f.cps.clear();
  f.slot.clear();
  f.kernKeys.clear();
  f.kernVals.clear();
  f.used = 0;
}

void TtfEpdFont::releaseResidentCaches() {
  for (int i = 0; i < 4; ++i) {
    Face& f = faces_[i];
    flushFace(f);
    freeink::font::PsramVector<uint8_t>().swap(f.bmp);
    freeink::font::PsramVector<EpdGlyph>().swap(f.glyphs);
    freeink::font::PsramVector<uint32_t>().swap(f.cps);
    freeink::font::PsramVector<uint16_t>().swap(f.slot);
    freeink::font::PsramVector<uint64_t>().swap(f.kernKeys);
    freeink::font::PsramVector<int8_t>().swap(f.kernVals);
    if (i == 0 || !f.inited) continue;
    f.ft.deinit();
    f.inited = false;
    f.ready = false;
  }
}

const EpdGlyph* TtfEpdFont::faultGlyph(Face& f, const uint32_t cp) {
  if (!f.inited) initFace(f);
  if (!f.ready) return nullptr;
  {
    const auto it = std::lower_bound(f.cps.begin(), f.cps.end(), cp);
    if (it != f.cps.end() && *it == cp) return &f.glyphs[f.slot[static_cast<size_t>(it - f.cps.begin())]];
  }
  freeink::font::FtFont::GlyphId gid = f.ft.glyphId(cp);
  if (gid == 0 && cp >= 0xFB00u && cp <= 0xFB04u) gid = f.ligGid[cp - 0xFB00u];
  if (gid == 0 && cp != REPLACEMENT_GLYPH) return nullptr;

  freeink::font::FtFont::GlyphMetrics gm;
  const bool haveMetrics = f.ft.metricsGlyph26_6(gid, size26_6_, gm);
  const freeink::font::GlyphBitmap* g = f.ft.rasterizeGlyph26_6(gid, size26_6_);
  ++vector_fonts::glyphRasterizations;
  uint32_t px = (g && g->pixels && g->width <= 255 && g->height <= 255)
                    ? static_cast<uint32_t>(g->width) * g->height
                    : 0;
  size_t bytes = px ? (px + 3) / 4 : 0;
  if (bytes > f.cap) {
    bytes = 0;
    px = 0;
  }
  if (f.glyphs.size() >= f.maxGlyphs || f.used + bytes > f.cap) flushFace(f);

  static constexpr size_t kTableStep = 64;
  if (!reserveChecked(f.glyphs, f.glyphs.size() + 1, kTableStep, f.maxGlyphs) ||
      !reserveChecked(f.cps, f.cps.size() + 1, kTableStep, f.maxGlyphs) ||
      !reserveChecked(f.slot, f.slot.size() + 1, kTableStep, f.maxGlyphs)) {
    return nullptr;  // PSRAM short: an uncached miss, never internal RAM
  }
  if (px && !reserveChecked(f.bmp, f.used + bytes, 4096, f.cap)) {
    bytes = 0;  // advance-only glyph: layout survives, the glyph is not drawn this time
    px = 0;
  }

  EpdGlyph eg{};
  const int32_t adv12_4 = haveMetrics ? (gm.advance26_6 + 2) >> 2 : (g ? g->advance << 4 : 0);
  eg.advanceX = static_cast<uint16_t>(std::clamp<int32_t>(adv12_4, 0, UINT16_MAX));
  eg.dataOffset = static_cast<uint32_t>(f.used);
  if (px && g && g->pixels) {
    if (f.bmp.size() < f.used + bytes) f.bmp.resize(f.used + bytes, 0);
    uint8_t* dst = f.bmp.data() + f.used;
    std::fill(dst, dst + bytes, 0);
    for (uint32_t i = 0; i < px; ++i) {
      // The .cpfont converter's 25/50/75% levels, so a TTF face prints at its .cpfont weight.
      const uint8_t a = g->pixels[i];
      const uint8_t v = a < 64 ? 0 : a < 128 ? 1 : a < 192 ? 2 : 3;
      dst[i >> 2] |= static_cast<uint8_t>(v << ((3 - (i & 3)) * 2));
    }
    eg.width = static_cast<uint8_t>(g->width);
    eg.height = static_cast<uint8_t>(g->height);
    eg.left = g->xoff;
    eg.top = static_cast<int16_t>(-g->yoff);  // FreeInkFont: negative above; EpdGlyph: positive above
    eg.dataLength = static_cast<uint16_t>(bytes);
    f.used += bytes;
  }
  f.glyphs.push_back(eg);
  const uint16_t newIdx = static_cast<uint16_t>(f.glyphs.size() - 1);
  const auto it = std::lower_bound(f.cps.begin(), f.cps.end(), cp);
  const size_t pos = static_cast<size_t>(it - f.cps.begin());
  f.cps.insert(it, cp);
  f.slot.insert(f.slot.begin() + pos, newIdx);
  return &f.glyphs[newIdx];
}

int8_t TtfEpdFont::faultKern(Face& f, const uint32_t leftCp, const uint32_t rightCp) {
  if (leftCp == 0 || rightCp == 0) return 0;
  if (!f.inited) initFace(f);
  if (!f.ready) return 0;
  const uint64_t key = (static_cast<uint64_t>(leftCp) << 32) | rightCp;
  {
    const auto it = std::lower_bound(f.kernKeys.begin(), f.kernKeys.end(), key);
    if (it != f.kernKeys.end() && *it == key) return f.kernVals[static_cast<size_t>(it - f.kernKeys.begin())];
  }
  const int32_t k26 = f.ft.kerning26_6(leftCp, rightCp, size26_6_);
  const int32_t k4 = std::clamp<int32_t>((k26 + (k26 < 0 ? -2 : 2)) / 4, -128, 127);
  static constexpr size_t kKernCap = 512;
  if (f.kernKeys.size() >= kKernCap) {
    f.kernKeys.clear();
    f.kernVals.clear();
  }
  if (!reserveChecked(f.kernKeys, kKernCap, kKernCap, kKernCap) ||
      !reserveChecked(f.kernVals, kKernCap, kKernCap, kKernCap)) {
    return static_cast<int8_t>(k4);
  }
  const auto it = std::lower_bound(f.kernKeys.begin(), f.kernKeys.end(), key);
  const size_t pos = static_cast<size_t>(it - f.kernKeys.begin());
  f.kernKeys.insert(it, key);
  f.kernVals.insert(f.kernVals.begin() + pos, static_cast<int8_t>(k4));
  return static_cast<int8_t>(k4);
}

const EpdGlyph* TtfEpdFont::missThunk(void* ctx, const uint32_t codepoint) {
  Face* f = static_cast<Face*>(ctx);
  return f->owner->faultGlyph(*f, codepoint);
}
int8_t TtfEpdFont::kernThunk(void* ctx, const uint32_t leftCp, const uint32_t rightCp) {
  Face* f = static_cast<Face*>(ctx);
  return f->owner->faultKern(*f, leftCp, rightCp);
}
const uint8_t* TtfEpdFont::bitmapThunk(void* ctx, const EpdGlyph* glyph) {
  if (glyph == nullptr || glyph->dataLength == 0) return nullptr;
  return static_cast<Face*>(ctx)->bmp.data() + glyph->dataOffset;
}
bool TtfEpdFont::coverageThunk(void* ctx, const uint32_t codepoint) {
  Face& reg = static_cast<Face*>(ctx)->owner->faces_[0];
  if (reg.ft.hasGlyph(codepoint)) return true;
  return codepoint >= 0xFB00u && codepoint <= 0xFB04u && reg.ligGid[codepoint - 0xFB00u] != 0;
}

EpdFontFamily TtfEpdFont::family() const {
  return EpdFontFamily(&faces_[0].font, &faces_[1].font, &faces_[2].font, &faces_[3].font);
}

#endif  // CROSSPOINT_VECTOR_FONTS
