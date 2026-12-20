#include "SdCardFontSystem.h"

#include <Arduino.h>
#include <EmbeddedEpdFont.h>
#include <EmbeddedFontAsset.h>
#include <SdFontPsram.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>

#include <cstring>
#include <iterator>

#include "CrossPointSettings.h"
#include "CustomZhTwProfile.h"
#include "ZhTwBaseFont.h"
#include "ReaderFontSizes.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/UiFontPolicy.h"
#include "util/ZhTwBaseFontSetup.h"
#include "util/ZhTwHqFontInstaller.h"

#if CROSSPOINT_VECTOR_FONTS
#include <TtfEpdFont.h>
#include <VectorFontSource.h>
#include <esp_heap_caps.h>
#endif

namespace {

// Point the reader font size at a size the given family actually ships, and
// persist the change so the settings UI and the loaded font never disagree.
// Guarded by the value-change check: a no-op snap must not write SPIFFS.
void snapFontPointSizeTo(const uint8_t availablePointSize) {
  if (availablePointSize == 0 || availablePointSize == SETTINGS.fontPointSize) return;
  LOG_DBG("SDFS", "Font size %u unavailable, snapping to %u", SETTINGS.fontPointSize, availablePointSize);
  SETTINGS.fontPointSize = availablePointSize;
  SETTINGS.saveToFile();
}

// Built-in UI fonts and their physical point sizes (at 150 DPI, matching the
// SD-font converter). Each is paired with a same-size SD fallback so CJK UI
// text matches the surrounding Latin. See SdCardFontSystem::setupUiFallbacks.
struct UiFontSize {
  int fontId;
  uint8_t pointSize;
};
#if CROSSFADE_CUSTOM_ZH_TW
// X3 zh-TW custom profile: all three builtin UI roles (small/author lines,
// list rows, book-cover titles/headers) get a CJK fallback -- never trade
// away UI coverage -- but they all point at the SAME loaded 14pt SD font,
// not three separately-loaded sizes. SdCardFontManager::loadFamilyExtraSize()
// dedupes by point size (see its "Reuse an already-loaded font of the same
// size" comment): the first of these three calls loads the file once, the
// second and third find it already in `loaded_` and return the same fontId
// for free, so setFallbackFont() ends up mapping SMALL_FONT_ID, UI_10_FONT_ID,
// and UI_12_FONT_ID all to that one instance. This is a deliberate,
// evidence-driven choice, not the graduated 8/10/12->10/12/14 plan originally
// sketched for this profile -- see the RAM rationale below and the
// static_assert enforcing it stays this way.
//
// RAM rationale (measured against the real corpus + the real
// GuanKiapTsingKhai font, see dist/x3-zh-tw/charset-stats.json and
// implementation-report.md): the font's own Han-block coverage is fragmented
// enough that the corpus-driven interval manifest cannot be merged below
// ~2,779 intervals per resident style without either dropping a required
// codepoint or having fontconvert_sdcard.py's own rasterizer silently
// re-split the interval anyway (SdCardFont.cpp's MAX_INTERVALS is a hard
// load-reject, not a soft target). At 6 bytes/interval that is ~16.7KB PER
// simultaneously-resident style. Three separately-sized fallbacks (10/12/14)
// would keep 4 styles resident by default (reader@28 + 3 fallback sizes,
// none matching 28) = ~66.7KB, exceeding the X3 framebuffer's own
// 52,272-byte footprint on a device with no PSRAM and no free-heap
// measurement to validate against. Sharing one size across all three roles
// keeps full glyph coverage while capping the worst case at 2 resident
// styles (~33.3KB, ~64% of the framebuffer) -- the RAM saving comes from
// sharing, not from dropping coverage. Revisit the shared size (or add a
// second one) once a real X3's free-heap headroom is measured -- see
// implementation-report.md's open questions.
//
// Trade-off this DOES keep, by choice, not oversight: small/author-line and
// list-row CJK text renders at the same (larger) 14pt fallback as titles,
// not at a size visually matched to their normally-smaller built-in Latin
// counterparts. That's a real visual mismatch in a fixed-height row sized
// for 8pt/10pt Latin text, not audited call-site-by-call-site here (only the
// two LyraCarouselTheme sites that already assumed a title-sized fallback
// were fixed to use the text-aware getLineHeight/getFontAscenderSize
// overloads -- see GfxRenderer.h). Full glyph coverage was the non-negotiable
// requirement; matching every role's line-height assumption was not asked
// for and is flagged as a follow-up, not silently declared solved.
constexpr UiFontSize kUiFontSizes[] = {
    {SMALL_FONT_ID, 14},
    {UI_10_FONT_ID, 14},
    {UI_12_FONT_ID, 14},
};
static_assert(kUiFontSizes[0].pointSize == kUiFontSizes[1].pointSize &&
                  kUiFontSizes[1].pointSize == kUiFontSizes[2].pointSize,
              "X3 zh-TW custom profile: all three builtin UI roles must share one SD fallback "
              "point size (see the RAM rationale above) -- if you're deliberately splitting them "
              "back into separate sizes, update the RAM accounting in the comment above and in "
              "implementation-report.md first, this assert is the tripwire for that decision.");
#else
constexpr UiFontSize kUiFontSizes[] = {
    {SMALL_FONT_ID, 8},
    {UI_10_FONT_ID, 10},
    {UI_12_FONT_ID, 12},
};
#endif

// True if `pointSize` is one of the sizes setupUiFallbacks() loads additively. When the reader
// font is at such a size, SdCardFontManager::loadFamilyExtraSize() has deduped it against the
// reader font, so the two roles share one LoadedFont -- see reloadReaderSize()'s preconditions.
bool isUiFallbackPointSize(const uint8_t pointSize) {
  for (const auto& ui : kUiFontSizes) {
    if (ui.pointSize == pointSize) return true;
  }
  return false;
}

// The HQ family the installer applied (zhTwHqFontAuto) is not on the card or does not load. An
// applied X4C KaiPixel that replaced the managed KaiVector goes back to KaiVector while that family
// is on the card (ZhTwHqFont::pixelRevert); otherwise embedded images read with OrbitInk Kai again,
// as the profile's managed default, instead of clearing to a built-in font without Chinese. True
// when the selection changed (call again if the new one does not load either: KaiVector then
// reverts to the embedded font).
bool revertHqFont(const SdCardFontRegistry& registry) {
#if !CROSSFADE_CUSTOM_ZH_TW
  (void)registry;
  return false;
#else
  // Any HQ family of this board, current or legacy, whatever PSRAM does this boot.
  const auto applied = zh_tw_hq_font::appliedPackage(SETTINGS.sdFontFamilyName);
  const bool selectionIsHq = applied != zh_tw_hq_font::AppliedHq::None;
  if (applied == zh_tw_hq_font::AppliedHq::KaiPixel) {
    const char* legacy = zh_tw_hq_font::legacyFamily();
    const auto step = ZhTwHqFont::pixelRevert(
        SETTINGS.zhTwHqFontAuto != 0, true, /*pixelLoads=*/false, SETTINGS.zhTwHqFontReplacedLegacy != 0,
        legacy != nullptr && registry.findFamily(legacy) != nullptr, embedded_font::linkedAsset() != nullptr);
    if (step == ZhTwHqFont::PixelRevert::None) return false;
    if (step == ZhTwHqFont::PixelRevert::ToLegacyHq) {
      LOG_ERR("SDFS", "HQ font %s unavailable; reading with %s again", SETTINGS.sdFontFamilyName, legacy);
      snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", legacy);
      SETTINGS.zhTwHqFontReplacedLegacy = 0;  // still managed (zhTwHqFontAuto stays 1)
      SETTINGS.saveToFile();
      return true;
    }
  } else if (!ZhTwHqFont::shouldRevertToEmbedded(SETTINGS.zhTwHqFontAuto != 0, selectionIsHq, /*hqLoads=*/false,
                                                 embedded_font::linkedAsset() != nullptr)) {
    return false;
  }
  LOG_ERR("SDFS", "HQ font %s unavailable; reading with %s again", SETTINGS.sdFontFamilyName,
          CustomZhTwProfile::EMBEDDED_FONT_FAMILY);
  snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", CustomZhTwProfile::EMBEDDED_FONT_FAMILY);
  SETTINGS.zhTwHqFontAuto = 0;
  SETTINGS.zhTwHqFontReplacedLegacy = 0;
  SETTINGS.zhTwEmbeddedFontAuto = 1;
  SETTINGS.saveToFile();
  return true;
#endif
}

#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C && CROSSPOINT_VECTOR_FONTS
// PSRAM for SD .cpfont data (SdFontPsram.h): lookup tables above SdCardFont::MAX_INTERVALS and the
// cross-page glyph caches. Installed only when PSRAM is present this boot.
void* psramAlloc(const size_t bytes) { return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void psramFree(void* block) { heap_caps_free(block); }
size_t psramLargestFreeBlock() { return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM); }
constexpr font_psram::Allocator kFontPsram{&psramAlloc, &psramFree, &psramLargestFreeBlock};
#endif

}  // namespace

