#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "VectorFontSupport.h"

struct SdCardFontFileInfo {
  std::string path;   // v4 on-disk naming: "/<root>/<Family>/<Family>_<size>.cpfont"
                      // where <root> is "/.fonts" (preferred, hidden) or "/fonts" (visible).
                      // e.g. "/.fonts/NotoSansCJK/NotoSansCJK_14.cpfont"
  uint8_t pointSize;  // parsed from filename: 14
  uint8_t style;      // always 0 in v4 (all 4 styles bundled in one file);
                      // kept for potential future formats
  // Rendered by the embedded font (EmbeddedFontAsset.h) instead of a file; `path` is empty.
  bool embedded = false;
};

struct SdCardFontFamilyInfo {
  std::string name;  // directory name, e.g. "NotoSansCJK"
  std::vector<SdCardFontFileInfo> files;
  // X4C vector builds only (VectorFontSupport.h): one .ttf/.otf/.ttc/.otc in the family folder,
  // rendered at any size while PSRAM allows. The family's .cpfont files above stay its fallback.
  // Empty everywhere else, so the X3 never sees a vector font.
  std::string vectorPath;
  bool hasVector() const { return !vectorPath.empty(); }
  // What the font picker shows; the embedded family has its own typeface name, every other
  // family shows its directory name.
  std::string displayName;
  const std::string& label() const { return displayName.empty() ? name : displayName; }
  // True when at least one size is an actual file on the card (or a vector file).
  bool hasRealFiles() const;
  // Point sizes provided by real .cpfont files only.
  uint32_t realSizeMask() const;

  const SdCardFontFileInfo* findFile(uint8_t size, uint8_t style = 0) const;
  // Installed file closest to `pointSize` (ties → smaller). nullptr when the
  // family ships nothing in `style`.
  const SdCardFontFileInfo* findNearestSize(uint8_t pointSize, uint8_t style = 0) const;
  bool hasSize(uint8_t size) const;
  std::vector<uint8_t> availableSizes() const;
};

class SdCardFontRegistry {
 public:
  static constexpr int MAX_SD_FAMILIES = 128;
  // Two top-level roots are scanned at discovery time. Hidden is preferred
  // when creating new installs; both are read from if present.
  static constexpr const char* FONTS_DIR_HIDDEN = "/.fonts";
  static constexpr const char* FONTS_DIR_VISIBLE = "/fonts";

  // Returns the existing root for `familyName` (the one that contains
  // /<root>/<familyName>/), or nullptr if the family is not installed in
  // either root. Used by writers to keep re-installs in their existing dir.
  static const char* findFamilyRoot(const char* familyName);

  // Returns the root path that should be used when creating a brand-new
  // family on disk (no prior install): the existing root if exactly one of
  // the two roots exists, otherwise the hidden root.
  static const char* defaultWriteRoot();

  // Scan SD card, populate families_. Returns true if any families found.
  bool discover();

  const std::vector<SdCardFontFamilyInfo>& getFamilies() const { return families_; }
  const SdCardFontFamilyInfo* findFamily(const std::string& name) const;
  // findFamily(), except that a stored legacy zh-TW family name (EmbeddedFontAsset.h
  // LEGACY_SD_FAMILY) whose files are all gone resolves to the embedded family, so the setting
  // stays readable at its size and the SD family wins again as soon as its files are back.
  // Without an embedded font this is findFamily().
  const SdCardFontFamilyInfo* findFamilyOrEmbedded(const std::string& name) const;

  // Embedded builds: adds the embedded family (all its sizes) and fills the sizes a legacy zh-TW
  // family is missing on the card with embedded entries. Real files always win. Pure (host tests);
  // discover() applies it when an embedded font is linked.
  static void addEmbeddedFamilies(std::vector<SdCardFontFamilyInfo>& families);
  int getFamilyIndex(const std::string& name) const;
  int getFamilyCount() const { return static_cast<int>(families_.size()); }

 private:
  std::vector<SdCardFontFamilyInfo> families_;  // sorted alphabetically

  static bool parseFilename(const char* filename, uint8_t& size, uint8_t& style);

 public:
  // Pure helpers (host tests). A TrueType/OpenType file or collection, case-insensitive.
  static bool isVectorFontFilename(const char* filename);
  // Of two vector files in one family folder, should `candidate` replace `current` as the one the
  // family renders? The regular upright design wins over bold/italic/light/... files; between
  // equals the alphabetically first name, so the choice never depends on directory order.
  static bool preferVectorFile(const char* candidate, const char* current);

 private:
  static void scanDirectory(const char* dirPath, SdCardFontFamilyInfo& family);
  // Scan one root (e.g. "/.fonts"), append families to `out`, dedup by name.
  static void scanRoot(const char* rootPath, std::vector<SdCardFontFamilyInfo>& out);
};
