#pragma once

#include <Print.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Epub/BookMetadataCache.h"
#include "Epub/css/CssParser.h"

class ZipFile;

class Epub {
 public:
  // Why a sleep cover was not built (generatePanelCoverBmp() / generateContrastCoverBmp()).
  //   NoSource: the book names no JPG or PNG cover (a property of the book file).
  //   Decode: the cover entry could not be read from the EPUB, or its image did not convert, while
  //     every write succeeded (a corrupt image; a decoder allocation failure also lands here).
  //   Transient: card or setup trouble (open, write, close, rename, metadata not loaded).
  enum class CoverBuildFailure : uint8_t { None, NoSource, Decode, Transient };

 private:
  // the ncx file (EPUB 2)
  std::string tocNcxItem;
  // the nav file (EPUB 3)
  std::string tocNavItem;
  // where is the EPUBfile?
  std::string filepath;
  // the base path for items in the EPUB file
  std::string contentBasePath;
  // Uniq cache key based on filepath
  std::string cachePath;
  // Spine and TOC cache
  std::unique_ptr<BookMetadataCache> bookMetadataCache;
  // CSS parser for styling
  std::unique_ptr<CssParser> cssParser;
  // CSS files
  std::vector<std::string> cssFiles;
  mutable int validatedHtmlSpine = -1;

  bool findContentOpfFile(std::string* contentOpfFile) const;
  bool parseContentOpf(BookMetadataCache::BookMetadata& bookMetadata, bool writeSpineEntries = true);
  bool parseTocNcxFile() const;
  bool parseTocNavFile() const;
  void discoverCssFilesFromZip();
  bool parseCssFiles() const;
  // Shared by both generateThumbBmp() overloads: decodes the cover image and
  // writes it to outputPath at (targetWidth, targetHeight), cover-cropped or
  // letterbox-contained per `crop`. Writes an empty placeholder on failure so
  // generation isn't retried every call.
  bool generateThumbBmpAtSize(const std::string& outputPath, int targetWidth, int targetHeight, bool crop) const;
  // Shared by the panel and Contrast sleep covers: extracts the JPG/PNG cover and writes
  // `coverPath` through a .tmp file renamed only after a complete decode and write. `levels` set:
  // the panel-level 2-bit cover; null: the 1-bit Contrast cover.
  bool generateSleepCoverBmp(const std::string& coverPath, bool cropped, int width, int height,
                             const uint8_t* levels, const char* kind, CoverBuildFailure* why) const;