#if CROSSPOINT_VECTOR_FONTS
namespace {
// Stable, non-zero renderer id for a vector family at a size; `role` separates the reader face
// from a UI face of the same size. Never collides with a .cpfont id in practice (different seed).
int computeVectorFontId(const std::string& familyName, const uint8_t pointSize, const char role) {
  uint32_t hash = 0x811C9DC5u ^ 0x54544600u;  // "TTF"
  for (const char c : familyName) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 16777619u;
  }
  hash ^= static_cast<uint8_t>(role);
  hash *= 16777619u;
  hash ^= pointSize;
  hash *= 16777619u;
  const int id = static_cast<int>(hash & 0x7FFFFFFF);
  return id != 0 ? id : 1;
}
// Reader face: a whole CJK chapter's working set stays cached (PSRAM only).
constexpr size_t VECTOR_READER_CACHE_BYTES = 1024 * 1024;
constexpr uint16_t VECTOR_READER_MAX_GLYPHS = 4096;
constexpr size_t VECTOR_UI_CACHE_BYTES = 128 * 1024;
constexpr uint16_t VECTOR_UI_MAX_GLYPHS = 768;
}  // namespace
#endif

SdCardFontSystem::SdCardFontSystem() = default;
SdCardFontSystem::~SdCardFontSystem() = default;

static_assert(sizeof(CustomZhTwProfile::EMBEDDED_FONT_FAMILY) == sizeof(embedded_font::FAMILY_NAME) &&
                  sizeof(CustomZhTwProfile::FONT_FAMILY) == sizeof(embedded_font::LEGACY_SD_FAMILY),
              "CustomZhTwProfile and EmbeddedFontAsset.h must name the same families");

