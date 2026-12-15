#include "BookMetadataCache.h"

#include <BufferedFile.h>
#include <Logging.h>
#include <Serialization.h>
#include <Utf8.h>
#include <ZipFile.h>

#include <deque>
#include <string_view>

#include "FsHelpers.h"

namespace {
// v9: added series name + series index (calibre/EPUB3 collection)
// v10: ignore ambiguous guide text references
// v11: reparse namespace-aware OPF/DC fields and chunk-independent author names
constexpr uint8_t BOOK_CACHE_VERSION = 11;
constexpr char bookBinFile[] = "/book.bin";
constexpr char tmpSpineBinFile[] = "/spine.bin.tmp";
constexpr char tmpTocBinFile[] = "/toc.bin.tmp";
// Buffer size for the buildBookBin streams. 3 buffers x 4KB, transient (freed on
// return); 4KB = 8 SD sectors per transfer, enough to stop the sector-cache thrash.
constexpr size_t BUILD_IO_BUFFER_SIZE = 4096;

// Entry (de)serializers, templated so they run over HalFile and the Buffered*
// wrappers alike (two instantiations each -- a few hundred bytes of flash, in
// exchange for the build path streaming at SD speed instead of per-pod).
template <typename F>
uint32_t writeSpineEntryTo(F& file, const BookMetadataCache::SpineEntry& entry) {
  const uint32_t pos = file.position();
  serialization::writeString(file, entry.href);
  serialization::writePod(file, entry.cumulativeSize);
  serialization::writePod(file, entry.tocIndex);
  return pos;
}

template <typename F>
uint32_t writeTocEntryTo(F& file, const BookMetadataCache::TocEntry& entry) {
  const uint32_t pos = file.position();
  serialization::writeString(file, entry.title);
  serialization::writeString(file, entry.href);
  serialization::writeString(file, entry.anchor);
  serialization::writePod(file, entry.level);
  serialization::writePod(file, entry.spineIndex);
  return pos;
}

template <typename F>
bool readSpineEntryFrom(F& file, BookMetadataCache::SpineEntry& entry) {
  return serialization::readString(file, entry.href) &&
         file.read(&entry.cumulativeSize, sizeof(entry.cumulativeSize)) == sizeof(entry.cumulativeSize) &&
         file.read(&entry.tocIndex, sizeof(entry.tocIndex)) == sizeof(entry.tocIndex);
}

template <typename F>
bool readTocEntryFrom(F& file, BookMetadataCache::TocEntry& entry) {
  return serialization::readString(file, entry.title) && serialization::readString(file, entry.href) &&
         serialization::readString(file, entry.anchor) &&
         file.read(&entry.level, sizeof(entry.level)) == sizeof(entry.level) &&
         file.read(&entry.spineIndex, sizeof(entry.spineIndex)) == sizeof(entry.spineIndex);
}

template <typename F>
BookMetadataCache::SpineEntry readSpineEntryFrom(F& file) {
  BookMetadataCache::SpineEntry entry;
  if (!readSpineEntryFrom(file, entry)) return {};
  return entry;
}

template <typename F>
BookMetadataCache::TocEntry readTocEntryFrom(F& file) {
  BookMetadataCache::TocEntry entry;
  if (!readTocEntryFrom(file, entry)) return {};
  return entry;
}
}  // namespace

/* ============= WRITING / BUILDING FUNCTIONS ================ */

bool BookMetadataCache::beginWrite() {
  buildMode = true;
  spineCount = 0;
  tocCount = 0;
  LOG_DBG("BMC", "Entering write mode");
  return true;
}

bool BookMetadataCache::beginContentOpfPass() {
  LOG_DBG("BMC", "Beginning content opf pass");

  // Open spine file for writing
  if (!Storage.openFileForWrite("BMC", cachePath + tmpSpineBinFile, spineFile)) {
    return false;
  }
  // Wrapper OOM is fine: createSpineEntry falls back to unbuffered writes.
  passOut = makeUniqueNoThrow<serialization::BufferedFileWriter>(spineFile, BUILD_IO_BUFFER_SIZE);
  return true;
}

