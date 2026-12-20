#pragma once

// The embedded bitmap font (EmbeddedFontFormat.h) at one point size, as an EpdFontFamily the
// renderer draws like any SD or vector font -- through the same on-demand hooks TtfEpdFont uses
// (glyphMissHandler / vectorBitmapHandler / coverageHandler), on both the X3 and the X4C.
//
//   * Code-point coverage: the asset's bitset, no I/O.
//   * Metrics: computed from the glyph record on request (layout never decodes a bitmap).
//   * Bitmaps: decoded and scaled only when the glyph is drawn, into a cache of fixed-size cells in
//     internal RAM allocated on first use. Glyph slots are recycled FIFO and slot s draws into cell
//     s % cells, each cell remembering which slot it holds, so a returned bitmap stays valid until
//     another glyph is drawn into its cell -- with the full cache that is never one of the last
//     `cells - 1` glyphs. A glyph larger than a cell uses one separate oversize buffer.
//   * Memory pressure (BookOrbit TLS, BLE): when the full cache does not fit, it is halved until
//     it does, down to ONE cell (~0.5 KB at 28 pt) -- text is still drawn, one decode per glyph
//     draw. If even that fails, drawing waits for the next releaseCache() rather than retrying an
//     allocation on every glyph.
//   * The cache can be released at any time (releaseAllCaches(), e.g. before a TLS handshake); the
//     next draw decodes again.
//   * External assets (the full font on the SD card, accelerated by the image's UI subset):
//     metrics read the glyph's record once per slot (none for a subset glyph), and a draw reads its
//     code into a small buffer allocated with the cache. A failed read leaves the glyph missing.
//     The reader size keeps more metric slots than bitmap cells (EXTERNAL_READER_METRIC_SLOTS,
//     about 33 B each), so a chapter's repeated characters are measured from RAM, not the card.
//     Slots are found through a 256-bucket chained index (no scan of the table).
//
// One style: bold and italic resolve to regular, as for the one-style .cpfont files.
//
// Depth: 1 bit everywhere, except the X4C reader size (READER_TWO_BIT), which keeps the scaler's
// coverage as four levels (EmbeddedFontScaler.h) so the reader's text AA draws real gray edges. Its
// "level >= 1" is the 1-bit glyph bit for bit, so B/W pages are unchanged. Metrics, and therefore
// font ids and section caches, do not depend on the depth.

#include <cstddef>
#include <cstdint>
#include <memory>

#include "EmbeddedFontFormat.h"
#include "EmbeddedFontScaler.h"
#include "EpdFont.h"
#include "EpdFontData.h"
#include "EpdFontFamily.h"

class EmbeddedEpdFont {
 public:
  // Bitmap cache budgets (internal RAM, allocated lazily on the first draw).
  static constexpr size_t READER_CACHE_BYTES = 24 * 1024;
  static constexpr size_t UI_CACHE_BYTES = 8 * 1024;
  // Same glyph count at twice the bits. Above the S3's 4 KiB malloc threshold, so with
  // CONFIG_SPIRAM_USE_MALLOC it lands in PSRAM when present and falls back to internal RAM (and
  // then to the halving below) when not.
  static constexpr size_t READER_CACHE_BYTES_2BIT = 2 * READER_CACHE_BYTES;
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  static constexpr bool READER_TWO_BIT = true;
#else
  static constexpr bool READER_TWO_BIT = false;  // X3, simulator: unchanged 1-bit reader
#endif
  static constexpr uint16_t MIN_SLOTS = 8;
  static constexpr uint16_t MAX_SLOTS = 255;
  // External assets with a reader-size budget (>= READER_CACHE_BYTES): the metric slot target. The
  // slots are cells x ceil(target / cells), then reduced by whole groups of cells until they fit
  // MAX_SLOTS, so they stay a multiple of the bitmap cells (slot s keeps cell s % cells and the last
  // cells - 1 glyphs drawn keep their bitmaps) and can end below the target. X3 28 pt: 46 cells,
  // 230 slots (about 7.6 KB plus the index); X4C 20 pt: 88 cells, 176 slots.
  static constexpr uint16_t EXTERNAL_READER_METRIC_SLOTS = 192;

  EmbeddedEpdFont();
  ~EmbeddedEpdFont();
  EmbeddedEpdFont(const EmbeddedEpdFont&) = delete;
  EmbeddedEpdFont& operator=(const EmbeddedEpdFont&) = delete;