void SdCardFontSystem::begin(GfxRenderer& renderer) {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C && CROSSPOINT_VECTOR_FONTS
  // Before any font loads. Without PSRAM nothing is installed: large tables do not load and no
  // glyph cache is kept, exactly as on the X3.
  if (psramFound() && heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) {
    font_psram::install(&kFontPsram);
    LOG_INF("SDFS", "PSRAM for .cpfont tables and glyph caches (largest block %u)",
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
  }
#endif
#if CROSSFADE_CUSTOM_ZH_TW
  // UI-subset images: recover, check and attach the basic Chinese font from the card before any
  // font loads (book text reads with it; without it the selection waits, the UI uses the subset).
  zh_tw_base_font::prepareAtBoot();
#endif
  registry_.discover();
  ++discoveries_;
  noteUiFontIntent();

  // Register this system as the SD font ID resolver in settings.
  // Uses a static trampoline since CrossPointSettings stores a plain function pointer.
  SETTINGS.sdFontIdResolver = [](void* ctx, const char* familyName, uint8_t pointSize) -> int {
    return static_cast<SdCardFontSystem*>(ctx)->resolveFontId(familyName, pointSize);
  };
  SETTINGS.sdFontResolverCtx = this;

  bool profileAlreadyLoaded = false;

#if CROSSFADE_CUSTOM_ZH_TW
  // Settings survive an upgrade from upstream, so compile-time member
  // initializers are not enough. Apply the private profile exactly once, and
  // only after every packaged size is visible on SD. This keeps a missing or
  // partially-copied font folder from switching the UI to a language the
  // built-in Latin fonts cannot render.
  // Settings from an embedded-font image on an image without the font: see
  // CustomZhTwProfile::embeddedSelectionRecovery. Runs before the profile below, which then
  // re-applies itself from a complete package whose resident sizes load (tryProfile), and otherwise
  // leaves the English UI in place and tries again next boot. An embedded image reflashed later
  // re-applies the embedded font the same way.
  {
    const auto recovery = CustomZhTwProfile::embeddedSelectionRecovery(
        embedded_font::linkedAsset() != nullptr,
        std::strcmp(SETTINGS.sdFontFamilyName, CustomZhTwProfile::EMBEDDED_FONT_FAMILY) == 0,
        registry_.findFamily(CustomZhTwProfile::EMBEDDED_FONT_FAMILY) != nullptr,
        SETTINGS.language == static_cast<uint8_t>(Language::ZH_TW));
    if (recovery.recover) {
      SETTINGS.zhTwEmbeddedFontAuto = 0;
      if (recovery.reapplyProfile) SETTINGS.zhTwCustomProfileApplied = 0;
      if (recovery.switchToEnglish) {
        SETTINGS.language = static_cast<uint8_t>(Language::EN);
        I18N.setLanguage(Language::EN);
      }
      SETTINGS.clearSdFontFamily();  // built-in reader size; saves
      LOG_ERR("SDFS", "Embedded font %s is not in this image; %s", CustomZhTwProfile::EMBEDDED_FONT_FAMILY,
              recovery.reapplyProfile ? "English UI until the zh-TW SD package loads" : "using the built-in font");
    }
  }

  // Sizes counted from real files only: the embedded entries a partial package is topped up with
  // (SdCardFontRegistry::addEmbeddedFamilies) never make it "complete".
  const auto* customFamily = registry_.findFamily(CustomZhTwProfile::FONT_FAMILY);
  const uint32_t availableSizeMask = customFamily ? customFamily->realSizeMask() : 0;
  const auto* embeddedFamily = embedded_font::linkedAsset() != nullptr
                                   ? registry_.findFamily(CustomZhTwProfile::EMBEDDED_FONT_FAMILY)
                                   : nullptr;
  const auto profileFont = CustomZhTwProfile::profileFont(SETTINGS.zhTwCustomProfileApplied != 0, availableSizeMask,
                                                          embeddedFamily != nullptr);
  auto appliedFont = profileFont;
  if (profileFont != CustomZhTwProfile::ProfileFont::None) {
    // File names alone are not enough: prove the two resident fonts parse and
    // allocate before persisting a language that depends on them. A truncated
    // package therefore remains in the safe Latin UI instead of booting into
    // tofu and marking the migration complete forever -- unless the image embeds
    // the font, which then applies the profile instead (the files stay as they are,
    // and replace it once they load: shouldMoveToSdPackage below).
    const auto tryProfile = [&](const SdCardFontFamilyInfo* candidate) {
      if (candidate == nullptr) return false;
      // A UI-subset image without the basic Chinese font on the card: the subset renders the whole
      // UI (ensureEmbeddedUiFallbacks below), so the profile applies; book text waits for the font
      // (the selection is kept, see keepsSelectionOnFailure).
      if (candidate == embeddedFamily && embedded_font::readerAsset() == nullptr) {
        return embedded_font::uiAsset() != nullptr;
      }
      const bool readerLoaded = manager_.loadFamily(*candidate, renderer, CustomZhTwProfile::READER_POINT_SIZE);
      const int uiFontId =
          readerLoaded ? manager_.loadFamilyExtraSize(*candidate, renderer, CustomZhTwProfile::UI_POINT_SIZE) : 0;
      if (readerLoaded && uiFontId != 0) return true;
      manager_.unloadAll(renderer);
      return false;
    };
    const auto* family = profileFont == CustomZhTwProfile::ProfileFont::Sd ? customFamily : embeddedFamily;
    bool loaded = tryProfile(family);
    if (!loaded && profileFont == CustomZhTwProfile::ProfileFont::Sd && embeddedFamily != nullptr) {
      LOG_ERR("SDFS", "X3 zh-TW SD font package failed validation; applying the embedded font instead");
      family = embeddedFamily;
      appliedFont = CustomZhTwProfile::ProfileFont::Embedded;
      loaded = tryProfile(family);
    }
    if (loaded) {
      std::strncpy(SETTINGS.sdFontFamilyName, family->name.c_str(), sizeof(SETTINGS.sdFontFamilyName) - 1);
      SETTINGS.sdFontFamilyName[sizeof(SETTINGS.sdFontFamilyName) - 1] = '\0';
      SETTINGS.fontPointSize = CustomZhTwProfile::READER_POINT_SIZE;
      SETTINGS.language = static_cast<uint8_t>(Language::ZH_TW);
      SETTINGS.zhTwCustomProfileApplied = 1;
      SETTINGS.zhTwEmbeddedFontAuto = appliedFont == CustomZhTwProfile::ProfileFont::Embedded ? 1 : 0;
      setupUiFallbacks(renderer);
      SETTINGS.saveToFile();
      I18N.setLanguage(Language::ZH_TW);
      profileAlreadyLoaded = true;
      LOG_INF("SDFS", "Applied X3 zh-TW font profile (%s)",
              appliedFont == CustomZhTwProfile::ProfileFont::Sd ? "SD package" : "embedded OrbitInk Kai");
    } else {
      LOG_ERR("SDFS", "X3 zh-TW font profile files failed validation; keeping safe language/font settings");
    }
  } else if (SETTINGS.zhTwCustomProfileApplied == 0) {
    LOG_ERR("SDFS", "X3 zh-TW font profile incomplete (mask=0x%08lx); keeping safe language/font settings",
            static_cast<unsigned long>(availableSizeMask));
  }
  // The profile chose the embedded font for lack of a complete package; the package is on the
  // card now, so its original-quality files take over (once; a later user choice is kept).
  if (CustomZhTwProfile::shouldMoveToSdPackage(
          SETTINGS.zhTwCustomProfileApplied != 0, SETTINGS.zhTwEmbeddedFontAuto != 0,
          std::strcmp(SETTINGS.sdFontFamilyName, CustomZhTwProfile::EMBEDDED_FONT_FAMILY) == 0, availableSizeMask)) {
    // Only a package whose reader and UI sizes actually load replaces it; a broken one is left on
    // the card untouched and tried again next boot.
    if (profileAlreadyLoaded) manager_.unloadAll(renderer);
    const uint8_t readerSize = snapReaderPointSize(&registry_, CustomZhTwProfile::FONT_FAMILY, SETTINGS.fontPointSize);
    const bool readerOk = manager_.loadFamily(*customFamily, renderer, readerSize);
    const bool uiOk = readerOk && manager_.loadFamilyExtraSize(*customFamily, renderer, CustomZhTwProfile::UI_POINT_SIZE) != 0;
    if (readerOk && uiOk) {
      std::strncpy(SETTINGS.sdFontFamilyName, CustomZhTwProfile::FONT_FAMILY, sizeof(SETTINGS.sdFontFamilyName) - 1);
      SETTINGS.sdFontFamilyName[sizeof(SETTINGS.sdFontFamilyName) - 1] = '\0';
      SETTINGS.zhTwEmbeddedFontAuto = 0;
      snapFontPointSizeTo(manager_.currentPointSize());
      setupUiFallbacks(renderer);
      SETTINGS.saveToFile();
      profileAlreadyLoaded = true;
      LOG_INF("SDFS", "Complete zh-TW SD font package found; it replaces the embedded font");
    } else {
      manager_.unloadAll(renderer);
      profileAlreadyLoaded = false;  // the stored embedded selection loads below
      LOG_ERR("SDFS", "zh-TW SD font package present but does not load; keeping the embedded font");
    }
  }
#endif

  // If user has a saved SD font selection, load it
  if (!profileAlreadyLoaded && SETTINGS.sdFontFamilyName[0] != '\0') {
#if CROSSFADE_CUSTOM_ZH_TW
    // Twice at most: KaiPixel -> KaiVector, and a KaiVector that is gone as well -> embedded.
    for (int step = 0; step < 2 && registry_.findFamily(SETTINGS.sdFontFamilyName) == nullptr; ++step) {
      if (!revertHqFont(registry_)) break;
    }
#endif
    const auto* family = registry_.findFamilyOrEmbedded(SETTINGS.sdFontFamilyName);
    bool handled = false;
#if CROSSPOINT_VECTOR_FONTS
    if (family && family->hasVector()) {
      if (loadVectorFamily(*family, renderer, false)) {
        handled = true;  // rendered from the vector file
      } else if (family->files.empty() && revertHqFont(registry_)) {
        family = registry_.findFamily(SETTINGS.sdFontFamilyName);  // the embedded family, loaded below
      } else if (family->files.empty()) {
        // Vector-only family and no vector rendering this boot (PSRAM gate closed): keep the
        // selection for a later boot and read with the built-in font meanwhile.
        LOG_ERR("SDFS", "Vector family %s unavailable this boot; using the built-in font", family->name.c_str());
        handled = true;
      }
    }
#endif
    if (handled) {
      // nothing more to load
    } else if (family) {
      const uint8_t readerPointSize =
          snapReaderPointSize(&registry_, SETTINGS.sdFontFamilyName, SETTINGS.fontPointSize);
      if (loadReaderFamily(*family, renderer, readerPointSize)) {
        // A stand-in for a KaiPixel that did not load keeps the stored size for when it does.
        if (standInFor_.empty()) snapFontPointSizeTo(manager_.currentPointSize());
        setupUiFallbacks(renderer);
        LOG_DBG("SDFS", "Loaded SD card font family: %s", SETTINGS.sdFontFamilyName);
      } else {
#if CROSSFADE_CUSTOM_ZH_TW
        // The font the HQ family replaced: KaiVector (vector path) for a KaiPixel that replaced it,
        // else, or when that fails too, the embedded font.
        bool recovered = false;
        for (int step = 0; step < 2 && !recovered && revertHqFont(registry_); ++step) {
          const auto* fallback = registry_.findFamilyOrEmbedded(SETTINGS.sdFontFamilyName);
          if (fallback == nullptr) continue;
#if CROSSPOINT_VECTOR_FONTS
          if (fallback->hasVector()) {
            recovered = loadVectorFamily(*fallback, renderer, false);
            if (recovered || fallback->files.empty()) continue;
          }
#endif
          if (loadReaderFamily(*fallback, renderer,
                               snapReaderPointSize(&registry_, SETTINGS.sdFontFamilyName, SETTINGS.fontPointSize))) {
            snapFontPointSizeTo(manager_.currentPointSize());
            setupUiFallbacks(renderer);
            recovered = true;
          }
        }
        if (!recovered)
#endif
        {
          if (keepsSelectionOnFailure(SETTINGS.sdFontFamilyName)) {
            LOG_ERR("SDFS", "%s does not load this boot; selection kept, built-in font meanwhile",
                    SETTINGS.sdFontFamilyName);
          } else {
            LOG_ERR("SDFS", "Failed to load SD font family: %s (clearing)", SETTINGS.sdFontFamilyName);
            SETTINGS.clearSdFontFamily();
          }
        }
      }
    } else {
      LOG_DBG("SDFS", "SD font family not found on card: %s (clearing)", SETTINGS.sdFontFamilyName);
      SETTINGS.clearSdFontFamily();
    }
  }

#if CROSSFADE_CUSTOM_ZH_TW
  // Existing devices already carry zhTwCustomProfileApplied, so a changed
  // member initializer alone would never reach them. Apply the latency profile
  // exactly once after the font profile is known-good, then preserve any later
  // user choice.
  if (CustomZhTwProfile::shouldApplyPerformanceDefaults(SETTINGS.zhTwCustomProfileApplied != 0,
                                                        SETTINGS.zhTwPerformanceProfileApplied != 0)) {
    SETTINGS.textAntiAliasing = CustomZhTwProfile::DEFAULT_TEXT_ANTI_ALIASING ? 1 : 0;
    SETTINGS.zhTwPerformanceProfileApplied = 1;
    SETTINGS.saveToFile();
    LOG_INF("SDFS", "Applied X3 zh-TW latency profile (text AA=%u)", SETTINGS.textAntiAliasing);
  }
  if (CustomZhTwProfile::shouldApplyHomeDefaults(SETTINGS.zhTwCustomProfileApplied != 0,
                                                 SETTINGS.zhTwHomeProfileApplied != 0)) {
    SETTINGS.uiTheme = CrossPointSettings::UI_THEME::BOOKORBIT;
    SETTINGS.zhTwHomeProfileApplied = 1;
    SETTINGS.saveToFile();
    UITheme::getInstance().reload();
    LOG_INF("SDFS", "Applied X3 zh-TW BookOrbit Home profile");
  }
  static_assert(CustomZhTwProfile::THEME_BOOKORBIT == CrossPointSettings::UI_THEME::BOOKORBIT &&
                    CustomZhTwProfile::THEME_JOURNAL == CrossPointSettings::UI_THEME::JOURNAL,
                "CustomZhTwProfile's persisted theme values must match CrossPointSettings::UI_THEME");
  {
    const auto journal = CustomZhTwProfile::journalMigration(SETTINGS.zhTwCustomProfileApplied != 0,
                                                             SETTINGS.zhTwJournalProfileApplied != 0, SETTINGS.uiTheme);
    if (journal.markApplied) {
      const bool themeChanged = journal.theme != SETTINGS.uiTheme;
      SETTINGS.uiTheme = journal.theme;
      SETTINGS.zhTwJournalProfileApplied = 1;
      SETTINGS.saveToFile();
      if (themeChanged) UITheme::getInstance().reload();
      LOG_INF("SDFS", "Applied X3 zh-TW Journal profile (theme %u)", SETTINGS.uiTheme);
    }
  }
  // X4C embedded-font reader quality, once, after the latency profile above (which turns text AA
  // off for the X3) so a fresh install and an existing device take the same step. Untouched old
  // defaults only; see CustomZhTwProfile::x4cEmbeddedReaderMigration.
  {
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
    constexpr bool x4cImage = true;
#else
    constexpr bool x4cImage = false;
#endif
    const auto step = CustomZhTwProfile::x4cEmbeddedReaderMigration(
        x4cImage, embedded_font::linkedAsset() != nullptr, SETTINGS.zhTwCustomProfileApplied != 0,
        SETTINGS.zhTwX4cReaderProfileApplied != 0, SETTINGS.zhTwEmbeddedFontAuto != 0,
        std::strcmp(SETTINGS.sdFontFamilyName, CustomZhTwProfile::EMBEDDED_FONT_FAMILY) == 0,
        CustomZhTwProfile::ReaderLook{SETTINGS.fontPointSize, SETTINGS.lineSpacing, SETTINGS.textAntiAliasing});
    if (step.markApplied) {
      if (step.change) {
        SETTINGS.fontPointSize = step.look.pointSize;
        SETTINGS.lineSpacing = step.look.lineSpacing;
        SETTINGS.textAntiAliasing = step.look.textAntiAliasing;
      }
      SETTINGS.zhTwX4cReaderProfileApplied = 1;
      SETTINGS.saveToFile();
      // The reader font loaded above at the old size: reload it at the new one (as a size change
      // in Settings does); the UI font and fallbacks are re-mapped below.
      if (step.change) ensureLoadedImpl(renderer);
      LOG_INF("SDFS", "X4C embedded reader profile %s (pt=%u spacing=%u AA=%u)", step.change ? "applied" : "recorded",
              SETTINGS.fontPointSize, SETTINGS.lineSpacing, SETTINGS.textAntiAliasing);
    }
  }
#endif

  // The saved UI font, after the reader font it may share (an absent or failing one leaves the
  // default UI fonts; the name is kept for when the card has it again).
  applyUiFontImpl(renderer, SETTINGS.uiFontFamilyName);
  ensureEmbeddedUiFallbacks(renderer);
  LOG_DBG("SDFS", "SD font system ready (%d families discovered)", registry_.getFamilyCount());
}

void SdCardFontSystem::ensureLoaded(GfxRenderer& renderer) {
  noteUiFontIntent();
  // The reader is about to load the family the UI font loaded on its own: unload the UI copy first
  // (same name and size would give the reader's font the UI font's id; see uiFontYieldsToReader).
  if (uiOwnsFallbacks_ && SETTINGS.sdFontFamilyName[0] != '\0') {
    const auto* reader = registry_.findFamilyOrEmbedded(SETTINGS.sdFontFamilyName);
    const bool mayUseEmbedded = embedded_font::linkedAsset() != nullptr &&
                                std::strcmp(SETTINGS.sdFontFamilyName, embedded_font::LEGACY_SD_FAMILY) == 0;
    if (ui_font::uiFontYieldsToReader(uiOwnsFallbacks_, uiFamily_.c_str(),
                                      reader ? reader->name.c_str() : SETTINGS.sdFontFamilyName, mayUseEmbedded,
                                      embedded_font::FAMILY_NAME)) {
      unloadUiFont(renderer);
    }
  }
  ensureLoadedImpl(renderer);
  // A reader change unloads with SdCardFontManager::unloadAll(), which clears the fallback map and
  // every SD-font registration: the UI font is re-registered and re-mapped (or reloaded) here.
  applyUiFontImpl(renderer, SETTINGS.uiFontFamilyName);
  ensureEmbeddedUiFallbacks(renderer);
}

bool SdCardFontSystem::applyUiFont(GfxRenderer& renderer, const char* familyName) {
  const bool served = applyUiFontImpl(renderer, familyName != nullptr ? familyName : "");
  ensureEmbeddedUiFallbacks(renderer);
  return served;
}

void SdCardFontSystem::ensureLoadedImpl(GfxRenderer& renderer) {
  // If the web server (or another task) installed/deleted fonts, re-discover.
  // Track whether we just re-discovered so we can force a reload below even
  // when the wanted family/size still maps to the same point size — the file
  // contents on disk may have changed (e.g. user re-uploaded a new build).
  const bool registryWasDirty = registryDirty_.exchange(false, std::memory_order_acquire);
  if (registryWasDirty) {
    LOG_DBG("SDFS", "Registry dirty — re-discovering fonts");
    registry_.discover();
    ++discoveries_;
  }

  const char* wantedFamily = SETTINGS.sdFontFamilyName;
  // The family that renders the selection: itself, or for a legacy zh-TW name whose files are gone,
  // the embedded family (SdCardFontRegistry::findFamilyOrEmbedded). The setting keeps its name.
  const SdCardFontFamilyInfo* wantedInfo = wantedFamily[0] != '\0' ? registry_.findFamilyOrEmbedded(wantedFamily) : nullptr;
  const std::string wantedName = wantedInfo ? wantedInfo->name : std::string(wantedFamily);

#if CROSSPOINT_VECTOR_FONTS
  if (wantedFamily[0] != '\0') {
    if (const auto* vfam = wantedInfo; vfam && vfam->hasVector()) {
      if (loadVectorFamily(*vfam, renderer, registryWasDirty)) return;
      if (vfam->files.empty()) {
        // No .cpfont to fall back to: the built-in font renders this session; the selection stays.
        unloadVector(renderer);
        if (!manager_.currentFamilyName().empty()) manager_.unloadAll(renderer);
        return;
      }
      LOG_INF("SDFS", "Vector font for %s unavailable; using its .cpfont files", wantedFamily);
    }
  }
  if (vectorFont_) {
    unloadVector(renderer);
    manager_.unloadAll(renderer);  // UI fallbacks loaded beside the vector face
  }
#endif

  const std::string& currentFamily = manager_.currentFamilyName();

  if (wantedFamily[0] == '\0') {
    legacyFallback_ = false;
    standInFor_.clear();
    if (!currentFamily.empty()) {
      manager_.unloadAll(renderer);
    }
    // Back on a built-in family, which exists only at BUILTIN_READER_POINT_SIZES:
    // a size inherited from an SD family has to come back into that set.
    snapFontPointSizeTo(snapToNearestPointSize(BUILTIN_READER_POINT_SIZES, std::size(BUILTIN_READER_POINT_SIZES),
                                               SETTINGS.fontPointSize));
    return;
  }

  const uint8_t wantedPointSize = snapReaderPointSize(&registry_, wantedFamily, SETTINGS.fontPointSize);

  // The embedded font already stands in for this KaiPixel at this size (it did not load): keep it
  // rather than failing the same load on every call. A rediscovered card or another size retries.
  if (!standInFor_.empty() && !registryWasDirty && standInFor_ == wantedName &&
      currentFamily == embedded_font::FAMILY_NAME && standInSize_ == wantedPointSize) {
    return;
  }

  // Reload if family changed OR if the user-selected size maps to a
  // different file than what's currently loaded OR if the registry was
  // just rediscovered (file may have been replaced on disk).
  // The embedded family already stands in for this legacy selection at the wanted size: keep it
  // (retrying the broken file on every call would re-read it from SD for nothing). A rediscovered
  // registry (files replaced) or another size tries the files again below.
  if (legacyFallback_ && !registryWasDirty && wantedName == embedded_font::LEGACY_SD_FAMILY &&
      currentFamily == embedded_font::FAMILY_NAME && wantedInfo) {
    const auto* selected = wantedInfo->findNearestSize(wantedPointSize);
    if (selected && selected->pointSize == manager_.currentPointSize()) {
      snapFontPointSizeTo(selected->pointSize);
      return;
    }
  }
  bool familyMatches = (currentFamily == wantedName);
  if (familyMatches) {
    const auto* family = wantedInfo;
    if (!family) {
      LOG_DBG("SDFS", "SD font family disappeared: %s (clearing)", wantedFamily);
      manager_.unloadAll(renderer);
      SETTINGS.clearSdFontFamily();
      return;
    }
    const auto* selected = family->findNearestSize(wantedPointSize);
    const uint8_t wantedPt = selected ? selected->pointSize : 0;
    // Snap before the early return: the wanted size can already be loaded while
    // the setting still names a size this family does not ship.
    snapFontPointSizeTo(wantedPt);
    if (!registryWasDirty && wantedPt == manager_.currentPointSize()) return;
    LOG_DBG("SDFS", "Reloading %s: size %u -> %u%s", wantedFamily, manager_.currentPointSize(), wantedPt,
            registryWasDirty ? " [registry dirty]" : "");

    // Reading-size-only change within the same family: swap just the reader font and keep the
    // UI fallback size resident. Unloading everything re-read an unchanged UI font off SD and
    // rebuilt its interval table (~16.7KB for the zh-TW profile's 14pt) for no reason, on the
    // heap-tightest device in the range.
    //
    // Not taken when the registry was rediscovered: the files on disk may have been replaced,
    // so every loaded size has to be re-read, which is exactly what unloadAll() gives us. Also
    // not taken when either the old or the new reader size IS a UI fallback size -- there the
    // reader font and a fallback are the same object (loadFamilyExtraSize dedupes by size), and
    // the full reload is both correct and rare.
    if (!registryWasDirty && !isUiFallbackPointSize(manager_.currentPointSize()) && !isUiFallbackPointSize(wantedPt)) {
      if (manager_.reloadReaderSize(*family, renderer, wantedPointSize)) {
        snapFontPointSizeTo(manager_.currentPointSize());
        // The fallback map still points at the untouched UI sizes, so nothing has to be
        // re-registered. Re-run anyway: it is a map lookup plus an already-loaded-size probe in
        // this state, and it keeps a single place responsible for the fallback wiring.
        setupUiFallbacks(renderer);
        LOG_DBG("SDFS", "Swapped reader size for %s, kept UI fallback sizes loaded", wantedFamily);
        return;
      }
      // reloadReaderSize() already unloaded everything on failure. Embedded images read a legacy
      // zh-TW size that does not load through the embedded font instead of clearing it.
      if (loadReaderFamily(*family, renderer, wantedPointSize)) {
        if (standInFor_.empty()) snapFontPointSizeTo(manager_.currentPointSize());
        setupUiFallbacks(renderer);
        return;
      }
      if (keepsSelectionOnFailure(wantedFamily)) {
        LOG_ERR("SDFS", "%s does not load; selection kept, built-in font meanwhile", wantedFamily);
        return;
      }
      LOG_ERR("SDFS", "Failed to swap reader size for %s (clearing)", wantedFamily);
      SETTINGS.clearSdFontFamily();
      return;
    }
  }

  if (!currentFamily.empty()) {
    manager_.unloadAll(renderer);
  }

  const auto* family = wantedInfo;
  if (family) {
    if (loadReaderFamily(*family, renderer, wantedPointSize)) {
      if (standInFor_.empty()) snapFontPointSizeTo(manager_.currentPointSize());
      setupUiFallbacks(renderer);
      LOG_DBG("SDFS", "Loaded SD font family: %s", wantedFamily);
    } else if (keepsSelectionOnFailure(wantedFamily)) {
      LOG_ERR("SDFS", "%s does not load; selection kept, built-in font meanwhile", wantedFamily);
    } else {
      LOG_ERR("SDFS", "Failed to load SD font family: %s (clearing)", wantedFamily);
      SETTINGS.clearSdFontFamily();
    }
  } else {
    LOG_DBG("SDFS", "SD font family not found: %s (clearing)", wantedFamily);
    SETTINGS.clearSdFontFamily();
  }
}

bool SdCardFontSystem::keepsSelectionOnFailure(const std::string& family) {
  // OrbitInk Kai (or the legacy package name it reads) on a UI-subset image whose basic Chinese
  // font is not on the card: kept for when it is.
  if (ZhTwBaseFont::keepsSelectionWithoutFont(
          embedded_font::needsSdFont(), embedded_font::readerAsset() != nullptr,
          family == embedded_font::FAMILY_NAME || family == embedded_font::LEGACY_SD_FAMILY)) {
    return true;
  }
#if CROSSFADE_CUSTOM_ZH_TW && defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  return ZhTwHqFont::pixelFailureKeepsSelection(
      zh_tw_hq_font::appliedPackage(family.c_str()) == zh_tw_hq_font::AppliedHq::KaiPixel,
      SETTINGS.zhTwHqFontAuto != 0);
#else
  return false;
#endif
}

