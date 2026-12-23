#include "SleepActivity.h"

#include <BitmapHelpers.h>
#include <Epub.h>
#include <Epub/converters/PngToFramebufferConverter.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <I18n.h>
#include <PerfTrace.h>
#include <Txt.h>
#include <Xtc.h>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "activities/reader/ReaderUtils.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "images/Logo120.h"
#include "images/MoonIcon.h"
#include "util/CoverThumb.h"
#include "util/SleepCoverFrame.h"
#include "util/SleepOverlay.h"

namespace {
// The panel's four image gray levels for the unfiltered EPUB sleep cover, sanitized: the X4C
// display driver's measured levels. The X3 and the simulator (whose HalDisplay is the simulator
// library's) have none and use even 0/85/170/255.
void sleepCoverPanelLevels(uint8_t levels[4]) {
  uint8_t reported[4] = {EVEN_PANEL_GRAY_LEVELS[0], EVEN_PANEL_GRAY_LEVELS[1], EVEN_PANEL_GRAY_LEVELS[2],
                         EVEN_PANEL_GRAY_LEVELS[3]};
#if defined(ORBITINK_TARGET_X4C) && ORBITINK_TARGET_X4C
  display.imageGrayLevels(reported);
#endif
  sanitizePanelGrayLevels(reported, levels);
}

}  // namespace

void SleepActivity::onEnter() {
  Activity::onEnter();
  const unsigned long enterMs = millis();
  PERF_MARK("sleep.enter");

  if (policy.preserveView) {
    if (auto* cache = renderer.getFontCacheManager()) cache->forceReleaseTransientCaches();
    const auto previousOrientation = renderer.getOrientation();
    if (policy.fromReader) ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
    const bool rendered = renderTransparentCustomSleepScreen();
    renderer.setOrientation(previousOrientation);
    if (rendered) return;
    return renderLastScreenSleepScreen();
  }

  // Show popup with reader orientation only when going to sleep from reader
  if (policy.fromReader) {
    ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
    GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  } else {
    GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
  }
  popupMs = millis() - enterMs;
  PERF_MARK("sleep.popup", static_cast<uint32_t>(popupMs));

  switch (policy.screen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::BLANK):
      return renderBlankSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM):
      return renderCustomSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER):
      return renderCoverSleepScreen();
    default:
      return renderDefaultSleepScreen();
  }
}

void SleepActivity::renderCustomSleepScreen() const {
  // Check if we have a /.sleep (preferred) or /sleep directory
  const char* sleepDir = nullptr;
  auto dir = Storage.open("/.sleep");

  // Look for sleep.bmp on the root of the sd card to determine if we should
  // render a custom sleep screen instead of the default.
  // This takes priority over the /sleep folder.
  HalFile file;
  if (Storage.openFileForRead("SLP", "/sleep.bmp", file)) {
    Bitmap bitmap(file, true);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      LOG_DBG("SLP", "Loading: /sleep.bmp");
      renderBitmapSleepScreen(bitmap);
      file.close();
      if (dir) dir.close();
      return;
    }
    file.close();
  }

  if (dir && dir.isDirectory()) {
    sleepDir = "/.sleep";
  } else {
    dir = Storage.open("/sleep");
    if (dir && dir.isDirectory()) {
      sleepDir = "/sleep";
    }
  }

  if (sleepDir) {
    std::vector<std::string> files;
    char name[500];
    // collect all valid BMP files
    for (auto dirFile = dir.openNextFile(); dirFile; dirFile = dir.openNextFile()) {
      if (dirFile.isDirectory()) {
        dirFile.close();
        continue;
      }
      dirFile.getName(name, sizeof(name));
      auto filename = std::string(name);
      if (filename[0] == '.') {
        dirFile.close();
        continue;
      }

      if (!FsHelpers::hasBmpExtension(filename)) {
        LOG_DBG("SLP", "Skipping non-.bmp file name: %s", name);
        dirFile.close();
        continue;
      }
      Bitmap bitmap(dirFile);
      if (bitmap.parseHeaders() != BmpReaderError::Ok) {
        LOG_DBG("SLP", "Skipping invalid BMP file: %s", name);
        dirFile.close();
        continue;
      }
      files.emplace_back(filename);
      dirFile.close();
    }
    const auto numFiles = files.size();
    if (numFiles > 0) {
      // Pick a random wallpaper, excluding recently shown ones.
      // Window: up to SLEEP_RECENT_COUNT entries, capped at numFiles-1.
      const uint16_t fileCount = static_cast<uint16_t>(std::min(numFiles, static_cast<size_t>(UINT16_MAX)));
      const uint8_t window =
          static_cast<uint8_t>(std::min(static_cast<size_t>(APP_STATE.recentSleepFill), numFiles - 1));
      auto randomFileIndex = static_cast<uint16_t>(random(fileCount));
      for (uint8_t attempt = 0; attempt < 20 && APP_STATE.isRecentSleep(randomFileIndex, window); attempt++) {
        randomFileIndex = static_cast<uint16_t>(random(fileCount));
      }
      APP_STATE.pushRecentSleep(randomFileIndex);
      APP_STATE.saveToFile();
      const auto filename = std::string(sleepDir) + "/" + files[randomFileIndex];
      HalFile randFile;
      if (Storage.openFileForRead("SLP", filename, randFile)) {
        LOG_DBG("SLP", "Randomly loading: %s/%s", sleepDir, files[randomFileIndex].c_str());
        delay(100);
        Bitmap bitmap(randFile, true);
        if (bitmap.parseHeaders() == BmpReaderError::Ok) {
          renderBitmapSleepScreen(bitmap);
          randFile.close();
          dir.close();
          return;
        }
        randFile.close();
      }
    }
  }
  if (dir) dir.close();

  renderDefaultSleepScreen();
}

