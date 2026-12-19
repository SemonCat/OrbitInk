#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "EpdFont.h"
#include "EpdFontData.h"
#include "SdGlyphCache.h"

// On-disk binary format version for .cpfont files. Defined as a preprocessor
// macro (rather than a constexpr) so it can be stringified into the SD-fonts
// release URL — see FONT_MANIFEST_URL in FontDownloadActivity.h. No integer
// suffix because stringification would include it (e.g. `4U` → `"4U"`).
//
// The canonical version for the build tooling lives in
// lib/EpdFont/scripts/cpfont_version.py. This firmware-side copy must be
// bumped manually when the firmware is updated to support a new format.
// Reader enforcement: SdCardFont::load().
#define CPFONT_VERSION 4

class SdCardFont {
 public:
  static constexpr uint16_t MAX_PAGE_GLYPHS = 512;
  static constexpr int PREWARM_ARENA_TOO_LARGE = -3;
  static constexpr uint8_t MAX_STYLES = 4;
  using CancellationCallback = bool (*)(const void*);
  static constexpr int PREWARM_FAILED = -1;
  static constexpr int PREWARM_CANCELLED = -2;

  // Interval records a style may have. Up to MAX_INTERVALS the lookup table is allocated as
  // always (internal RAM on the X3). Above it, and up to MAX_PSRAM_INTERVALS, a style loads only
  // while a PSRAM allocator is installed (SdFontPsram.h, the X4C), and its table is allocated from
  // PSRAM only: if that fails, the file does not load. A larger table never loads.
  static constexpr uint32_t MAX_INTERVALS = 4096;
  static constexpr uint32_t MAX_PSRAM_INTERVALS = 8192;

  // Cross-page glyph cache (SdGlyphCache.h, PSRAM only): bitmap ring bytes and entries for the
  // reader-size font and for an additional (UI) size. A 2-bit 20 pt CJK glyph is about 350 bytes,
  // so the reader cache holds about 2,900 such glyphs (about 1,500 at 28 pt).
  static constexpr uint32_t READER_GLYPH_CACHE_BYTES = 1024u * 1024u;
  static constexpr uint16_t READER_GLYPH_CACHE_ENTRIES = 4096;
  static constexpr uint32_t UI_GLYPH_CACHE_BYTES = 192u * 1024u;
  static constexpr uint16_t UI_GLYPH_CACHE_ENTRIES = 1024;

  SdCardFont() = default;
  ~SdCardFont();
  // Owns raw buffers freed in dtor — no shallow-copy semantics. Make any
  // accidental pass-by-value or move a compile-time error.
  SdCardFont(const SdCardFont&) = delete;
  SdCardFont& operator=(const SdCardFont&) = delete;
  SdCardFont(SdCardFont&&) = delete;
  SdCardFont& operator=(SdCardFont&&) = delete;

  // Load .cpfont file: reads header + intervals into RAM, records file layout offsets.
  // Supports v4 (multi-style) format.
  // Returns true on success.
  bool load(const char* path);

  // Pre-read glyphs needed for the given UTF-8 text from SD card.
  // styleMask: bitmask of styles to prewarm (bit 0=regular, 1=bold, 2=italic, 3=bolditalic).
  // Default 0x0F = all present styles.
  // When metadataOnly=true, only glyph metrics are loaded (no bitmap data).
  // Returns number of glyphs that couldn't be loaded (0 on full success).
  // Cancellation is polled every 16 codepoints/glyphs. By default (the page render) a style whose
  // in-place arena rebuild has begun is dropped when cancelled. finishStartedStyle (the reader's
  // idle preload): cancellation is honoured only before a style's rebuild begins and between
  // styles; a started style finishes (at most MAX_PAGE_GLYPHS records and bitmaps, plus its kern
  // tables), so the reusable arena is never freed by a cancel and holds a complete page.
  int prewarm(const char* utf8Text, uint8_t styleMask = 0x0F, bool metadataOnly = false,
              CancellationCallback isCancelled = nullptr, const void* cancellationContext = nullptr,
              bool finishStartedStyle = false);

  // Build a compact advance-only table for layout measurement.
  // Extracts ALL unique codepoints from words (no MAX_PAGE_GLYPHS cap),
  // batch-reads advanceX from SD, stores in a sorted per-style table.
  // extraText: optional additional codepoints to warm in the same SD pass
  // (e.g. shaped Arabic presentation forms the measurement path will look up).
  // Returns number of codepoints not found in font coverage.
  int buildAdvanceTable(const char* utf8Text, uint8_t styleMask = 0x0F, const char* extraText = nullptr);
  int buildAdvanceTable(const std::vector<std::string>& words, bool includeHyphen, uint8_t styleMask = 0x0F,
                        const char* extraText = nullptr);

