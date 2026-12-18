#pragma once

// One definition of "visible text offset", shared by the page builder (ChapterHtmlSlimParser,
// driven by Expat) and the bounded XPath tokenizer used for sync (ChapterXPathResolverInternal.h).
// Layout, upload and download must agree on this unit or a position saved on one layout lands on
// different text on another, so neither side may count on its own.
//
// Unit: zero-based count of Unicode code points of character data inside <body>, outside the
// non-visible elements below. Entities count as their decoded code points; whitespace counts as
// written (no collapsing); XML line-end normalisation applies ("\r\n" and a lone "\r" are one code
// point, as Expat reports them). CDATA content counts; comments and processing instructions do
// not. Attribute values never count.
//
// Anything that changes what is counted must bump RULE_VERSION together with the section cache
// version and the sync position cache version, so stored offsets are never reinterpreted.
//
// Adapted from CrossPoint Reader 2.0.0 lib/Epub/Epub/VisibleTextUtils.h (#3923, MIT).

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace visibletext {

constexpr uint8_t RULE_VERSION = 1;

// Marks a page whose LUT entry has no text of its own (image/rule-only). The stored offset is the
// previous page's, so lookups stay monotone; outgoing sync must not anchor at it.
constexpr uint32_t NO_TEXT_FLAG = 0x80000000u;
constexpr uint32_t OFFSET_MASK = 0x7FFFFFFFu;
constexpr uint32_t UNKNOWN_OFFSET = 0xFFFFFFFFu;

inline const char* localName(const char* name) {
  if (!name) return "";
  const char* colon = std::strrchr(name, ':');
  return colon ? colon + 1 : name;
}

inline bool equalsIgnoreCase(const char* a, const char* lowerB) {
  for (; *a && *lowerB; ++a, ++lowerB) {
    const char c = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + ('a' - 'A')) : *a;
    if (c != *lowerB) return false;
  }
  return *a == '\0' && *lowerB == '\0';
}

inline bool equalsIgnoreCaseBoth(const char* a, const char* b) {
  for (; *a && *b; ++a, ++b) {
    const char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + ('a' - 'A')) : *a;
    const char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + ('a' - 'A')) : *b;
    if (ca != cb) return false;
  }
  return *a == '\0' && *b == '\0';
}

inline bool isNonVisibleElement(const char* rawName) {
  const char* name = localName(rawName);
  return equalsIgnoreCase(name, "head") || equalsIgnoreCase(name, "style") || equalsIgnoreCase(name, "script") ||
         equalsIgnoreCase(name, "title") || equalsIgnoreCase(name, "rp");
}

inline bool isBody(const char* rawName) { return equalsIgnoreCase(localName(rawName), "body"); }

inline bool isUtf8Lead(uint8_t byte) { return (byte & 0xC0) != 0x80; }

// Only these four are whitespace for anchoring purposes (crengine's IsEmptySpace()).
inline bool isAnchorWhitespace(uint32_t cp) { return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r'; }

// Element-state half of the rule: whether character data at the current position is counted.
// Feed every start/end tag in document order (including ones the caller otherwise skips).
class Tracker {
 public:
  void onStart(const char* name) {
    if (!insideBody_) {
      if (isBody(name)) {
        insideBody_ = true;
        bodyDepth_ = depth_;
      }
      depth_++;
      return;
    }
    if (nonVisibleDepth_ > 0 || isNonVisibleElement(name)) nonVisibleDepth_++;
    depth_++;
  }

  void onEnd(const char* name) {
    if (depth_ > 0) depth_--;
    if (!insideBody_) return;
    if (depth_ == bodyDepth_ && isBody(name)) {
      insideBody_ = false;
      nonVisibleDepth_ = 0;
      return;
    }
    if (nonVisibleDepth_ > 0) nonVisibleDepth_--;
  }

  bool counting() const { return insideBody_ && nonVisibleDepth_ == 0; }
  bool insideBody() const { return insideBody_; }

 private:
  bool insideBody_ = false;
  int bodyDepth_ = -1;
  int depth_ = 0;
  uint16_t nonVisibleDepth_ = 0;
};

// Code points in an already-decoded UTF-8 run (what Expat hands to character-data handlers).
inline uint32_t countCodepoints(const char* data, size_t len) {
  uint32_t n = 0;
  for (size_t i = 0; i < len; ++i) {
    if (isUtf8Lead(static_cast<uint8_t>(data[i]))) n++;
  }
  return n;
}

// Section's LUT lookup rule, fed one page entry at a time in page order: the last page whose start
// is <= target. Among equal starts the first page that has text wins (a leading full-page image
// carries start 0 flagged; the text at offset 0 is on the next page), else the first of them.
// feed() returns true once an entry starts past the target (the answer is final).
struct PagePicker {
  explicit PagePicker(const uint32_t target) : target(target) {}
  bool feed(const uint32_t entry, const uint16_t page) {
    const uint32_t start = entry & OFFSET_MASK;
    if (start > target) return true;
    const bool hasText = (entry & NO_TEXT_FLAG) == 0;
    if (!found || start > bestStart || (start == bestStart && hasText && !bestHasText)) {
      found = true;
      best = page;
      bestStart = start;
      bestHasText = hasText;
    }
    return false;
  }
  uint32_t target;
  bool found = false;
  uint16_t best = 0;
  uint32_t bestStart = 0;
  bool bestHasText = false;
};

}  // namespace visibletext
