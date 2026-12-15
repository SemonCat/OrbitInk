#pragma once

#include <cstddef>
#include <cstdint>

// Board compatibility tag, the scheme CrossPoint 2.0.0 uses (src/network/FirmwareBoardTag.cpp):
// every image built for a board carries one literal "CROSSPOINT-BOARD-V1:<name>;". chip_id alone
// cannot tell ESP32-S3 boards apart (X4 Classic, X4 Pro, Sticky, PaperMono ... are all 0x0009), so
// on the X4C build esp_image::StreamingValidator additionally REQUIRES exactly this board's tag in
// a candidate image: any image tagged for another board, or carrying no tag at all, is refused on
// the SD, web-upload and OTA paths alike. An upstream CrossPoint x4c image carries the same tag and
// stays installable (the way back to stock CrossPoint). The X3 build compiles no tag and keeps its
// historic chip-only check.
//
// Pure byte scanning, no allocation; host-tested in test/firmware_update/BoardTagTest.cpp.
namespace board_tag {

inline constexpr char MAGIC[] = "CROSSPOINT-BOARD-V1:";
inline constexpr size_t MAGIC_LEN = sizeof(MAGIC) - 1;
inline constexpr size_t MAX_NAME = 24;

// Length of a board name terminated by NUL or ';' (runningBoard() points into the tag literal).
inline size_t nameLength(const char* name) {
  size_t n = 0;
  while (name && name[n] != '\0' && name[n] != ';') n++;
  return n;
}

class Scanner {
 public:
  // `expected`: the board name a compatible image must carry (e.g. "x4c" or "x4c;").
  explicit Scanner(const char* expected);

  void feed(const uint8_t* data, size_t len);

  // A well-formed tag naming a different board was seen.
  bool mismatch() const { return mismatchFound; }
  // At least one well-formed tag naming `expected` was seen.
  bool matched() const { return matchFound; }
  // Compatible: carries the expected tag and no conflicting one.
  bool compatible() const { return matchFound && !mismatchFound; }

 private:
  const char* expected;
  size_t expectedLen;
  size_t magicMatched = 0;
  bool capturing = false;
  char captured[MAX_NAME + 1] = {};
  size_t nameLen = 0;
  bool mismatchFound = false;
  bool matchFound = false;
};

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
// This image's own tag ("CROSSPOINT-BOARD-V1:x4c;"). runningBoard() parses the bare name OUT OF TAG
// at run time, and the image validator's default requirement is runningBoard(): that live reference
// is what keeps the literal in the linked image (`used` alone does not survive --gc-sections), so the
// next X4C image -- and upstream tooling -- can recognise this one. runningBoard() returns a
// pointer into TAG, i.e. "x4c;" (use nameLength()).
extern const char TAG[];
const char* runningBoard();
#endif

}  // namespace board_tag