bool SdCardFontSystem::readerWaitsForBaseFont() const {
  if (!embedded_font::needsSdFont() || embedded_font::readerAsset() != nullptr) return false;
  if (!manager_.currentFamilyName().empty()) return false;  // a real SD family reads the books
#if CROSSPOINT_VECTOR_FONTS
  if (vectorFont_) return false;
#endif
  // Nothing loaded for OrbitInk Kai, or for the legacy package name: its own files are gone, or the
  // wanted size has no file of its own (a partial package, topped up with entries only the full
  // font can serve) or does not load. The selection and size are kept (keepsSelectionOnFailure),
  // and the basic font is what reads them.
  const char* name = SETTINGS.sdFontFamilyName;
  return std::strcmp(name, embedded_font::FAMILY_NAME) == 0 || std::strcmp(name, embedded_font::LEGACY_SD_FAMILY) == 0;
}

bool SdCardFontSystem::loadReaderFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer,
                                        const uint8_t pointSize) {
  legacyFallback_ = false;
  standInFor_.clear();
  if (manager_.loadFamily(family, renderer, pointSize)) return true;
  const bool legacy = family.name == embedded_font::LEGACY_SD_FAMILY;
  const bool keptPixel = keepsSelectionOnFailure(family.name);
  if (embedded_font::readerAsset() == nullptr || (!legacy && !keptPixel)) return false;
  const auto* embedded = registry_.findFamily(embedded_font::FAMILY_NAME);
  if (embedded == nullptr || !manager_.loadFamily(*embedded, renderer, pointSize)) return false;
  legacyFallback_ = legacy;
  if (keptPixel) {
    standInFor_ = family.name;
    standInSize_ = pointSize;
  }
  LOG_ERR("SDFS", "%s %upt does not load; reading it with the embedded font (files and selection left untouched)",
          family.name.c_str(), static_cast<unsigned>(pointSize));
  return true;
}

