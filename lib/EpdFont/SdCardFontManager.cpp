#include "SdCardFontManager.h"

#include <EmbeddedEpdFont.h>
#include <EmbeddedFontAsset.h>
#include <EpdFontFamily.h>
#include <GfxRenderer.h>
#include <Logging.h>
#include <SdCardFont.h>
#include <SdCardFontRegistry.h>

#include <algorithm>
#include <new>

SdCardFontManager::~SdCardFontManager() {
  for (auto& lf : loaded_) destroy(lf);
}

void SdCardFontManager::destroy(LoadedFont& lf) {
  delete lf.font;
  delete lf.embedded;
  lf.font = nullptr;
  lf.embedded = nullptr;
}

int SdCardFontManager::loadEmbedded(const SdCardFontFileInfo& file, const char* familyName, GfxRenderer& renderer,
                                    const bool reader) {
  // Book text needs the full font (a UI-subset image without its SD copy loads no reader size);
  // UI sizes take the SD copy when attached, else the subset.
  const embedded_font::Asset* asset = reader ? embedded_font::readerAsset() : embedded_font::uiAsset();
  if (!asset) return 0;
  auto* font = new (std::nothrow) EmbeddedEpdFont();
  // X4C reader: 2-bit coverage for text AA (B/W pixels unchanged); UI sizes and the X3 stay 1-bit.
  const bool twoBit = reader && EmbeddedEpdFont::READER_TWO_BIT;
  const size_t cacheBytes = !reader  ? EmbeddedEpdFont::UI_CACHE_BYTES
                            : twoBit ? EmbeddedEpdFont::READER_CACHE_BYTES_2BIT
                                     : EmbeddedEpdFont::READER_CACHE_BYTES;
  if (!font || !font->load(*asset, file.pointSize, cacheBytes, twoBit)) {
    LOG_ERR("SDMGR", "Failed to load embedded %s size=%u", familyName, file.pointSize);
    delete font;
    return 0;
  }
  const int fontId = EmbeddedEpdFont::fontId(*asset, familyName, file.pointSize);
  if (renderer.getFontMap().count(fontId) != 0) {
    LOG_ERR("SDMGR", "Font ID %d collides with existing font, skipping embedded %s", fontId, familyName);
    delete font;
    return 0;
  }
  loaded_.push_back({nullptr, font, fontId, file.pointSize});
  renderer.insertFont(fontId, font->family());
  LOG_DBG("SDMGR", "Loaded embedded %s size=%u id=%d", familyName, file.pointSize, fontId);
  return fontId;
}

// FNV-1a continuation: seeds with contentHash, then hashes family name + point size.
// Produces a deterministic ID that is stable across load/unload cycles and reboots,
// and changes when font content changes (different header/TOC = different contentHash).
int SdCardFontManager::computeFontId(uint32_t contentHash, const char* familyName, uint8_t pointSize) {
  static constexpr uint32_t FNV_PRIME = 16777619u;
  uint32_t hash = contentHash;
  while (*familyName) {
    hash ^= static_cast<uint8_t>(*familyName++);
    hash *= FNV_PRIME;
  }
  hash ^= pointSize;
  hash *= FNV_PRIME;
  int id = static_cast<int>(hash);
  return id != 0 ? id : 1;  // 0 is reserved as "not found" sentinel
}

int SdCardFontManager::loadFile(const SdCardFontFileInfo& file, const char* familyName, GfxRenderer& renderer,
                                const bool reader) {
  if (file.embedded) return loadEmbedded(file, familyName, renderer, reader);
  auto* font = new (std::nothrow) SdCardFont();
  if (!font) {
    LOG_ERR("SDMGR", "Failed to allocate SdCardFont for %s", file.path.c_str());
    return 0;
  }

  if (!font->load(file.path.c_str())) {
    LOG_ERR("SDMGR", "Failed to load %s", file.path.c_str());
    delete font;
    return 0;
  }

  int fontId = computeFontId(font->contentHash(), familyName, file.pointSize);
  // Guard against collision with built-in font IDs (astronomically unlikely
  // with FNV-1a hashes, but provides a safety net)
  if (renderer.getFontMap().count(fontId) != 0) {
    LOG_ERR("SDMGR", "Font ID %d collides with existing font, skipping %s", fontId, file.path.c_str());
    delete font;
    return 0;
  }
  // X4C with PSRAM only (no-op elsewhere): glyphs read from SD stay in a bounded PSRAM cache, so a
  // later page or a page turned back to copies them instead of reading the card again.
  font->enableGlyphCache(reader);
  renderer.registerSdCardFont(fontId, font);
  loaded_.push_back({font, nullptr, fontId, file.pointSize});

  LOG_DBG("SDMGR", "Loaded %s size=%u id=%d styles=%u", file.path.c_str(), file.pointSize, fontId, font->styleCount());

  EpdFontFamily fontFamily(font->getEpdFont(0), font->getEpdFont(1), font->getEpdFont(2), font->getEpdFont(3));
  renderer.insertFont(fontId, fontFamily);
  return fontId;
}