  // Look up advanceX for a codepoint from the advance table.
  // Returns the 12.4 fixed-point advance, or 0 if not found.
  uint16_t getAdvance(uint32_t codepoint, uint8_t style) const;
  // Measurement fallback reads the glyph record only, never its bitmap.
  uint16_t measureAdvance(uint32_t codepoint, uint8_t style) const;

  // Returns true if advance table is populated for at least one style.
  bool hasAdvanceTable() const;

  // Free mini data for all styles and restore stub EpdFontData.
  // Preserves the persistent advance cache so repeated layout passes can reuse
  // previously fetched metrics. Retention of the freed arenas' replacement is
  // subject to resetStyleMiniData()'s heap-floor bet -- see
  // releaseTransientRenderCache() for an unconditional variant.
  void clearCache();

  // Force-release every render-path TRANSIENT allocation (per-page mini
  // glyph/bitmap/kern arenas, the on-demand overflow ring) regardless of
  // current free heap -- bypasses the retention bet clearCache() makes via
  // resetStyleMiniData(). Coverage/interval tables, glyph metrics/headers, the
  // persistent per-style kern-class + ligature tables, and the persistent
  // advance-measurement cache are left untouched, so the font stays fully
  // usable (a later prewarm() rebuilds what was freed). Intended for callers
  // that need a specific amount of free contiguous heap guaranteed right now
  // (e.g. before a TLS handshake) and would rather pay a full re-prewarm than
  // risk the normal render-path retention holding onto memory it doesn't need
  // yet. See lib/GfxRenderer/FontCacheManager.h's forceReleaseTransientCaches()
  // for the multi-font entry point callers should normally use instead of
  // calling this directly per SdCardFont instance.
  void releaseTransientRenderCache();

  // Drop the persistent advance cache. Call when unloading the SD font or
  // when font/size/family/glyph-table state changes.
  void clearPersistentCache();

  // Turns on the cross-page PSRAM glyph cache for this font with the reader or the UI budget.
  // No-op (returns false) without a PSRAM allocator (SdFontPsram.h): the X3 never has one. The
  // PSRAM block itself is allocated by the first glyph read from SD; it is freed by
  // releaseTransientRenderCache(), a new load() and destruction. Survives load().
  bool enableGlyphCache(bool readerSize);
  // The cache object (nullptr until enableGlyphCache() succeeded). Tests and diagnostics.
  const SdGlyphCache* glyphCache() const { return glyphCache_.get(); }
  // A PSRAM allocator is installed: large interval tables and glyph caches are possible.
  static bool psramAvailable();

  // Returns pointer to the managed EpdFont for a given style.
  // Returns nullptr if the style is not present.
  EpdFont* getEpdFont(uint8_t style = 0);

  // Returns true if the given style is present in this font file.
  bool hasStyle(uint8_t style) const;

  // Resolve requested style bits to the closest present style.
  uint8_t resolveStyle(uint8_t style) const;

  // Resolve every requested style bit through fallback and return the actual
  // styles that need cache/advance preparation.
  uint8_t resolveStyleMask(uint8_t styleMask) const;

  // Number of styles present in this font file.
  uint8_t styleCount() const { return styleCount_; }

  // Returns true if the glyph pointer points into the overflow buffer.
  bool isOverflowGlyph(const EpdGlyph* glyph) const;

  // Returns the bitmap for an on-demand-loaded (overflow) glyph.
  const uint8_t* getOverflowBitmap(const EpdGlyph* glyph) const;

  // Extract SdCardFont* from an opaque glyphMissCtx pointer.
  // Used by GfxRenderer::getGlyphBitmap() to recover the SdCardFont from EpdFontData::glyphMissCtx.
  static SdCardFont* fromMissCtx(void* ctx);