bool BookMetadataCache::endContentOpfPass() {
  const bool flushed = !passOut || passOut->flush();
  passOut.reset();
  // Explicit close() required: member variable persists beyond function scope
  spineFile.close();
  if (!flushed) {
    LOG_ERR("BMC", "Failed writing spine tmp file");
  }
  return flushed;
}

bool BookMetadataCache::beginTocPass() {
  LOG_DBG("BMC", "Beginning toc pass");

  if (!Storage.openFileForRead("BMC", cachePath + tmpSpineBinFile, spineFile)) {
    return false;
  }
  if (!Storage.openFileForWrite("BMC", cachePath + tmpTocBinFile, tocFile)) {
    // Explicit close() required: member variable persists beyond function scope
    spineFile.close();
    return false;
  }

  spineHrefIndex.reset();
  spineHrefIndexCount = 0;
  if (spineCount >= LARGE_SPINE_THRESHOLD) {
    spineHrefIndex = makeUniqueNoThrow<SpineHrefIndexEntry[]>(spineCount);
    if (!spineHrefIndex) {
      // createTocEntry then scans the spine file for every TOC entry: slower, same results.
      LOG_ERR("BMC", "Failed to allocate %u B spine href index; scanning %u spine items per TOC entry",
              static_cast<unsigned>(spineCount * sizeof(SpineHrefIndexEntry)), static_cast<unsigned>(spineCount));
    }
  }
  if (spineHrefIndex) {
    spineFile.seek(0);
    for (uint16_t i = 0; i < spineCount; i++) {
      auto entry = readSpineEntry(spineFile);
      SpineHrefIndexEntry& idx = spineHrefIndex[i];
      idx.hrefHash = fnvHash64(entry.href);
      idx.hrefLen = static_cast<uint16_t>(entry.href.size());
      idx.spineIndex = static_cast<int16_t>(i);
    }
    spineHrefIndexCount = spineCount;
    std::sort(spineHrefIndex.get(), spineHrefIndex.get() + spineHrefIndexCount,
              [](const SpineHrefIndexEntry& a, const SpineHrefIndexEntry& b) {
                return a.hrefHash < b.hrefHash || (a.hrefHash == b.hrefHash && a.hrefLen < b.hrefLen);
              });
    spineFile.seek(0);
    LOG_DBG("BMC", "Using fast index for %d spine items", spineCount);
  }

  // Wrapper OOM is fine: createTocEntry falls back to unbuffered writes.
  passOut = makeUniqueNoThrow<serialization::BufferedFileWriter>(tocFile, BUILD_IO_BUFFER_SIZE);
  return true;
}

bool BookMetadataCache::endTocPass() {
  const bool flushed = !passOut || passOut->flush();
  passOut.reset();
  if (!flushed) {
    LOG_ERR("BMC", "Failed writing toc tmp file");
  }
  // Explicit close() required: member variables persist beyond function scope
  tocFile.close();
  spineFile.close();

  spineHrefIndex.reset();
  spineHrefIndexCount = 0;

  return flushed;
}

bool BookMetadataCache::endWrite() {
  if (!buildMode) {
    LOG_DBG("BMC", "endWrite called but not in build mode");
    return false;
  }

  buildMode = false;
  LOG_DBG("BMC", "Wrote %d spine, %d TOC entries", spineCount, tocCount);
  return true;
}

