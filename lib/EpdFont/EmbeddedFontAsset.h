#pragma once

// The embedded zh-TW font asset ("OrbitInk Kai", EmbeddedFontFormat.h), linked into a firmware or
// simulator image only when the build defines ORBITINK_EMBEDDED_ZH_TW_FONT=1 and
// ORBITINK_EMBEDDED_ZH_TW_FONT_PATH (scripts/embedded_font_build.py sets both from the
// ORBITINK_EMBEDDED_ZH_TW_FONT_ASSET environment variable). The asset is generated privately and
// never committed; every other build compiles this to "no embedded font".

#include <cstddef>
#include <cstdint>

#include "EmbeddedFontFormat.h"

#ifndef ORBITINK_EMBEDDED_ZH_TW_FONT
#define ORBITINK_EMBEDDED_ZH_TW_FONT 0
#endif

namespace embedded_font {

// Family id of the embedded typeface. Deliberately not the source font's name: the source reserves
// "原俠" and "GuanKiap" (SIL OFL 1.1 Reserved Font Names), so its modified, embedded rendition
// carries its own name. See licenses/OrbitInkKai-OFL.txt.
inline constexpr char FAMILY_NAME[] = "OrbitInkKai";
inline constexpr char DISPLAY_NAME[] = "OrbitInk Kai";
// The zh-TW package's SD family. Only real files on the card carry this name; a stored setting
// naming it stays readable through the embedded font (SdCardFontRegistry::findFamilyOrEmbedded).
inline constexpr char LEGACY_SD_FAMILY[] = "GuanKiapTsingKhai";
// Point sizes the embedded family offers (the zh-TW package's .cpfont sizes; 14 serves the UI).
inline constexpr uint8_t POINT_SIZES[] = {14, 18, 20, 22, 24, 26, 28};

// The parsed, validated asset; nullptr when none is linked or it failed validation (logged once).
const Asset* linkedAsset();

}  // namespace embedded_font
