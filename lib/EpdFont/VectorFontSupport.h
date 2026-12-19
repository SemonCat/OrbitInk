#pragma once

#include <cstddef>
#include <cstdint>

// Runtime TTF/OTF/TTC rendering (FreeInkFont/FreeType through TtfEpdFont) is an X4C feature.
// ORBITINK_VECTOR_FONTS is set only by the x4c_zh_tw_custom environment, which also links
// FreeInkFont; every other build (the X3 above all) compiles the whole path out, never links
// FreeType, never lists .ttf/.otf/.ttc files, and keeps .cpfont as its only SD font route.
//
// Compiling it in is not enough to use it: vectorFontsUsable() is a RUNTIME PSRAM check made at
// every family load. FreeType's memory and every glyph cache are allocated from PSRAM only (no
// internal-RAM fallback), so a board that booted without working PSRAM, or one whose PSRAM is
// short, loads the family's .cpfont files instead (or the built-in font when it has none).
#if defined(ORBITINK_VECTOR_FONTS) && ORBITINK_VECTOR_FONTS && defined(BOARD_HAS_PSRAM)
#define CROSSPOINT_VECTOR_FONTS 1
#else
#define CROSSPOINT_VECTOR_FONTS 0
#endif

namespace vector_fonts {

// PSRAM a vector family needs before it is loaded: FreeType's face state, the 1 MB reader glyph
// cache, the 1 MB streaming prefix and room to spare.
constexpr size_t MIN_PSRAM_TOTAL = 2 * 1024 * 1024;
constexpr size_t MIN_PSRAM_LARGEST_BLOCK = 1536 * 1024;

// Pure decision, host-testable: total and largest free PSRAM block in bytes.
constexpr bool psramSuffices(const size_t totalBytes, const size_t largestFreeBlock) {
  return totalBytes >= MIN_PSRAM_TOTAL && largestFreeBlock >= MIN_PSRAM_LARGEST_BLOCK;
}

#if CROSSPOINT_VECTOR_FONTS
// Reads the live PSRAM heap (TtfEpdFont.cpp).
bool vectorFontsUsable();
// FreeType rasterizations since boot (glyph cache misses of every TtfEpdFont face). Trace evidence
// for the reader's idle next-page preload: what it did ahead, and what page renders still did.
uint32_t rasterizedGlyphs();
#else
constexpr bool vectorFontsUsable() { return false; }
constexpr uint32_t rasterizedGlyphs() { return 0; }
#endif

}  // namespace vector_fonts
