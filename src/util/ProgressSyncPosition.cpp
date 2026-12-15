#include "ProgressSyncPosition.h"

#include <ArduinoJson.h>
#include <Epub/SectionMetadata.h>
#include <Epub/VisibleText.h>
#include <HalStorage.h>

#include <cmath>
#include <cstring>

#include "AtomicFileReplace.h"
#include "ChapterXPathResolver.h"

namespace ProgressSyncPosition {
namespace {
// v3: previous versions could retain unenriched headless positions.
// v4: page-start visible-text anchors in CREngine units (VisibleText.h RULE_VERSION 1); v3 entries
//     held paragraph-based XPaths and are recomputed, never reused.
// v5: v4 could hold a ratio fallback cached for a page of an incomplete chapter (stock 3.11 S1:
//     0.207 -> .../p[9]/text()[1].119 instead of the page start); such anchors are no longer
//     cached, and v4 entries are recomputed.
// v6: v5 could hold a ratio cached for an image-only page of a partial section (or a finished
//     one whose paragraph LUT had no entry); recomputed.
constexpr int POSITION_CACHE_VERSION = 6;

constexpr char PAGE_START_MAGIC[4] = {'P', 'G', 'S', '1'};
constexpr size_t PAGE_START_BYTES = 4 + 2 + 2 + 2 + 8 + 4 + 1;
uint8_t pageStartChecksum(const uint8_t* data, size_t len) {
  uint8_t sum = 0x5A;
  for (size_t i = 0; i < len; ++i) sum = static_cast<uint8_t>((sum << 1 | sum >> 7) ^ data[i]);
  return sum;
}
}  // namespace

namespace {
// 5c88962's section format, for legacyPushedAnchor() only (git show 5c88962:lib/Epub/Epub/
// SectionMetadata.h): version 34, a 37-byte header (no paragraph-indent byte), page count at
// HEADER - 18, paragraph LUT offset at HEADER - 8.
constexpr uint8_t V34_VERSION = 34;
constexpr uint32_t V34_HEADER = 37;
constexpr int V3_CACHE_VERSION = 3;

uint32_t sectionLayoutHash(HalFile& section) {
  uint32_t layout = 2166136261U;
  if (!section || !section.seekSet(0)) return layout;
  uint8_t header[64];
  const int count = section.read(header, sizeof(header));
  for (int i = 0; i < count; ++i) layout = (layout ^ header[i]) * 16777619U;
  return layout;
}

std::optional<uint16_t> v34ParagraphForPage(HalFile& f, const uint16_t savedCount, const uint16_t page) {
  uint8_t version = 0;
  uint16_t count = 0;
  uint32_t lut = 0;
  uint16_t lutCount = 0;
  uint16_t paragraph = 0;
  const uint64_t size = f.size();
  if (size < V34_HEADER || !f.seekSet(0) || f.read(&version, 1) != 1 || version != V34_VERSION ||
      !f.seekSet(V34_HEADER - sizeof(uint32_t) * 4 - sizeof(uint16_t)) || f.read(&count, 2) != 2 ||
      count != savedCount || !f.seekSet(V34_HEADER - sizeof(uint32_t) * 2) || f.read(&lut, 4) != 4 ||
      lut < V34_HEADER || lut >= size || !f.seekSet(lut) || f.read(&lutCount, 2) != 2 || lutCount == 0 ||
      page >= lutCount || static_cast<uint64_t>(lut) + 2 + static_cast<uint64_t>(lutCount) * 2 > size ||
      !f.seekSet(lut + 2 + page * 2u) || f.read(&paragraph, 2) != 2 || paragraph == 0) {
    return std::nullopt;
  }
  return paragraph;
}
}  // namespace

std::optional<LegacyPush> legacyPushedAnchor(const std::shared_ptr<Epub>& epub, const CrossPointPosition& position,
                                             const std::string& binaryDocument) {
  if (!epub || binaryDocument.size() != 32 || position.spineIndex < 0 || position.pageNumber <= 0 ||
      position.totalPages <= 0 || position.pageNumber >= position.totalPages || position.totalPages > 0xFFFF) {
    return std::nullopt;
  }
  HalFile section;
  const bool haveSection = Storage.openFileForRead(
      "SyncPos", epub->getCachePath() + "/sections/" + std::to_string(position.spineIndex) + ".bin", section);
  const uint32_t layout = haveSection ? sectionLayoutHash(section) : 2166136261U;
  // (1) The v3 cache entry: exactly what it pushed for this position on this layout.
  const std::string cachePath = epub->getCachePath() + "/sync_position.json";
  HalFile cached;
  if (Storage.openFileForRead("SyncPos", cachePath, cached) && cached.size() <= 4096) {
    JsonDocument doc;
    const std::string key = binaryDocument + ":" + std::to_string(position.spineIndex) + ":" +
                            std::to_string(position.pageNumber) + ":" + std::to_string(position.totalPages) + ":" +
                            std::to_string(layout);
    if (!deserializeJson(doc, cached) && doc["version"] == V3_CACHE_VERSION && doc["key"].is<std::string>() &&
        doc["key"].as<std::string>() == key && doc["xpath"].is<std::string>() && doc["percentage"].is<float>()) {
      LegacyPush push{doc["xpath"].as<std::string>(), doc["percentage"].as<float>(), true};
      if (!push.xpath.empty() && push.xpath.size() <= 1024 && std::isfinite(push.percentage) &&
          push.percentage >= 0.0f && push.percentage <= 1.0f) {
        return push;
      }
    }
  }
  // (2) Its own v34 section file, finished, with the saved page count.
  if (!haveSection) return std::nullopt;
  const auto paragraph = v34ParagraphForPage(section, static_cast<uint16_t>(position.totalPages),
                                             static_cast<uint16_t>(position.pageNumber - 1));
  section.close();
  if (!paragraph) return std::nullopt;
  LegacyPush push;
  push.xpath = ChapterXPathResolver::findXPathForParagraph(epub, position.spineIndex, *paragraph);
  if (push.xpath.empty()) return std::nullopt;
  return push;
}

bool savePageStart(const std::string& cachePath, const PageStart& start) {
  if (cachePath.empty() || (start.visibleOffset & visibletext::NO_TEXT_FLAG) != 0) return false;
  uint8_t data[PAGE_START_BYTES];
  memcpy(data, PAGE_START_MAGIC, 4);
  memcpy(data + 4, &start.spine, 2);
  memcpy(data + 6, &start.page, 2);
  memcpy(data + 8, &start.pages, 2);
  memcpy(data + 10, &start.timestamp, 8);
  memcpy(data + 18, &start.visibleOffset, 4);
  data[22] = pageStartChecksum(data, 22);
  const std::string path = cachePath + "/page_start.bin";
  if (!AtomicFileReplace::recover("SyncPos", path)) return false;
  HalFile file;
  if (!Storage.openFileForWrite("SyncPos", AtomicFileReplace::tmpPath(path), file)) return false;
  const bool written = file.write(data, sizeof(data)) == sizeof(data);
  const bool closed = file.close();
  return written && closed && AtomicFileReplace::verifyTmp("SyncPos", path, sizeof(data)) &&
         AtomicFileReplace::promote("SyncPos", path);
}

std::optional<uint32_t> loadPageStart(const std::string& cachePath, const uint16_t spine, const uint16_t page,
                                      const uint16_t pages, const uint64_t timestamp) {
  const std::string path = cachePath + "/page_start.bin";
  if (cachePath.empty() || !AtomicFileReplace::recover("SyncPos", path)) return std::nullopt;
  HalFile file;
  if (!Storage.openFileForRead("SyncPos", path, file) || file.size() != PAGE_START_BYTES) return std::nullopt;
  uint8_t data[PAGE_START_BYTES];
  if (file.read(data, sizeof(data)) != static_cast<int>(sizeof(data)) || memcmp(data, PAGE_START_MAGIC, 4) != 0 ||
      data[22] != pageStartChecksum(data, 22)) {
    return std::nullopt;
  }
  PageStart s;
  memcpy(&s.spine, data + 4, 2);
  memcpy(&s.page, data + 6, 2);
  memcpy(&s.pages, data + 8, 2);
  memcpy(&s.timestamp, data + 10, 8);
  memcpy(&s.visibleOffset, data + 18, 4);
  if (s.spine != spine || s.page != page || s.pages != pages || s.timestamp != timestamp ||
      (s.visibleOffset & visibletext::NO_TEXT_FLAG) != 0) {
    return std::nullopt;
  }
  return s.visibleOffset;
}


std::optional<float> chapterProgress(const CrossPointPosition& position, int spineCount) {
  if (position.spineIndex < 0 || position.spineIndex >= spineCount || position.pageNumber < 0 ||
      position.totalPages < 0) return std::nullopt;
  if (position.totalPages == 0) {
    return position.pageNumber == 0 ? std::optional<float>{0.0f} : std::nullopt;
  }
  if (position.pageNumber >= position.totalPages) return std::nullopt;
  return static_cast<float>(position.pageNumber) / position.totalPages;
}

SavedProgressPosition resolve(const std::shared_ptr<Epub>& epub, CrossPointPosition position,
                               const std::string& binaryDocument, const uint64_t eventTimestamp) {
  const std::string path = epub->getCachePath() + "/sync_position.json";
  uint32_t layout = 2166136261U;
  HalFile sectionFile;
  if (Storage.openFileForRead("SyncPos",
                              epub->getCachePath() + "/sections/" + std::to_string(position.spineIndex) + ".bin",
                              sectionFile)) {
    uint8_t header[64];
    const int count = sectionFile.read(header, sizeof(header));
    if (count > 0) {
      for (int i = 0; i < count; ++i) layout = (layout ^ header[i]) * 16777619U;
    }
  }
  // (1) What the reader recorded it showed for this event, when the layout was incomplete.
  const std::optional<uint32_t> recordedStart =
      position.pageNumber > 0 && position.spineIndex >= 0 && position.pageNumber <= 0xFFFF &&
              position.totalPages >= 0 && position.totalPages <= 0xFFFF
          ? loadPageStart(epub->getCachePath(), static_cast<uint16_t>(position.spineIndex),
                          static_cast<uint16_t>(position.pageNumber), static_cast<uint16_t>(position.totalPages),
                          eventTimestamp)
          : std::nullopt;
  const std::string key = binaryDocument + ":" + std::to_string(position.spineIndex) + ":" +
                          std::to_string(position.pageNumber) + ":" + std::to_string(position.totalPages) + ":" +
                          std::to_string(layout) + ":" + (recordedStart ? std::to_string(*recordedStart) : "-");
  bool cacheable = binaryDocument.size() == 32;
  if (cacheable && AtomicFileReplace::recover("SyncPos", path)) {
    HalFile cached;
    if (Storage.openFileForRead("SyncPos", path, cached) && cached.size() <= 4096) {
      JsonDocument doc;
      if (!deserializeJson(doc, cached) && doc["version"] == POSITION_CACHE_VERSION && doc["key"].is<std::string>() &&
          doc["key"].as<std::string>() == key && doc["xpath"].is<std::string>() && doc["percentage"].is<float>()) {
        SavedProgressPosition result{doc["xpath"].as<std::string>(), doc["percentage"].as<float>()};
        if (!result.xpath.empty() && result.xpath.size() <= 1024 && std::isfinite(result.percentage) &&
            result.percentage >= 0 && result.percentage <= 1) return result;
      }
    }
  }
  bool pageStartKnown = position.pageNumber == 0;  // a chapter start needs no page start
  if (recordedStart) {
    position.visibleTextOffset = *recordedStart;
    position.hasVisibleTextOffset = true;
    pageStartKnown = true;
  } else if (sectionFile && position.pageNumber > 0) {
    const auto cachedPages = sectionmetadata::pageCount(sectionFile);
    // (2) a finished section with the saved count, or (3) a suspended build (PARTIAL_VERSION),
    // whose LUT is exact for its watermark pages and whose count is never compared with the
    // saved estimate. Both read the same way: the page's text start, or for a page without text
    // (a full-page image) the paragraph that page follows. Only one of those is a known page
    // start; without either the anchor is an estimate and is not cached.
    const bool partial = !cachedPages && sectionmetadata::currentLayout(sectionFile, /*allowPartial=*/true);
    if (partial || (cachedPages && *cachedPages == position.totalPages)) {
      const auto entry = sectionmetadata::visibleTextEntryForPage(sectionFile, static_cast<uint16_t>(position.pageNumber));
      if (entry && (*entry & visibletext::NO_TEXT_FLAG) == 0) {
        position.visibleTextOffset = *entry;
        position.hasVisibleTextOffset = true;
        pageStartKnown = true;
      } else if (!entry) {
        cacheable = false;  // I/O failure, truncated LUT or past a partial's watermark: retry later
      }
      if (const auto paragraph = sectionmetadata::paragraphIndexForPage(sectionFile, position.pageNumber - 1)) {
        position.paragraphIndex = *paragraph;
        position.hasParagraphIndex = *paragraph > 0;
        if (*paragraph > 0 && entry) pageStartKnown = true;  // an image page's own paragraph anchor
      } else {
        cacheable = false;  // Retry incomplete/transient LUT reads rather than persisting a coarse anchor.
      }
    } else if (!cachedPages) {
      cacheable = false;  // neither a finished nor a current partial layout
    }
  }
  // A ratio/paragraph estimate for a page whose start is unknown is never cached: the next resolve,
  // with the reader's recorded page start or a finished layout, must be able to replace it.
  if (!pageStartKnown) cacheable = false;
  auto result = ProgressMapper::toSavedProgress(epub, position);
  if (cacheable && !result.xpath.empty() && result.xpath.size() <= 1024 &&
      AtomicFileReplace::recover("SyncPos", path)) {
    JsonDocument doc;
    doc["version"] = POSITION_CACHE_VERSION;
    doc["key"] = key;
    doc["xpath"] = result.xpath;
    doc["percentage"] = result.percentage;
    HalFile file;
    if (Storage.openFileForWrite("SyncPos", AtomicFileReplace::tmpPath(path), file)) {
      const size_t expected = measureJson(doc);
      const bool written = serializeJson(doc, file) == expected;
      const bool closed = file.close();
      if (written && closed && AtomicFileReplace::verifyTmp("SyncPos", path, expected)) {
        AtomicFileReplace::promote("SyncPos", path);
      }
    }
  }
  return result;
}
}  // namespace ProgressSyncPosition
