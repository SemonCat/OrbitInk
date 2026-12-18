#pragma once

// Source-size gate for JpegToBmpConverter, header-only so the host tests run the production rule
// (test/cover_thumbs).
namespace jpeg_limits {

constexpr int MAX_IMAGE_WIDTH = 2048;
constexpr int MAX_IMAGE_HEIGHT = 3072;
// JPEGDEC decodes a progressive stream on its 1/8 grid. With an output box (thumbnails, covers)
// every buffer is then sized by that grid or by the box, never by the source, so a progressive
// source may be twice the baseline cap (decode grid <= 512x768). High-resolution progressive EPUB
// covers (e.g. 2400x3600) were rejected only by the full-size check. Baseline streams, and any
// decode without an output box (full size), keep the original cap.
constexpr int PROGRESSIVE_SCALED_FACTOR = 2;

inline bool sourceSupported(const int width, const int height, const bool progressive, const bool scaledOutput) {
  if (width <= 0 || height <= 0) return false;
  const int factor = progressive && scaledOutput ? PROGRESSIVE_SCALED_FACTOR : 1;
  return width <= MAX_IMAGE_WIDTH * factor && height <= MAX_IMAGE_HEIGHT * factor;
}

}  // namespace jpeg_limits
