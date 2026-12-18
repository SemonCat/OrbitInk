#pragma once
#include <Epub/ReaderRenderSpec.h>
struct CrossPointSettings {
  enum { PORTRAIT, LANDSCAPE_CW, INVERTED, LANDSCAPE_CCW };
  uint8_t orientation = PORTRAIT;
  uint8_t screenMargin = 10;
  uint8_t embeddedStyle = 1;
  // "When positions differ" (src/CrossPointSettings.h): Jump ahead, Stay behind by default.
  uint8_t bookOrbitWhenAhead = 0;
  uint8_t bookOrbitWhenBehind = 2;
  ReaderRenderSpec readerRenderSpec(uint16_t w, uint16_t h) {
    ReaderRenderSpec spec;
    spec.viewportWidth = w;
    spec.viewportHeight = h;
    return spec;
  }
};
inline CrossPointSettings SETTINGS;