  // False when the asset is invalid or the slot tables cannot be allocated. `twoBit`: 2-bit coverage
  // glyphs (EpdFontData::is2Bit) instead of 1-bit.
  bool load(const embedded_font::Asset& asset, uint8_t pointSize, size_t cacheBytes, bool twoBit = false);
  bool twoBit() const { return bitsPerPixel_ == 2; }
  // True for an EpdFontData this class serves (as opposed to a FreeType face, which shares the
  // on-demand bitmap hook): the reader's chapter prefetch is for FreeType caches only.
  static bool owns(const EpdFontData* data);
  EpdFontFamily family() const { return EpdFontFamily(&font_); }
  uint8_t pointSize() const { return pointSize_; }
  bool loaded() const { return asset_ != nullptr; }
  // Renderer font id for this asset, size and role: stable across boots, changes with the asset.
  static int fontId(const embedded_font::Asset& asset, const char* familyName, uint8_t pointSize);

  // Frees the bitmap arena and scratch (slot metrics stay valid: they need no memory beyond the
  // small tables). The next draw allocates again.
  void releaseCache();
  static void releaseAllCaches();

  // Host tests only: an arena larger than this many bytes is treated as an allocation failure
  // (0 = no limit; production never sets it).
  static size_t testArenaLimitBytes;

  // Test/diagnostic counters.
  struct Stats {
    uint32_t metricMisses = 0;
    uint32_t decodes = 0;
    uint32_t oversize = 0;
    uint32_t allocFailures = 0;
  };
  const Stats& stats() const { return stats_; }
  uint16_t slotCount() const { return slots_; }
  uint16_t arenaSlotCount() const { return arenaSlots_; }  // bitmap cells the full cache holds
  uint16_t cellCount() const { return cells_; }  // 0 until the first draw allocates the cache
  size_t slotBytes() const { return slotBytes_; }

 private:
  static const EpdGlyph* missThunk(void* ctx, uint32_t codepoint);
  static const uint8_t* bitmapThunk(void* ctx, const EpdGlyph* glyph);
  static bool coverageThunk(void* ctx, uint32_t codepoint);

  const EpdGlyph* fault(uint32_t codepoint);
  const uint8_t* bitmap(const EpdGlyph* glyph);
  bool ensureArena();

  const embedded_font::Asset* asset_ = nullptr;
  embedded_font::Scale scale_{};
  uint8_t pointSize_ = 0;
  uint8_t bitsPerPixel_ = 1;
  uint16_t slots_ = 0;
  size_t slotBytes_ = 0;
  size_t oversizeBytes_ = 0;
  uint16_t next_ = 0;
  // Per slot, what bitmap() needs to decode it: the master box and advance, the code's range in
  // its asset's stream, and whether that asset is the accelerator (12 bytes).
  struct SlotRec {
    uint32_t begin = 0;  // stream offset (24 bits) | FROM_ACCEL
    uint16_t length = 0;
    uint16_t advanceUnits = 0;
    uint8_t width = 0, height = 0;
    int8_t left = 0, top = 0;
    static constexpr uint32_t FROM_ACCEL = 1u << 31;
  };
  embedded_font::GlyphRecord recordOf(uint16_t slot) const;
  void unlinkSlot(uint16_t slot);

  uint16_t arenaSlots_ = 0;  // bitmap cells of the full cache; slots_ is a multiple of it
  std::unique_ptr<EpdGlyph[]> glyphs_;
  std::unique_ptr<uint32_t[]> cps_;
  std::unique_ptr<SlotRec[]> recs_;
  std::unique_ptr<uint8_t[]> chain_;  // next slot in the same bucket, NO_SLOT8 at the end
  std::unique_ptr<uint16_t[]> cellOwner_;  // slot whose bitmap a cell holds, NO_SLOT when none
  uint16_t cells_ = 0;
  bool allocBlocked_ = false;  // every size failed: wait for releaseCache()
  uint8_t buckets_[256] = {};  // first slot of the codepoints with this low byte, NO_SLOT8 when none
  std::unique_ptr<uint8_t[]> arena_;
  std::unique_ptr<uint8_t[]> oversize_;
  std::unique_ptr<uint8_t[]> scratch_;
  std::unique_ptr<uint8_t[]> code_;  // external assets: one glyph's code (Asset::maxCodeBytes())
  std::unique_ptr<int32_t[]> tables_;  // ScaleTables storage: 2 x tableEntries_
  size_t tableEntries_ = 0;
  const EpdGlyph* oversizeOwner_ = nullptr;
  bool loggedAllocFailure_ = false;
  Stats stats_{};
  EpdFontData data_{};
  EpdFont font_{&data_};
  EmbeddedEpdFont* nextLive_ = nullptr;  // intrusive list for releaseAllCaches()
};