void SdCardFontSystem::setupUiFallbacks(GfxRenderer& renderer) {
  // A separately chosen UI font owns (or is about to own) the UI roles: the reader family's UI
  // sizes would be dead RAM -- on the X3 a third resident 14pt interval table.
  if (uiOwnsFallbacks_ || uiWantsOwn_) return;
  const std::string& loadedName = manager_.currentFamilyName();
  if (loadedName.empty()) return;  // no SD family loaded — nothing to fall back to

  // While the embedded font stands in for a legacy zh-TW reader size that does not load, the UI
  // sizes still come from that family's own files where they load (its original quality); a UI
  // size that does not load is covered by ensureEmbeddedUiFallbacks().
  const auto* family = registry_.findFamily(legacyFallback_ ? std::string(embedded_font::LEGACY_SD_FAMILY) : loadedName);
  if (!family) family = registry_.findFamily(loadedName);
  if (!family) return;

  // Probe the already-loaded reader-size font before paying for the UI sizes:
  // resolveTextFontId only redirects on CJK codepoints, so a Latin-only family
  // can never act as a fallback and its UI sizes would be dead weight in RAM.
  const auto readerIt = renderer.getFontMap().find(manager_.getFontId(loadedName));
  if (readerIt == renderer.getFontMap().end()) return;
  // One representative codepoint per script: Han, Hiragana, Katakana, Hangul.
  static constexpr uint32_t kCjkProbes[] = {0x4E00, 0x3042, 0x30A2, 0xAC00};
  bool hasCjk = false;
  for (const uint32_t cp : kCjkProbes) {
    if (readerIt->second.hasCodepoint(cp)) {
      hasCjk = true;
      break;
    }
  }
  if (!hasCjk) {
    LOG_DBG("SDFS", "%s has no CJK coverage - skipping UI fallback sizes", family->name.c_str());
    return;
  }

  for (const auto& ui : kUiFontSizes) {
    const int sdFontId = manager_.loadFamilyExtraSize(*family, renderer, ui.pointSize);
    if (sdFontId != 0) {
      renderer.setFallbackFont(ui.fontId, sdFontId);
    } else {
      LOG_DBG("SDFS", "No %u pt SD glyphs for UI fallback in %s", ui.pointSize, family->name.c_str());
    }
  }
}

