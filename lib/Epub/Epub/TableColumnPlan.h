#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

// Column widths of a grid table, decided once per table from its first grid row and reused by
// every later row with the same column count, so the columns stay aligned down the table.
//
// Rows are streamed one at a time (the whole table is never buffered), so the first row is the
// only content known when the widths must be fixed. Usually it is the header row, which names
// the columns. Widths follow its content the way a browser's automatic table layout does, within
// bounds that keep one odd header from starving the others:
//   - Everything fits: each column gets its content width plus an equal share of what is left.
//   - Otherwise: each column's content width is clamped to [half, double] the equal share, and
//     the clamped widths are scaled to the full table width.
namespace table_column_plan {

// widths[i] receives column i's width in px (padding included). The widths sum to exactly
// tableWidth; the last column takes the rounding remainder. natural[i] is the unwrapped content
// width of the first row's cell i, padding included.
inline void plan(const uint16_t* natural, const size_t count, const uint16_t tableWidth, uint16_t* widths) {
  if (count == 0) return;
  const uint32_t share = tableWidth / count;
  uint32_t naturalSum = 0;
  for (size_t i = 0; i < count; ++i) naturalSum += natural[i];

  uint32_t assigned = 0;
  if (naturalSum <= tableWidth) {
    const uint32_t extra = (tableWidth - naturalSum) / count;
    for (size_t i = 0; i < count; ++i) {
      widths[i] = static_cast<uint16_t>(natural[i] + extra);
      assigned += widths[i];
    }
  } else {
    const uint32_t lo = std::max<uint32_t>(1, share / 2);
    const uint32_t hi = std::max<uint32_t>(lo, share * 2);
    uint32_t clampedSum = 0;
    for (size_t i = 0; i < count; ++i) clampedSum += std::clamp<uint32_t>(natural[i], lo, hi);
    for (size_t i = 0; i < count; ++i) {
      const uint32_t c = std::clamp<uint32_t>(natural[i], lo, hi);
      widths[i] = static_cast<uint16_t>(static_cast<uint64_t>(c) * tableWidth / clampedSum);
      assigned += widths[i];
    }
  }
  if (assigned < tableWidth) widths[count - 1] = static_cast<uint16_t>(widths[count - 1] + (tableWidth - assigned));
}

// Left edge of logical column `column` in a row laid out right to left or left to right.
inline uint16_t columnX(const uint16_t* widths, const size_t count, const size_t column, const bool rtl) {
  uint32_t x = 0;
  if (rtl) {
    for (size_t k = column + 1; k < count; ++k) x += widths[k];
  } else {
    for (size_t k = 0; k < column; ++k) x += widths[k];
  }
  return static_cast<uint16_t>(x);
}

}  // namespace table_column_plan
