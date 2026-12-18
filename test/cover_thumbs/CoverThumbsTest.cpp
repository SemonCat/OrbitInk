// Cover thumbnails on Home and the BookOrbit lists. The decisions are the production headers the
// firmware calls (src/util/CoverThumbPolicy.h, lib/JpegToBmpConverter/JpegSourceLimits.h); the
// SD/Epub/Bitmap wiring is checked against the real sources (as test/x4c_recovery does).
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "JpegSourceLimits.h"
#include "util/CoverThumbPolicy.h"

namespace {

using namespace cover_thumb;

std::string source(const char* path) {
  std::ifstream in(std::string(REPO_ROOT) + path);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string braced(const std::string& text, const size_t from) {
  if (from == std::string::npos) return {};
  const auto open = text.find('{', from);
  if (open == std::string::npos) return {};
  int depth = 0;
  for (size_t i = open; i < text.size(); ++i) {
    if (text[i] == '{') ++depth;
    if (text[i] == '}' && --depth == 0) return text.substr(open, i - open + 1);
  }
  return {};
}

// A 1-bit BMP as JpegToBmpConverter writes it: 14 + 40 header bytes, a 2-entry palette, rows padded
// to 4 bytes.
Facts bmp1(const int w, const int h, const size_t truncateBy = 0) {
  Facts f;
  f.exists = true;
  f.headersOk = true;
  f.width = w;
  f.height = h;
  f.rowBytes = (w + 31) / 32 * 4;
  f.pixelDataOffset = 14 + 40 + 8;
  f.fileSize = f.pixelDataOffset + static_cast<size_t>(f.rowBytes) * h - truncateBy;
  return f;
}

// --- thumbnail state ----------------------------------------------------------------------------

TEST(CoverThumbState, AbsentMarkerValidAndInvalid) {
  EXPECT_EQ(classify(Facts{}, 112, 166), State::Absent);
  Facts marker;
  marker.exists = true;  // Epub's empty "no usable cover image" file
  EXPECT_EQ(classify(marker, 112, 166), State::NoCoverMarker);
  EXPECT_EQ(classify(bmp1(112, 166), 112, 166), State::Valid);
  EXPECT_EQ(classify(bmp1(90, 166), 112, 166), State::Valid) << "letterboxed inside the box";
}

TEST(CoverThumbState, TornWritesAndForeignFilesAreInvalidNotDrawable) {
  EXPECT_EQ(classify(bmp1(112, 166, 1), 112, 166), State::Invalid) << "last row one byte short";
  EXPECT_EQ(classify(bmp1(112, 166, 16 * 100), 112, 166), State::Invalid) << "header kept, rows lost";
  Facts garbage = bmp1(112, 166);
  garbage.headersOk = false;  // not a BMP (e.g. a stray JPEG renamed, or a zero-filled cluster)
  EXPECT_EQ(classify(garbage, 112, 166), State::Invalid);
  Facts zeroDims = bmp1(112, 166);
  zeroDims.width = 0;
  EXPECT_EQ(classify(zeroDims, 112, 166), State::Invalid);
  // A thumbnail generated for another box (stale layout) is rebuilt rather than drawn clipped.
  EXPECT_EQ(classify(bmp1(200, 300), 112, 166), State::Invalid);
  // Height-template thumbnails are cover-cropped and may overflow their nominal width.
  EXPECT_EQ(classify(bmp1(300, 400), 0, 400), State::Valid);
  EXPECT_EQ(classify(bmp1(300, 401), 0, 400), State::Invalid);
}

TEST(CoverThumbState, OnlyMissingOrBrokenFilesAreBuiltAndOnlyBrokenOnesRemoved) {
  EXPECT_TRUE(needsBuild(State::Absent));
  EXPECT_TRUE(needsBuild(State::Invalid));
  EXPECT_FALSE(needsBuild(State::Valid));
  EXPECT_FALSE(needsBuild(State::NoCoverMarker)) << "a book without art is not re-extracted every visit";
  EXPECT_TRUE(removeFirst(State::Invalid));
  for (const State s : {State::Absent, State::Valid, State::NoCoverMarker}) EXPECT_FALSE(removeFirst(s));
}

TEST(CoverThumbState, HugeHeadersCannotOverflowTheSizeCheck) {
  Facts f = bmp1(112, 166);
  f.height = 0x7fffffff;
  f.rowBytes = 0x7fffffff;
  EXPECT_EQ(classify(f, 0, 0), State::Invalid);
}

// --- metadata and picture source ----------------------------------------------------------------

TEST(CoverThumbSource, BookCacheFirstThenOpfOnlyNeverAFullBuild) {
  EXPECT_EQ(metadataSource(true, false), MetadataSource::BookCache);
  EXPECT_EQ(metadataSource(false, true), MetadataSource::OpfOnly) << "downloaded, never opened";
  EXPECT_EQ(metadataSource(false, false), MetadataSource::None);
}

TEST(CoverThumbSource, CatalogFirstInListsLocalEpubWhenNoCatalogArt) {
  EXPECT_EQ(pick(true, true, false), Source::Catalog) << "lists keep the fetched catalog cover";
  EXPECT_EQ(pick(false, true, false), Source::LocalEpub) << "never fetched / offline / none on server";
  EXPECT_EQ(pick(true, false, false), Source::Catalog);
  EXPECT_EQ(pick(false, false, false), Source::None);
  EXPECT_EQ(pick(true, true, true), Source::LocalEpub);
  EXPECT_EQ(pick(true, false, true), Source::Catalog) << "local preferred but missing: catalog fallback";
}

// --- progressive JPEG covers --------------------------------------------------------------------

TEST(CoverThumbJpeg, ProgressiveCoversDecodedOnTheEighthGridMayBeLarger) {
  using jpeg_limits::sourceSupported;
  EXPECT_TRUE(sourceSupported(1600, 2560, false, true));
  EXPECT_TRUE(sourceSupported(2048, 3072, false, true));
  EXPECT_FALSE(sourceSupported(2400, 3600, false, true)) << "baseline: MCU rows sized by the source";
  EXPECT_TRUE(sourceSupported(2400, 3600, true, true)) << "progressive thumbnail: 300x450 decode grid";
  EXPECT_TRUE(sourceSupported(4096, 6144, true, true));
  EXPECT_FALSE(sourceSupported(4097, 6144, true, true));
  EXPECT_FALSE(sourceSupported(2400, 3600, true, false)) << "no output box: full-size buffers";
  EXPECT_FALSE(sourceSupported(0, 100, true, true));
  EXPECT_FALSE(sourceSupported(100, -1, false, true));
}

TEST(CoverThumbJpeg, ConverterUsesTheSharedGate) {
  const auto conv = source("/lib/JpegToBmpConverter/JpegToBmpConverter.cpp");
  EXPECT_NE(conv.find("jpeg_limits::sourceSupported(srcWidth, srcHeight, progressiveDecode, scaledOutput)"),
            std::string::npos);
  EXPECT_NE(conv.find("const bool scaledOutput = targetWidth > 0 && targetHeight > 0;"), std::string::npos);
  EXPECT_EQ(conv.find("srcWidth > MAX_IMAGE_WIDTH"), std::string::npos);
  // The decode grid, not the source, sizes the MCU buffer.
  EXPECT_NE(conv.find("const int decodedSrcWidth = progressiveDecode ? ((srcWidth + 7) >> 3) : srcWidth;"),
            std::string::npos);
  EXPECT_NE(conv.find("makeUniqueNoThrow<uint8_t[]>(MAX_MCU_HEIGHT * ctx.srcWidth)"), std::string::npos);
  EXPECT_NE(conv.find("ctx.srcWidth = scaleSrcWidth;"), std::string::npos);
}

// --- wiring -------------------------------------------------------------------------------------

TEST(CoverThumbWiring, EnsureEpubChecksTheFileUsesOpfOnlyAndNeverBuildsTheBookCache) {
  const auto cpp = source("/src/util/CoverThumb.cpp");
  const auto ensure = braced(cpp, cpp.find("Result ensureEpub("));
  ASSERT_FALSE(ensure.empty());
  const auto exists = ensure.find("!Storage.exists(epubPath.c_str())");
  const auto ctor = ensure.find("Epub epub(epubPath");
  ASSERT_NE(exists, std::string::npos);
  EXPECT_LT(exists, ctor) << "no Epub calls on a missing file";
  EXPECT_NE(ensure.find("epub.load(/*buildIfMissing=*/false, /*skipLoadingCss=*/true)"), std::string::npos);
  EXPECT_NE(ensure.find("!bookCache && epub.loadMetadataOnly()"), std::string::npos);
  EXPECT_EQ(ensure.find("load(true"), std::string::npos);
  EXPECT_EQ(ensure.find("buildIfMissing=*/true"), std::string::npos);
  EXPECT_LT(ensure.find("epub.setupCacheDir();"), ensure.find("generateThumbBmp("))
      << "a never-opened book has no cache directory";
  EXPECT_LT(ensure.find("prepare(thumb"), ensure.find("epub.load("))
      << "a valid thumbnail or the no-cover marker costs one header read, no EPUB access";
  const auto prepare = braced(cpp, cpp.find("State prepare("));
  EXPECT_NE(prepare.find("Storage.remove(path.c_str())"), std::string::npos);
  EXPECT_NE(prepare.find("removeFirst(s)"), std::string::npos);
  const auto probe = braced(cpp, cpp.find("State probe("));
  EXPECT_NE(probe.find("bitmap.getPixelDataOffset()"), std::string::npos);
  EXPECT_NE(source("/lib/GfxRenderer/Bitmap.h").find("uint32_t getPixelDataOffset() const { return bfOffBits; }"),
            std::string::npos);
}

TEST(CoverThumbWiring, HomeDerivesAfterPaintOfflineAndWritesNoStore) {
  const auto home = source("/src/activities/home/BookOrbitHomeActivity.cpp");
  const auto hero = braced(home, home.find("bool BookOrbitHomeActivity::loadHeroCover()"));
  EXPECT_NE(hero.find("cover_thumb::ensureEpub(shown[0].book.path"), std::string::npos);
  const auto journal = braced(home, home.find("bool BookOrbitHomeActivity::loadNextJournalCover()"));
  ASSERT_FALSE(journal.empty());
  const auto ensure = journal.find("cover_thumb::ensureEpub(s.book.path, box.width, box.height, /*exactBox=*/true)");
  const auto catalog = journal.find("BookOrbitCoverCache::cachedPath(BookOrbitStats::currentOwner(), s.catalogId)");
  ASSERT_NE(ensure, std::string::npos);
  ASSERT_NE(catalog, std::string::npos);
  EXPECT_LT(ensure, catalog) << "the book's own art first";
  EXPECT_NE(journal.find("journalCoverTried[slot] = true;"), std::string::npos) << "once per slot per visit";
  for (const char* never : {"fetch(", "Session", "WiFi", "RECENT_BOOKS.update", "load(true", "saveToFile"}) {
    EXPECT_EQ(journal.find(never), std::string::npos) << never;
    EXPECT_EQ(hero.find(never), std::string::npos) << never;
  }
  // The passes run only after the frame is out.
  const auto render = home.find("if (loadNextJournalCover()) requestUpdate();");
  ASSERT_NE(render, std::string::npos);
  EXPECT_LT(home.rfind("renderer.displayBuffer", render), render);
  // Stale stored templates: derived from the path in memory, for recents and downloaded picks.
  EXPECT_NE(home.find("s.book.coverBmpPath = Epub(book.path, \"/.crosspoint\").getThumbBmpPath();"), std::string::npos);
  EXPECT_NE(home.find("s.book.coverBmpPath = Epub(e.path, \"/.crosspoint\").getThumbBmpPath();"), std::string::npos);
  EXPECT_EQ(home.find("RECENT_BOOKS.updateBook"), std::string::npos);
  EXPECT_NE(home.find("s.catalogId = b.id;"), std::string::npos);
  EXPECT_NE(home.find("if (s.downloaded) s.catalogId = e.bookId;"), std::string::npos);
  EXPECT_EQ(home.find("BookOrbitCoverCache>("), std::string::npos) << "no scan/recovery writes on Home";
}

TEST(CoverThumbWiring, CatalogLookupForHomeIsReadOnlyAndOwnerScoped) {
  const auto cache = source("/src/util/BookOrbitCoverCache.cpp");
  const auto lookup = braced(cache, cache.find("std::string BookOrbitCoverCache::cachedPath("));
  ASSERT_FALSE(lookup.empty());
  EXPECT_NE(lookup.find("owner.isZero()"), std::string::npos);
  EXPECT_NE(lookup.find("directoryFor(owner)"), std::string::npos);
  EXPECT_NE(lookup.find("validBitmap(path)"), std::string::npos);
  for (const char* never : {"remove", "recover", "promote", "fetch", "openFileForWrite", "ensureDirectoryExists"}) {
    EXPECT_EQ(lookup.find(never), std::string::npos) << never;
  }
  const auto dir = braced(cache, cache.find("std::string directoryFor("));
  EXPECT_NE(dir.find("BookOrbitLibrary::ownerKey(owner, bookOrbitFirmwareSha256())"), std::string::npos);
}

TEST(CoverThumbWiring, BookOrbitListsUseTheDownloadedEpubWithoutNetworkAndBounded) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto derive = braced(view, view.find("void BookOrbitCatalogBrowserActivity::deriveVisibleLocalCover()"));
  ASSERT_FALSE(derive.empty());
  EXPECT_NE(derive.find("millis() - browseIdleAt < 350"), std::string::npos) << "same idle gate as the fetch";
  EXPECT_NE(derive.find("downloadedPresent[i]"), std::string::npos) << "Downloaded: only present files";
  EXPECT_NE(derive.find("booksDownloaded[i] && library"), std::string::npos);
  EXPECT_NE(derive.find("Storage.exists(e.path.c_str())"), std::string::npos);
  EXPECT_NE(derive.find("localCoverAttempts[i] = 1;"), std::string::npos);
  EXPECT_NE(derive.find("result == cover_thumb::Result::Built || result == cover_thumb::Result::Failed) return;"),
            std::string::npos)
      << "one decode per loop pass";
  for (const char* never : {"offline ||", "|| offline", "(offline", "!offline", "catalogSession", "fetch("}) {
    EXPECT_EQ(derive.find(never), std::string::npos) << never << ": works offline, never downloads";
  }
  const auto render = braced(view, view.find("void BookOrbitCatalogBrowserActivity::renderCover("));
  EXPECT_NE(render.find("cover_thumb::pick(catalog, !localThumb.empty(), /*preferLocal=*/false)"), std::string::npos);
  EXPECT_EQ(render.find("ensureEpub"), std::string::npos) << "never decodes on the paint path";
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  EXPECT_NE(activity.find("fetchVisibleCover();\n      deriveVisibleLocalCover();"), std::string::npos);
  EXPECT_NE(activity.find("resetLocalCovers(books.size());\n  browseIdleAt"), std::string::npos);
  EXPECT_NE(activity.find("resetLocalCovers(downloaded.size());"), std::string::npos);
  EXPECT_NE(activity.find("resetLocalCovers(books.size());  // rows moved"), std::string::npos);
}

TEST(CoverThumbWiring, LegacyHomeFallsBackToOpfOnlyAndRebuildsInvalidThumbs) {
  const auto home = source("/src/activities/home/HomeActivity.cpp");
  EXPECT_NE(home.find("cover_thumb::metadataSource(bookCache, !bookCache && epub.loadMetadataOnly())"),
            std::string::npos);
  EXPECT_NE(home.find("needsLegacy = cover_thumb::needsBuild(cover_thumb::prepare(coverPath, 0, coverHeight));"),
            std::string::npos);
  EXPECT_EQ(home.find("needsLegacy = !Storage.exists"), std::string::npos);
  const auto fallback = home.find("epub.loadMetadataOnly()");
  EXPECT_LT(fallback, home.find("epub.setupCacheDir();", fallback));
}

TEST(CoverThumbWiring, LocalCoversGridAlreadyUsedOpfOnly) {
  // Browse Books > Covers (local files) matched CrossPoint 2.1 before this change; keep it so.
  const auto resolver = source("/src/util/BookMetadataResolver.cpp");
  EXPECT_NE(resolver.find("haveMetadata = epub.loadMetadataOnly();"), std::string::npos);
  EXPECT_NE(resolver.find("epub.setupCacheDir();"), std::string::npos);
}

}  // namespace