// Sleep screens paint with a single HALF refresh (stock parity): the OEM X4
// firmware's only clean refresh in normal operation is the single-pass 0xD7
// sequence, used once for the sleep image. It never runs the multi-flash GC
// waveform (0xF7) that FULL_REFRESH selects (#2471's blinking complaint).
void SleepActivity::renderDefaultSleepScreen() const {
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSPOINT), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_SLEEPING));

  // Make sleep screen dark unless light is selected in settings
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT) {
    renderer.invertScreen();
  }

  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void SleepActivity::renderBitmapSleepScreen(const Bitmap& bitmap, const bool preserveBackground,
                                            sleep_frame::Writer* capture) const {
  int x, y;
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  float cropX = 0, cropY = 0;

  LOG_DBG("SLP", "bitmap %d x %d, screen %d x %d", bitmap.getWidth(), bitmap.getHeight(), pageWidth, pageHeight);
  if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
    // image will scale, make sure placement is right
    float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);

    LOG_DBG("SLP", "bitmap ratio: %f, screen ratio: %f", ratio, screenRatio);
    if (ratio > screenRatio) {
      // image wider than viewport ratio, scaled down image needs to be centered vertically
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropX = 1.0f - (screenRatio / ratio);
        LOG_DBG("SLP", "Cropping bitmap x: %f", cropX);
        ratio = (1.0f - cropX) * static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      }
      x = 0;
      y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
      LOG_DBG("SLP", "Centering with ratio %f to y=%d", ratio, y);
    } else {
      // image taller than viewport ratio, scaled down image needs to be centered horizontally
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropY = 1.0f - (ratio / screenRatio);
        LOG_DBG("SLP", "Cropping bitmap y: %f", cropY);
        ratio = static_cast<float>(bitmap.getWidth()) / ((1.0f - cropY) * static_cast<float>(bitmap.getHeight()));
      }
      x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
      y = 0;
      LOG_DBG("SLP", "Centering with ratio %f to x=%d", ratio, x);
    }
  } else {
    // center the image
    x = (pageWidth - bitmap.getWidth()) / 2;
    y = (pageHeight - bitmap.getHeight()) / 2;
  }

  LOG_DBG("SLP", "drawing to %d x %d", x, y);
  if (!preserveBackground) renderer.clearScreen();

  const bool hasGreyscale = bitmap.hasGreyscale() &&
                            SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;

  renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY);
  const bool bwComplete = renderer.lastBitmapDrawComplete();

  const bool inverted =
      SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE;
  if (inverted) {
    renderer.invertScreen();
  }

  if (hasGreyscale) {
    // OEM grayscale pipeline base. Must stay HALF: the gray nudge LUT is
    // calibrated against the pixel state the single-pass HALF waveform leaves
    // behind. A FULL (GC) base parks pixels in a different charge state and
    // the differential nudge then lands unevenly (blotchy noise in gray areas).
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
  // The frame cache saves the plane as drawn, after its refresh is on screen (the card write no longer
  // delays the first visible cover). The refresh leaves the framebuffer as it was; the inverted filter
  // is undone for the write and redone after, so the frame keeps the drawn plane and the screen
  // buffer is unchanged for anything drawn over it later (the low-battery prompt).
  if (capture) {
    if (inverted) renderer.invertScreen();
    capture->addPlane(renderer.getFrameBuffer(), bwComplete);
    if (inverted) renderer.invertScreen();
  }

  if (hasGreyscale) {
    bitmap.rewindToData();
    renderer.clearScreen(0x00);
    renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
    renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY);
    const bool lsbComplete = renderer.lastBitmapDrawComplete();
    renderer.copyGrayscaleLsbBuffers();
    if (capture) capture->addPlane(renderer.getFrameBuffer(), lsbComplete);

    bitmap.rewindToData();
    renderer.clearScreen(0x00);
    renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
    renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY);
    const bool msbComplete = renderer.lastBitmapDrawComplete();
    renderer.copyGrayscaleMsbBuffers();

    renderer.displayGrayBuffer();
    // After the gray refresh: the framebuffer still holds the MSB plane it was drawn from.
    if (capture) capture->addPlane(renderer.getFrameBuffer(), msbComplete);
    renderer.setRenderMode(GfxRenderer::BW);
  }
}

