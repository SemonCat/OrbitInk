#pragma once

#include <SdCardFontManager.h>
#include <SdCardFontRegistry.h>

#include <VectorFontSupport.h>

#include <atomic>
#include <memory>
#include <vector>

class GfxRenderer;
class EmbeddedEpdFont;
class TtfEpdFont;
class VectorFontSource;

/// Facade that owns the SD card font registry, manager, and resolver logic.
/// Hides implementation details behind a single begin() + ensureLoaded() API.
class SdCardFontSystem {
 public:
  SdCardFontSystem();
  ~SdCardFontSystem();
  SdCardFontSystem(const SdCardFontSystem&) = delete;
  SdCardFontSystem& operator=(const SdCardFontSystem&) = delete;
  /// Discover SD card fonts and load user's saved selection. Call once during setup.
  void begin(GfxRenderer& renderer);

  /// Ensure the correct SD font family is loaded for the current settings.
  /// Call before entering the reader or after settings change.
  /// Also re-discovers if the registry has been marked dirty (e.g. by web upload).
  void ensureLoaded(GfxRenderer& renderer);
  // Destructor needs EmbeddedEpdFont complete: defined in the .cpp.

  /// Resolve an SD card font ID from family name + reader point size.
  /// Returns 0 if not found. Used by CrossPointSettings::getReaderFontId().
  int resolveFontId(const char* familyName, uint8_t pointSize) const;

  /// UI-subset images: the reader selection is OrbitInk Kai (or the legacy name read through it)
  /// but the basic Chinese font is not on the card, so books read with the built-in font this boot.
  bool readerWaitsForBaseFont() const;

  /// Access the registry (e.g. for settings UI to enumerate available fonts).
  const SdCardFontRegistry& registry() const { return registry_; }

  /// Non-const access to the registry (for FontInstaller).
  SdCardFontRegistry& registry() { return registry_; }

  /// Mark the registry as needing re-discovery.
  /// Thread-safe: can be called from the web server task.
  void markRegistryDirty() { registryDirty_.store(true, std::memory_order_release); }

  /// If the registry is dirty, re-scan the SD card now and clear the flag.
  /// Used by the web UI so uploaded/deleted fonts appear in the list
  /// without waiting for the reader activity to run ensureLoaded().
  void refreshIfDirty() {
    if (registryDirty_.exchange(false, std::memory_order_acquire)) {
      registry_.discover();
      ++discoveries_;
    }
  }

  // ---- UI font (CrossPoint 2.1 Display -> UI font; policy in util/UiFontPolicy.h) ----------------
  // Applies `familyName` ("" = default) as the UI font now, then tops up any UI role still without
  // a CJK font with the embedded font. True when the request is served; false leaves the default
  // UI fonts in place (the caller restores the previous choice and says so). Caller holds the
  // RenderLock when a render task exists. Does not change or save SETTINGS.
  bool applyUiFont(GfxRenderer& renderer, const char* familyName);
  // Name of the family rendering the UI font right now; "" = default.
  const char* activeUiFontName() const { return activeUiFontName_; }
  // Listed in the UI-font picker (every UI size as .cpfont/embedded, or a vector file on X4C).
  static bool offersUiFont(const SdCardFontFamilyInfo& family);

 private:
  // Load the active SD family at the built-in UI point sizes and register each
  // as a size-matched CJK fallback for the corresponding UI font, so CJK book
  // titles/list rows render at the same size as the surrounding Latin UI text.
  // No-op when no SD family is loaded. Safe to call repeatedly (sizes already
  // loaded are reused).
  void setupUiFallbacks(GfxRenderer& renderer);
  void ensureLoadedImpl(GfxRenderer& renderer);
  // UI font: SETTINGS.uiFontFamilyName applied after every reader-font change (begin/ensureLoaded).
  bool applyUiFontImpl(GfxRenderer& renderer, const char* familyName);
  bool loadUiFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer);
  void unloadUiFont(GfxRenderer& renderer);
  void mapUiFont(GfxRenderer& renderer) const;
  // A separate family loaded for the UI roles only; never the reader family (same ids would collide).
  SdCardFontManager uiManager_;
  bool uiOwnsFallbacks_ = false;
  bool uiWantsOwn_ = false;  // set by noteUiFontIntent() for the reader load that follows it
  void noteUiFontIntent();
  std::string uiFamily_;
  uint32_t uiDiscovery_ = 0;
  int uiRoleIds_[3] = {};
  char activeUiFontName_[32] = "";
  uint32_t discoveries_ = 0;  // registry_.discover() count, so a rescanned card reloads the UI font
  // manager_.loadFamily(), plus, in embedded-font images only: a legacy zh-TW family whose file at
  // this size does not load (corrupt, truncated) is read through the embedded family at the same
  // size. Nothing on the card is changed and the setting keeps its name, so the files win again as
  // soon as they load. Every other family fails exactly as before.
  bool loadReaderFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer, uint8_t pointSize);
  // The embedded family is standing in for a legacy zh-TW family that did not load.
  bool legacyFallback_ = false;
  // X4C: the embedded family reads for a KaiPixel the user picked that did not load this boot (no
  // PSRAM, a refused allocation, a bad file). The setting keeps its family and size; the next boot
  // or font change tries KaiPixel again. Empty otherwise. `standInSize_`: the size it was asked for.
  std::string standInFor_;
  uint8_t standInSize_ = 0;
  // A failed load of this family keeps the saved selection (ZhTwHqFont::pixelFailureKeepsSelection).
  static bool keepsSelectionOnFailure(const std::string& family);
  // Embedded-font images: any UI role still without a CJK fallback (a built-in or Latin-only
  // reader family, or one without the UI size) gets OrbitInk Kai at the UI size, so the zh-TW UI
  // never shows tofu whatever the reader font is. Unused instances drop their glyph cache.
  void ensureEmbeddedUiFallbacks(GfxRenderer& renderer);
  std::vector<std::unique_ptr<EmbeddedEpdFont>> embeddedUi_;
  std::vector<int> embeddedUiIds_;

#if CROSSPOINT_VECTOR_FONTS
  // X4C vector path (VectorFontSupport.h). True when the family is now rendered from its
  // TTF/OTF/TTC file; false sends the caller to the .cpfont path (PSRAM short, or the file failed).
  bool loadVectorFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer, bool registryWasDirty);
  void unloadVector(GfxRenderer& renderer);
  void setupVectorUiFallbacks(const SdCardFontFamilyInfo& family, GfxRenderer& renderer);
  std::unique_ptr<VectorFontSource> vectorSource_;
  std::unique_ptr<TtfEpdFont> vectorFont_;
  std::string vectorFamily_;
  int vectorFontId_ = 0;
  // UI-size TTF faces for a vector-only family (sharing vectorSource_), with their renderer ids.
  std::vector<std::unique_ptr<TtfEpdFont>> vectorUiFonts_;
  std::vector<int> vectorUiIds_;
  // UI font from a vector-only family: its own source and faces, apart from the reader's.
  std::unique_ptr<VectorFontSource> uiVectorSource_;
  std::vector<std::unique_ptr<TtfEpdFont>> uiVectorFaces_;
  std::vector<int> uiVectorIds_;
#endif

  SdCardFontRegistry registry_;
  SdCardFontManager manager_;
  std::atomic<bool> registryDirty_{false};
};

// Global SD card font system instance (defined in main.cpp).
extern SdCardFontSystem sdFontSystem;