#if CROSSPOINT_VECTOR_FONTS
bool SdCardFontSystem::loadVectorFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer,
                                        const bool registryWasDirty) {
  if (!vector_fonts::vectorFontsUsable()) {
    LOG_INF("SDFS", "PSRAM gate closed (total %u, largest %u); %s uses its .cpfont files",
            static_cast<unsigned>(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)), family.name.c_str());
    unloadVector(renderer);
    return false;
  }
  const uint8_t size = snapReaderPointSize(&registry_, family.name.c_str(), SETTINGS.fontPointSize);
  snapFontPointSizeTo(size);
  if (!registryWasDirty && vectorFont_ && vectorFamily_ == family.name && vectorFont_->pointSize() == size) {
    return true;
  }

  // Same file, new size: rebuild only the reader face (the section caches key on the new font id).
  if (!registryWasDirty && vectorFont_ && vectorFamily_ == family.name) {
    renderer.removeFont(vectorFontId_);
    if (vectorFont_->load(size, VECTOR_READER_CACHE_BYTES, VECTOR_READER_MAX_GLYPHS)) {
      vectorFontId_ = computeVectorFontId(family.name, size, 'R');
      renderer.insertFont(vectorFontId_, vectorFont_->family());
      return true;
    }
  }

  unloadVector(renderer);
  manager_.unloadAll(renderer);  // a .cpfont reader face or UI fallbacks of any family

  auto source = std::unique_ptr<VectorFontSource>(new (std::nothrow) VectorFontSource());
  auto font = std::unique_ptr<TtfEpdFont>(new (std::nothrow) TtfEpdFont());
  if (!source || !font || !source->open(family.vectorPath)) {
    LOG_ERR("SDFS", "Could not open vector font %s", family.vectorPath.c_str());
    return false;
  }
  font->setStreamSource(&VectorFontSource::read, source.get(), source->size());
  if (!font->load(size, VECTOR_READER_CACHE_BYTES, VECTOR_READER_MAX_GLYPHS)) {
    LOG_ERR("SDFS", "Vector font %s failed to load at %upt", family.vectorPath.c_str(), size);
    return false;
  }
  vectorSource_ = std::move(source);
  vectorFont_ = std::move(font);
  vectorFamily_ = family.name;
  vectorFontId_ = computeVectorFontId(family.name, size, 'R');
  renderer.insertFont(vectorFontId_, vectorFont_->family());
  setupVectorUiFallbacks(family, renderer);
  LOG_INF("SDFS", "Vector font %s @%upt (face %u); internal heap free %u, PSRAM free %u", family.name.c_str(), size,
          static_cast<unsigned>(vectorSource_->faceIndex()),
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  return true;
}

