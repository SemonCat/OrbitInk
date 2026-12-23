#pragma once

#include <HalStorage.h>

#include <cstdint>

class Print;
class ZipFile;

class JpegToBmpConverter {
  // panelLevels: null for the legacy 2-bit tuning, else see jpegFileToPanelBmpStream().
  // contrastTone (1-bit only): see jpegFileToContrastBmpStream().
  static bool jpegFileToBmpStreamInternal(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop = true, const uint8_t* panelLevels = nullptr,
                                          bool contrastTone = false);

 public:
  static bool jpegFileToBmpStream(HalFile& jpegFile, Print& bmpOut, bool crop = true);
  // 2-bit BMP with the native 0/85/170/255 palette, scaled to the target box like
  // jpegFileToBmpStream(), and Atkinson-dithered to the panel's gray levels (black, dark, light,
  // white; see AtkinsonDitherer). Invalid levels fall back to even spacing. Unfiltered EPUB sleep
  // covers only.
  static bool jpegFileToPanelBmpStream(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                       bool crop, const uint8_t panelLevels[4]);
  // 1-bit BMP (palette black, white), scaled to the target box like jpegFileToBmpStream(), with the
  // X3 Contrast tone (CONTRAST_TONE) and serpentine Floyd-Steinberg error diffusion
  // (ContrastDitherer). The X3 EPUB sleep cover under the Contrast filters only.
  static bool jpegFileToContrastBmpStream(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool crop);
  // Convert with custom target size (for thumbnails)
  static bool jpegFileToBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
  // Convert to 1-bit BMP (black and white only, no grays) for fast home screen rendering.
  // crop=true (default, existing callers): scales to COVER the target box, overflowing
  // whichever dimension doesn't match the source aspect ratio -- the caller is expected to
  // crop/clip at draw time. crop=false: scales to fit WITHIN the box (letterbox), so the
  // output BMP's own dimensions never exceed targetMaxWidth/targetMaxHeight and a caller
  // that draws it at that exact box size needs no further scaling.
  static bool jpegFileTo1BitBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight,
                                              bool crop = true);
};