bool BookMetadataCache::buildBookBin(const std::string& epubPath, const BookMetadata& metadata) {
  // Open all three files, writing to meta, reading from spine and toc
  if (!Storage.openFileForWrite("BMC", cachePath + bookBinFile, bookFile)) {
    return false;
  }

  if (!Storage.openFileForRead("BMC", cachePath + tmpSpineBinFile, spineFile)) {
    // Explicit close() required: member variable persists beyond function scope
    bookFile.close();
    return false;
  }

  if (!Storage.openFileForRead("BMC", cachePath + tmpTocBinFile, tocFile)) {
    // Explicit close() required: member variables persist beyond function scope
    bookFile.close();
    spineFile.close();
    return false;
  }

  // Buffered streams for the whole build: every access below is sequential per
  // file, but interleaved ACROSS files, which thrashes SdFat's single shared
  // sector cache when unbuffered (one 512B SD transaction per 4-byte pod --
  // measured 31s for a 1,732-spine omnibus). Three 4KB buffers, freed on return.
  serialization::BufferedFileWriter bookOut(bookFile, BUILD_IO_BUFFER_SIZE);
  serialization::BufferedFileReader spineIn(spineFile, BUILD_IO_BUFFER_SIZE);
  serialization::BufferedFileReader tocIn(tocFile, BUILD_IO_BUFFER_SIZE);

  constexpr uint32_t headerASize = sizeof(uint32_t) /* fork magic */ + sizeof(BOOK_CACHE_VERSION) +
                                   /* LUT Offset */ sizeof(uint32_t) + sizeof(spineCount) + sizeof(tocCount);
  const uint32_t metadataSize = metadata.title.size() + metadata.author.size() + metadata.language.size() +
                                metadata.coverItemHref.size() + metadata.textReferenceHref.size() +
                                metadata.series.size() + sizeof(uint32_t) * 6 + sizeof(metadata.seriesIndex);
  const uint32_t lutSize = sizeof(uint32_t) * spineCount + sizeof(uint32_t) * tocCount;
  const uint32_t lutOffset = headerASize + metadataSize;

  // Header A
  serialization::writeForkMagic(bookOut);
  serialization::writePod(bookOut, BOOK_CACHE_VERSION);
  serialization::writePod(bookOut, lutOffset);
  serialization::writePod(bookOut, spineCount);
  serialization::writePod(bookOut, tocCount);
  // Metadata
  serialization::writeString(bookOut, metadata.title);
  serialization::writeString(bookOut, metadata.author);
  serialization::writeString(bookOut, metadata.language);
  serialization::writeString(bookOut, metadata.coverItemHref);
  serialization::writeString(bookOut, metadata.textReferenceHref);
  serialization::writeString(bookOut, metadata.series);
  serialization::writePod(bookOut, metadata.seriesIndex);

  // Loop through spine entries, writing LUT positions
  spineIn.seek(0);
  for (int i = 0; i < spineCount; i++) {
    const uint32_t pos = spineIn.position();
    readSpineEntryFrom(spineIn);
    serialization::writePod(bookOut, pos + lutOffset + lutSize);
  }
  // Total size of the spine tmp file: entries land in book.bin after the toc LUT
  // and the full spine block, so toc LUT positions are offset by it.
  const auto spineBytes = static_cast<uint32_t>(spineIn.position());

  // Loop through toc entries, writing LUT positions
  tocIn.seek(0);
  for (int i = 0; i < tocCount; i++) {
    const uint32_t pos = tocIn.position();
    readTocEntryFrom(tocIn);
    serialization::writePod(bookOut, pos + lutOffset + lutSize + spineBytes);
  }

  // LUTs complete
  // Loop through spines from spine file matching up TOC indexes, calculating cumulative size and writing to book.bin

  // Build spineIndex->tocIndex mapping in one pass (O(n) instead of O(n*m))
  std::deque<int16_t> spineToTocIndex(spineCount, -1);
  tocIn.seek(0);
  for (int j = 0; j < tocCount; j++) {
    auto tocEntry = readTocEntryFrom(tocIn);
    if (tocEntry.spineIndex >= 0 && tocEntry.spineIndex < spineCount) {
      if (spineToTocIndex[tocEntry.spineIndex] == -1) {
        spineToTocIndex[tocEntry.spineIndex] = static_cast<int16_t>(j);
      }
    }
  }

  ZipFile zip(epubPath);
  // Pre-open zip file to speed up size calculations
  if (!zip.open()) {
    LOG_ERR("BMC", "Could not open EPUB zip for size calculations");
    // Explicit close() required: member variables persist beyond function scope
    bookFile.close();
    spineFile.close();
    tocFile.close();
    return false;
  }
  // NOTE: We intentionally skip calling loadAllFileStatSlims() here.
  // For large EPUBs (2000+ chapters), pre-loading all ZIP central directory entries
  // into memory causes OOM crashes on ESP32-C3's limited ~380KB RAM.
  // Instead, for large books we use a one-pass batch lookup that scans the ZIP
  // central directory once and matches against spine targets using hash comparison.
  // This is O(n*log(m)) instead of O(n*m) while avoiding memory exhaustion.
  // See: https://github.com/crosspoint-reader/crosspoint-reader/issues/134

  // Large spines look sizes up in bounded chunks (CrossPoint #3733): one central-directory scan
  // per chunk with at most SIZE_BATCH targets alive, instead of one target per spine item (a
  // 5,000-item book needed ~100 KB at once and aborted on a failed allocation). The chunk arrays
  // are nothrow; on OOM the chunk halves, and at the floor every item uses the per-entry lookup.
  const bool useBatchSizes = spineCount >= LARGE_SPINE_THRESHOLD;
  std::unique_ptr<ZipFile::SizeTarget[]> targets;
  std::unique_ptr<uint32_t[]> chunkSizes;
  size_t chunkCapacity = 0;
  if (useBatchSizes) {
    for (size_t want = std::min<size_t>(SIZE_BATCH, spineCount); want >= MIN_SIZE_BATCH; want /= 2) {
      targets = makeUniqueNoThrow<ZipFile::SizeTarget[]>(want);
      chunkSizes = makeUniqueNoThrow<uint32_t[]>(want);
      if (targets && chunkSizes) {
        chunkCapacity = want;
        break;
      }
      targets.reset();
      chunkSizes.reset();
    }
    LOG_DBG("BMC", "Chunked size lookup for %d spine items (%u per scan)", spineCount,
            static_cast<unsigned>(chunkCapacity));
  }
  size_t chunkStart = 0;
  size_t chunkCount = 0;

  uint32_t cumSize = 0;
  spineIn.seek(0);
  int lastSpineTocIndex = -1;
  for (int i = 0; i < spineCount; i++) {
    if (chunkCapacity > 0 && static_cast<size_t>(i) == chunkStart + chunkCount) {
      // Next chunk: read its hrefs ahead, look them up in one scan, then rewind and stream on.
      const uint32_t resume = spineIn.position();
      chunkStart = static_cast<size_t>(i);
      chunkCount = std::min(chunkCapacity, static_cast<size_t>(spineCount) - chunkStart);
      for (size_t k = 0; k < chunkCount; ++k) {
        const std::string path = FsHelpers::normalisePath(readSpineEntryFrom(spineIn).href);
        targets[k] = {ZipFile::fnvHash64(path.c_str(), path.size()), static_cast<uint16_t>(path.size()),
                      static_cast<uint16_t>(k)};
        chunkSizes[k] = 0;
      }
      std::sort(targets.get(), targets.get() + chunkCount, [](const ZipFile::SizeTarget& a, const ZipFile::SizeTarget& b) {
        return a.hash < b.hash || (a.hash == b.hash && a.len < b.len);
      });
      const int matched = zip.fillUncompressedSizes(targets.get(), chunkCount, chunkSizes.get(), chunkCount);
      LOG_DBG("BMC", "Chunk %u+%u matched %d", static_cast<unsigned>(chunkStart), static_cast<unsigned>(chunkCount),
              matched);
      spineIn.seek(resume);
    }
    auto spineEntry = readSpineEntryFrom(spineIn);

    spineEntry.tocIndex = spineToTocIndex[i];

    // Not a huge deal if we don't fine a TOC entry for the spine entry, this is expected behaviour for EPUBs
    // Logging here is for debugging
    if (spineEntry.tocIndex == -1) {
      LOG_DBG("BMC", "Warning: Could not find TOC entry for spine item %d: %s, using title from last section", i,
              spineEntry.href.c_str());
      spineEntry.tocIndex = lastSpineTocIndex;
    }
    lastSpineTocIndex = spineEntry.tocIndex;

    size_t itemSize = chunkCapacity > 0 ? chunkSizes[static_cast<size_t>(i) - chunkStart] : 0;
    if (itemSize == 0) {
      // Unmatched in its batch (or no batch): one directory lookup, cursor-resumed.
      const std::string path = FsHelpers::normalisePath(spineEntry.href);
      if (!zip.getInflatedFileSize(path.c_str(), &itemSize)) {
        LOG_ERR("BMC", "Warning: Could not get size for spine item: %s", path.c_str());
      }
    }

    cumSize += itemSize;
    spineEntry.cumulativeSize = cumSize;

    // Write out spine data to book.bin
    writeSpineEntryTo(bookOut, spineEntry);
  }
  // Close opened zip file
  zip.close();

  // Loop through toc entries from toc file writing to book.bin
  tocIn.seek(0);
  for (int i = 0; i < tocCount; i++) {
    auto tocEntry = readTocEntryFrom(tocIn);
    writeTocEntryTo(bookOut, tocEntry);
  }

  const bool written = bookOut.flush();

  // Explicit close() required: member variables persist beyond function scope
  bookFile.close();
  spineFile.close();
  tocFile.close();

  if (!written) {
    // A short write (card full/removed) would leave a truncated book.bin that
    // still passes the version check on load; remove it so the next open rebuilds.
    LOG_ERR("BMC", "Failed writing book.bin, removing truncated file");
    Storage.remove((cachePath + bookBinFile).c_str());
    return false;
  }

  LOG_DBG("BMC", "Successfully built book.bin");
  return true;
}

