#pragma once

#include <cstdint>
#include <cstring>
#include <new>

struct BmpHeader;

// Helper functions
uint8_t quantize(int gray, int x, int y);
uint8_t quantizeSimple(int gray);
uint8_t quantize1bit(int gray, int x, int y);
int adjustPixel(int gray);

// Panel gray levels: how light the four 2-bit image levels (black, dark, light, white) look on the
// panel, 0 = black to 255 = white. Only the panel-aware sleep cover uses them; the BMP still stores
// level indices 0..3 under the native 0/85/170/255 palette.
constexpr uint8_t EVEN_PANEL_GRAY_LEVELS[4] = {0, 85, 170, 255};

// Midpoint quantization needs strictly increasing levels.
inline bool panelGrayLevelsValid(const uint8_t levels[4]) {
  return levels && levels[0] < levels[1] && levels[1] < levels[2] && levels[2] < levels[3];
}

// Copies valid levels, otherwise the even fallback.
inline void sanitizePanelGrayLevels(const uint8_t in[4], uint8_t out[4]) {
  const uint8_t* src = panelGrayLevelsValid(in) ? in : EVEN_PANEL_GRAY_LEVELS;
  for (int i = 0; i < 4; ++i) out[i] = src[i];
}

// Nearest panel level, split at the midpoints of adjacent levels. A value exactly on a midpoint
// takes the lighter level. levelValue receives that level's actual lightness.
inline uint8_t quantizeToPanelLevel(const int value, const uint8_t levels[4], int& levelValue) {
  uint8_t level = 0;
  while (level < 3 && value * 2 >= levels[level] + levels[level + 1]) ++level;
  levelValue = levels[level];
  return level;
}

// --- X3 "Contrast" sleep cover tone ----------------------------------------------------------------
// The X3 EPUB sleep cover under the Contrast filter (and its inverted variant) is a black-and-white
// image, as before, but built from the cover's grays instead of collapsing every gray to black. A
// gentle, fixed tone curve: input at or below CONTRAST_BLACK_POINT is solid black and at or above
// CONTRAST_WHITE_POINT solid white (the endpoints the filter promises), the range between is
// stretched linearly and blended halfway with a smoothstep S-curve, so midtones gain contrast while
// a dark gray still maps to a dark (not black) level. Monotonic; 128 stays 128. A rendering choice,
// not a measured panel calibration.
constexpr int CONTRAST_BLACK_POINT = 24;
constexpr int CONTRAST_WHITE_POINT = 232;

constexpr uint8_t contrastToneLevel(const int gray) {
  constexpr int ONE = 4096;
  int t = (gray - CONTRAST_BLACK_POINT) * ONE / (CONTRAST_WHITE_POINT - CONTRAST_BLACK_POINT);
  if (t < 0) t = 0;
  if (t > ONE) t = ONE;
  const long long smooth = static_cast<long long>(t) * t * (3LL * ONE - 2LL * t) / (static_cast<long long>(ONE) * ONE);
  const long long blended = (t + smooth) / 2;
  return static_cast<uint8_t>((blended * 255 + ONE / 2) / ONE);
}

struct ContrastToneTable {
  uint8_t level[256] = {};
  constexpr ContrastToneTable() {
    for (int i = 0; i < 256; ++i) level[i] = contrastToneLevel(i);
  }
};
inline constexpr ContrastToneTable CONTRAST_TONE{};

// 1-bit Floyd-Steinberg error diffusion for that cover, serpentine (alternate rows run right to
// left) and with the full error carried, so even a deep shadow keeps a proportional density of
// white dots (Atkinson's 75% carry turns every flat value below roughly 70 solid black). The caller
// buffers one row of grays (setPixel), then finishRow() applies CONTRAST_TONE, dithers the row and
// packs it MSB first, 1 = white, the 1-bit BMP palette order. RAM: one byte and two int16 error
// slots per column (about 3 KiB for a 528-pixel row); no other allocation.
class ContrastDitherer {
 public:
  explicit ContrastDitherer(const int width)
      : width(width > 0 ? width : 0),
        grays(new (std::nothrow) uint8_t[this->width + 1]()),
        errorRow(new (std::nothrow) int16_t[this->width + 2]()),
        nextErrorRow(new (std::nothrow) int16_t[this->width + 2]()) {}
  ~ContrastDitherer() {
    delete[] grays;
    delete[] errorRow;
    delete[] nextErrorRow;
  }
  ContrastDitherer(const ContrastDitherer&) = delete;
  ContrastDitherer& operator=(const ContrastDitherer&) = delete;

