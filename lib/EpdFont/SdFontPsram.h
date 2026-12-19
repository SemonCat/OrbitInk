#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

// PSRAM for SD .cpfont data (X4C only). Header-only so every target that compiles SdCardFont.cpp
// links without another source file. Not the FreeInkFont SDK's FontPsram.h (freeink::font, used by
// the TTF path): both are included by the same X4C translation units, so the names must differ.
//
// Nothing here allocates from PSRAM unless an allocator is installed. The X4C image installs one at
// boot when PSRAM is present (SdCardFontSystem::begin). The X3, the simulator and other boards never
// install one, so they keep the internal-RAM limits and allocations they always had. Host tests
// install a fake allocator to count, fail and inspect PSRAM use.
//
// What may use it:
//  * Lookup tables of styles with more than SdCardFont::MAX_INTERVALS intervals (up to
//    MAX_PSRAM_INTERVALS). Those tables live in PSRAM only. When the allocation fails the file does
//    not load; such a table never falls back to internal RAM.
//  * The cross-page glyph caches (SdGlyphCache.h). They are bounded in total by
//    GLYPH_CACHE_TOTAL_MAX_BYTES and leave at least GLYPH_CACHE_PSRAM_RESERVE_BYTES of the largest
//    free PSRAM block to everything else (TTF faces, gray planes). A refused allocation only means
//    no cache: every glyph is then read from SD as before.
namespace font_psram {

struct Allocator {
  void* (*alloc)(size_t bytes);
  void (*free)(void* block);
  size_t (*largestFreeBlock)();
};

// One reader-size cache (about 1.19 MB with its tables) and up to three UI-size ones (about
// 0.23 MB each: the reader family's 14 pt, a separate UI font) fit; a second reader-size one does
// not, whichever font allocates first.
inline constexpr size_t GLYPH_CACHE_TOTAL_MAX_BYTES = 2u * 1024u * 1024u;
inline constexpr size_t GLYPH_CACHE_PSRAM_RESERVE_BYTES = 2u * 1024u * 1024u;

namespace detail {
inline const Allocator* installed = nullptr;
inline std::atomic<size_t> glyphCacheBytes{0};
}  // namespace detail

// Installed once at boot (or by a host test). nullptr uninstalls: only valid with nothing allocated.
inline void install(const Allocator* allocator) { detail::installed = allocator; }
inline bool available() { return detail::installed != nullptr; }

// A lookup table: PSRAM or nothing.
inline void* allocTable(const size_t bytes) {
  const Allocator* a = detail::installed;
  return a != nullptr && bytes > 0 ? a->alloc(bytes) : nullptr;
}
inline void freeTable(void* block) {
  if (block != nullptr && detail::installed != nullptr) detail::installed->free(block);
}

// Pure budget rule (host-tested): may a glyph cache of `bytes` be allocated now?
constexpr bool glyphCacheFits(const size_t bytes, const size_t cachesNow, const size_t largestFreeBlock) {
  return bytes > 0 && bytes <= GLYPH_CACHE_TOTAL_MAX_BYTES && cachesNow <= GLYPH_CACHE_TOTAL_MAX_BYTES - bytes &&
         largestFreeBlock >= GLYPH_CACHE_PSRAM_RESERVE_BYTES &&
         largestFreeBlock - GLYPH_CACHE_PSRAM_RESERVE_BYTES >= bytes;
}

inline void* allocGlyphCache(const size_t bytes) {
  const Allocator* a = detail::installed;
  if (a == nullptr) return nullptr;
  if (!glyphCacheFits(bytes, detail::glyphCacheBytes.load(), a->largestFreeBlock())) return nullptr;
  void* block = a->alloc(bytes);
  if (block != nullptr) detail::glyphCacheBytes += bytes;
  return block;
}
inline void freeGlyphCache(void* block, const size_t bytes) {
  if (block == nullptr || detail::installed == nullptr) return;
  detail::installed->free(block);
  detail::glyphCacheBytes -= bytes;
}
// Bytes currently held by every glyph cache (diagnostics and tests).
inline size_t glyphCacheBytes() { return detail::glyphCacheBytes.load(); }

}  // namespace font_psram