bool BookMetadataCache::cleanupTmpFiles() const {
  const auto spineBinFile = cachePath + tmpSpineBinFile;
  if (Storage.exists(spineBinFile.c_str())) {
    Storage.remove(spineBinFile.c_str());
  }
  const auto tocBinFile = cachePath + tmpTocBinFile;
  if (Storage.exists(tocBinFile.c_str())) {
    Storage.remove(tocBinFile.c_str());
  }
  return true;
}

uint32_t BookMetadataCache::writeSpineEntry(HalFile& file, const SpineEntry& entry) const {
  return writeSpineEntryTo(file, entry);
}

uint32_t BookMetadataCache::writeTocEntry(HalFile& file, const TocEntry& entry) const {
  return writeTocEntryTo(file, entry);
}

// Note: for the LUT to be accurate, this **MUST** be called for all spine items before `addTocEntry` is ever called
// this is because in this function we're marking positions of the items
void BookMetadataCache::createSpineEntry(const std::string& href) {
  if (!buildMode || !spineFile) {
    LOG_DBG("BMC", "createSpineEntry called but not in build mode");
    return;
  }

  const SpineEntry entry(href, 0, -1);
  if (passOut) {
    writeSpineEntryTo(*passOut, entry);
  } else {
    writeSpineEntry(spineFile, entry);
  }
  spineCount++;
}

