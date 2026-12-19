#pragma once

#include <HalStorage.h>

#include <cstdint>

class Print;

class PngToBmpConverter {
  // panelLevels: null for the legacy 2-bit tuning, else see pngFileToPanelBmpStream().
  static bool pngFileToBmpStreamInternal(HalFile& pngFile, Print& bmpOut, int targetWidth, int targetHeight,
                                         bool oneBit, bool crop = true, const uint8_t* panelLevels = nullptr);

 public:
  static bool pngFileToBmpStream(HalFile& pngFile, Print& bmpOut, bool crop = true);
  // Same as JpegToBmpConverter::jpegFileToPanelBmpStream(): native 2-bit palette, Atkinson-dithered
  // to the panel's gray levels. Unfiltered EPUB sleep covers only.
  static bool pngFileToPanelBmpStream(HalFile& pngFile, Print& bmpOut, int targetWidth, int targetHeight, bool crop,
                                      const uint8_t panelLevels[4]);
  static bool pngFileToBmpStreamWithSize(HalFile& pngFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
  // crop=true (default, existing callers): scales to COVER the target box, overflowing
  // whichever dimension doesn't match the source aspect ratio -- the caller is expected to
  // crop/clip at draw time. crop=false: scales to fit WITHIN the box (letterbox), so the
  // output BMP's own dimensions never exceed targetMaxWidth/targetMaxHeight.
  static bool pngFileTo1BitBmpStreamWithSize(HalFile& pngFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight,
                                             bool crop = true);
};
