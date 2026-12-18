// Cover thumbnails on Home and the BookOrbit lists. The decisions are the production headers the
// firmware calls (src/util/CoverThumbPolicy.h, lib/JpegToBmpConverter/JpegSourceLimits.h); the
// SD/Epub/Bitmap wiring is checked against the real sources (as test/x4c_recovery does).
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <sstream>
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
  EXPECT_EQ(classify(Facts{}, exactBox(112, 166)), State::Absent);
  Facts marker;
  marker.exists = true;  // Epub's empty "no usable cover image" file
  EXPECT_EQ(classify(marker, exactBox(112, 166)), State::NoCoverMarker);
  EXPECT_EQ(classify(bmp1(112, 166), exactBox(112, 166)), State::Valid);
  EXPECT_EQ(classify(bmp1(90, 166), exactBox(112, 166)), State::Valid) << "letterboxed inside the box";
}

TEST(CoverThumbState, TornWritesAndForeignFilesAreInvalidNotDrawable) {
  EXPECT_EQ(classify(bmp1(112, 166, 1), exactBox(112, 166)), State::Invalid) << "last row one byte short";
  EXPECT_EQ(classify(bmp1(112, 166, 16 * 100), exactBox(112, 166)), State::Invalid) << "header kept, rows lost";
  Facts garbage = bmp1(112, 166);
  garbage.headersOk = false;  // not a BMP (e.g. a stray JPEG renamed, or a zero-filled cluster)
  EXPECT_EQ(classify(garbage, exactBox(112, 166)), State::Invalid);
  Facts zeroDims = bmp1(112, 166);
  zeroDims.width = 0;
  EXPECT_EQ(classify(zeroDims, exactBox(112, 166)), State::Invalid);
  // A thumbnail generated for another box (stale layout) is rebuilt rather than drawn clipped.
  EXPECT_EQ(classify(bmp1(200, 300), exactBox(112, 166)), State::Invalid);
  // Height-template thumbnails are cover-cropped: one axis fills the box, either may overflow
  // (see the CoverThumbCrop tests below).
  EXPECT_EQ(classify(bmp1(300, 400), coverCropBox(400)), State::Valid) << "wide cover";
  EXPECT_EQ(classify(bmp1(240, 426), coverCropBox(400)), State::Valid) << "tall cover (reviewer P2)";
  EXPECT_EQ(classify(bmp1(300, 401 + 200), coverCropBox(400)), State::Invalid) << "both axes over the box";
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
  EXPECT_EQ(classify(f, exactBox(2048, 3072)), State::Invalid);
  EXPECT_EQ(classify(f, coverCropBox(400)), State::Invalid);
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

size_t occurrences(const std::string& text, const std::string& needle) {
  size_t n = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
  return n;
}

TEST(CoverThumbWiring, BookOrbitListsUseTheDownloadedEpubWithoutNetworkAndBounded) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  // bool: whether this turn's one optional parse/decode was used.
  const auto derive = braced(view, view.find("bool BookOrbitCatalogBrowserActivity::deriveVisibleLocalCover()"));
  ASSERT_FALSE(derive.empty());
  EXPECT_NE(source("/src/activities/browser/BookOrbitCatalogBrowserActivity.h").find("bool deriveVisibleLocalCover();"),
            std::string::npos);
  EXPECT_NE(derive.find("millis() - browseIdleAt < BROWSE_IDLE_MS) return false;"), std::string::npos)
      << "same idle gate as the fetch";
  EXPECT_NE(derive.find("downloadedPresent[i]"), std::string::npos) << "Downloaded: only present files";
  EXPECT_NE(derive.find("booksDownloaded[i] && library"), std::string::npos);
  EXPECT_NE(derive.find("Storage.exists(e.path.c_str())"), std::string::npos);
  EXPECT_NE(derive.find("localCoverAttempts[i] = 1;"), std::string::npos);
  EXPECT_NE(derive.find("result == cover_thumb::Result::Built || result == cover_thumb::Result::Failed) return true;"),
            std::string::npos)
      << "one decode per loop turn";
  EXPECT_EQ(occurrences(derive, "cover_thumb::ensureEpub("), 1u);
  for (const char* never : {"offline ||", "|| offline", "(offline", "!offline", "catalogSession", "fetch(", "gpio."}) {
    EXPECT_EQ(derive.find(never), std::string::npos) << never << ": works offline, never downloads";
  }

  // Ownership: both optional steps run only from optionalCoverStep(), the fetch first, the local
  // decode only when the fetch did nothing and no key interrupted it.
  EXPECT_EQ(occurrences(view, "deriveVisibleLocalCover();"), 1u);
  EXPECT_EQ(occurrences(activity, "deriveVisibleLocalCover("), 0u);
  EXPECT_EQ(occurrences(activity, "fetchVisibleCover("), 0u);
  const auto step = braced(view, view.find("void BookOrbitCatalogBrowserActivity::optionalCoverStep()"));
  ASSERT_FALSE(step.empty());
  EXPECT_LT(step.find("if (!optionalWorkAllowed()) return;"), step.find("fetchVisibleCover()"));
  EXPECT_NE(step.find("const bool worked = fetchVisibleCover();"), std::string::npos);
  EXPECT_NE(step.find("if (!worked && !optionalInterrupted) deriveVisibleLocalCover();"), std::string::npos);
  // Idle gate: every navigation key edge restarts it, and a held key (Left included) blocks it.
  const auto allowed = braced(view, view.find("bool BookOrbitCatalogBrowserActivity::optionalWorkAllowed() const"));
  ASSERT_FALSE(allowed.empty());
  EXPECT_NE(allowed.find("millis() - browseIdleAt < BROWSE_IDLE_MS"), std::string::npos);
  EXPECT_NE(allowed.find("{B::Back, B::Confirm, B::Left, B::Right, B::Up, B::Down}"), std::string::npos);
  EXPECT_NE(allowed.find("mappedInput.isPressed(b)"), std::string::npos);
  const auto input = braced(view, view.find("void BookOrbitCatalogBrowserActivity::handleBrowseInput()"));
  EXPECT_NE(input.find("if (mappedInput.wasAnyPressed() || mappedInput.wasAnyReleased()) browseIdleAt = now;"),
            std::string::npos);
  // Interruption: the transfer's abort poll stops on the first key edge, keeps it for the browse
  // handler (no second GPIO update), and a reader-stopped request is retried later.
  const auto fetch = braced(view, view.find("bool BookOrbitCatalogBrowserActivity::fetchVisibleCover()"));
  ASSERT_FALSE(fetch.empty());
  EXPECT_NE(fetch.find("if (interrupted) return true;"), std::string::npos);
  EXPECT_LT(fetch.find("if (interrupted) return true;"), fetch.find("gpio.update();"));
  EXPECT_NE(fetch.find("interrupted = mappedInput.wasAnyPressed() || mappedInput.wasAnyReleased();"),
            std::string::npos);
  EXPECT_NE(fetch.find("optionalInterrupted = true;"), std::string::npos);
  EXPECT_NE(fetch.find("if (!fetched) coverAttempts[i] = 0;"), std::string::npos);
  EXPECT_EQ(occurrences(fetch, "coverCache->fetch("), 1u) << "one network request per loop turn";

  const auto render = braced(view, view.find("void BookOrbitCatalogBrowserActivity::renderCover("));
  EXPECT_NE(render.find("cover_thumb::pick(catalog, !localThumb.empty(), /*preferLocal=*/false)"), std::string::npos);
  EXPECT_EQ(render.find("ensureEpub"), std::string::npos) << "never decodes on the paint path";
  EXPECT_EQ(render.find("->available("), std::string::npos) << "validity comes from the visible-page memo";
  EXPECT_NE(activity.find("resetLocalCovers(books.size());\n  browseIdleAt"), std::string::npos);
  EXPECT_NE(activity.find("resetLocalCovers(downloaded.size());"), std::string::npos);
  EXPECT_NE(activity.find("resetLocalCovers(books.size());  // rows moved"), std::string::npos);
}