void BookMetadataCache::createTocEntry(const std::string& title, const std::string& href, const std::string& anchor,
                                       const uint8_t level) {
  if (!buildMode || !tocFile || !spineFile) {
    LOG_DBG("BMC", "createTocEntry called but not in build mode");
    return;
  }

  int16_t spineIndex = -1;

  if (spineHrefIndex) {
    uint64_t targetHash = fnvHash64(href);
    uint16_t targetLen = static_cast<uint16_t>(href.size());
    const SpineHrefIndexEntry* const begin = spineHrefIndex.get();
    const SpineHrefIndexEntry* const end = begin + spineHrefIndexCount;

    auto it = std::lower_bound(begin, end, SpineHrefIndexEntry{targetHash, targetLen, 0},
                               [](const SpineHrefIndexEntry& a, const SpineHrefIndexEntry& b) {
                                 return a.hrefHash < b.hrefHash || (a.hrefHash == b.hrefHash && a.hrefLen < b.hrefLen);
                               });

    while (it != end && it->hrefHash == targetHash && it->hrefLen == targetLen) {
      spineIndex = it->spineIndex;
      break;
    }

    if (spineIndex == -1) {
      LOG_DBG("BMC", "createTocEntry: Could not find spine item for TOC href %s", href.c_str());
    }
  } else {
    spineFile.seek(0);
    for (int i = 0; i < spineCount; i++) {
      auto spineEntry = readSpineEntry(spineFile);
      if (spineEntry.href == href) {
        spineIndex = static_cast<int16_t>(i);
        break;
      }
    }
    if (spineIndex == -1) {
      LOG_DBG("BMC", "createTocEntry: Could not find spine item for TOC href %s", href.c_str());
    }
  }

  // Compose the title to NFC at index time so the cache stores precomposed glyphs;
  // device fonts have no combining-mark positioning, so NFD titles render broken.
  const TocEntry entry(utf8ComposeNfc(title), href, anchor, level, spineIndex);
  if (passOut) {
    writeTocEntryTo(*passOut, entry);
  } else {
    writeTocEntry(tocFile, entry);
  }
  tocCount++;
}