  bool ok() const { return grays && errorRow && nextErrorRow; }
  void setPixel(const int x, const uint8_t gray) {
    if (x >= 0 && x < width) grays[x] = gray;
  }

  // `packed` holds at least (width + 7) / 8 bytes, zeroed by the caller (black).
  void finishRow(uint8_t* packed) {
    const bool reverse = (row & 1) != 0;
    for (int i = 0; i < width; ++i) {
      const int x = reverse ? width - 1 - i : i;
      int value = CONTRAST_TONE.level[grays[x]] + errorRow[x + 1];
      if (value < 0) value = 0;
      if (value > 255) value = 255;
      const bool white = value >= 128;
      const int error = value - (white ? 255 : 0);
      if (white) packed[x / 8] |= static_cast<uint8_t>(0x80u >> (x % 8));
      const int ahead = reverse ? x : x + 2;   // the next pixel on this row
      const int behind = reverse ? x + 2 : x;  // the pixel below and back
      errorRow[ahead] = static_cast<int16_t>(errorRow[ahead] + error * 7 / 16);
      nextErrorRow[behind] = static_cast<int16_t>(nextErrorRow[behind] + error * 3 / 16);
      nextErrorRow[x + 1] = static_cast<int16_t>(nextErrorRow[x + 1] + error * 5 / 16);
      nextErrorRow[ahead] = static_cast<int16_t>(nextErrorRow[ahead] + error / 16);
    }
    int16_t* swap = errorRow;
    errorRow = nextErrorRow;
    nextErrorRow = swap;
    memset(nextErrorRow, 0, (width + 2) * sizeof(int16_t));
    ++row;
  }

 private:
  int width;
  uint8_t* grays;
  int16_t* errorRow;
  int16_t* nextErrorRow;
  uint32_t row = 0;
};

enum class BmpRowOrder { BottomUp, TopDown };

// Populates a 1-bit BMP header in the provided memory.
void createBmpHeader(BmpHeader* bmpHeader, int width, int height, BmpRowOrder rowOrder);

// 1-bit Atkinson dithering - better quality than noise dithering for thumbnails
// Error distribution pattern (same as 2-bit but quantizes to 2 levels):
//     X  1/8 1/8
// 1/8 1/8 1/8
//     1/8
class Atkinson1BitDitherer {
 public:
  explicit Atkinson1BitDitherer(int width) : width(width) {
    errorRow0 = new int16_t[width + 4]();  // Current row
    errorRow1 = new int16_t[width + 4]();  // Next row
    errorRow2 = new int16_t[width + 4]();  // Row after next
  }

  ~Atkinson1BitDitherer() {
    delete[] errorRow0;
    delete[] errorRow1;
    delete[] errorRow2;
  }

  // EXPLICITLY DELETE THE COPY CONSTRUCTOR
  Atkinson1BitDitherer(const Atkinson1BitDitherer& other) = delete;

  // EXPLICITLY DELETE THE COPY ASSIGNMENT OPERATOR
  Atkinson1BitDitherer& operator=(const Atkinson1BitDitherer& other) = delete;

  uint8_t processPixel(int gray, int x) {
    // Apply brightness/contrast/gamma adjustments
    gray = adjustPixel(gray);

    // Add accumulated error
    int adjusted = gray + errorRow0[x + 2];
    if (adjusted < 0) adjusted = 0;
    if (adjusted > 255) adjusted = 255;

    // Quantize to 2 levels (1-bit): 0 = black, 1 = white
    uint8_t quantized;
    int quantizedValue;
    if (adjusted < 128) {
      quantized = 0;
      quantizedValue = 0;
    } else {
      quantized = 1;
      quantizedValue = 255;
    }

    // Calculate error (only distribute 6/8 = 75%)
    int error = (adjusted - quantizedValue) >> 3;  // error/8

    // Distribute 1/8 to each of 6 neighbors
    errorRow0[x + 3] += error;  // Right
    errorRow0[x + 4] += error;  // Right+1
    errorRow1[x + 1] += error;  // Bottom-left
    errorRow1[x + 2] += error;  // Bottom
    errorRow1[x + 3] += error;  // Bottom-right
    errorRow2[x + 2] += error;  // Two rows down

    return quantized;
  }

