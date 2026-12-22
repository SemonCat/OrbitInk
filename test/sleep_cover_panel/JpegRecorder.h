#pragma once

#include <cstdint>

// The JPEG converter recorder SleepCoverPanelTest.cpp defines (JPEGDEC is not a host dependency),
// shared with SleepCoverFrameTest.cpp.
struct JpegCall {
  int calls = 0;          // jpegFileToPanelBmpStream()
  int contrastCalls = 0;  // jpegFileToContrastBmpStream()
  int width = 0;
  int height = 0;
  bool crop = false;
  uint8_t levels[4] = {};
  bool result = true;
};
extern JpegCall jpeg;
