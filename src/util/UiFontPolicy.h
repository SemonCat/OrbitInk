#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// Which SD/embedded font families may serve as the UI font, and whether there is room to load one.
// Pure decisions over values the caller measured (no I/O, no allocation), host-tested in
// test/cp21_ux. The UX follows CrossPoint 2.1.0 (Display -> UI font, "Default" first, families that
// carry every UI size); the rendering is OrbitInk's: the chosen family renders UI text the
// built-in UI fonts cannot draw (CJK, hence all zh-TW UI text), and built-in Latin stays as it is.
namespace ui_font {

struct FamilyFacts {
  bool hasEveryUiSize = false;  // a .cpfont (or embedded) entry at every UI point size
  bool hasVector = false;       // a TTF/OTF/TTC file (X4C vector builds only)
};

// Offered in the picker: its .cpfont sizes cover the UI, or a vector file it can render at any
// size where vector fonts are compiled in. The PSRAM gate is checked when it is applied, not here,
// so the list does not change from one moment to the next.
constexpr bool offered(const FamilyFacts& f, const bool vectorBuild) {
  return f.hasEveryUiSize || (vectorBuild && f.hasVector);
}

// X3 has no PSRAM: a UI font is another resident .cpfont (interval tables of ~17 KB for the zh-TW
// subset, plus its glyph cache). Loading starts only with this much contiguous heap, and the font is
// kept only if this much heap is still free afterwards -- the 20 KB TLS block BookOrbit sync needs
// and the reader's own allocations come out of what is left. Same 50 KB floor as CrossPoint 2.1's
// loadUiCpfonts().
constexpr size_t MIN_LARGEST_BLOCK_BEFORE = 24 * 1024;
constexpr size_t MIN_FREE_AFTER = 50 * 1024;

constexpr bool roomToLoad(const size_t largestFreeBlock) { return largestFreeBlock >= MIN_LARGEST_BLOCK_BEFORE; }
constexpr bool roomAfterLoad(const size_t freeHeap) { return freeHeap >= MIN_FREE_AFTER; }

// How a requested UI family is served.
enum class Source : uint8_t {
  Default,     // no family requested: the reader family / embedded fallbacks as before
  ReaderFonts, // the requested family is the reader family: its UI sizes are already loaded
  OwnFonts,    // a separate family, loaded for the UI roles only
  Unavailable, // requested but absent, not offered, or not loadable now: default fonts, name kept
};

constexpr Source sourceFor(const bool requested, const bool found, const bool isOffered, const bool isReaderFamily) {
  if (!requested) return Source::Default;
  if (!found || !isOffered) return Source::Unavailable;
  return isReaderFamily ? Source::ReaderFonts : Source::OwnFonts;
}

// A UI family loaded on its own must be unloaded before the reader loads that same family: the
// same family name and point size give the same font id, so the reader's load would collide with
// the UI registration, fail, and clear the reader selection (the reader at a UI size: 14 pt on the
// zh-TW builds, 8/10/12 pt elsewhere). `readerFamily` is the family the reader will load (the stored
// name resolved through the embedded alias); `readerMayUseEmbedded`: the reader may read some size
// through the embedded family (a legacy zh-TW family on an embedded-font image). After the reader
// loads, applyUiFontImpl serves the UI from the reader's own fonts (Source::ReaderFonts).
inline bool uiFontYieldsToReader(const bool uiOwnsFallbacks, const char* uiFamily, const char* readerFamily,
                                 const bool readerMayUseEmbedded, const char* embeddedFamily) {
  if (!uiOwnsFallbacks || !uiFamily || !*uiFamily) return false;
  if (readerFamily && *readerFamily && std::strcmp(uiFamily, readerFamily) == 0) return true;
  return readerMayUseEmbedded && embeddedFamily && std::strcmp(uiFamily, embeddedFamily) == 0;
}

}  // namespace ui_font