void SleepActivity::renderCoverSleepScreen() const {
  void (SleepActivity::*renderNoCoverSleepScreen)() const;
  switch (SETTINGS.sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      renderNoCoverSleepScreen = &SleepActivity::renderCustomSleepScreen;
      break;
    default:
      renderNoCoverSleepScreen = &SleepActivity::renderDefaultSleepScreen;
      break;
  }

  if (APP_STATE.openEpubPath.empty()) {
    return (this->*renderNoCoverSleepScreen)();
  }

  std::string coverBmpPath;
  bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;

  // Check if the current book is XTC, TXT, or EPUB
  if (FsHelpers::hasXtcExtension(APP_STATE.openEpubPath)) {
    // Handle XTC file
    Xtc lastXtc(APP_STATE.openEpubPath, "/.crosspoint");
    if (!lastXtc.load()) {
      LOG_ERR("SLP", "Failed to load last XTC");
      return (this->*renderNoCoverSleepScreen)();
    }

    if (!lastXtc.generateCoverBmp()) {
      LOG_ERR("SLP", "Failed to generate XTC cover bmp");
      return (this->*renderNoCoverSleepScreen)();
    }

    coverBmpPath = lastXtc.getCoverBmpPath();
  } else if (FsHelpers::hasTxtExtension(APP_STATE.openEpubPath)) {
    // Handle TXT file - looks for cover image in the same folder
    Txt lastTxt(APP_STATE.openEpubPath, "/.crosspoint");
    if (!lastTxt.load()) {
      LOG_ERR("SLP", "Failed to load last TXT");
      return (this->*renderNoCoverSleepScreen)();
    }

    if (!lastTxt.generateCoverBmp()) {
      LOG_ERR("SLP", "No cover image found for TXT file");
      return (this->*renderNoCoverSleepScreen)();
    }

    coverBmpPath = lastTxt.getCoverBmpPath();
  } else if (FsHelpers::hasEpubExtension(APP_STATE.openEpubPath)) {
    // Handle EPUB file
    Epub lastEpub(APP_STATE.openEpubPath, "/.crosspoint");
    // X3: the saved frame, else the X3 cover kind built from the book's own OPF. What it cannot show
    // falls through to the legacy cover below, still from the OPF (the X3's cover caches are this
    // book's by then, see renderX3EpubCover()); a book it cannot confirm gets no cached cover.
    const bool x3Cover = gpio.deviceIsX3();
    if (x3Cover) {
      const X3Cover x3 = renderX3EpubCover(lastEpub, cropped);
      if (x3 == X3Cover::Shown) return;
      if (x3 == X3Cover::NoCover) return (this->*renderNoCoverSleepScreen)();
      lastEpub.setupCacheDir();
    }

    // Skip loading css since we only need metadata here
    // X3: an existing legacy cover is this book's by now and generateCoverBmp() reuses it without
    // metadata, so the OPF is parsed only when that cover has to be built.
    const bool legacyCached = x3Cover && Storage.exists(lastEpub.getCoverBmpPath(cropped).c_str());
    if (!legacyCached && !(x3Cover ? lastEpub.loadMetadataOnly() : lastEpub.load(true, true))) {
      LOG_ERR("SLP", "Failed to load last epub");
      return (this->*renderNoCoverSleepScreen)();
    }

    // Unfiltered covers dither to the panel's own gray levels; the filters keep the legacy cover. The
    // X3 already tried its panel cover above.
    if (!x3Cover && SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER &&
        renderPanelCoverSleepScreen(lastEpub, cropped)) {
      return;
    }

    if (!lastEpub.generateCoverBmp(cropped)) {
      LOG_ERR("SLP", "Failed to generate cover bmp");
      return (this->*renderNoCoverSleepScreen)();
    }

    coverBmpPath = lastEpub.getCoverBmpPath(cropped);
  } else {
    return (this->*renderNoCoverSleepScreen)();
  }

  HalFile file;
  if (Storage.openFileForRead("SLP", coverBmpPath, file)) {
    Bitmap bitmap(file);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      LOG_DBG("SLP", "Rendering sleep cover: %s", coverBmpPath.c_str());
      renderBitmapSleepScreen(bitmap);
      return;
    }
  }

  return (this->*renderNoCoverSleepScreen)();
}

