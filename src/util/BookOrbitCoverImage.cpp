#include "BookOrbitCoverImage.h"

#include <cstring>

namespace {
constexpr uint32_t MAX_WIDTH = 512;
constexpr uint32_t MAX_HEIGHT = 768;
// Bounds SD work on a malformed header (e.g. 256 KiB of 0xff fill) independently of the input
// cap. Seeks still skip large legitimate APPn segments without counting their bytes.
constexpr int MAX_HEADER_BYTE_READS = 512;
constexpr int MAX_HEADER_MARKERS = 128;

int readByte(HalFile& f, size_t& pos, int& budget) {
  uint8_t b = 0;
  if (--budget < 0 || f.read(&b, 1) != 1) return -1;
  ++pos;
  return b;
}
}  // namespace

bool bookOrbitCoverImageSupported(HalFile& f, bool& png, const bool allowProgressive) {
  uint8_t head[33] = {};
  png = false;
  if (!f.seek(0) || f.read(head, sizeof(head)) != sizeof(head)) return false;
  png = memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0;
  uint32_t width = 0, height = 0;
  if (png) {
    if (memcmp(head + 12, "IHDR", 4) != 0 || head[24] != 8 || head[28] != 0) return false;
    for (int i = 0; i < 4; ++i) {
      width = width * 256 + head[16 + i];
      height = height * 256 + head[20 + i];
    }
  } else {
    size_t pos = 2;
    const size_t size = f.size();
    int budget = MAX_HEADER_BYTE_READS;
    if (head[0] != 0xff || head[1] != 0xd8 || !f.seek(pos)) return false;
    for (int markers = 0; pos + 4 <= size; ++markers) {
      if (markers >= MAX_HEADER_MARKERS || readByte(f, pos, budget) != 0xff) return false;
      int marker = readByte(f, pos, budget);
      while (marker == 0xff) marker = readByte(f, pos, budget);
      if (marker < 0 || marker == 0xda || marker == 0xd9) return false;
      const int hi = readByte(f, pos, budget), lo = readByte(f, pos, budget);
      if (hi < 0 || lo < 0) return false;
      const size_t length = static_cast<size_t>(hi * 256 + lo);
      if (length < 2 || pos + length - 2 > size) return false;
      if (marker == 0xc0 || (allowProgressive && marker == 0xc2)) {
        uint8_t frame[6];
        if (length < 8 || f.read(frame, sizeof(frame)) != sizeof(frame) || frame[0] != 8) return false;
        height = frame[1] * 256 + frame[2];
        width = frame[3] * 256 + frame[4];
        // JPEGDEC renders a progressive file from its first (DC) scan alone, so a body cut short
        // after that scan would still decode as if complete. Require the end-of-image marker.
        uint8_t eoi[2] = {};
        if (marker == 0xc2 && (size < 4 || !f.seek(size - 2) || f.read(eoi, 2) != 2 || eoi[0] != 0xff ||
                               eoi[1] != 0xd9))
          return false;
        break;
      }
      if (marker >= 0xc1 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) return false;
      pos += length - 2;
      if (!f.seek(pos)) return false;
    }
  }
  return width > 0 && width <= MAX_WIDTH && height > 0 && height <= MAX_HEIGHT && f.seek(0);
}
