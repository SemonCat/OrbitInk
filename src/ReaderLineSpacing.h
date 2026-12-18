#pragma once

#include <cstddef>
#include <cstdint>

// Seven reader line spacings, persisted by index under "readerLineSpacing" (append only).
//
// Index 1..4 are exactly the four spacings every earlier release offered (Tight, Normal, Wide,
// Extra Wide, stored 0..3 under "lineSpacing"): a migrated file keeps its multiplier bit for bit,
// so its layout and its section caches stay what they were. Index 0 is one step tighter, 5 and 6
// two steps wider. The multiplier scales the font's own line advance, as before; it never touches
// the text, so character offsets are the same at every spacing and only page breaks move.
namespace reader_line_spacing {

inline constexpr uint8_t COUNT = 7;
inline constexpr uint8_t DEFAULT_INDEX = 2;  // "Normal", the old default (legacy 1)

// Built-in serif and every SD-card family (the neutral Bookerly-like values).
inline constexpr float SERIF_MULTIPLIERS[COUNT] = {0.90f, 0.95f, 1.0f, 1.1f, 1.2f, 1.35f, 1.5f};
// Built-in sans: its line advance is taller, so each step sits a little lower.
inline constexpr float SANS_MULTIPLIERS[COUNT] = {0.85f, 0.90f, 0.95f, 1.0f, 1.05f, 1.15f, 1.25f};

constexpr uint8_t clampIndex(const unsigned index) {
  return index < COUNT ? static_cast<uint8_t>(index) : DEFAULT_INDEX;
}

constexpr float multiplier(const unsigned index, const bool builtinSans) {
  return builtinSans ? SANS_MULTIPLIERS[clampIndex(index)] : SERIF_MULTIPLIERS[clampIndex(index)];
}

// Old four-option value (0..3) -> new index. Out-of-range legacy values fall back to Normal,
// as the old loader's clamp did.
constexpr uint8_t fromLegacy(const unsigned legacy) {
  return legacy < 4 ? static_cast<uint8_t>(legacy + 1) : DEFAULT_INDEX;
}

// New index -> the nearest old option, written alongside so an older firmware reading this file
// keeps a close spacing instead of resetting it.
constexpr uint8_t toLegacy(const unsigned index) {
  const uint8_t i = clampIndex(index);
  if (i == 0) return 0;
  if (i >= 5) return 3;
  return static_cast<uint8_t>(i - 1);
}

}  // namespace reader_line_spacing