// Builds (once) and shows the panel-level EPUB cover. False leaves the screen untouched, so the
// caller falls back to the legacy cover. A torn, empty or wrong-size file is removed and rebuilt.
bool SleepActivity::renderPanelCoverSleepScreen(const Epub& epub, const bool cropped) const {
  // Portrait target, as JpegToBmpConverter::jpegFileToBmpStream() sizes the legacy cover.
  const int width = display.getDisplayHeight();
  const int height = display.getDisplayWidth();
  uint8_t levels[4];
  sleepCoverPanelLevels(levels);
  const std::string path = epub.getPanelCoverBmpPath(cropped, width, height, levels);
  const cover_thumb::Box box{width, height, cropped};

  auto state = cover_thumb::probe(path, box);
  if (state != cover_thumb::State::Valid) {
    if (state != cover_thumb::State::Absent) Storage.remove(path.c_str());
    epub.generatePanelCoverBmp(cropped, width, height, levels);
    state = cover_thumb::probe(path, box);
  }
  if (state != cover_thumb::State::Valid) {
    if (state != cover_thumb::State::Absent) Storage.remove(path.c_str());
    LOG_ERR("SLP", "Panel cover unavailable, using the legacy cover");
    return false;
  }

  HalFile file;
  if (!Storage.openFileForRead("SLP", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;
  // The common cover diagnostic (also logged by the legacy path) plus the panel-specific one.
  LOG_DBG("SLP", "Rendering sleep cover: %s", path.c_str());
  LOG_DBG("SLP", "Rendering panel sleep cover: %s", path.c_str());
  renderBitmapSleepScreen(bitmap);
  return true;
}

// X3 EPUB cover (see SleepCoverFrame.h). Kinds: unfiltered -> the panel-level cover, BW plus the two
// gray planes; Contrast and inverted Contrast -> the 1-bit Contrast cover, one plane.
//
// Epub's cache directory is named after the path alone, so everything here is tied to the book
// file's BookId (bounded ZIP tail digest), read on every sleep: the frame carries it in its trailer,
// and the cover BMPs in the directory are trusted only while sleep_cover_book.bin names it. A frame
// of that book is shown without opening its metadata or a cover BMP. Otherwise, when the recorded
// book differs (another book at this path, or none recorded yet), every sleep cover of the directory
// (X3 frames, the X3 cover BMPs for this panel, the legacy cover.bmp / cover_crop.bmp) is removed
// before the new book is recorded; progress, sections and book.bin are left alone. A miss builds the
// cover from the book's own OPF (never book.bin, which may describe the book that was replaced, and
// never a full index build), draws it and saves the planes it drew.
//   Shown: on screen. Fallback: the covers are this book's (or gone) and the build hit card trouble;
//   the caller may build the legacy cover from the OPF. NoCover: the configured no-cover screen
//   (Custom for Cover + Custom, else the default): the book or its cache cannot be confirmed, or the
//   book has no usable image or it does not decode (recorded, see SleepCoverFrame.h CoverMiss).
SleepActivity::X3Cover SleepActivity::renderX3EpubCover(Epub& epub, const bool cropped) const {
  using namespace sleep_frame;
  const unsigned long startMs = millis();
  const bool contrast =
      SETTINGS.sleepScreenCoverFilter != CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
  const char* kindName = contrast ? "contrast" : "panel";
  BookId book;
  if (!renderer.getFrameBuffer() || !bookIdentity(epub.getPath(), book)) {
    LOG_ERR("SLP", "Book file unreadable for the sleep cover");
    return X3Cover::NoCover;
  }
  PERF_MARK("sleep.book_id");
  Spec spec;
  spec.kind = contrast ? Kind::Contrast : Kind::Panel;
  spec.crop = cropped;
  spec.planes = planesFor(spec.kind);
  spec.planeBytes = static_cast<uint32_t>(renderer.getBufferSize());
  spec.panelWidth = static_cast<uint16_t>(display.getDisplayWidth());
  spec.panelHeight = static_cast<uint16_t>(display.getDisplayHeight());
  spec.bookSize = book.size;
  spec.bookDigest = book.digest;
  spec.orientation = static_cast<uint8_t>(renderer.getOrientation());
  // Portrait target, as JpegToBmpConverter::jpegFileToBmpStream() sizes the legacy cover.
  const int width = display.getDisplayHeight();
  const int height = display.getDisplayWidth();
  uint8_t levels[4];
  sleepCoverPanelLevels(levels);
  const std::string coverPath = contrast ? epub.getContrastCoverBmpPath(cropped, width, height)
                                         : epub.getPanelCoverBmpPath(cropped, width, height, levels);
  spec.sourceTag = sourceTag(coverPath);

  const std::string& dir = epub.getCachePath();
  const std::string framePath = path(dir, spec.kind, cropped);
  Reader reader;
  const State state = reader.open(framePath, spec);
  PERF_MARK("sleep.frame_probe", static_cast<uint32_t>(state));
  if (state == State::Valid) {
    bool shown = false;
    const bool complete = renderSleepFrame(reader, spec, framePath, shown);
    reader.close();
    if (complete) {
      LOG_INF("SLP", "Sleep cover %s %s: frame cache, popup %lu ms, cover %lu ms", kindName, cropped ? "crop" : "fit",
              popupMs, millis() - startMs);
      return X3Cover::Shown;
    }
    Storage.remove(framePath.c_str());
    if (shown) {
      // The BW base is on screen; only a gray plane failed to read. Keep it, rebuild next sleep.
      LOG_ERR("SLP", "Sleep frame gray plane unreadable; shown without the gray pass");
      return X3Cover::Shown;
    }
  } else {
    reader.close();
    if (state != State::Absent) Storage.remove(framePath.c_str());
  }

  // The cover BMPs here are this book's only while the directory records it. Otherwise drop every
  // sleep cover of the directory, then record the book; a step that fails trusts nothing cached.
  BookId recorded;
  if (!loadCoverBook(dir, recorded) || recorded != book) {
    const std::string stale[] = {path(dir, Kind::Panel, true),
                                 path(dir, Kind::Panel, false),
                                 path(dir, Kind::Contrast, true),
                                 path(dir, Kind::Contrast, false),
                                 epub.getContrastCoverBmpPath(true, width, height),
                                 epub.getContrastCoverBmpPath(false, width, height),
                                 epub.getPanelCoverBmpPath(true, width, height, levels),
                                 epub.getPanelCoverBmpPath(false, width, height, levels),
                                 epub.getCoverBmpPath(true),
                                 epub.getCoverBmpPath(false),
                                 missPath(epub.getContrastCoverBmpPath(true, width, height)),
                                 missPath(epub.getContrastCoverBmpPath(false, width, height)),
                                 missPath(epub.getPanelCoverBmpPath(true, width, height, levels)),
                                 missPath(epub.getPanelCoverBmpPath(false, width, height, levels))};
    bool cleared = true;
    for (const std::string& file : stale) {
      if (Storage.exists(file.c_str()) && !Storage.remove(file.c_str())) cleared = false;
    }
    epub.setupCacheDir();
    if (!cleared || !saveCoverBook(dir, book)) {
      LOG_ERR("SLP", "Sleep covers of a replaced book could not be cleared");
      return X3Cover::NoCover;
    }
    LOG_INF("SLP", "Sleep cover caches reset for this book file");
  }

  const cover_thumb::Box box{width, height, cropped};
  auto coverState = cover_thumb::probe(coverPath, box);
  const bool build = coverState != cover_thumb::State::Valid;
  if (build) {
    if (coverState != cover_thumb::State::Absent) Storage.remove(coverPath.c_str());
    // A cover this book file is known not to have (or, for now, not to decode): straight to the
    // configured no-cover screen, without the OPF, a decode or the legacy cover (SleepCoverFrame.h).
    CoverMiss miss;
    const bool missPresent = loadMiss(coverPath, miss);
    CoverMiss next;
    if (missStep(missPresent, miss, book, next) == MissStep::Skip) {
      if (next.skipped != miss.skipped) saveMiss(coverPath, next);
      if (miss.reason == MissReason::Oversize) {
        // The converter's output for this image never fits: the legacy cover path, no rebuild.
        LOG_INF("SLP", "Sleep cover %s %s: oversize (recorded), legacy cover", kindName, cropped ? "crop" : "fit");
        return X3Cover::Fallback;
      }
      LOG_INF("SLP", "Sleep cover %s %s: no cover (%s, recorded), cover %lu ms", kindName, cropped ? "crop" : "fit",
              miss.reason == MissReason::NoSource ? "no image" : "does not decode", millis() - startMs);
      return X3Cover::NoCover;
    }
    // The cover href from the book's own OPF: book.bin may belong to a book replaced at this path.
    if (!epub.loadMetadataOnly()) {
      LOG_ERR("SLP", "No metadata for the %s sleep cover", kindName);
      return X3Cover::Fallback;
    }
    epub.setupCacheDir();
    Epub::CoverBuildFailure why = Epub::CoverBuildFailure::None;
    // Only a file this conversion wrote can prove an oversize result (not one a failed remove left).
    const bool freshBuild = !Storage.exists(coverPath.c_str());
    const bool built = contrast ? epub.generateContrastCoverBmp(cropped, width, height, &why)
                                : epub.generatePanelCoverBmp(cropped, width, height, levels, &why);
    coverState = cover_thumb::probe(coverPath, box);
    if (coverState != cover_thumb::State::Valid) {
      // Converted and complete, but too large for the box (a very tall image under Crop): recorded,
      // so later sleeps do not convert it again; this sleep and those go to the legacy cover path.
      const bool oversize = freshBuild && built && why == Epub::CoverBuildFailure::None &&
                            coverState == cover_thumb::State::Invalid && completeOversize(coverPath, box);
      if (coverState != cover_thumb::State::Absent) Storage.remove(coverPath.c_str());
      if (oversize) {
        saveMiss(coverPath, afterFailure(missPresent, miss, book, MissReason::Oversize));
        LOG_ERR("SLP", "The %s sleep cover is too large for the screen, using the legacy cover", kindName);
        return X3Cover::Fallback;
      }
      // The book has no usable image, or it did not decode: the legacy cover reads and decodes that
      // same image, so it is not tried again. Remembered for the next sleeps. Card trouble is not
      // remembered and keeps the legacy fallback.
      if (why == Epub::CoverBuildFailure::NoSource || why == Epub::CoverBuildFailure::Decode) {
        const MissReason reason = why == Epub::CoverBuildFailure::NoSource ? MissReason::NoSource : MissReason::Decode;
        saveMiss(coverPath, afterFailure(missPresent, miss, book, reason));
        LOG_ERR("SLP", "The %s sleep cover is unavailable (%s)", kindName,
                reason == MissReason::NoSource ? "no image" : "does not decode");
        return X3Cover::NoCover;
      }
      LOG_ERR("SLP", "The %s sleep cover is unavailable, using the legacy cover", kindName);
      return X3Cover::Fallback;
    }
    if (missPresent) Storage.remove(missPath(coverPath).c_str());
  }

  HalFile file;
  if (!Storage.openFileForRead("SLP", coverPath, file)) return X3Cover::Fallback;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return X3Cover::Fallback;
  // The common cover diagnostic the sleep smoke relies on, as the other cover paths log it.
  LOG_DBG("SLP", "Rendering sleep cover: %s", coverPath.c_str());
  Writer writer;
  if (!writer.begin(framePath, spec)) LOG_ERR("SLP", "Sleep frame cannot be written; drawn without saving one");
  renderBitmapSleepScreen(bitmap, false, writer.active() ? &writer : nullptr);
  const bool saved = writer.active() && writer.commit();
  LOG_INF("SLP", "Sleep cover %s %s: %s, frame %s, popup %lu ms, cover %lu ms", kindName, cropped ? "crop" : "fit",
          build ? "built" : "drawn", saved ? "saved" : "not saved", popupMs, millis() - startMs);
  return X3Cover::Shown;
}

// Shows a verified frame: the BW plane (inverted for the inverted filter), then the gray planes
// through the same refresh sequence renderBitmapSleepScreen() uses. `shown`: the BW refresh ran.
bool SleepActivity::renderSleepFrame(sleep_frame::Reader& reader, const sleep_frame::Spec& spec,
                                     const std::string& framePath, bool& shown) const {
  uint8_t* frame = renderer.getFrameBuffer();
  shown = false;
  if (!reader.verifyAll(frame)) return false;
  PERF_MARK("sleep.frame_read");
  // The common cover diagnostic the sleep smoke relies on, once the frame can render.
  LOG_DBG("SLP", "Rendering sleep cover: %s", framePath.c_str());
  if (spec.planes == 1) {
    if (SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE) {
      renderer.invertScreen();
    }
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    shown = true;
    return true;
  }
  // As renderBitmapSleepScreen(): the gray pipeline's base must stay HALF.
  renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  shown = true;
  if (!reader.readPlane(1, frame)) return false;
  renderer.copyGrayscaleLsbBuffers();
  if (!reader.readPlane(2, frame)) return false;
  renderer.copyGrayscaleMsbBuffers();
  renderer.displayGrayBuffer();
  return true;
}

void SleepActivity::renderLastScreenSleepScreen() const {
  const auto pageHeight = renderer.getScreenHeight();
  renderer.drawImage(MoonIcon, 0, pageHeight - MOONICON_HEIGHT, MOONICON_WIDTH, MOONICON_HEIGHT);
  if (gpio.deviceIsX3()) {
    // The controller still holds the displayed page, so its differential base
    // waveform can add the moon without a full-screen flash.
    renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
}

void SleepActivity::renderBlankSleepScreen() const {
  renderer.clearScreen();
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

bool SleepActivity::renderSleepOverlayFile(HalFile& file, const char* pathForLog) const {
  const auto alphaResult = SleepOverlay::tryRenderTransparentOverlayBmp(file, renderer, pathForLog);
  if (alphaResult == SleepOverlay::AlphaOverlayResult::Rendered) return true;
  if (alphaResult == SleepOverlay::AlphaOverlayResult::Error) {
    SleepOverlay::restoreBaseFrame("/.crosspoint/sleep_frame.bin", renderer);
    return false;
  }

  Bitmap bitmap(file);
  const auto parseResult = bitmap.parseHeaders();
  if (parseResult != BmpReaderError::Ok) {
    LOG_ERR("SLP", "Invalid sleep overlay BMP %s: %s", pathForLog, Bitmap::errorToString(parseResult));
    return false;
  }

  LOG_DBG("SLP", "Rendering regular BMP sleep overlay: %s (%dx%d)", pathForLog, bitmap.getWidth(), bitmap.getHeight());
  // drawBitmap leaves white pixels untouched; skipping the initial clear makes
  // them transparent while retaining the existing grayscale pipeline.
  renderBitmapSleepScreen(bitmap, true);
  return true;
}

bool SleepActivity::renderTransparentOverlayPng(const std::string& path) const {
  HalFile header;
  if (!Storage.openFileForRead("SLP", path, header) || !SleepOverlay::isValidPngHeader(header)) return false;
  header.close();
  // The normal sleep release preserves layout advances (up to 6 KiB/style).
  // Reclaim those RAM-only tables only for a valid PNG attempt under pressure,
  // before even the dimensions probe allocates the decoder. Wake resets us;
  // the font remains usable if this attempt falls through to another overlay.
  if (!PngToFramebufferConverter::hasDecoderHeadroom()) {
    if (auto* cache = renderer.getFontCacheManager()) cache->forceReleaseSleepOverlayCaches();
  }
  ImageDimensions dimensions;
  if (!PngToFramebufferConverter::getDimensionsStatic(path, dimensions)) return false;

  const auto placement = SleepOverlay::calculateBitmapPlacement(dimensions.width, dimensions.height, renderer);
  RenderConfig config;
  config.x = placement.x;
  config.y = placement.y;
  config.maxWidth = renderer.getScreenWidth();
  config.maxHeight = renderer.getScreenHeight();
  config.useDithering = false;
  config.sourceCropX = placement.cropX;
  config.sourceCropY = placement.cropY;
  config.useExactDimensions = placement.cropX > 0.0f || placement.cropY > 0.0f;
  config.preserveAlpha = true;

  PngToFramebufferConverter converter;
  LOG_DBG("SLP", "Rendering transparent PNG overlay: %s (%dx%d)", path.c_str(), dimensions.width, dimensions.height);

  if (!converter.decodeToFramebuffer(path, renderer, config)) {
    // A decoder may have emitted scanlines before detecting corrupt/truncated input.
    // Roll back from the existing SD snapshot, without allocating a second frame.
    SleepOverlay::restoreBaseFrame("/.crosspoint/sleep_frame.bin", renderer);
    return false;
  }
  renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);

  renderer.clearScreen(0x00);
  renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
  if (!converter.decodeToFramebuffer(path, renderer, config)) {
    renderer.setRenderMode(GfxRenderer::BW);
    return true;
  }
  renderer.copyGrayscaleLsbBuffers();

  renderer.clearScreen(0x00);
  renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
  if (!converter.decodeToFramebuffer(path, renderer, config)) {
    renderer.setRenderMode(GfxRenderer::BW);
    return true;
  }
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);
  return true;
}

bool SleepActivity::renderSleepOverlayPath(const std::string& path) const {
  if (FsHelpers::hasPngExtension(path)) {
    return Storage.exists(path.c_str()) && renderTransparentOverlayPng(path);
  }

  HalFile file;
  return Storage.openFileForRead("SLP", path, file) && renderSleepOverlayFile(file, path.c_str());
}

bool SleepActivity::renderTransparentCustomSleepScreen() const {
  if (renderSleepOverlayPath("/sleep-overlay.bmp")) return true;
  if (renderSleepOverlayPath("/sleep-overlay.png")) return true;
  // Reservoir selection keeps RAM bounded regardless of directory size.
  for (const char* directory : {"/.sleep-overlay", "/sleep-overlay"}) {
    auto dir = Storage.open(directory);
    if (!dir || !dir.isDirectory()) continue;
    std::string selected;
    uint32_t count = 0;
    char name[256];
    for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
      if (file.isDirectory()) continue;
      file.getName(name, sizeof(name));
      const std::string filename(name);
      if (filename.empty() || filename[0] == '.' ||
          (!FsHelpers::hasBmpExtension(filename) && !FsHelpers::hasPngExtension(filename)))
        continue;
      if (random(++count) == 0) selected = std::string(directory) + "/" + filename;
    }
    if (!selected.empty() && renderSleepOverlayPath(selected)) return true;
  }
  return false;
}
