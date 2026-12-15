#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

// Bounded-RAM ordering for the BookOrbit SD indexes (downloaded books and the catalog snapshot).
//
// The shape follows CrossPoint 2.0.0's library index (lib/LibraryIndex/LibraryBuilder.cpp, MIT):
// one fixed-size sort element per book holding a short folded key prefix plus a 16-bit record
// ordinal, sorted once with a fallible allocation and persisted as an ordinal permutation, so
// nothing proportional to the library stays resident while browsing. This is an independent
// implementation for OrbitInk's BookOrbit records; no CrossPoint code is copied.
//
// Keys compare as raw bytes. ASCII letters fold to lower case, leading spaces and ASCII
// punctuation are skipped, and other UTF-8 (CJK included) keeps code point order, which UTF-8
// byte order preserves. An empty value sorts after every non-empty one.
namespace BookOrbitRank {

constexpr size_t KEY_BYTES = 12;
constexpr uint16_t NO_ORDINAL = 0xFFFF;

struct SortKey {
  uint8_t key[KEY_BYTES];
  uint16_t ordinal;
};
static_assert(sizeof(SortKey) == 14, "one sort element per book: keep it small");

inline bool keyLess(const SortKey& a, const SortKey& b) {
  const int c = memcmp(a.key, b.key, KEY_BYTES);
  return c != 0 ? c < 0 : a.ordinal < b.ordinal;  // stable: ties keep record order
}

inline char foldAscii(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

inline bool isSkippedLead(const unsigned char c) {
  return c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '(' || c == '[' || c == '.' || c == '-' || c == '_';
}

// Folds `text` into `out[0, len)`. Returns false (and fills 0xFF) for an empty/blank value.
inline bool foldInto(const std::string& text, uint8_t* out, const size_t len) {
  size_t i = 0;
  while (i < text.size() && isSkippedLead(static_cast<unsigned char>(text[i]))) i++;
  if (i >= text.size()) {
    memset(out, 0xFF, len);
    return false;
  }
  memset(out, 0, len);
  for (size_t o = 0; o < len && i < text.size(); ++i, ++o) out[o] = static_cast<uint8_t>(foldAscii(text[i]));
  return true;
}

inline void textKey(const std::string& text, SortKey& k) { foldInto(text, k.key, KEY_BYTES); }

// Series name (8 folded bytes) then the series position as a big-endian fixed-point number
// (hundredths), so "2" sorts before "10" and "2.5" between 2 and 3. A missing or non-numeric
// position sorts last within its series; a book without a series sorts after every series.
inline uint32_t seriesPosition(const std::string& index) {
  if (index.empty()) return 0xFFFFFFFFu;
  uint64_t whole = 0;
  size_t i = 0;
  for (; i < index.size() && index[i] >= '0' && index[i] <= '9'; ++i) {
    whole = whole * 10 + static_cast<uint64_t>(index[i] - '0');
    if (whole > 40000000ull) return 0xFFFFFFFEu;
  }
  if (i == 0) return 0xFFFFFFFEu;
  uint64_t frac = 0;
  if (i < index.size() && index[i] == '.') {
    ++i;
    int digits = 0;
    for (; i < index.size() && index[i] >= '0' && index[i] <= '9'; ++i) {
      if (digits < 2) frac = frac * 10 + static_cast<uint64_t>(index[i] - '0');
      digits++;
    }
    if (digits == 1) frac *= 10;
  }
  if (i != index.size()) return 0xFFFFFFFEu;
  return static_cast<uint32_t>(whole * 100 + frac);
}

inline void seriesKey(const std::string& series, const std::string& index, SortKey& k) {
  if (!foldInto(series, k.key, 8)) {
    memset(k.key, 0xFF, KEY_BYTES);
    return;
  }
  const uint32_t pos = seriesPosition(index);
  k.key[8] = static_cast<uint8_t>(pos >> 24);
  k.key[9] = static_cast<uint8_t>(pos >> 16);
  k.key[10] = static_cast<uint8_t>(pos >> 8);
  k.key[11] = static_cast<uint8_t>(pos);
}

// Newest first: the complement of the time, big-endian.
inline void newestFirstKey(const uint32_t seconds, SortKey& k) {
  memset(k.key, 0, KEY_BYTES);
  const uint32_t inv = ~seconds;
  k.key[0] = static_cast<uint8_t>(inv >> 24);
  k.key[1] = static_cast<uint8_t>(inv >> 16);
  k.key[2] = static_cast<uint8_t>(inv >> 8);
  k.key[3] = static_cast<uint8_t>(inv);
}

inline void sortKeys(SortKey* keys, const size_t n) { std::sort(keys, keys + n, keyLess); }

// Case-insensitive (ASCII) substring test used by offline search. The on-device keyboard is
// QWERTY-English, so queries are Latin titles, authors, series names or ISBN-like digits.
inline bool containsFolded(const std::string& haystack, const std::string& needle) {
  if (needle.empty()) return true;
  if (needle.size() > haystack.size()) return false;
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    size_t j = 0;
    while (j < needle.size() && foldAscii(haystack[i + j]) == foldAscii(needle[j])) j++;
    if (j == needle.size()) return true;
  }
  return false;
}

// 64-bit FNV-1a, for in-RAM duplicate detection and on-SD lookup keys (never an identity proof:
// every hit is confirmed against the full record).
inline uint64_t fnv64(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (const unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}
inline uint32_t fnv32(const std::string& s) {
  const uint64_t h = fnv64(s);
  return static_cast<uint32_t>(h ^ (h >> 32));
}

}  // namespace BookOrbitRank