bool SdCardFontManager::loadFamily(const SdCardFontFamilyInfo& family, GfxRenderer& renderer, uint8_t pointSize) {
  // Unload any previously loaded family first
  if (!loadedFamilyName_.empty()) {
    unloadAll(renderer);
  }

  const SdCardFontFileInfo* selected = family.findNearestSize(pointSize);
  if (!selected) {
    LOG_ERR("SDMGR", "Family %s has no files to load", family.name.c_str());
    return false;
  }

  if (loadFile(*selected, family.name.c_str(), renderer, /*reader=*/true) == 0) {
    return false;
  }

  loadedFamilyName_ = family.name;
  loadedPointSize_ = selected->pointSize;
  return true;
}

int SdCardFontManager::loadFamilyExtraSize(const SdCardFontFamilyInfo& family, GfxRenderer& renderer,
                                           uint8_t pointSize) {
  const SdCardFontFileInfo* file = family.findFile(pointSize);
  if (!file) return 0;  // family has no .cpfont at this exact size

  // Reuse an already-loaded font of the same size (e.g. when a reader size
  // happens to match a UI size) instead of double-loading the file.
  for (const auto& lf : loaded_) {
    if (lf.size == pointSize) return lf.fontId;
  }

  return loadFile(*file, family.name.c_str(), renderer, /*reader=*/false);
}

bool SdCardFontManager::reloadReaderSize(const SdCardFontFamilyInfo& family, GfxRenderer& renderer,
                                         const uint8_t pointSize) {
  if (loaded_.empty() || loadedFamilyName_ != family.name) {
    LOG_ERR("SDMGR", "reloadReaderSize called without %s loaded", family.name.c_str());
    return false;
  }

  const SdCardFontFileInfo* selected = family.findNearestSize(pointSize);
  if (!selected) {
    LOG_ERR("SDMGR", "Family %s has no files to load", family.name.c_str());
    unloadAll(renderer);
    return false;
  }
  if (selected->pointSize == loaded_.front().size) {
    return true;  // already the wanted size; extras untouched
  }

  // Free the outgoing reader font BEFORE loading the new one: on a device with ~380KB and no
  // PSRAM, holding two full interval tables at once to make the swap "atomic" is exactly the
  // allocation peak worth avoiding. The caller's preconditions guarantee nothing else refers to
  // this font -- the UI fallback map points only at extra sizes, which are a different size and
  // therefore a different LoadedFont.
  LoadedFont outgoing = loaded_.front();
  renderer.removeFont(outgoing.fontId);  // erases from fontMap and sdCardFonts_ together
  destroy(outgoing);
  loaded_.erase(loaded_.begin());

  const int fontId = loadFile(*selected, family.name.c_str(), renderer, /*reader=*/true);
  if (fontId == 0) {
    // No old font left to fall back to. Unload the rest so the manager is in the same
    // everything-gone state a failed loadFamily() leaves behind, and the caller's existing
    // failure handling (clear the family setting) applies unchanged.
    unloadAll(renderer);
    return false;
  }

  // loadFile() appended the new font; getFontId() reads loaded_.front(), so rotate it to the
  // front to restore the "reader font is first" invariant.
  std::rotate(loaded_.begin(), loaded_.end() - 1, loaded_.end());
  loadedPointSize_ = selected->pointSize;
  return true;
}

void SdCardFontManager::unloadAll(GfxRenderer& renderer) {
  // Drop UI CJK fallbacks before the SD fonts they point at are freed.
  renderer.clearFallbackFonts();
  renderer.clearSdCardFonts();
  for (auto& lf : loaded_) {
    renderer.removeFont(lf.fontId);
    destroy(lf);
  }
  loaded_.clear();
  loadedFamilyName_.clear();
  loadedPointSize_ = 0;
}

void SdCardFontManager::unloadOwn(GfxRenderer& renderer) {
  for (auto& lf : loaded_) {
    renderer.removeFont(lf.fontId);  // its font-map entry and its SD-font registration only
    destroy(lf);
  }
  loaded_.clear();
  loadedFamilyName_.clear();
  loadedPointSize_ = 0;
}

void SdCardFontManager::unloadExtras(GfxRenderer& renderer) {
  if (loaded_.size() <= 1) return;
  for (size_t i = 1; i < loaded_.size(); ++i) {
    renderer.removeFont(loaded_[i].fontId);
    destroy(loaded_[i]);
  }
  loaded_.resize(1);
}

void SdCardFontManager::reregister(GfxRenderer& renderer) const {
  for (const auto& lf : loaded_) {
    if (lf.font != nullptr) renderer.registerSdCardFont(lf.fontId, lf.font);
  }
}

std::vector<int> SdCardFontManager::fontIds() const {
  std::vector<int> ids;
  ids.reserve(loaded_.size());
  for (const auto& lf : loaded_) ids.push_back(lf.fontId);
  return ids;
}

int SdCardFontManager::getFontId(const std::string& familyName) const {
  if (familyName != loadedFamilyName_ || loaded_.empty()) return 0;
  return loaded_.front().fontId;
}
