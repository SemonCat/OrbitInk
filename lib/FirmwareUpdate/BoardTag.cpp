#include "BoardTag.h"

#include <cstring>

// Scanner logic follows CrossPoint 2.0.0 src/network/FirmwareBoardTag.cpp (MIT), extended to
// remember a positive match so a missing tag can be refused, not only a conflicting one.
namespace board_tag {

Scanner::Scanner(const char* expected) : expected(expected), expectedLen(nameLength(expected)) {}

void Scanner::feed(const uint8_t* data, const size_t len) {
  for (size_t i = 0; i < len; i++) {
    const char c = static_cast<char>(data[i]);
    if (capturing) {
      if (c == ';') {
        capturing = false;
        captured[nameLen] = '\0';
        if (nameLen == 0) continue;
        if (nameLen == expectedLen && memcmp(captured, expected, nameLen) == 0) {
          matchFound = true;
        } else {
          mismatchFound = true;
        }
      } else if (nameLen < MAX_NAME && c > 0x20 && c < 0x7F) {
        captured[nameLen++] = c;
      } else {
        // Overlong or non-printable: a chance byte collision (or the bare magic literal itself),
        // not a real tag.
        capturing = false;
      }
      continue;
    }
    // The magic's first character does not recur inside it, so a one-byte lookback is exact.
    if (c == MAGIC[magicMatched]) {
      if (++magicMatched == MAGIC_LEN) {
        magicMatched = 0;
        capturing = true;
        nameLen = 0;
      }
    } else {
      magicMatched = (c == MAGIC[0]) ? 1 : 0;
    }
  }
}

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
const char TAG[] = "CROSSPOINT-BOARD-V1:x4c;";

// A pointer INTO TAG (";"-terminated name). Taking TAG's address from reachable code is what keeps
// the literal through --gc-sections; no copy, no mutable state, safe from any task.
const char* runningBoard() { return TAG + MAGIC_LEN; }
#endif

}  // namespace board_tag