  void nextRow() {
    int16_t* temp = errorRow0;
    errorRow0 = errorRow1;
    errorRow1 = errorRow2;
    errorRow2 = temp;
    memset(errorRow2, 0, (width + 4) * sizeof(int16_t));
  }

  void reset() {
    memset(errorRow0, 0, (width + 4) * sizeof(int16_t));
    memset(errorRow1, 0, (width + 4) * sizeof(int16_t));
    memset(errorRow2, 0, (width + 4) * sizeof(int16_t));
  }

 private:
  int width;
  int16_t* errorRow0;
  int16_t* errorRow1;
  int16_t* errorRow2;
};

// Atkinson dithering - distributes only 6/8 (75%) of error for cleaner results
// Error distribution pattern:
//     X  1/8 1/8
// 1/8 1/8 1/8
//     1/8
// Less error buildup = fewer artifacts than Floyd-Steinberg
class AtkinsonDitherer {
 public:
  explicit AtkinsonDitherer(int width) : width(width) {
    errorRow0 = new int16_t[width + 4]();  // Current row
    errorRow1 = new int16_t[width + 4]();  // Next row
    errorRow2 = new int16_t[width + 4]();  // Row after next
  }

  // Panel-aware: quantizes to these panel gray levels (sanitized, see sanitizePanelGrayLevels) at
  // their midpoints and diffuses the error against the chosen level's actual lightness.
  AtkinsonDitherer(int width, const uint8_t levels[4]) : AtkinsonDitherer(width) {
    usePanelLevels = true;
    sanitizePanelGrayLevels(levels, panelLevels);
  }

  ~AtkinsonDitherer() {
    delete[] errorRow0;
    delete[] errorRow1;
    delete[] errorRow2;
  }
  // **1. EXPLICITLY DELETE THE COPY CONSTRUCTOR**
  AtkinsonDitherer(const AtkinsonDitherer& other) = delete;

  // **2. EXPLICITLY DELETE THE COPY ASSIGNMENT OPERATOR**
  AtkinsonDitherer& operator=(const AtkinsonDitherer& other) = delete;

  uint8_t processPixel(int gray, int x) {
    // Add accumulated error
    int adjusted = gray + errorRow0[x + 2];
    if (adjusted < 0) adjusted = 0;
    if (adjusted > 255) adjusted = 255;

    // Quantize to 4 levels
    uint8_t quantized;
    int quantizedValue;
    if (usePanelLevels) {
      quantized = quantizeToPanelLevel(adjusted, panelLevels, quantizedValue);
    } else if (false) {  // original thresholds
      if (adjusted < 43) {
        quantized = 0;
        quantizedValue = 0;
      } else if (adjusted < 128) {
        quantized = 1;
        quantizedValue = 85;
      } else if (adjusted < 213) {
        quantized = 2;
        quantizedValue = 170;
      } else {
        quantized = 3;
        quantizedValue = 255;
      }
    } else {  // fine-tuned to X4 eink display
      if (adjusted < 30) {
        quantized = 0;
        quantizedValue = 15;
      } else if (adjusted < 50) {
        quantized = 1;
        quantizedValue = 30;
      } else if (adjusted < 140) {
        quantized = 2;
        quantizedValue = 80;
      } else {
        quantized = 3;
        quantizedValue = 210;
      }
    }

    // Calculate error (only distribute 6/8 = 75%)
    int error = (adjusted - quantizedValue) >> 3;  // error/8

    // Distribute 1/8 to each of 6 neighbors
    errorRow0[x + 3] += error;  // Right
    errorRow0[x + 4] += error;  // Right+1
    errorRow1[x + 1] += error;  // Bottom-left
    errorRow1[x + 2] += error;  // Bottom
    errorRow1[x + 3] += error;  // Bottom-right
    errorRow2[x + 2] += error;  // Two rows down

    return quantized;
  }

  void nextRow() {
    int16_t* temp = errorRow0;
    errorRow0 = errorRow1;
    errorRow1 = errorRow2;
    errorRow2 = temp;
    memset(errorRow2, 0, (width + 4) * sizeof(int16_t));
  }

  void reset() {
    memset(errorRow0, 0, (width + 4) * sizeof(int16_t));
    memset(errorRow1, 0, (width + 4) * sizeof(int16_t));
    memset(errorRow2, 0, (width + 4) * sizeof(int16_t));
  }