/* ============= READING / LOADING FUNCTIONS ================ */

bool BookMetadataCache::load() {
  std::lock_guard<std::mutex> guard(readMutex);
  loaded = false;
  cachedSpines = {};
  cachedToc = {};
  nextSpine = nextToc = 0;
  if (!Storage.openFileForRead("BMC", cachePath + bookBinFile, bookFile)) {
    return false;
  }

  if (!serialization::readForkMagic(bookFile)) {
    LOG_DBG("BMC", "Cache fork marker mismatch -- not this fork's book.bin");
    // Explicit close() required: member variable persists beyond function scope
    bookFile.close();
    return false;
  }

  uint8_t version = 0;
  serialization::readPod(bookFile, version);
  if (version != BOOK_CACHE_VERSION) {
    LOG_DBG("BMC", "Cache version mismatch: expected %d, got %d", BOOK_CACHE_VERSION, version);
    // Explicit close() required: member variable persists beyond function scope
    bookFile.close();
    return false;
  }

  if (bookFile.read(&lutOffset, sizeof(lutOffset)) != sizeof(lutOffset) ||
      bookFile.read(&spineCount, sizeof(spineCount)) != sizeof(spineCount) ||
      bookFile.read(&tocCount, sizeof(tocCount)) != sizeof(tocCount) ||
      !serialization::readString(bookFile, coreMetadata.title) ||
      !serialization::readString(bookFile, coreMetadata.author) ||
      !serialization::readString(bookFile, coreMetadata.language) ||
      !serialization::readString(bookFile, coreMetadata.coverItemHref) ||
      !serialization::readString(bookFile, coreMetadata.textReferenceHref) ||
      !serialization::readString(bookFile, coreMetadata.series) ||
      bookFile.read(&coreMetadata.seriesIndex, sizeof(coreMetadata.seriesIndex)) != sizeof(coreMetadata.seriesIndex) ||
      bookFile.position() != lutOffset || lutOffset > bookFile.size() ||
      sizeof(uint32_t) * (spineCount + tocCount) > bookFile.size() - lutOffset) {
    bookFile.close();
    return false;
  }

  loaded = true;
  LOG_DBG("BMC", "Loaded cache data: %d spine, %d TOC entries", spineCount, tocCount);
  return true;
}

