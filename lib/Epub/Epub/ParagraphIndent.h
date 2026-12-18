#pragma once

#include <cstdint>

// First-line paragraph indentation, as a pure policy the layout engine asks per paragraph.
//
// The indent is a horizontal offset of the first line only. It never inserts characters into the
// paragraph, so visible-text offsets (progress positions, bookmarks, XPointer character offsets)
// are identical in every mode; only line breaks and therefore page boundaries move.
//
// Modes are persisted by value in crossfade-settings.json ("paragraphIndent") -- append only.
namespace paragraph_indent {

enum Mode : uint8_t {
  // The behavior every release before this setting had: CSS text-indent when the book sets one
  // (dropped when extra paragraph spacing is on), else three spaces when paragraphs are not
  // separated by extra spacing. A settings file without the key loads as this mode.
  BOOK = 0,
  NONE = 1,
  ONE_EM = 2,
  TWO_EM = 3,
  MODE_COUNT
};

struct Inputs {
  uint8_t mode = BOOK;
  bool firstLine = true;       // the line being laid out starts the paragraph
  bool naturalAlign = true;    // justified or start-aligned; centered/end-aligned text is never indented
  bool suppressed = false;     // block that must not take a paragraph indent (table cells)
  bool cssDefined = false;     // the book set text-indent on this block
  int16_t cssIndent = 0;       // that value, in px
  bool extraParagraphSpacing = false;
  int spaceWidth = 0;          // px of one regular space in the paragraph font
  int emWidth = 0;             // px of one full-width character (U+3000) in the paragraph font
};

// One em when the font measures U+3000; four spaces (about one em in Latin faces) when it does not.
constexpr int effectiveEm(const int emWidth, const int spaceWidth) {
  return emWidth > spaceWidth && emWidth > 0 ? emWidth : spaceWidth * 4;
}

constexpr int resolve(const Inputs& in) {
  if (!in.firstLine || !in.naturalAlign) return 0;
  // A negative text-indent is a hanging indent (lists, poetry, glossaries): structure, not
  // decoration. Every mode keeps it.
  if (in.cssDefined && in.cssIndent < 0) return in.cssIndent;
  if (in.suppressed) return 0;
  switch (in.mode) {
    case NONE:
      return 0;
    case ONE_EM:
      return effectiveEm(in.emWidth, in.spaceWidth);
    case TWO_EM:
      return 2 * effectiveEm(in.emWidth, in.spaceWidth);
    case BOOK:
    default:
      if (in.cssDefined) return in.extraParagraphSpacing ? 0 : in.cssIndent;
      return in.extraParagraphSpacing ? 0 : in.spaceWidth * 3;
  }
}

constexpr bool needsEmWidth(const uint8_t mode) { return mode == ONE_EM || mode == TWO_EM; }

}  // namespace paragraph_indent