 private:
  int width;
  int16_t* errorRow0;
  int16_t* errorRow1;
  int16_t* errorRow2;
  bool usePanelLevels = false;
  uint8_t panelLevels[4] = {0, 85, 170, 255};
};

// Floyd-Steinberg error diffusion dithering with serpentine scanning
// Serpentine scanning alternates direction each row to reduce "worm" artifacts
// Error distribution pattern (left-to-right):
//       X   7/16
// 3/16 5/16 1/16
// Error distribution pattern (right-to-left, mirrored):
// 1/16 5/16 3/16
//      7/16  X
class FloydSteinbergDitherer {
 public:
  explicit FloydSteinbergDitherer(int width) : width(width), rowCount(0) {
    errorCurRow = new int16_t[width + 2]();  // +2 for boundary handling
    errorNextRow = new int16_t[width + 2]();
  }

  ~FloydSteinbergDitherer() {
    delete[] errorCurRow;
    delete[] errorNextRow;
  }

  // **1. EXPLICITLY DELETE THE COPY CONSTRUCTOR**
  FloydSteinbergDitherer(const FloydSteinbergDitherer& other) = delete;

  // **2. EXPLICITLY DELETE THE COPY ASSIGNMENT OPERATOR**
  FloydSteinbergDitherer& operator=(const FloydSteinbergDitherer& other) = delete;

  // Process a single pixel and return quantized 2-bit value
  // x is the logical x position (0 to width-1), direction handled internally
  uint8_t processPixel(int gray, int x) {
    // Add accumulated error to this pixel
    int adjusted = gray + errorCurRow[x + 1];

    // Clamp to valid range
    if (adjusted < 0) adjusted = 0;
    if (adjusted > 255) adjusted = 255;

    // Quantize to 4 levels (0, 85, 170, 255)
    uint8_t quantized;
    int quantizedValue;
    if (false) {  // original thresholds
      if (adjusted < 43) {
        quantized = 0;
        quantizedValue = 0;
      } else if (adjusted < 128) {
        quantized = 1;
        quantizedValue = 85;
      } else if (adjusted < 213) {
        quantized = 2;
        quantizedValue = 170;
      } else {
        quantized = 3;
        quantizedValue = 255;
      }
    } else {  // fine-tuned to X4 eink display
      if (adjusted < 30) {
        quantized = 0;
        quantizedValue = 15;
      } else if (adjusted < 50) {
        quantized = 1;
        quantizedValue = 30;
      } else if (adjusted < 140) {
        quantized = 2;
        quantizedValue = 80;
      } else {
        quantized = 3;
        quantizedValue = 210;
      }
    }

    // Calculate error
    int error = adjusted - quantizedValue;

    // Distribute error to neighbors (serpentine: direction-aware)
    if (!isReverseRow()) {
      // Left to right: standard distribution
      // Right: 7/16
      errorCurRow[x + 2] += (error * 7) >> 4;
      // Bottom-left: 3/16
      errorNextRow[x] += (error * 3) >> 4;
      // Bottom: 5/16
      errorNextRow[x + 1] += (error * 5) >> 4;
      // Bottom-right: 1/16
      errorNextRow[x + 2] += (error) >> 4;
    } else {
      // Right to left: mirrored distribution
      // Left: 7/16
      errorCurRow[x] += (error * 7) >> 4;
      // Bottom-right: 3/16
      errorNextRow[x + 2] += (error * 3) >> 4;
      // Bottom: 5/16
      errorNextRow[x + 1] += (error * 5) >> 4;
      // Bottom-left: 1/16
      errorNextRow[x] += (error) >> 4;
    }

    return quantized;
  }

  // Call at the end of each row to swap buffers
  void nextRow() {
    // Swap buffers
    int16_t* temp = errorCurRow;
    errorCurRow = errorNextRow;
    errorNextRow = temp;
    // Clear the next row buffer
    memset(errorNextRow, 0, (width + 2) * sizeof(int16_t));
    rowCount++;
  }

  // Check if current row should be processed in reverse
  bool isReverseRow() const { return (rowCount & 1) != 0; }

  // Reset for a new image or MCU block
  void reset() {
    memset(errorCurRow, 0, (width + 2) * sizeof(int16_t));
    memset(errorNextRow, 0, (width + 2) * sizeof(int16_t));
    rowCount = 0;
  }

 private:
  int width;
  int rowCount;
  int16_t* errorCurRow;
  int16_t* errorNextRow;
};
