#pragma once

#include <cstdint>

#ifndef CROSSFADE_CUSTOM_ZH_TW
#define CROSSFADE_CUSTOM_ZH_TW 0
#endif

namespace CustomZhTwProfile {

inline constexpr char FONT_FAMILY[] = "GuanKiapTsingKhai";
inline constexpr uint8_t UI_POINT_SIZE = 14;
inline constexpr uint8_t READER_POINT_SIZE = 28;
// The X3's grayscale text pipeline re-renders every page twice and runs a
// second waveform. Keep it opt-in for this latency-focused private build.
inline constexpr bool DEFAULT_TEXT_ANTI_ALIASING = false;
// Idle prewarm runs from Activity::loop() on the same task that polls buttons.
// It cannot observe a new button edge until it returns, so on X3 it creates a
// visible input stall rather than useful background work. The render task's
// normal, cancellable page prewarm remains enabled.
inline constexpr bool IDLE_PAGE_PREWARM_ENABLED = CROSSFADE_CUSTOM_ZH_TW == 0;
// Where that main-loop path is off, the reader preloads the next page's glyphs on the render task
// instead (EpubReaderActivity::renderIdle(), IdlePrewarmPolicy.h): ~400 ms after a page is shown
// with no input, SD .cpfont glyphs and, on the X4C, TTF/OTF rasterizations. The main loop keeps
// polling; any input or render request stops it at its next check. Always on, no setting.
inline constexpr bool RENDER_TASK_PAGE_PREWARM_ENABLED = !IDLE_PAGE_PREWARM_ENABLED;

constexpr uint32_t sizeBit(const uint8_t pointSize) {
  return pointSize < 32 ? (uint32_t{1} << pointSize) : 0;
}

inline constexpr uint32_t REQUIRED_SIZE_MASK =
    sizeBit(UI_POINT_SIZE) | sizeBit(18) | sizeBit(20) | sizeBit(22) | sizeBit(24) | sizeBit(26) |
    sizeBit(READER_POINT_SIZE);

constexpr bool assetsComplete(const uint32_t availableSizeMask) {
  return (availableSizeMask & REQUIRED_SIZE_MASK) == REQUIRED_SIZE_MASK;
}

constexpr bool shouldApplyDefaults(const bool alreadyApplied, const uint32_t availableSizeMask) {
  return !alreadyApplied && assetsComplete(availableSizeMask);
}

// Embedded-font images (ORBITINK_EMBEDDED_ZH_TW_FONT): the profile's font when the card does not
// carry the complete package. The embedded typeface has its own name (the source reserves its
// names); FONT_FAMILY above names only real files on the card.
inline constexpr char EMBEDDED_FONT_FAMILY[] = "OrbitInkKai";

enum class ProfileFont : uint8_t { None, Sd, Embedded };

// Which font the one-time profile applies: the complete SD package when present (as before),
// else the embedded font when the image has one, else nothing (safe Latin UI, as before).
// `realSdMask`: sizes present as real .cpfont files.
constexpr ProfileFont profileFont(const bool alreadyApplied, const uint32_t realSdMask, const bool embeddedAvailable) {
  if (alreadyApplied) return ProfileFont::None;
  if (assetsComplete(realSdMask)) return ProfileFont::Sd;
  return embeddedAvailable ? ProfileFont::Embedded : ProfileFont::None;
}

// The embedded font the profile chose gives way, once, to a complete SD copy found later. A font
// the user picked is never replaced (the marker is only set by the profile itself).
constexpr bool shouldMoveToSdPackage(const bool fontProfileApplied, const bool embeddedChosenByProfile,
                                     const bool selectionIsEmbedded, const uint32_t realSdMask) {
  return fontProfileApplied && embeddedChosenByProfile && selectionIsEmbedded && assetsComplete(realSdMask);
}

// A settings file written by an embedded-font image can reach an image without the embedded font
// (the standard zh-TW image, or the embedded one built without its asset). The stored
// EMBEDDED_FONT_FAMILY then names nothing: left alone, the selection is cleared while the
// language stays ZH_TW, the profile counts as applied, and the built-in Latin fonts draw the UI
// as missing glyphs on every boot -- also after the SD package is restored.
struct EmbeddedSelectionRecovery {
  bool recover;          // drop the selection and the profile's embedded marker
  bool reapplyProfile;   // zhTwCustomProfileApplied = 0: a complete, loadable package re-applies it
  bool switchToEnglish;  // the Latin UI stays readable until then
};

// `selectionIsEmbedded`: the stored family is EMBEDDED_FONT_FAMILY. `familyOnCard`: a real SD
// family of that name exists (kept and loaded as usual). Only a ZH_TW UI is changed: any other
// language was the user's own choice and the built-in fonts render it, so the profile stays done
// and never switches that user back to Chinese.
constexpr EmbeddedSelectionRecovery embeddedSelectionRecovery(const bool imageHasEmbeddedFont,
                                                              const bool selectionIsEmbedded,
                                                              const bool familyOnCard, const bool languageIsZhTw) {
  const bool recover = !imageHasEmbeddedFont && selectionIsEmbedded && !familyOnCard;
  return {recover, recover && languageIsZhTw, recover && languageIsZhTw};
}

constexpr bool shouldApplyPerformanceDefaults(const bool fontProfileApplied,
                                              const bool performanceProfileApplied) {
  return fontProfileApplied && !performanceProfileApplied;
}

// The BookOrbit-first Home (UI theme BOOKORBIT) is applied once, after the zh-TW font profile is
// known-good, so it never lands on a device that would still render tofu. A later user theme
// choice is preserved.
constexpr bool shouldApplyHomeDefaults(const bool fontProfileApplied, const bool homeProfileApplied) {
  return fontProfileApplied && !homeProfileApplied;
}

// Journal (文藝刊物) migration, independent of and after the Home migration above. It moves only the
// product default -- theme BOOKORBIT, which the Home migration set -- to JOURNAL, and leaves any
// other saved theme alone. The marker is recorded whenever the font profile is known-good, so a
// later deliberate choice of BOOKORBIT is never migrated again. Themes are passed as raw
// persisted values (BOOKORBIT = 6, JOURNAL = 7 in CrossPointSettings::UI_THEME).
inline constexpr uint8_t THEME_BOOKORBIT = 6;
inline constexpr uint8_t THEME_JOURNAL = 7;

struct JournalMigration {
  bool markApplied;  // persist zhTwJournalProfileApplied = 1
  uint8_t theme;     // resulting uiTheme
};

constexpr JournalMigration journalMigration(const bool fontProfileApplied, const bool journalProfileApplied,
                                            const uint8_t currentTheme) {
  if (!fontProfileApplied || journalProfileApplied) return {false, currentTheme};
  return {true, currentTheme == THEME_BOOKORBIT ? THEME_JOURNAL : currentTheme};
}

// X4C embedded-font reader quality (2-bit OrbitInk Kai with the X4C one-pass text AA). The zh-TW
// profile's reader settings were made for the X3 and its SD package: 28 pt -- a 1.33x upscale of
// the embedded 44 px master to 58 px, about 7.5 characters on a portrait X4C line -- with text AA
// off and the font's own 1.0 em line advance. On the X4C the embedded font reads best near its
// master size: 20 pt (41.7 px, a slight area downscale, about 10.5 characters per line), text AA on
// (gray coverage on every stroke edge), and the 1.35x line spacing so CJK lines get leading.
//
// Applied once, after the font, latency, Home and Journal profiles, to fresh installs and existing
// devices alike -- but only to settings still exactly at the old defaults: the profile chose the
// embedded font, it is still the reader font, 28 pt, AA off, Normal spacing. Any other value is a
// user choice: the step is then recorded as done and nothing changes. Never reapplied. X3 and
// images without the embedded font never run it (and never record it, so a later embedded image
// still can).
inline constexpr uint8_t X4C_EMBEDDED_READER_POINT_SIZE = 20;
inline constexpr uint8_t LINE_SPACING_NORMAL = 2;      // reader_line_spacing::DEFAULT_INDEX
inline constexpr uint8_t X4C_EMBEDDED_LINE_SPACING = 5;  // reader_line_spacing VERY_WIDE (1.35x)

struct ReaderLook {
  uint8_t pointSize;
  uint8_t lineSpacing;
  uint8_t textAntiAliasing;
};

struct X4cReaderMigration {
  bool markApplied;  // persist zhTwX4cReaderProfileApplied = 1
  bool change;       // write `look` (and reload the reader font)
  ReaderLook look;
};

constexpr X4cReaderMigration x4cEmbeddedReaderMigration(const bool x4cImage, const bool imageHasEmbeddedFont,
                                                        const bool fontProfileApplied, const bool migrationApplied,
                                                        const bool embeddedChosenByProfile,
                                                        const bool selectionIsEmbedded, const ReaderLook current) {
  if (!x4cImage || !imageHasEmbeddedFont || !fontProfileApplied || migrationApplied) return {false, false, current};
  const bool untouched = embeddedChosenByProfile && selectionIsEmbedded && current.pointSize == READER_POINT_SIZE &&
                         current.lineSpacing == LINE_SPACING_NORMAL &&
                         current.textAntiAliasing == (DEFAULT_TEXT_ANTI_ALIASING ? 1 : 0);
  if (!untouched) return {true, false, current};
  return {true, true, ReaderLook{X4C_EMBEDDED_READER_POINT_SIZE, X4C_EMBEDDED_LINE_SPACING, 1}};
}

}  // namespace CustomZhTwProfile