TEST(CoverThumbWiring, LegacyHomeFallsBackToOpfOnlyAndRebuildsInvalidThumbs) {
  const auto home = source("/src/activities/home/HomeActivity.cpp");
  EXPECT_NE(home.find("cover_thumb::metadataSource(bookCache, !bookCache && epub.loadMetadataOnly())"),
            std::string::npos);
  EXPECT_NE(home.find("cover_thumb::needsBuild(cover_thumb::prepare(coverPath, cover_thumb::coverCropBox(coverHeight)));"),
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


// --- reviewer P2: cover-cropped thumb_H overflows either axis ------------------------------------

// The generators' output size: JPEG/PNG scale by max (crop) or min (contain) of the fit factors with
// float truncation (JpegToBmpConverter.cpp / PngToBmpConverter.cpp); XTC the same, except that it
// never scales up and then copies the page at its own size (Xtc.cpp).
struct Size {
  int w, h;
};
Size generated(const int srcW, const int srcH, const int boxW, const int boxH, const bool crop, const bool xtc) {
  const float sx = static_cast<float>(boxW) / srcW, sy = static_cast<float>(boxH) / srcH;
  const float scale = crop ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
  if (xtc && scale >= 1.0f) return {srcW, srcH};
  return {std::max(1, static_cast<int>(srcW * scale)), std::max(1, static_cast<int>(srcH * scale))};
}

TEST(CoverThumbCrop, ReviewerCaseTallCoverAtHeroHeightIsKept) {
  // 1080x1920 at H 400: crop factor max(240/1080, 400/1920) = 0.222 -> 240 x 426.
  const Size s = generated(1080, 1920, 240, 400, true, false);
  EXPECT_EQ(s.w, 240);
  EXPECT_EQ(s.h, 426);
  EXPECT_EQ(classify(bmp1(s.w, s.h), coverCropBox(400)), State::Valid);
  EXPECT_FALSE(removeFirst(classify(bmp1(s.w, s.h), coverCropBox(400)))) << "never deleted and rebuilt forever";
  // The same file judged as an exact box would be rejected: the two rules stay separate.
  EXPECT_EQ(classify(bmp1(s.w, s.h), exactBox(240, 400)), State::Invalid);
  EXPECT_EQ(coverCropBox(400).width, 240);
}

TEST(CoverThumbCrop, EveryGeneratedCropAndContainThumbnailIsAcceptedOnBothAxes) {
  // Heights: BookOrbit hero (LyraMetrics homeCoverHeight), legacy Home heights, and a few odd ones.
  const int heights[] = {226, 300, 333, 400, 480, 517, 600};
  int checked = 0;
  for (const int H : heights) {
    const Box crop = coverCropBox(H);
    for (int ratioPct = 15; ratioPct <= 400; ratioPct += 5) {  // width/height of the source, 0.15 .. 4.0
      for (const int srcH : {90, 300, 801, 1920, 3000}) {
        const int srcW = std::max(1, srcH * ratioPct / 100);
        for (const bool xtc : {false, true}) {
          const Size c = generated(srcW, srcH, crop.width, crop.height, true, xtc);
          if (c.w > 2048 || c.h > 3072) continue;  // Bitmap's own size limit: parse fails, never drawn
          EXPECT_EQ(classify(bmp1(c.w, c.h), crop), State::Valid)
              << "crop " << srcW << "x" << srcH << " -> " << c.w << "x" << c.h << " H=" << H << " xtc=" << xtc;
          const Size e = generated(srcW, srcH, crop.width, H, false, xtc);
          EXPECT_EQ(classify(bmp1(e.w, e.h), exactBox(crop.width, H)), State::Valid)
              << "contain " << srcW << "x" << srcH << " -> " << e.w << "x" << e.h;
          ++checked;
        }
      }
    }
  }
  EXPECT_GT(checked, 3000);
}

TEST(CoverThumbCrop, BothAxesOverOrRunawayAspectAreRejectedSafely) {
  const Box b = coverCropBox(400);  // 240 x 400
  EXPECT_EQ(classify(bmp1(241, 401), b), State::Valid) << "+1 px float rounding on the fitting axis";
  EXPECT_EQ(classify(bmp1(243, 403), b), State::Invalid) << "both axes over: not this box's thumbnail";
  EXPECT_EQ(classify(bmp1(500, 900), b), State::Invalid) << "a larger box's thumbnail";
  EXPECT_EQ(classify(bmp1(240, CROP_OVERFLOW * 400), b), State::Valid);
  EXPECT_EQ(classify(bmp1(240, CROP_OVERFLOW * 400 + 1), b), State::Invalid) << "runaway tall aspect";
  EXPECT_EQ(classify(bmp1(CROP_OVERFLOW * 240 + 1, 400), b), State::Invalid) << "runaway wide aspect";
  EXPECT_EQ(classify(bmp1(120, 200), b), State::Valid) << "XTC page smaller than the box (no upscale)";
  EXPECT_FALSE(fitsBox(10, 10, Box{0, 400, true})) << "no box, nothing fits";
  // Structure still decides first: a torn crop thumbnail is invalid whatever its size.
  EXPECT_EQ(classify(bmp1(240, 426, 1), b), State::Invalid);
  // Exact boxes stay strict on both axes.
  EXPECT_EQ(classify(bmp1(113, 166), exactBox(112, 166)), State::Invalid);
  EXPECT_EQ(classify(bmp1(112, 167), exactBox(112, 166)), State::Invalid);
}

TEST(CoverThumbCrop, CallersPassTheBoxKindTheGeneratorUsed) {
  const auto cpp = source("/src/util/CoverThumb.cpp");
  const auto ensure = braced(cpp, cpp.find("Result ensureEpub("));
  EXPECT_NE(ensure.find("exactBox ? cover_thumb::exactBox(width, height) : coverCropBox(height)"), std::string::npos);
  EXPECT_NE(ensure.find("prepare(thumb, box)"), std::string::npos);
  EXPECT_NE(ensure.find("probe(thumb, box)"), std::string::npos);
  EXPECT_NE(ensure.find("epub.generateThumbBmp(width, height) : epub.generateThumbBmp(height)"), std::string::npos)
      << "exact box -> (w, h) letterbox; otherwise (h) crop";
  // BookOrbit hero: thumb_H (crop); Journal and lists: exact boxes.
  const auto home = source("/src/activities/home/BookOrbitHomeActivity.cpp");
  EXPECT_NE(home.find("static_cast<int>(h * 0.6), h, /*exactBox=*/false)"), std::string::npos);
  EXPECT_NE(home.find("box.width, box.height, /*exactBox=*/true)"), std::string::npos);
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  EXPECT_NE(view.find("LOCAL_COVER_W, LOCAL_COVER_H, /*exactBox=*/true)"), std::string::npos);
  // Legacy Home: carousel exact boxes, Continue Reading thumb_H crop (EPUB and XTC templates alike).
  const auto legacy = source("/src/activities/home/HomeActivity.cpp");
  EXPECT_NE(legacy.find("cover_thumb::exactBox(LyraCarouselTheme::kCenterThumbW, LyraCarouselTheme::kCenterThumbH)"),
            std::string::npos);
  EXPECT_NE(legacy.find("cover_thumb::exactBox(LyraCarouselTheme::kSideCoverW, LyraCarouselTheme::kSideCoverH)"),
            std::string::npos);
  EXPECT_NE(legacy.find("cover_thumb::coverCropBox(coverHeight)"), std::string::npos);
  EXPECT_EQ(legacy.find("prepare(coverPath, 0,"), std::string::npos);
  // The box width matches both generators' thumb_H width.
  EXPECT_NE(source("/lib/Epub/Epub.cpp").find("const int targetWidth = static_cast<int>(height * 0.6);"),
            std::string::npos);
  EXPECT_NE(source("/lib/Xtc/Xtc.cpp").find("const int targetWidth = static_cast<int>(height * 0.6);"),
            std::string::npos);
}

// --- reviewer note: localCoverThumbs is read by the render task -----------------------------------

TEST(CoverThumbLocking, ListThumbPathsArePublishedUnderAShortRenderLockNeverDuringDecode) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto derive = braced(view, view.find("bool BookOrbitCatalogBrowserActivity::deriveVisibleLocalCover()"));
  ASSERT_FALSE(derive.empty());
  const auto memo = derive.find("catalogCover(static_cast<int>(i), static_cast<int>(first), id)");
  const auto decode = derive.find("cover_thumb::ensureEpub(");
  const auto lock = derive.find("RenderLock lock(*this);");
  const auto publish = derive.find("localCoverThumbs[i] = std::move(thumb);");
  const auto pending = derive.find("coverPaintPending = true;");
  ASSERT_NE(memo, std::string::npos);
  ASSERT_NE(decode, std::string::npos);
  ASSERT_NE(lock, std::string::npos);
  ASSERT_NE(publish, std::string::npos);
  ASSERT_NE(pending, std::string::npos);
  // The loop task reads the memo through the locking accessor, before (never inside) the publish lock.
  EXPECT_LT(memo, decode);
  EXPECT_EQ(derive.find("catalogCoverLocked("), std::string::npos) << "the unlocked accessor is the render task's";
  EXPECT_LT(decode, lock) << "the decode runs without the lock";
  EXPECT_LT(lock, publish);
  EXPECT_LT(publish, pending) << "publish under the lock, then mark the batch pending";
  const auto scope = braced(derive, derive.rfind('{', lock));
  EXPECT_NE(scope.find("localCoverThumbs[i] = std::move(thumb);"), std::string::npos);
  for (const char* never : {"ensureEpub", "coverPaintPending", "repaint", "requestUpdate"}) {
    EXPECT_EQ(scope.find(never), std::string::npos) << never << ": the lock only covers the publication";
  }
  EXPECT_EQ(derive.find("localCoverThumbs[i] = cover_thumb"), std::string::npos) << "no unlocked publication";
  // Neither optional step paints; the batch is flushed by optionalCoverStep() alone.
  EXPECT_EQ(derive.find("requestUpdate"), std::string::npos);
  EXPECT_EQ(derive.find("repaint"), std::string::npos);
  const auto fetch = braced(view, view.find("bool BookOrbitCatalogBrowserActivity::fetchVisibleCover()"));
  ASSERT_FALSE(fetch.empty());
  EXPECT_EQ(fetch.find("requestUpdate"), std::string::npos);
  EXPECT_EQ(fetch.find("repaint"), std::string::npos);
  const auto fetchLock = fetch.find("RenderLock lock(*this);");
  ASSERT_NE(fetchLock, std::string::npos);
  const auto fetchScope = braced(fetch, fetch.rfind('{', fetchLock));
  EXPECT_NE(fetchScope.find("coverMemo[slot] = COVER_CATALOG;"), std::string::npos);
  EXPECT_EQ(fetchScope.find("coverPaintPending"), std::string::npos);
  EXPECT_EQ(fetchScope.find("coverCache->fetch("), std::string::npos) << "the transfer runs without the lock";
  EXPECT_GT(fetch.find("coverPaintPending = true;"), fetchLock);
  // Flush: once when the visible screen has nothing left to try (also after a failed last attempt),
  // or after COVER_FLUSH_MS on a slow link; never while a key's own redraw is due.
  const auto step = braced(view, view.find("void BookOrbitCatalogBrowserActivity::optionalCoverStep()"));
  ASSERT_FALSE(step.empty());
  EXPECT_NE(step.find("if (optionalInterrupted || !coverPaintPending) return;"), std::string::npos);
  EXPECT_NE(step.find("if (!visibleCoverWorkLeft() || millis() - coverBatchAt >= COVER_FLUSH_MS) repaint();"),
            std::string::npos);
  EXPECT_EQ(step.find("RenderLock"), std::string::npos) << "no repaint under the lock";
  const auto repaint = braced(view, view.find("void BookOrbitCatalogBrowserActivity::repaint()"));
  ASSERT_FALSE(repaint.empty());
  EXPECT_NE(repaint.find("coverPaintPending = false;"), std::string::npos);
  EXPECT_NE(repaint.find("requestUpdate();"), std::string::npos);
  EXPECT_EQ(repaint.find("RenderLock"), std::string::npos);
  // The memo itself is guarded the same way: locking accessor for the loop task, locked variant for
  // render() (which already holds the lock), reset with the rows.
  const auto locked = braced(view, view.find("bool BookOrbitCatalogBrowserActivity::catalogCover("));
  EXPECT_NE(locked.find("RenderLock lock(*this);"), std::string::npos);
  const auto library = braced(view, view.find("void BookOrbitCatalogBrowserActivity::renderLibrary()"));
  EXPECT_NE(library.find("catalogCoverLocked(i, first, *s.id)"), std::string::npos);
  EXPECT_EQ(library.find("RenderLock lock"), std::string::npos)
      << "render() already holds it; the mutex is not recursive";
  EXPECT_EQ(library.find("catalogCover("), std::string::npos) << "only the non-locking variant on the render task";

  const auto reset = braced(view, view.find("void BookOrbitCatalogBrowserActivity::resetLocalCovers("));
  EXPECT_LT(reset.find("RenderLock lock(*this);"), reset.find("localCoverThumbs.assign("));
  EXPECT_LT(reset.find("RenderLock lock(*this);"), reset.find("coverMemo.fill(COVER_UNKNOWN);"));
  // The mutex is not recursive: no caller of resetLocalCovers() may hold RenderLock.
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  for (const char* caller : {"void BookOrbitCatalogBrowserActivity::loadBooks(",
                             "void BookOrbitCatalogBrowserActivity::loadDownloaded(",
                             "void BookOrbitCatalogBrowserActivity::returnFromDetail("}) {
    const auto body = braced(activity, activity.find(caller));
    ASSERT_FALSE(body.empty()) << caller;
    EXPECT_NE(body.find("resetLocalCovers("), std::string::npos) << caller;
    EXPECT_EQ(body.find("RenderLock"), std::string::npos) << caller;
  }
  // onExit() runs under the manager's lock (exitActivity): it frees directly, never via the locking reset.
  // Code only: the comment there explains why it must not call the locking reset.
  std::string onExit;
  {
    std::istringstream lines(braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::onExit()")));
    for (std::string line; std::getline(lines, line);) {
      const auto first = line.find_first_not_of(' ');
      if (first == std::string::npos || line.compare(first, 2, "//") != 0) onExit += line + "\n";
    }
  }
  EXPECT_NE(onExit.find("std::vector<std::string>().swap(localCoverThumbs);"), std::string::npos);
  EXPECT_EQ(onExit.find("resetLocalCovers("), std::string::npos);
  EXPECT_EQ(onExit.find("RenderLock"), std::string::npos);
  const auto manager = source("/src/activities/ActivityManager.cpp");
  EXPECT_NE(braced(manager, manager.find("void ActivityManager::exitActivity(")).find("currentActivity->onExit();"),
            std::string::npos);
}

// --- the shown rows change only after the render drawing them is out ------------------------------

// Lines of `body` that are not // comments.
std::string codeLines(const std::string& body) {
  std::string out;
  std::istringstream lines(body);
  for (std::string line; std::getline(lines, line);) {
    const auto first = line.find_first_not_of(' ');
    if (first == std::string::npos || line.compare(first, 2, "//") != 0) out += line + "\n";
  }
  return out;
}

TEST(CoverThumbLocking, RowsAreReplacedOnlyAfterTheRenderBarrierAndNeverUnderTheLock) {
  constexpr auto npos = std::string::npos;
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  // render() draws the rows (renderLibrary(), or the plain ROOT/FACETS list) only in BROWSING.
  const auto render = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::render(RenderLock&&)"));
  ASSERT_FALSE(render.empty());
  EXPECT_NE(render.find("if (state == BrowserState::BROWSING && isBookBrowse()) { renderLibrary(); return; }"), npos);
  // requestUpdate(true) only notifies the render task. The barrier waits out a render in progress under
  // the lock, leaves BROWSING, and does nothing else: no SD, HTTP, cache or nested locking call.
  const auto barrier =
      codeLines(braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::beginRowChange()")));
  ASSERT_FALSE(barrier.empty());
  const auto lock = barrier.find("RenderLock lock(*this);");
  ASSERT_NE(lock, npos);
  EXPECT_LT(lock, barrier.find("state = BrowserState::LOADING;"));
  for (const char* never : {"Storage.", "catalogSession", "catalogCache", "library->", "resetLocalCovers",
                            "catalogCover(", "requestUpdate", "markDownloadedBooks", "reloadLocalOrder", "load"}) {
    EXPECT_EQ(barrier.find(never), npos) << never;
  }
  // Every load passes the barrier before its first change to the list the render reads, keeps no lock
  // itself (resetLocalCovers() locks again), and commits its rows before it sets BROWSING.
  struct Loader {
    const char* name;
    const char* firstChange;
    const char* commit;
  };
  for (const Loader& l : {Loader{"void BookOrbitCatalogBrowserActivity::loadBooks(", "listKind = ListKind::BOOKS;",
                                 "books = std::move(result.items);"},
                          Loader{"void BookOrbitCatalogBrowserActivity::loadFacets(", "listKind = ListKind::FACETS;",
                                 "facets = std::move(result.items);"},
                          Loader{"void BookOrbitCatalogBrowserActivity::loadDownloaded(",
                                 "listKind = ListKind::DOWNLOADED;", "downloaded = std::move(rows);"},
                          Loader{"void BookOrbitCatalogBrowserActivity::loadRoot()", "listKind = ListKind::ROOT;",
                                 "sections = std::move(rows);"}}) {
    const auto body = braced(activity, activity.find(l.name));
    ASSERT_FALSE(body.empty()) << l.name;
    const auto begin = body.find("beginRowChange();");
    ASSERT_NE(begin, npos) << l.name;
    EXPECT_LT(begin, body.find(l.firstChange)) << l.name;
    EXPECT_LT(begin, body.find(l.commit)) << l.name;
    EXPECT_LT(body.find(l.commit), body.rfind("state = BrowserState::BROWSING;")) << l.name;
    EXPECT_EQ(body.find("RenderLock"), npos) << l.name;
  }
  const auto books = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::loadBooks("));
  EXPECT_LT(books.find("beginRowChange();"), books.find("catalogSession()")) << "drained before the request";
  EXPECT_LT(books.find("beginRowChange();"), books.find("resetLocalCovers("));
  const auto local = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::loadDownloaded("));
  EXPECT_LT(local.find("beginRowChange();"), local.find("reloadLocalOrder();"));
  EXPECT_LT(local.find("beginRowChange();"), local.find("downloadedPresent.assign("));
  EXPECT_LT(local.find("beginRowChange();"), local.find("resetLocalCovers("));
  // The entry branch of loadRoot() only delegates to loadBooks()/loadDownloaded(), which pass the barrier.
  const auto root = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::loadRoot()"));
  EXPECT_LT(root.find("loadBooks(0);"), root.find("beginRowChange();"));
  // After a detail, the offline filter edits and erases rows loadBooks() may just have asked to draw:
  // the same barrier first, and the state loadBooks() left (BROWSING) restored after the edit.
  const auto back = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::returnFromDetail("));
  const auto filter = braced(back, back.find("if (offline || !listNotice.empty()) {"));
  ASSERT_FALSE(filter.empty());
  const auto begin = filter.find("beginRowChange();");
  ASSERT_NE(begin, npos);
  EXPECT_LT(filter.find("const BrowserState shown = state;"), begin);
  EXPECT_LT(begin, filter.find("book.readStatus = detail.readStatus;"));
  EXPECT_LT(begin, filter.find("books.erase("));
  EXPECT_LT(begin, filter.find("markDownloadedBooks();"));
  EXPECT_LT(filter.find("resetLocalCovers(books.size());"), filter.find("state = shown;"));
  // A failed page keeps its rows: their notice is written before BROWSING draws them again.
  const auto report = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::reportSessionError("));
  const auto paging = braced(report, report.find("if (paging) {"));
  ASSERT_FALSE(paging.empty());
  EXPECT_LT(paging.find("listNotice = localizedError(error);"), paging.find("state = BrowserState::BROWSING;"));
  // Not recursive: the loop-task callers of the loads (browse keys, tools, bulk) never hold the lock,
  // and the activity's only own locks are the two scoped ones.
  EXPECT_EQ(occurrences(activity, "RenderLock lock"), 2u) << "prepareCatalogHeap() and beginRowChange()";
  EXPECT_EQ(source("/src/activities/browser/BookOrbitLibraryPhase2.cpp").find("RenderLock"), npos);
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  for (const char* caller : {"void BookOrbitCatalogBrowserActivity::changeTab(",
                             "void BookOrbitCatalogBrowserActivity::pageBrowse(",
                             "void BookOrbitCatalogBrowserActivity::handleBrowseInput()"}) {
    const auto body = braced(view, view.find(caller));
    ASSERT_FALSE(body.empty()) << caller;
    EXPECT_EQ(body.find("RenderLock"), npos) << caller;
  }
  // The manager runs result handlers (search, Wi-Fi) and onEnter() after releasing its lock.
  const auto manager = source("/src/activities/ActivityManager.cpp");
  const auto unlock = manager.find("lock.unlock();  // Handler may acquire its own lock");
  ASSERT_NE(unlock, npos);
  EXPECT_LT(unlock, manager.find("handler(pendingResult);", unlock));
  EXPECT_LT(manager.find("lock.unlock();  // onEnter may acquire its own lock"), manager.find("currentActivity->onEnter();\n\n"));
}

}  // namespace