  struct Stats {
    uint32_t prewarmTotalMs = 0;
    uint32_t sdReadTimeMs = 0;
    uint32_t seekCount = 0;
    uint32_t uniqueGlyphs = 0;
    uint32_t bitmapBytes = 0;
    uint32_t overflowHits = 0;
    uint32_t overflowLoads = 0;
    uint32_t overflowSdReadTimeMs = 0;
    uint32_t overflowSeekCount = 0;
    uint32_t overflowBitmapBytes = 0;
    // Glyphs (and their bitmap bytes, included in bitmapBytes) a prewarm kept from the previous
    // page's arena instead of reading them from SD again.
    uint32_t reusedGlyphs = 0;
    uint32_t reusedBitmapBytes = 0;
    // Glyphs (and their bitmap bytes, included in bitmapBytes) a prewarm copied from the
    // cross-page PSRAM glyph cache instead of reading them from SD; on-demand misses it served.
    uint32_t cachedGlyphs = 0;
    uint32_t cachedBitmapBytes = 0;
    uint32_t overflowCacheHits = 0;
  };
  void logStats(const char* label = "SDCF");
  void resetStats();
  const Stats& getStats() const { return stats_; }

  // Content hash of the file header + style TOC entries (computed during load).
  // Used to generate deterministic font IDs for section cache invalidation.
  uint32_t contentHash() const { return contentHash_; }

 private:
  // Per-style metadata (parsed from file header/TOC)
  struct CpFontHeader {
    uint32_t intervalCount = 0;
    uint32_t glyphCount = 0;
    uint8_t advanceY = 0;
    int16_t ascender = 0;
    int16_t descender = 0;
    bool is2Bit = false;
    uint16_t kernLeftEntryCount = 0;
    uint16_t kernRightEntryCount = 0;
    uint8_t kernLeftClassCount = 0;
    uint8_t kernRightClassCount = 0;
    uint8_t ligaturePairCount = 0;
  };

  // All per-style data: file offsets, intervals, kern/lig, prewarm cache, EpdFont
  struct PerStyle {
    CpFontHeader header{};

    // File layout offsets for this style's data sections
    uint32_t intervalsFileOffset = 0;
    uint32_t glyphsFileOffset = 0;
    uint32_t kernLeftFileOffset = 0;
    uint32_t kernRightFileOffset = 0;
    uint32_t kernMatrixFileOffset = 0;
    uint32_t ligatureFileOffset = 0;
    uint32_t bitmapFileOffset = 0;

    // Full intervals loaded from file (kept in RAM for codepoint lookup)
    EpdUnicodeInterval* fullIntervals = nullptr;
    EPD_PACKED_BEGIN
    struct BmpInterval16 {
      uint16_t first;
      uint16_t last;
      uint16_t offset;
    } EPD_PACKED_ATTR;
    EPD_PACKED_END
    static_assert(sizeof(BmpInterval16) == 6, "BmpInterval16 must remain compact");
    BmpInterval16* bmpIntervals = nullptr;
    bool intervalsAreBmp16 = false;
    uint32_t bmpCoveredPages[8] = {};
    uint32_t* bmpCoverageData = nullptr;
    uint16_t bmpCoveragePageCount = 0;
    bool intervalsAreBmpCoverage = false;
    // Slot in the process-wide shared lookup-table registry (SdCardFont.cpp), or -1 when this
    // style owns its table privately. Styles of one file and sizes of one family almost always
    // cover the same codepoints; on a CJK family each copy is several KB to tens of KB.
    int8_t sharedTableSlot = -1;
    // The lookup table came from PSRAM (SdFontPsram.h: more than MAX_INTERVALS intervals) and is
    // freed there.
    bool lookupInPsram = false;

    // Persistent kern-class + ligature tables (lazy-loaded on first prewarm).
    // The full kern MATRIX is NOT resident — on Literata-class fonts a single
    // style's matrix is ~36-42KB contiguous, and 4 styles' worth won't fit
    // alongside bitmaps + framebuffer on a 380KB device. Only kernLeftClasses
    // and kernRightClasses (small codepoint→classId tables, ~3KB each) stay
    // resident; the matrix is reconstructed per-page as miniKernMatrix.
    EpdKernClassEntry* kernLeftClasses = nullptr;
    EpdKernClassEntry* kernRightClasses = nullptr;
    EpdLigaturePair* ligaturePairs = nullptr;
    bool kernLigLoaded = false;

    // Stub EpdFontData returned when not prewarmed
    EpdFontData stubData{};