void SdCardFontSystem::setupVectorUiFallbacks(const SdCardFontFamilyInfo& family, GfxRenderer& renderer) {
  if (uiOwnsFallbacks_ || uiWantsOwn_) return;  // see setupUiFallbacks()
  const auto it = renderer.getFontMap().find(vectorFontId_);
  if (it == renderer.getFontMap().end()) return;
  static constexpr uint32_t kCjkProbes[] = {0x4E00, 0x3042, 0x30A2, 0xAC00};
  bool hasCjk = false;
  for (const uint32_t cp : kCjkProbes) hasCjk = hasCjk || it->second.hasCodepoint(cp);
  if (!hasCjk) return;
  for (const auto& ui : kUiFontSizes) {
    // The family's own .cpfont at the UI size first: proven glyphs, no second FreeType face.
    int id = family.findFile(ui.pointSize) ? manager_.loadFamilyExtraSize(family, renderer, ui.pointSize) : 0;
    if (id == 0) {
      const int wanted = computeVectorFontId(family.name, ui.pointSize, 'U');
      for (const int existing : vectorUiIds_) {
        if (existing == wanted) id = existing;
      }
      if (id == 0) {
        auto face = std::unique_ptr<TtfEpdFont>(new (std::nothrow) TtfEpdFont());
        if (face) {
          face->setStreamSource(&VectorFontSource::read, vectorSource_.get(), vectorSource_->size());
          if (face->load(ui.pointSize, VECTOR_UI_CACHE_BYTES, VECTOR_UI_MAX_GLYPHS)) {
            id = wanted;
            renderer.insertFont(id, face->family());
            vectorUiIds_.push_back(id);
            vectorUiFonts_.push_back(std::move(face));
          }
        }
      }
    }
    if (id != 0) renderer.setFallbackFont(ui.fontId, id);
  }
}

void SdCardFontSystem::unloadVector(GfxRenderer& renderer) {
  if (!vectorFont_ && vectorUiFonts_.empty() && !vectorSource_) return;
  renderer.clearFallbackFonts();
  for (const int id : vectorUiIds_) renderer.removeFont(id);
  vectorUiIds_.clear();
  vectorUiFonts_.clear();
  if (vectorFontId_ != 0) renderer.removeFont(vectorFontId_);
  vectorFontId_ = 0;
  vectorFont_.reset();
  vectorSource_.reset();  // after every face that reads it
  vectorFamily_.clear();
}
#endif

int SdCardFontSystem::resolveFontId(const char* familyName, uint8_t /*pointSize*/) const {
#if CROSSPOINT_VECTOR_FONTS
  if (vectorFont_ && vectorFamily_ == familyName) return vectorFontId_;
#endif
  // The manager holds exactly one reader-size font, already selected for
  // SETTINGS.fontPointSize, so the size argument is implicit — always return
  // that font's ID. ensureLoaded() must have run for the current settings first.
  // Runs in the page render loop: compare in place, no string is built.
  const std::string& loaded = manager_.currentFamilyName();
  if (loaded.empty()) return 0;
  // A legacy zh-TW name is rendered by the embedded family only when ensureLoaded() aliased it
  // (its files are gone), so the loaded name alone decides.
  // Likewise a KaiPixel the user picked that did not load this boot (standInFor_).
  if (loaded == familyName ||
      (std::strcmp(familyName, embedded_font::LEGACY_SD_FAMILY) == 0 && loaded == embedded_font::FAMILY_NAME) ||
      (!standInFor_.empty() && standInFor_ == familyName && loaded == embedded_font::FAMILY_NAME)) {
    return manager_.getFontId(loaded);
  }
  return 0;
}

void SdCardFontSystem::ensureEmbeddedUiFallbacks(GfxRenderer& renderer) {
  // The SD font when attached (titles and authors get every glyph, fixed strings still come from
  // the image's subset first), else the linked asset.
  const embedded_font::Asset* asset = embedded_font::uiAsset();
  if (asset == nullptr) return;
  for (const auto& ui : kUiFontSizes) {
    if (renderer.fallbackFontFor(ui.fontId) != 0) continue;  // the reader family already covers it
    int id = 0;
    for (size_t i = 0; i < embeddedUi_.size(); ++i) {
      if (embeddedUi_[i]->pointSize() == ui.pointSize) id = embeddedUiIds_[i];
    }
    if (id == 0) {
      auto font = std::unique_ptr<EmbeddedEpdFont>(new (std::nothrow) EmbeddedEpdFont());
      if (!font || !font->load(*asset, ui.pointSize, EmbeddedEpdFont::UI_CACHE_BYTES)) {
        LOG_ERR("SDFS", "Embedded UI font %upt unavailable", ui.pointSize);
        continue;
      }
      // Its own id (the "-UI" role), so it never collides with the reader family's same size.
      id = EmbeddedEpdFont::fontId(*asset, "OrbitInkKai-UI", ui.pointSize);
      if (renderer.getFontMap().count(id) != 0) {
        LOG_ERR("SDFS", "Embedded UI font id %d collides; not registered", id);
        continue;
      }
      renderer.insertFont(id, font->family());
      embeddedUi_.push_back(std::move(font));
      embeddedUiIds_.push_back(id);
    }
    renderer.setFallbackFont(ui.fontId, id);
  }
  // An embedded UI instance no UI role uses right now keeps no glyph cache.
  for (size_t i = 0; i < embeddedUi_.size(); ++i) {
    bool used = false;
    for (const auto& ui : kUiFontSizes) used = used || renderer.fallbackFontFor(ui.fontId) == embeddedUiIds_[i];
    if (!used) embeddedUi_[i]->releaseCache();
  }
}

// ---- UI font (CrossPoint 2.1.0 "UI font", adapted; see util/UiFontPolicy.h) ----------------------

namespace {
// One representative codepoint per CJK script, as setupUiFallbacks() probes: the renderer redirects
// only CJK strings to a UI fallback (GfxRenderer::resolveTextFontId), so a family without any of
// these could never show.
constexpr uint32_t kUiFontProbes[] = {0x4E00, 0x3042, 0x30A2, 0xAC00};
}  // namespace

bool SdCardFontSystem::offersUiFont(const SdCardFontFamilyInfo& family) {
  ui_font::FamilyFacts facts;
  facts.hasEveryUiSize = true;
  for (const auto& ui : kUiFontSizes) facts.hasEveryUiSize = facts.hasEveryUiSize && family.findFile(ui.pointSize);
  facts.hasVector = family.hasVector();
  return ui_font::offered(facts, CROSSPOINT_VECTOR_FONTS != 0);
}

void SdCardFontSystem::mapUiFont(GfxRenderer& renderer) const {
  uiManager_.reregister(renderer);
  for (size_t i = 0; i < std::size(kUiFontSizes); ++i) {
    if (uiRoleIds_[i] != 0) renderer.setFallbackFont(kUiFontSizes[i].fontId, uiRoleIds_[i]);
  }
}

