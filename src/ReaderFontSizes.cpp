#include "ReaderFontSizes.h"

#include <VectorFontSupport.h>

#if CROSSFADE_CUSTOM_ZH_TW && defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
#include <ZhTwHqFont.h>
#endif

#include <algorithm>
#include <cstring>
#include <iterator>

std::vector<uint8_t> readerFontPointSizes(const SdCardFontRegistry* registry, const char* sdFamilyName) {
  if (registry && sdFamilyName && sdFamilyName[0] != '\0') {
    // findFamilyOrEmbedded: a legacy zh-TW name whose files are gone is read through the embedded
    // family at its stored size, so its sizes are offered (and snapped to) unchanged.
    if (const auto* family = registry->findFamilyOrEmbedded(sdFamilyName)) {
#if CROSSFADE_CUSTOM_ZH_TW && defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
      // KaiPixel (the X4C HQ package, ZhTwHqFont.h) offers exactly its files, at most 28 pt, even
      // if a vector file was copied into its folder by hand.
      if (family->name == ZhTwHqFont::KAI_PIXEL_FAMILY) {
        auto sizes = family->availableSizes();
        sizes.erase(std::remove_if(sizes.begin(), sizes.end(),
                                   [](const uint8_t pt) { return pt > ZhTwHqFont::KAI_PIXEL_MAX_POINT_SIZE; }),
                    sizes.end());
        if (!sizes.empty()) return sizes;
      }
#endif
      // A vector family renders at any size while the PSRAM gate is open (X4C); its .cpfont sizes
      // are what it offers otherwise.
      if (family->hasVector() && vector_fonts::vectorFontsUsable()) {
        return {std::begin(VECTOR_READER_POINT_SIZES), std::end(VECTOR_READER_POINT_SIZES)};
      }
      auto sizes = family->availableSizes();
#if CROSSFADE_CUSTOM_ZH_TW
      // OrbitInkKaiHD: the X3 HQ package (ZhTwHqFont.h), whose 14 pt file serves the UI only.
      if (family->name == "GuanKiapTsingKhai" || family->name == "OrbitInkKai" || family->name == "OrbitInkKaiHD") {
        sizes.erase(std::remove_if(sizes.begin(), sizes.end(), [](const uint8_t pointSize) {
                      return pointSize < CUSTOM_ZH_TW_READER_MIN_POINT_SIZE ||
                             pointSize > CUSTOM_ZH_TW_READER_MAX_POINT_SIZE;
                    }),
                    sizes.end());
      }
#endif
      if (!sizes.empty()) return sizes;
    }
  }
  return {std::begin(BUILTIN_READER_POINT_SIZES), std::end(BUILTIN_READER_POINT_SIZES)};
}

uint8_t snapToNearestPointSize(const uint8_t* sizes, const size_t count, const uint8_t pt) {
  if (!sizes || count == 0) return pt;

  uint8_t best = sizes[0];
  uint8_t bestDelta = best > pt ? best - pt : pt - best;
  for (size_t i = 1; i < count; i++) {
    const uint8_t delta = sizes[i] > pt ? sizes[i] - pt : pt - sizes[i];
    // Strictly-less keeps the smaller size on a tie, since `sizes` is ascending.
    if (delta < bestDelta) {
      best = sizes[i];
      bestDelta = delta;
    }
  }
  return best;
}

uint8_t snapReaderPointSize(const SdCardFontRegistry* registry, const char* sdFamilyName, const uint8_t pt) {
  return snapToNearestPointSize(readerFontPointSizes(registry, sdFamilyName), pt);
}
