#pragma once

#include <cstddef>
#include <cstdint>

// One face of a TrueType/OpenType collection (.ttc/.otc) presented as a one-face collection.
//
// The pinned FreeInkFont SDK opens face index 0 only, and it is read-only here. A collection's
// header is 'ttcf', version, numFonts and then numFonts big-endian offsets to each face's table
// directory; every table offset inside a face is absolute in the file. Rewriting just numFonts to
// 1 and the first offset to the chosen face's offset therefore makes face 0 BE the chosen face,
// with every other byte read straight from the file. Pure byte logic, so host tests run it.
namespace ttc_face_view {

constexpr uint32_t TAG_TTCF = 0x74746366u;  // 'ttcf'
constexpr uint32_t MAX_FACES = 64;          // more is not a font collection anyone ships

inline uint32_t readBe32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

// Face count of a collection from its first 12 bytes, 0 when this is not a usable collection
// (a plain .ttf/.otf, a truncated file, or an implausible count).
inline uint32_t faceCount(const uint8_t* head, const size_t len) {
  if (len < 12 || readBe32(head) != TAG_TTCF) return 0;
  const uint32_t n = readBe32(head + 8);
  return n >= 1 && n <= MAX_FACES ? n : 0;
}

struct View {
  bool active = false;    // false: pass every byte through (not a collection, or face 0 asked)
  uint32_t faceOffset = 0;  // the chosen face's table-directory offset

  // Rewrite the bytes of [offset, offset + count) just read from the file into `buf`.
  void patch(const unsigned long offset, uint8_t* buf, const unsigned long count) const {
    if (!active || count == 0 || offset >= 16) return;
    const uint8_t replaced[8] = {0,
                                 0,
                                 0,
                                 1,  // numFonts = 1
                                 static_cast<uint8_t>(faceOffset >> 24),
                                 static_cast<uint8_t>(faceOffset >> 16),
                                 static_cast<uint8_t>(faceOffset >> 8),
                                 static_cast<uint8_t>(faceOffset)};
    for (unsigned long i = 0; i < count; ++i) {
      const unsigned long at = offset + i;
      if (at >= 16) break;
      if (at >= 8) buf[i] = replaced[at - 8];
    }
  }
};

// The view for face `index` of a collection whose header begins with `head` (at least
// 12 + 4 * (index + 1) bytes). Inactive for index 0, a plain font, or an out-of-range index.
inline View select(const uint8_t* head, const size_t len, const uint32_t index) {
  View v;
  const uint32_t n = faceCount(head, len);
  if (n == 0 || index == 0 || index >= n || len < 12 + 4 * (static_cast<size_t>(index) + 1)) return v;
  v.active = true;
  v.faceOffset = readBe32(head + 12 + 4 * index);
  return v;
}

// Script preference for a face's family name, higher is better: Traditional Chinese first (the
// device's language), then Hong Kong, then any other CJK face. Case-sensitive tokens as the
// Noto/Source Han collections name them ("Noto Serif CJK TC", "Source Han Sans HC", ...).
inline int zhTwPreference(const char* family) {
  if (family == nullptr) return 0;
  auto contains = [family](const char* token) {
    for (const char* p = family; *p; ++p) {
      const char* a = p;
      const char* b = token;
      while (*a && *b && *a == *b) {
        ++a;
        ++b;
      }
      if (*b == '\0' && (*a == '\0' || *a == ' ')) return true;
    }
    return false;
  };
  if (contains(" TC") || contains(" TW")) return 3;
  if (contains(" HK") || contains(" HC")) return 2;
  if (contains(" SC") || contains(" JP") || contains(" KR") || contains(" CN")) return 1;
  return 0;
}

}  // namespace ttc_face_view