    // Mini EpdFontData built during prewarm. Buffers are kept-if-fits across pages
    // (capacities below track allocated sizes): freeing and reallocating slightly
    // different sizes on every page turn was a primary heap fragmenter — each page's
    // freed hole rarely fit the next page's need, so maxAlloc eroded all session.
    // The per-render PrewarmScope calls clearCache() -> resetStyleMiniData(), which
    // keeps both the allocations AND the loaded data. Buffers: reuse means
    // ensureArrayCapacity early-returns once capacities converge on the book's
    // max, so page turns stop touching the allocator (the free/realloc-per-page
    // pattern was a primary heap fragmenter). Data: the next prewarm
    // subset-checks against the resident tables (see prewarmStyle), so the idle
    // prewarm of page N+1 serves the actual turn with zero SD reads. Retention
    // is bounded two ways in resetStyleMiniData(): a heap floor frees outright
    // under pressure, and sustained underuse (an outlier page's oversized bitmap
    // arena) frees after a few consecutive low-use rebuilds. freeStyleMiniData()
    // remains the full teardown (zeroes capacities) for style eviction / font
    // unload.
    EpdFontData miniData{};
    EpdUnicodeInterval* miniIntervals = nullptr;
    EpdGlyph* miniGlyphs = nullptr;
    uint8_t* miniBitmap = nullptr;
    uint32_t miniIntervalCount = 0;
    uint32_t miniGlyphCount = 0;
    uint32_t miniIntervalCapacity = 0;
    uint32_t miniGlyphCapacity = 0;
    uint32_t miniBitmapCapacity = 0;
    // Bitmap bytes the current page actually used (set by prewarmStyle), the
    // underuse-hysteresis signal; 0 = no bitmap built this scope (metadata-only
    // prewarm), which leaves the hysteresis counter untouched.
    uint32_t miniBitmapUsed = 0;
    uint32_t measuredBytesPerGlyph = 0;
    uint8_t miniUnderuseRuns = 0;
    // True when the resident mini was built metadata-only (no bitmaps): it can
    // serve metadata requests but a full render request must rebuild.
    bool miniMetadataOnly = false;
    // Set by a rebuild, consumed by resetStyleMiniData: gates the underuse
    // hysteresis to one evaluation per rebuild (scopes reset twice, and subset
    // hits load nothing new to judge).
    bool miniHysteresisPending = false;

    // Per-page mini kern matrix (built by buildMiniKernMatrix on each full
    // prewarm). miniKernLeftClasses/miniKernRightClasses map ONLY the codepoints
    // used on the current page to renumbered class IDs (1..miniKern*ClassCount).
    // miniKernMatrix is a small miniKernLeftClassCount × miniKernRightClassCount
    // flat matrix. Typical Latin page: ~25×25 matrix = ~625 bytes per style vs
    // ~36KB for the full Literata matrix — ~50× reduction.
    EpdKernClassEntry* miniKernLeftClasses = nullptr;
    EpdKernClassEntry* miniKernRightClasses = nullptr;
    uint16_t miniKernLeftEntryCount = 0;
    uint16_t miniKernRightEntryCount = 0;
    uint8_t miniKernLeftClassCount = 0;
    uint8_t miniKernRightClassCount = 0;
    int8_t* miniKernMatrix = nullptr;
    // Kept-if-fits capacities, same rationale as the mini glyph buffers above.
    uint16_t miniKernLeftCapacity = 0;
    uint16_t miniKernRightCapacity = 0;
    uint32_t miniKernMatrixCapacity = 0;

    // The EpdFont whose data pointer we manage
    EpdFont epdFont{&stubData};

    bool present = false;
  };

  PerStyle styles_[MAX_STYLES] = {};
  uint8_t styleCount_ = 0;

  char filePath_[128] = {};

  // Overflow context: glyphMissHandler needs to know which style it's serving
  struct OverflowContext {
    SdCardFont* self;
    uint8_t styleIdx;
  };
  OverflowContext overflowCtx_[MAX_STYLES] = {};

  // Shared on-demand overflow buffer (ring buffer of glyphs loaded via glyphMissHandler)
  static constexpr uint32_t OVERFLOW_CAPACITY = 8;
  struct OverflowEntry {
    EpdGlyph glyph;
    uint8_t* bitmap = nullptr;
    uint32_t codepoint = 0;
    uint8_t styleIdx = 0;
  };
  OverflowEntry overflow_[OVERFLOW_CAPACITY] = {};
  uint32_t overflowCount_ = 0;
  uint32_t overflowNext_ = 0;