 public:
  explicit Epub(std::string filepath, const std::string& cacheDir) : filepath(std::move(filepath)) {
    // create a cache key based on the filepath
    cachePath = cacheDir + "/epub_" + std::to_string(std::hash<std::string>{}(this->filepath));
  }
  ~Epub() = default;
  std::string& getBasePath() { return contentBasePath; }
  bool load(bool buildIfMissing = true, bool skipLoadingCss = false);
  // Lightweight alternative to load(true, ...) for a book that has never been
  // opened: parses content.opf for title/author/cover only (no spine/TOC, no
  // book.bin written), then generateThumbBmp() works normally off the result.
  // Returns true immediately if a real or metadata-only cache is already loaded.
  bool loadMetadataOnly();
  bool clearCache() const;
  void setupCacheDir() const;
  const std::string& getCachePath() const;
  const std::string& getPath() const;
  const std::string& getTitle() const;
  const std::string& getAuthor() const;
  const std::string& getLanguage() const;
  // Series name (empty if the book has no series metadata) and index (-1.0f if no index was
  // given). Sourced from calibre:series/calibre:series_index if present, else an EPUB3
  // belongs-to-collection entry -- see ContentOpfParser.
  const std::string& getSeries() const;
  float getSeriesIndex() const;
  std::string getCoverBmpPath(bool cropped = false) const;
  bool generateCoverBmp(bool cropped = false) const;
  // Unfiltered full-screen sleep cover dithered to the panel's gray levels (black, dark, light,
  // white), callers pass them sanitized. A versioned file per crop mode, target size and levels,
  // e.g. cover_p1_crop_480x800_002b7dff.bmp, so another panel or screen never reuses it and the
  // legacy cover.bmp / cover_crop.bmp stay for the cover filters and older firmware.
  std::string getPanelCoverBmpPath(bool cropped, int width, int height, const uint8_t levels[4]) const;
  // Writes a .tmp file and renames it only after a complete decode and write, so an interrupted
  // conversion never leaves a partial cover under the final name. An existing file is kept.
  bool generatePanelCoverBmp(bool cropped, int width, int height, const uint8_t levels[4],
                             CoverBuildFailure* why = nullptr) const;
  // X3 sleep cover under the Contrast filters (and its inverted variant): 1-bit, the Contrast tone
  // and error diffusion (JpegToBmpConverter::jpegFileToContrastBmpStream()), sized and fitted like
  // the panel cover. Its own versioned name per crop mode and target size, e.g.
  // cover_c1_crop_528x792.bmp, beside the legacy cover the X4C and the X4 keep using.
  std::string getContrastCoverBmpPath(bool cropped, int width, int height) const;
  // Atomic like generatePanelCoverBmp(); an existing file is kept.
  bool generateContrastCoverBmp(bool cropped, int width, int height, CoverBuildFailure* why = nullptr) const;
  std::string getThumbBmpPath() const;
  // Continue Reading card thumbnail: height-only, 0.6:1 width:height assumption,
  // cover-crop scaled (may overflow the nominal width -- see generateThumbBmp(int)).
  std::string getThumbBmpPath(int height) const;
  // Exact-size thumbnail (e.g. a grid cell): both dimensions explicit, so the
  // cache filename changes whenever the target box does -- a stale entry from a
  // different box size is simply never looked up, not misrendered.
  std::string getThumbBmpPath(int width, int height) const;
  // Cover-crop scaled to (height*0.6, height); may overflow the nominal width
  // to fill both dimensions (see JpegToBmpConverter's crop=true doc). Intended
  // for the Continue Reading card, which crops at draw time.
  bool generateThumbBmp(int height) const;
  // Letterbox-contained to exactly (width, height): neither output dimension
  // ever exceeds the target, so a caller drawing at that exact box size needs
  // no further scaling. Intended for grid cells, which center instead of crop.
  bool generateThumbBmp(int width, int height) const;
  uint8_t* readItemContentsToBytes(const std::string& itemHref, size_t* size = nullptr,
                                   bool trailingNullByte = false) const;
  bool readItemContentsToStream(const std::string& itemHref, Print& out, size_t chunkSize,
                                bool allowEarlyStop = false) const;
  // Reuse extracted chapter HTML only after checking its CRC against the current archive.
  bool readSpineContentsToStream(int spineIndex, Print& out, size_t chunkSize, bool allowEarlyStop = false) const;
  // Extract an item to a file on SD. On failure the partial file is removed.
  bool extractItemToFile(const std::string& itemHref, const std::string& destPath) const;
  bool getItemSize(const std::string& itemHref, size_t* size) const;
  BookMetadataCache::SpineEntry getSpineItem(int spineIndex) const;
  BookMetadataCache::TocEntry getTocItem(int tocIndex) const;
  int getSpineItemsCount() const;
  int getTocItemsCount() const;
  int getSpineIndexForTocIndex(int tocIndex) const;
  int getTocIndexForSpineIndex(int spineIndex) const;
  size_t getCumulativeSpineItemSize(int spineIndex) const;
  int getSpineIndexForTextReference() const;

  size_t getBookSize() const;
  float calculateProgress(int currentSpineIndex, float currentSpineRead) const;
  CssParser* getCssParser() const { return cssParser.get(); }
  int resolveHrefToSpineIndex(const std::string& href) const;
};
