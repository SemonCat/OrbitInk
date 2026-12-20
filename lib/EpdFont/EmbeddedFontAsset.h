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

// The parsed, validated asset linked into the image; nullptr when none is linked or it failed
// validation (logged once). Either the full font (legacy embedded builds) or the UI subset.
const Asset* linkedAsset();

// A linked asset with fewer glyphs than this is the UI subset (Nightly images): it renders every
// fixed UI string, never book text. The full font has 16,313 glyphs.
inline constexpr uint32_t UI_SUBSET_MAX_GLYPHS = 3000;
inline bool isUiSubset(const Asset& asset) { return asset.glyphCount() < UI_SUBSET_MAX_GLYPHS; }

// The image links the UI subset: book text needs the full font from the SD card (attachedAsset()).
bool needsSdFont();

// The full font on the SD card, accelerated by the linked subset (EmbeddedFontSdAsset.h), once
// attached at boot; nullptr otherwise. Set by attachAsset(); never changes while fonts are loaded.
const Asset* attachedAsset();
void attachAsset(const Asset* asset);

// Book text (the reader family): the linked asset when it is the full font, else the attached SD
// font, else nullptr (a subset image without the SD font reads no book text with OrbitInk Kai).
const Asset* readerAsset();
// UI text (fallback roles, UI font): the attached SD font when there is one (book titles and
// authors get every glyph), else the linked asset (the subset covers every fixed UI string).
const Asset* uiAsset();

namespace test_hooks {
// Host tests only: stand in for the linked asset (nullptr restores the real one).
void overrideLinkedAsset(const Asset* asset);
}  // namespace test_hooks

}  // namespace embedded_font