  // Compact advance-only table for layout measurement (per-style).
  // Built by buildAdvanceTable(), queried by getAdvance().
  struct AdvanceEntry {
    uint32_t codepoint;
    uint16_t advanceX;  // 12.4 fixed-point
  };
  // Per-style advance table. Sorted by codepoint for binary lookup.
  // Bounded to ADVANCE_CACHE_LIMIT entries; persists across layout passes
  // (across calls to clearCache()) so repeated indexing of the same font
  // amortizes SD reads. Cleared only on font unload or clearPersistentCache().
  static constexpr uint32_t ADVANCE_CACHE_LIMIT = 768;
  AdvanceEntry* advanceTable_[MAX_STYLES] = {};
  uint32_t advanceTableSize_[MAX_STYLES] = {};
  bool advanceTableLookup(uint8_t styleIdx, uint32_t codepoint, uint16_t* outAdvance) const;
  // Merge sortedNew (sorted by codepoint, no overlap with existing) into the
  // advance table, preferring this request's new entries and existing hits.
  void mergeIntoAdvanceTable(uint8_t styleIdx, const AdvanceEntry* sortedNew, uint32_t newCount,
                             const uint32_t* sortedRequested, uint32_t requestedCount);

  Stats stats_;
  // Cross-page PSRAM glyph cache (enableGlyphCache); nullptr on the X3 and without PSRAM.
  std::unique_ptr<SdGlyphCache> glyphCache_;
  uint32_t contentHash_ = 0;
  uint32_t fileSize_ = 0;                     // bounds glyph bitmap ranges (glyphEntryValid)
  mutable uint8_t corruptGlyphsLogged_ = 0;  // first few corrupt entries per load are logged
  bool loaded_ = false;

  // Per-style helpers
  void freeStyleMiniData(PerStyle& s);
  // Per-scope variant: drop the page's data, keep the allocations (see the
  // PerStyle comment). May escalate to freeStyleMiniData under heap pressure
  // or sustained underuse.
  void resetStyleMiniData(PerStyle& s);
  void freeStyleAll(PerStyle& s);
  // Drops this style's reference to its lookup table (fullIntervals/bmpIntervals/bmpCoverageData);
  // the last reference frees it.
  static void releaseLookupTable(PerStyle& s);

 public:
  // Lookup tables currently shared through the registry, and their total references (tests and
  // heap diagnostics).
  static uint8_t sharedLookupTableCount();
  static uint16_t sharedLookupTableReferences();

 private:
  void freeStyleKernLigatureData(PerStyle& s);
  void freeStyleMiniKern(PerStyle& s);
  bool loadStyleKernLigatureData(PerStyle& s);
  bool buildMiniKernMatrix(PerStyle& s, const uint32_t* codepoints, uint32_t cpCount);
  void applyKernLigaturePointers(PerStyle& s, EpdFontData& data) const;
  void applyGlyphMissCallback(uint8_t styleIdx);
  int32_t findGlobalGlyphIndex(const PerStyle& s, uint32_t codepoint) const;
  // False for a glyph record the file cannot back (a corrupt .cpfont): its data length must be
  // the packed size of its pixels and its bitmap must lie inside the file. Every path that
  // consumes a record from SD (prewarm, advance measurement/batch, overflow miss) treats such
  // an entry as an empty glyph: no bitmap read or allocation, zero advance. Load already
  // rejects interval layouts that could index past glyphCount.
  bool glyphEntryValid(const PerStyle& s, const EpdGlyph& glyph, uint32_t codepoint) const;
  int fetchAdvancesForCodepoints(uint32_t* codepoints, uint32_t cpCount, uint8_t styleMask);
  template <typename Iter>
  int buildAdvanceTableRange(Iter begin, Iter end, bool includeSpace, bool includeHyphen, uint8_t styleMask,
                             const char* extraText = nullptr);
  int prewarmStyle(uint8_t styleIdx, const uint32_t* codepoints, uint32_t cpCount, bool metadataOnly,
                   CancellationCallback isCancelled, const void* cancellationContext, bool finishStartedStyle);

  // Global helpers
  void freeAll();
  void clearOverflow();
  static void computeStyleFileOffsets(PerStyle& s, uint32_t baseOffset);

  // Static callback for EpdFontData::glyphMissHandler (per-style via OverflowContext)
  static const EpdGlyph* onGlyphMiss(void* ctx, uint32_t codepoint);

  // Static callback for EpdFontData::coverageHandler: answers hasCodepoint()
  // from the RAM-resident full interval table, without SD I/O.
  static bool onCoverageQuery(void* ctx, uint32_t codepoint);
};