int BookMetadataCache::resolveSpineHref(const std::string& target) {
  std::lock_guard<std::mutex> guard(readMutex);
  if (!loaded || spineCount == 0) return -1;
  const auto basename = [](const std::string& path) {
    const auto slash = path.find_last_of('/');
    return std::string_view(path).substr(slash == std::string::npos ? 0 : slash + 1);
  };
  const auto filename = basename(target);
  // Spine payloads are contiguous after both LUTs. One buffered sequential scan avoids
  // reopening/seeking through the LUT for every entry in an omnibus.
  if (!bookFile.seek(lutOffset + sizeof(uint32_t) * (spineCount + tocCount))) return -1;
  serialization::BufferedFileReader reader(bookFile, BUILD_IO_BUFFER_SIZE);
  for (int i = 0; i < spineCount; ++i) {
    SpineEntry entry;
    if (!readSpineEntryFrom(reader, entry)) return -1;
    if (entry.href == target || basename(entry.href) == filename) return i;
  }
  return -1;
}

void BookMetadataCache::setMetadataOnly(const BookMetadata& metadata) {
  coreMetadata = metadata;
  spineCount = 0;
  tocCount = 0;
  loaded = true;
}

BookMetadataCache::SpineEntry BookMetadataCache::getSpineEntry(const int index) {
  std::lock_guard<std::mutex> lock(readMutex);
  if (!loaded) {
    LOG_ERR("BMC", "getSpineEntry called but cache not loaded");
    return {};
  }

  if (index < 0 || index >= static_cast<int>(spineCount)) {
    LOG_ERR("BMC", "getSpineEntry index %d out of range", index);
    return {};
  }

  for (const auto& cached : cachedSpines) {
    if (cached.index == index) return cached.entry;
  }
  uint32_t spineEntryPos = 0;
  if (!bookFile.seek(lutOffset + sizeof(uint32_t) * index) ||
      bookFile.read(&spineEntryPos, sizeof(spineEntryPos)) != sizeof(spineEntryPos) ||
      spineEntryPos < lutOffset + sizeof(uint32_t) * (spineCount + tocCount) ||
      spineEntryPos >= bookFile.size() || !bookFile.seek(spineEntryPos)) return {};
  SpineEntry entry;
  if (!readSpineEntryFrom(bookFile, entry)) return {};
  cachedSpines[nextSpine] = {index, entry};
  nextSpine = (nextSpine + 1) % cachedSpines.size();
  return entry;
}

BookMetadataCache::TocEntry BookMetadataCache::getTocEntry(const int index) {
  std::lock_guard<std::mutex> lock(readMutex);
  if (!loaded) {
    LOG_ERR("BMC", "getTocEntry called but cache not loaded");
    return {};
  }

  if (index < 0 || index >= static_cast<int>(tocCount)) {
    LOG_ERR("BMC", "getTocEntry index %d out of range", index);
    return {};
  }

  for (const auto& cached : cachedToc) {
    if (cached.index == index) return cached.entry;
  }
  uint32_t tocEntryPos = 0;
  if (!bookFile.seek(lutOffset + sizeof(uint32_t) * spineCount + sizeof(uint32_t) * index) ||
      bookFile.read(&tocEntryPos, sizeof(tocEntryPos)) != sizeof(tocEntryPos) ||
      tocEntryPos < lutOffset + sizeof(uint32_t) * (spineCount + tocCount) ||
      tocEntryPos >= bookFile.size() || !bookFile.seek(tocEntryPos)) return {};
  TocEntry entry;
  if (!readTocEntryFrom(bookFile, entry)) return {};
  cachedToc[nextToc] = {index, entry};
  nextToc = (nextToc + 1) % cachedToc.size();
  return entry;
}

BookMetadataCache::SpineEntry BookMetadataCache::readSpineEntry(HalFile& file) const {
  return readSpineEntryFrom(file);
}

BookMetadataCache::TocEntry BookMetadataCache::readTocEntry(HalFile& file) const { return readTocEntryFrom(file); }