void SdCardFontSystem::unloadUiFont(GfxRenderer& renderer) {
  for (size_t i = 0; i < std::size(kUiFontSizes); ++i) {
    // Only mappings that point at our fonts; 0 reads as "no fallback" (GfxRenderer::fallbackFontFor),
    // so ensureEmbeddedUiFallbacks() fills the role again.
    if (uiRoleIds_[i] != 0 && renderer.fallbackFontFor(kUiFontSizes[i].fontId) == uiRoleIds_[i]) {
      renderer.setFallbackFont(kUiFontSizes[i].fontId, 0);
    }
    uiRoleIds_[i] = 0;
  }
  uiManager_.unloadOwn(renderer);
#if CROSSPOINT_VECTOR_FONTS
  for (const int id : uiVectorIds_) renderer.removeFont(id);
  uiVectorIds_.clear();
  uiVectorFaces_.clear();
  uiVectorSource_.reset();  // after the faces that read it
#endif
  uiOwnsFallbacks_ = false;
  uiFamily_.clear();
}

bool SdCardFontSystem::loadUiFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer) {
  bool needsCpfont = false;
  for (const auto& ui : kUiFontSizes) needsCpfont = needsCpfont || family.findFile(ui.pointSize) != nullptr;
  // X3 has no PSRAM: a .cpfont UI font only starts with a contiguous block to spare.
  if (needsCpfont && !ui_font::roomToLoad(ESP.getMaxAllocHeap())) {
    LOG_ERR("SDFS", "UI font %s: largest free block %u too small", family.name.c_str(),
            static_cast<unsigned>(ESP.getMaxAllocHeap()));
    return false;
  }
  for (size_t i = 0; i < std::size(kUiFontSizes); ++i) {
    const auto& ui = kUiFontSizes[i];
    int id = 0;
    if (family.findFile(ui.pointSize)) {
      // Additive, UI-sized glyph cache; sizes shared by several roles load once.
      id = uiManager_.loadFamilyExtraSize(family, renderer, ui.pointSize);
    }
#if CROSSPOINT_VECTOR_FONTS
    if (id == 0 && family.hasVector() && vector_fonts::vectorFontsUsable()) {
      const int wanted = computeVectorFontId(family.name, ui.pointSize, 'I');
      for (const int existing : uiVectorIds_) {
        if (existing == wanted) id = existing;
      }
      if (id == 0) {
        if (!uiVectorSource_) {
          auto source = std::unique_ptr<VectorFontSource>(new (std::nothrow) VectorFontSource());
          if (source && source->open(family.vectorPath)) uiVectorSource_ = std::move(source);
        }
        auto face = std::unique_ptr<TtfEpdFont>(new (std::nothrow) TtfEpdFont());
        if (uiVectorSource_ && face) {
          face->setStreamSource(&VectorFontSource::read, uiVectorSource_.get(), uiVectorSource_->size());
          if (face->load(ui.pointSize, VECTOR_UI_CACHE_BYTES, VECTOR_UI_MAX_GLYPHS) &&
              renderer.getFontMap().count(wanted) == 0) {
            renderer.insertFont(wanted, face->family());
            uiVectorIds_.push_back(wanted);
            uiVectorFaces_.push_back(std::move(face));
            id = wanted;
          }
        }
      }
    }
#endif
    if (id == 0) {
      LOG_ERR("SDFS", "UI font %s has no loadable %upt face", family.name.c_str(), ui.pointSize);
      return false;
    }
    uiRoleIds_[i] = id;
  }
  // A family without CJK glyphs could never render a UI string here (see kUiFontProbes).
  const auto it = renderer.getFontMap().find(uiRoleIds_[0]);
  bool hasCjk = false;
  if (it != renderer.getFontMap().end()) {
    for (const uint32_t cp : kUiFontProbes) hasCjk = hasCjk || it->second.hasCodepoint(cp);
  }
  if (!hasCjk) {
    LOG_ERR("SDFS", "UI font %s has no CJK glyphs; not used", family.name.c_str());
    return false;
  }
  if (needsCpfont && !ui_font::roomAfterLoad(ESP.getFreeHeap())) {
    LOG_ERR("SDFS", "UI font %s leaves only %u B free; not used", family.name.c_str(),
            static_cast<unsigned>(ESP.getFreeHeap()));
    return false;
  }
  return true;
}

void SdCardFontSystem::noteUiFontIntent() {
  // Before the reader font loads: a saved UI family other than the reader family takes the UI
  // roles, so the reader path need not load its own UI sizes first (applyUiFontImpl clears this).
  const char* want = SETTINGS.uiFontFamilyName;
  const auto* family = want[0] != '\0' ? registry_.findFamily(want) : nullptr;
  uiWantsOwn_ = family != nullptr && offersUiFont(*family) && family->name != SETTINGS.sdFontFamilyName;
}

bool SdCardFontSystem::applyUiFontImpl(GfxRenderer& renderer, const char* want) {
  using ui_font::Source;
  uiWantsOwn_ = false;  // decided below; the fallback path may load the reader's UI sizes again
  const SdCardFontFamilyInfo* family = want[0] != '\0' ? registry_.findFamily(want) : nullptr;
  bool isReader = family != nullptr && manager_.currentFamilyName() == family->name;
#if CROSSPOINT_VECTOR_FONTS
  isReader = isReader || (family != nullptr && vectorFont_ && vectorFamily_ == family->name);
#endif
  const Source source = ui_font::sourceFor(want[0] != '\0', family != nullptr,
                                           family != nullptr && offersUiFont(*family), isReader);

  // Already loaded and the card was not rescanned since: put registrations and mappings back.
  if (source == Source::OwnFonts && uiOwnsFallbacks_ && uiFamily_ == family->name && uiDiscovery_ == discoveries_) {
    mapUiFont(renderer);
    snprintf(activeUiFontName_, sizeof(activeUiFontName_), "%s", want);
    return true;
  }

  // Anything else starts from no UI font of our own (and frees its RAM before loading another).
  unloadUiFont(renderer);
  activeUiFontName_[0] = '\0';
  if (source == Source::OwnFonts) {
    // The reader family's additive UI sizes are not needed while another family serves the UI.
    for (const auto& ui : kUiFontSizes) {
      if (renderer.fallbackFontFor(ui.fontId) != 0) renderer.setFallbackFont(ui.fontId, 0);
    }
    manager_.unloadExtras(renderer);
    if (loadUiFamily(*family, renderer)) {
      uiOwnsFallbacks_ = true;
      uiFamily_ = family->name;
      uiDiscovery_ = discoveries_;
      mapUiFont(renderer);
      snprintf(activeUiFontName_, sizeof(activeUiFontName_), "%s", want);
      LOG_INF("SDFS", "UI font: %s", want);
      return true;
    }
    unloadUiFont(renderer);
    LOG_ERR("SDFS", "UI font %s could not be loaded; using the default UI fonts", want);
  } else if (source == Source::Unavailable) {
    LOG_ERR("SDFS", "UI font %s is not on the card or not usable; using the default UI fonts", want);
  }

  // Default fonts: the reader family's UI sizes where it covers CJK (the embedded font tops up).
  setupUiFallbacks(renderer);
#if CROSSPOINT_VECTOR_FONTS
  if (vectorFont_) {
    if (const auto* readerFamily = registry_.findFamily(vectorFamily_)) setupVectorUiFallbacks(*readerFamily, renderer);
  }
#endif
  if (source == Source::ReaderFonts) {
    // Served only if the reader family really renders a UI role now.
    const int id = renderer.fallbackFontFor(kUiFontSizes[0].fontId);
    if (id != 0 && renderer.getFontMap().count(id) != 0) {
      snprintf(activeUiFontName_, sizeof(activeUiFontName_), "%s", want);
      return true;
    }
    return false;
  }
  return source == Source::Default;
}
