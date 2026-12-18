#include "BookOrbitCatalogBrowserActivity.h"

#include <Arduino.h>
#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>

#include "BookOrbitLibraryLayout.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/CoverThumb.h"
#include "util/DeviceTarget.h"

namespace {
using CatalogClient = BookOrbitCatalogClient;
namespace LY = bookorbit_library_layout;
using Style = EpdFontFamily::Style;
constexpr const char* TABS[] = {"", "reading", "unread", "finished"};
// Optional cover work waits this long after any key edge, so a burst of presses is never slowed.
constexpr unsigned long BROWSE_IDLE_MS = 350;
// On a slow link, covers that already arrived are shown at most this long after the first one.
constexpr unsigned long COVER_FLUSH_MS = 1200;
// Confirm held at least this long on a book opens the tools when it is released, never the book.
constexpr unsigned long LONG_CONFIRM_MS = 600;

const char* tabLabel(int tab) {
  const StrId ids[] = {StrId::STR_BO_ALL_TAB, StrId::STR_BO_READING, StrId::STR_BO_UNREAD, StrId::STR_BO_FINISHED};
  return I18N.get(ids[tab]);
}

const char* sortName(const std::string& sort) {
  static constexpr const char* values[] = {"title", "author", "series", "recently_added", "recently_read",
                                           "recently_updated"};
  const StrId ids[] = {StrId::STR_BO_TITLE, StrId::STR_BO_AUTHOR, StrId::STR_BO_SERIES,
                       StrId::STR_BO_RECENT, StrId::STR_BO_RECENT_READ, StrId::STR_BO_RECENT_UPDATE};
  for (int i = 0; i < 6; ++i)
    if (sort == values[i]) return I18N.get(ids[i]);
  return tr(STR_BO_TITLE);
}

// The reading state worth showing on a book. Unread is the default and stays unlabeled, so the
// metadata column only carries what tells the reader something.
std::string readingText(const CatalogClient::BookSummary& book, const bool withProgress) {
  using State = BookOrbitCatalogBrowserPolicy::ReadState;
  const State state = BookOrbitCatalogBrowserPolicy::readState(book.readStatus);
  std::string label;
  switch (state) {
    case State::Unread: break;
    case State::WantToRead: label = tr(STR_BO_WANT); break;
    case State::Reading: label = tr(STR_BO_READING); break;
    case State::OnHold: label = tr(STR_BO_HOLD); break;
    case State::Finished: label = tr(STR_BO_FINISHED); break;
    case State::Abandoned: label = tr(STR_BO_ABANDONED); break;
    case State::Other: label = tr(STR_BO_OTHER_STATE); break;
  }
  if (withProgress && state != State::Finished && book.progressPercent > 0) {
    if (!label.empty()) label += " ";
    label += std::to_string(static_cast<int>(book.progressPercent + 0.5f)) + "%";
  }
  return label;
}

// The most specific part of a "A / B / C" location, for the heading.
std::string lastSegment(const std::string& location) {
  const auto at = location.rfind(" / ");
  return at == std::string::npos ? location : location.substr(at + 3);
}

std::string firstCharacter(const std::string& value) {
  size_t start = value.find_first_not_of(' ');
  if (start == std::string::npos) return {};
  size_t end = start + 1;
  while (end < value.size() && (static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) ++end;
  return value.substr(start, end - start);
}

// Line fitting with the resident font at the drawn scale. Prefix widths never shrink as characters
// are added, so the longest fitting prefix is bisected: O(log n) measurements per line instead of
// one per character. Same result shape as BookOrbitCatalogBrowserPolicy::wrapTitle: break at the
// last space when there is one, and the final allowed line ends in "..." when the text is longer.
std::vector<std::string> fitLines(const GfxRenderer& r, std::string value, const int height, const int width,
                                  const int maxLines, const Style style) {
  const auto measure = [&](const std::string& s) {
    return r.getTextWidthSized(UI_10_FONT_ID, s.c_str(), height, style);
  };
  std::vector<std::string> lines;
  std::vector<size_t> ends;  // byte offset after each character
  while (!value.empty() && static_cast<int>(lines.size()) < maxLines && width > 0) {
    if (measure(value) <= width) {
      lines.push_back(value);
      break;
    }
    ends.clear();
    for (size_t i = 1; i <= value.size(); ++i)
      if (i == value.size() || (static_cast<unsigned char>(value[i]) & 0xc0) != 0x80) ends.push_back(i);
    const auto prefix = [&](const size_t chars) { return chars == 0 ? std::string() : value.substr(0, ends[chars - 1]); };
    size_t lo = 0, hi = ends.size();  // lo characters fit, hi characters do not
    while (lo + 1 < hi) {
      const size_t mid = (lo + hi) / 2;
      (measure(prefix(mid)) <= width ? lo : hi) = mid;
    }
    if (static_cast<int>(lines.size()) + 1 == maxLines) {
      if (measure("...") > width) break;
      size_t a = 0, b = lo + 1;  // a characters plus "..." fit, b do not
      while (a + 1 < b) {
        const size_t mid = (a + b) / 2;
        (measure(prefix(mid) + "...") <= width ? a : b) = mid;
      }
      lines.push_back(prefix(a) + "...");
      break;
    }
    size_t fit = lo == 0 ? 0 : ends[lo - 1];
    const size_t space = value.rfind(' ', fit);
    if (space != std::string::npos && space > 0) fit = space;
    if (fit == 0) break;  // no complete character fits the width
    lines.push_back(value.substr(0, fit));
    value.erase(0, fit);
    while (!value.empty() && value.front() == ' ') value.erase(0, 1);
  }
  return lines;
}

// Draws up to `lines` wrapped lines and returns how many were drawn.
int text(const GfxRenderer& r, int x, int y, const std::string& value, int height, int width, int lines = 1,
         bool bold = false, bool black = true, int lineStep = 0) {
  const Style style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const auto wrapped = fitLines(r, value, height, width, lines, style);
  for (size_t i = 0; i < wrapped.size(); ++i)
    r.drawTextSized(UI_10_FONT_ID, x, y + static_cast<int>(i) * (lineStep ? lineStep : height), wrapped[i].c_str(),
                    height, black, style);
  return static_cast<int>(wrapped.size());
}

enum class Align { Center, Right };
// One line inside [x, x + width), centered or right-aligned.
void textAligned(const GfxRenderer& r, int x, int y, int width, const std::string& value, int height, Align align,
                 bool bold = false, bool black = true) {
  const Style style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const auto line = fitLines(r, value, height, width, 1, style);
  if (line.empty()) return;
  const int w = r.getTextWidthSized(UI_10_FONT_ID, line[0].c_str(), height, style);
  const int dx = align == Align::Center ? (width - w) / 2 : width - w;
  r.drawTextSized(UI_10_FONT_ID, x + std::max(0, dx), y, line[0].c_str(), height, black, style);
}

void outline(const GfxRenderer& r, int x, int y, int width, int height, int thickness) {
  for (int i = 0; i < thickness; ++i) r.drawRect(x + i, y + i, width - 2 * i, height - 2 * i);
}

// Selection-mode mark: an empty square, filled once the book is marked.
void markBox(const GfxRenderer& r, int x, int y, bool marked) {
  outline(r, x, y, 15, 15, 2);
  if (marked) r.fillRect(x + 4, y + 4, 7, 7);
}

void progressBar(const GfxRenderer& r, int x, int y, int width, int height, float percent) {
  r.drawRect(x, y, width, height);
  const int fill = static_cast<int>((width - 2) * std::min(100.0f, std::max(0.0f, percent)) / 100.0f);
  if (fill > 0) r.fillRect(x + 1, y + 1, fill, height - 2);
}
}  // namespace

bool BookOrbitCatalogBrowserActivity::isBookBrowse() const {
  return listKind == ListKind::BOOKS || listKind == ListKind::DOWNLOADED;
}

void BookOrbitCatalogBrowserActivity::repaint() {
  coverPaintPending = false;  // this redraw also shows every cover that has arrived
  coverBatchAt = 0;
  requestUpdate();
}

void BookOrbitCatalogBrowserActivity::openTools() {
  buildTools();
  choiceIndex = 0;
  state = BrowserState::TOOLS;
  repaint();
}

// ---- Browse input -------------------------------------------------------------------------------
//
// Books:   front Left/Right previous/next book (Left on the first book reaches the Tools button),
//          short Confirm detail (or mark, while selecting), long Confirm tools, side Up/Down screens,
//          Back one level (ends selection mode first; leaves the library at its entry level).
// Focus:   Left walks Tools -> Finished -> ... -> All, Right walks back to the books; Confirm on a
//          tab shows that status and returns to the books, on Tools opens the tools; Back returns
//          to the books.
void BookOrbitCatalogBrowserActivity::handleBrowseInput() {
  using B = MappedInputManager::Button;
  // Also called a second time in a turn, with the edges an interrupted cover transfer read.
  const unsigned long now = millis();
  if (mappedInput.wasAnyPressed() || mappedInput.wasAnyReleased()) browseIdleAt = now;
  // Confirm's own press edge. A press and release in the same frame (a remapped button, a
  // synthesized tap) is recorded first and so measures as a short press below.
  if (mappedInput.wasPressed(B::Confirm)) {
    confirmDown = true;
    confirmDownAt = now;
  }
  if (mappedInput.wasReleased(B::Confirm)) {
    const bool seen = confirmDown;
    const bool held = seen && now - confirmDownAt >= LONG_CONFIRM_MS;
    confirmDown = false;
    // A release whose press was not seen here (pressed on another screen, while loading, or
    // cancelled by another key) does nothing at all.
    if (!seen) return;
    if (browseFocus == 4) openTools();
    else if (browseFocus >= 0) changeTab(browseFocus);
    // Long press: the tools open at their first row and this release is spent. The book under
    // the selection is never opened or marked, and no tool runs on this same release.
    else if (held) openTools();
    else if (selecting && listKind == ListKind::BOOKS && selectorIndex < static_cast<int>(books.size()))
      toggleSelected(books[selectorIndex].id);  // 選取多本: Confirm marks instead of opening
    else activateSelected();
    return;
  }
  // Any other browse key that acts cancels a Confirm still held, so its release does nothing.
  if (mappedInput.wasReleased(B::Back)) {
    confirmDown = false;
    backFromBrowse();
    return;
  }
  // Side buttons page; front arrows select. NavNext combines both and must not be used here.
  if (mappedInput.wasReleased(B::Down)) {
    confirmDown = false;
    pageBrowse(1);
    return;
  }
  if (mappedInput.wasReleased(B::Up)) {
    confirmDown = false;
    pageBrowse(-1);
    return;
  }
  if (mappedInput.wasReleased(B::Right)) {
    confirmDown = false;
    if (browseFocus >= 0) moveBrowseFocus(1);
    else moveSelection(1);
    return;
  }
  if (mappedInput.wasReleased(B::Left)) {
    confirmDown = false;
    if (browseFocus >= 0) {
      moveBrowseFocus(-1);
    } else if (selectorIndex == 0) {
      browseFocus = 4;
      repaint();
    } else {
      moveSelection(-1);
    }
  }
}

void BookOrbitCatalogBrowserActivity::moveBrowseFocus(const int direction) {
  // Left: Tools (4) -> Finished (3) -> ... -> All (0), stopping there. Right: back to the books.
  const int next = direction > 0 ? (browseFocus == 4 ? -1 : browseFocus + 1) : std::max(0, browseFocus - 1);
  if (next == browseFocus) return;  // already at All: no redraw
  if (next < 0) {
    const int n = listPageItems();
    selectorIndex = selectorIndex / n * n;  // the first book of the visible screen
  }
  browseFocus = next;
  repaint();
}

void BookOrbitCatalogBrowserActivity::backFromBrowse() {
  if (browseFocus >= 0) {
    browseFocus = -1;
    repaint();
    return;
  }
  if (selecting) {
    selecting = false;  // marks stay, for 下載已選 in the tools
    repaint();
    return;
  }
  // At the level the library opened on, Back leaves it (Settings or Home, as before).
  if (navigationHistory.empty()) {
    goBackOrHome();
    return;
  }
  navigateBack();
}

void BookOrbitCatalogBrowserActivity::changeTab(int tab) {
  if (tab < 0 || tab > 3) return;
  browseFocus = -1;  // Confirm on a tab always returns to the books
  if (listKind != ListKind::DOWNLOADED && currentQuery.readStatus == TABS[tab]) {
    repaint();  // this status is already shown: no request
    return;
  }
  // Downloaded entries contain no authoritative reading state. Selecting a status
  // explicitly returns to the server catalog; never label local-only rows "All".
  if (listKind == ListKind::DOWNLOADED) {
    currentQuery = CatalogClient::BookQuery{};
    currentQuery.sort = "title";
    location = tr(STR_BO_ALL_BOOKS);
  }
  const auto previous = currentQuery;
  const auto previousKind = listKind;
  const int savedPage = currentPage, savedIndex = selectorIndex;
  currentQuery.readStatus = TABS[tab];
  paging = previousKind == ListKind::BOOKS;
  state = BrowserState::LOADING;
  statusMessage = tr(STR_LOADING);
  requestUpdate(true);
  loadBooks(0);
  paging = false;
  if (!listNotice.empty()) { currentQuery = previous; currentPage = savedPage; selectorIndex = savedIndex; }
  repaint();
}

void BookOrbitCatalogBrowserActivity::pageBrowse(int direction) {
  browseIdleAt = millis();
  const bool hadFocus = browseFocus >= 0;
  browseFocus = -1;
  const int n = listPageItems();
  const int first = selectorIndex / n * n;
  const int target = first + direction * n;
  if (target >= 0 && target < static_cast<int>(itemCount())) {
    selectorIndex = target;
    repaint();
    return;
  }
  if ((direction < 0 && currentPage == 0) || (direction > 0 && !currentPageHasNext)) {
    if (hadFocus) repaint();  // only the focus moved back to the books; at a bound nothing else changes
    return;
  }
  const int next = currentPage + direction;
  paging = true;
  state = BrowserState::LOADING;
  statusMessage = tr(STR_LOADING);
  requestUpdate(true);
  if (listKind == ListKind::BOOKS) loadBooks(next);
  else loadDownloaded(next);
  paging = false;
  if (state == BrowserState::BROWSING && currentPage == next && direction < 0)
    selectorIndex = std::max(0, (static_cast<int>(itemCount()) - 1) / n * n);
  requestUpdate();
}

// ---- Covers: memoized validity, one bounded optional step per idle turn, batched repaint ---------

bool BookOrbitCatalogBrowserActivity::catalogCoverLocked(const int index, const int first, const std::string& id) {
  if (!coverCache) return false;
  if (first != coverMemoFirst) {  // another visible page: nothing known about it yet
    coverMemo.fill(COVER_UNKNOWN);
    coverMemoFirst = first;
  }
  const int slot = index - first;
  if (slot < 0 || slot >= MAX_VISIBLE) return coverCache->available(id);
  // One complete-row validation per visible book, kept until the rows or the page change. A miss
  // is remembered too; a fetch that lands marks its slot directly.
  if (coverMemo[slot] == COVER_UNKNOWN) coverMemo[slot] = coverCache->available(id) ? COVER_CATALOG : COVER_NONE;
  return coverMemo[slot] == COVER_CATALOG;
}

bool BookOrbitCatalogBrowserActivity::catalogCover(const int index, const int first, const std::string& id) {
  RenderLock lock(*this);
  return catalogCoverLocked(index, first, id);
}

bool BookOrbitCatalogBrowserActivity::optionalWorkAllowed() const {
  using B = MappedInputManager::Button;
  if (state != BrowserState::BROWSING || !isBookBrowse()) return false;
  // Any press, release or hold of a navigation key keeps optional work away (browseIdleAt is reset
  // by every key edge in handleBrowseInput()). The power key belongs to the system.
  if (millis() - browseIdleAt < BROWSE_IDLE_MS) return false;
  for (const B b : {B::Back, B::Confirm, B::Left, B::Right, B::Up, B::Down})
    if (mappedInput.isPressed(b)) return false;
  return true;
}

bool BookOrbitCatalogBrowserActivity::visibleCoverWorkLeft() const {
  const int n = listPageItems();
  const size_t first = static_cast<size_t>(selectorIndex / n * n);
  const size_t end = std::min(itemCount(), first + static_cast<size_t>(n));
  const bool catalogWork = listKind == ListKind::BOOKS && !offline && coverCache;
  for (size_t i = first; i < end; ++i) {
    if (catalogWork && i < coverAttempts.size() && !coverAttempts[i]) return true;
    if (i < localCoverAttempts.size() && !localCoverAttempts[i]) return true;
  }
  return false;
}

void BookOrbitCatalogBrowserActivity::optionalCoverStep() {
  if (!optionalWorkAllowed()) return;
  // At most one network request, or one EPUB parse/decode, per loop turn.
  const bool worked = fetchVisibleCover();
  if (!worked && !optionalInterrupted) deriveVisibleLocalCover();
  if (optionalInterrupted || !coverPaintPending) return;  // the key's own redraw shows what arrived
  // One repaint for the whole visible page, including when its last attempt failed; a slow link
  // still shows arrived covers after COVER_FLUSH_MS.
  if (!visibleCoverWorkLeft() || millis() - coverBatchAt >= COVER_FLUSH_MS) repaint();
}

bool BookOrbitCatalogBrowserActivity::fetchVisibleCover() {
  if (listKind != ListKind::BOOKS || offline || !coverCache) return false;
  const int n = listPageItems();
  const size_t first = static_cast<size_t>(selectorIndex / n * n);
  const size_t end = std::min(books.size(), first + static_cast<size_t>(n));
  for (size_t i = first; i < end && i < coverAttempts.size(); ++i) {
    if (coverAttempts[i]) continue;
    coverAttempts[i] = 1;
    // Cheap: no advertised cover, or a cached BMP already known valid for this slot.
    if (!books[i].hasCover || catalogCover(static_cast<int>(i), static_cast<int>(first), books[i].id)) continue;
    std::vector<std::string> visibleIds;
    visibleIds.reserve(end - first);
    for (size_t j = first; j < end; ++j) visibleIds.push_back(books[j].id);
    // The transfer polls input. The first key edge stops it and is kept (later polls do not refresh
    // the GPIO state again), so loop() hands that edge to handleBrowseInput() in the same turn.
    bool interrupted = false;
    const bool fetched = coverCache->fetch(catalogSession(), books[i].id, [this, &interrupted] {
      if (interrupted) return true;
      gpio.update();
      interrupted = mappedInput.wasAnyPressed() || mappedInput.wasAnyReleased();
      return interrupted;
    }, visibleIds, device_target::supportsStockBookOrbitThumbnails());
    if (interrupted) {
      optionalInterrupted = true;
      if (!fetched) coverAttempts[i] = 0;  // stopped by the reader, not failed: try again when idle
    }
    if (fetched) {
      RenderLock lock(*this);
      const int slot = static_cast<int>(i - first);
      if (coverMemoFirst == static_cast<int>(first) && slot < MAX_VISIBLE) coverMemo[slot] = COVER_CATALOG;
    }
    if (fetched && !coverPaintPending) {
      coverPaintPending = true;
      coverBatchAt = millis();
    }
    return true;  // one network request per loop turn
  }
  return false;
}

void BookOrbitCatalogBrowserActivity::resetLocalCovers(const size_t count) {
  // renderLibrary() reads localCoverThumbs and the cover memo on the render task. Callers
  // (loadBooks, loadDownloaded, returnFromDetail) run on the loop task without RenderLock, after
  // beginRowChange() has released it -- the mutex is not recursive; onExit() frees the vectors
  // under the manager's lock instead.
  RenderLock lock(*this);
  localCoverThumbs.assign(count, std::string());
  localCoverAttempts.assign(count, 0);
  coverMemo.fill(COVER_UNKNOWN);  // the rows changed: nothing known about their art yet
  coverMemoFirst = -1;
}

bool BookOrbitCatalogBrowserActivity::deriveVisibleLocalCover() {
  // A downloaded book's own EPUB cover, for when the catalog thumbnail was never fetched, the book
  // has none on the server, or the list is offline. No network; book.bin or an OPF-only parse,
  // never a full build; at most one parse/decode per loop turn. Works offline and in 已下載.
  // Called only from optionalCoverStep(), which also requires every navigation key to be up.
  const bool localOnly = listKind == ListKind::DOWNLOADED;
  if (!isBookBrowse() || millis() - browseIdleAt < BROWSE_IDLE_MS) return false;
  const int n = listPageItems();
  const size_t first = static_cast<size_t>(selectorIndex / n * n);
  const size_t end = std::min(itemCount(), first + static_cast<size_t>(n));
  for (size_t i = first; i < end && i < localCoverAttempts.size(); ++i) {
    if (localCoverAttempts[i]) continue;
    localCoverAttempts[i] = 1;
    std::string path;
    std::string id;
    if (localOnly) {
      if (i < downloaded.size() && i < downloadedPresent.size() && downloadedPresent[i]) {
        path = downloaded[i].path;
        id = downloaded[i].bookId;
      }
    } else if (i < books.size() && i < booksDownloaded.size() && booksDownloaded[i] && library) {
      BookOrbitLibrary::Entry e;
      if (library->find(books[i].id, e) && Storage.exists(e.path.c_str())) path = e.path;
      id = books[i].id;
    }
    // Nothing local, or catalog art already shown (memoized for this slot).
    if (path.empty() || catalogCover(static_cast<int>(i), static_cast<int>(first), id)) continue;
    const auto result = cover_thumb::ensureEpub(path, LOCAL_COVER_W, LOCAL_COVER_H, /*exactBox=*/true);
    if (result == cover_thumb::Result::Ready || result == cover_thumb::Result::Built) {
      // Built outside the lock (the decode above never holds it); published under a short RenderLock
      // so the render task never reads a std::string mid-assignment.
      std::string thumb = cover_thumb::epubThumbPath(path, LOCAL_COVER_W, LOCAL_COVER_H, /*exactBox=*/true);
      {
        RenderLock lock(*this);
        localCoverThumbs[i] = std::move(thumb);
      }
      if (!coverPaintPending) {
        coverPaintPending = true;
        coverBatchAt = millis();
      }
    }
    // A probe of an existing file is cheap; a parse or decode is this turn's one optional step.
    if (result == cover_thumb::Result::Built || result == cover_thumb::Result::Failed) return true;
  }
  return false;
}

// `catalog`: this book's cached catalog BMP is valid (the visible-page memo). A downloaded book
// without one uses its own EPUB thumbnail; a missing, unsupported or corrupt file falls back to a
// plain book block with the title's first character, never a second copy of the title.
void BookOrbitCatalogBrowserActivity::renderCover(const std::string& bookId, const std::string& title,
                                                  const std::string& localThumb, const bool catalog, int x, int y,
                                                  int w, int h) {
  bool rendered = false;
  // `catalog` is false without a cover cache (catalogCoverLocked), so the path below always exists.
  const auto source = cover_thumb::pick(catalog, !localThumb.empty(), /*preferLocal=*/false);
  const std::string coverFile = source == cover_thumb::Source::Catalog && coverCache ? coverCache->pathFor(bookId)
                                : source == cover_thumb::Source::LocalEpub          ? localThumb
                                                                                    : std::string();
  if (!coverFile.empty()) {
    HalFile f;
    if (Storage.openFileForRead("BOCover", coverFile, f)) {
      Bitmap bitmap(f);
      if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
        const float scale = std::min(static_cast<float>(w - 2) / bitmap.getWidth(),
                                     static_cast<float>(h - 2) / bitmap.getHeight());
        const int dw = std::min(w - 2, static_cast<int>(bitmap.getWidth() * std::min(1.0f, scale)));
        const int dh = std::min(h - 2, static_cast<int>(bitmap.getHeight() * std::min(1.0f, scale)));
        renderer.drawBitmap(bitmap, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh);
        rendered = true;
      }
    }
  }
  renderer.drawRect(x, y, w, h);  // a thin frame keeps light covers distinct from the paper
  if (!rendered) {
    renderer.drawLine(x + 6, y + 1, x + 6, y + h - 2);
    const std::string initial = firstCharacter(title);
    const int size = std::min(40, h / 3);
    if (!initial.empty()) textAligned(renderer, x + 8, y + (h - size) / 2, w - 10, initial, size, Align::Center, true);
  }
}

void BookOrbitCatalogBrowserActivity::renderLibrary() {
  using LY::MARGIN;
  const bool localOnly = listKind == ListKind::DOWNLOADED;
  const bool reading = view == View::Covers && !localOnly && currentQuery.readStatus == "reading";
  const int n = listPageItems();
  const int first = selectorIndex / n * n;
  const int end = std::min(static_cast<int>(itemCount()), first + n);
  const uint32_t total = localOnly ? static_cast<uint32_t>(localOrder.size()) : totalBooks;
  // 528 px on the X3, 480 px on the X4 Classic portrait: see BookOrbitLibraryLayout.h.
  const auto L = bookorbit_library_layout::forScreenWidth(renderer.getScreenWidth());
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool scoped = !currentQuery.searchText.empty() || !currentQuery.authorId.empty() ||
                      !currentQuery.seriesId.empty() || !currentQuery.libraryId.empty() ||
                      !currentQuery.collectionId.empty() || !currentQuery.smartScopeId.empty();
  const bool marking = selecting && !localOnly;

  // ---- Every visible string first, so their glyphs come from the SD font in one batch ----------
  const std::string heading = localOnly ? std::string(tr(STR_BO_LOCAL))
                              : scoped  ? lastSegment(location)
                                        : std::string(tr(STR_BO_MY_LIBRARY));
  char count[32];
  snprintf(count, sizeof(count), tr(STR_BO_BOOK_COUNT), static_cast<unsigned>(total));
  std::string summary;
  if (localOnly) {
    const StrId localSorts[] = {StrId::STR_BO_LOCAL_SORT_RECENT, StrId::STR_BO_TITLE, StrId::STR_BO_AUTHOR,
                                StrId::STR_BO_SERIES};
    summary = std::string(tr(STR_BO_SORT)) + " " + I18N.get(localSorts[static_cast<int>(localSort) % 4]);
    if (!localSearch.empty()) summary += " · " + std::string(tr(STR_SEARCH)) + " " + localSearch;
  } else {
    summary = std::string(tr(STR_BO_SORT)) + " " + sortName(currentQuery.sort);
  }
  summary += std::string(" · ") + (view == View::Titles ? tr(STR_BO_VIEW_LIST)
                                   : reading            ? tr(STR_BO_VIEW_CARDS)
                                                        : tr(STR_BO_VIEW_COVERS));

  // Pointers into the shown rows (no copies on the render task's stack). render() draws them only in
  // BROWSING; the loop task replaces or erases them only after beginRowChange() has waited out this
  // render under the RenderLock and left BROWSING.
  struct Shown {
    const std::string* id = nullptr;
    const std::string* title = nullptr;
    const std::string* authors = nullptr;
    const std::string* thumb = nullptr;
    float progressPercent = -1;
    bool catalog = false;
    bool marked = false;
    bool progress = false;
    const char* availability = "";  // once per book, and only where it says something
    std::string status;             // reading state (with %); "已選" first while marking
  };
  static const std::string noThumb;
  Shown shown[MAX_VISIBLE];
  int shownCount = 0;
  for (int i = first; i < end && shownCount < MAX_VISIBLE; ++i) {
    Shown& s = shown[shownCount++];
    bool local = false;
    bool present = true;
    if (localOnly) {
      const auto& entry = downloaded[i];
      s.id = &entry.bookId;
      s.title = &entry.title;
      s.authors = &entry.authors;
      present = i < static_cast<int>(downloadedPresent.size()) && downloadedPresent[i];
    } else {
      const auto& book = books[i];
      s.id = &book.id;
      s.title = &book.title;
      s.authors = &book.authors;
      s.progressPercent = book.progressPercent;
      local = i < static_cast<int>(booksDownloaded.size()) && booksDownloaded[i];
      if (!fromSnapshot) {
        const bool withProgress = currentQuery.readStatus != "finished";
        s.status = readingText(book, withProgress);
        s.progress = withProgress && book.progressPercent > 0 &&
                     BookOrbitCatalogBrowserPolicy::readState(book.readStatus) !=
                         BookOrbitCatalogBrowserPolicy::ReadState::Finished;
      }
    }
    s.thumb = i < static_cast<int>(localCoverThumbs.size()) ? &localCoverThumbs[i] : &noThumb;
    s.catalog = catalogCoverLocked(i, first, *s.id);  // render() holds the RenderLock
    // In 已下載 every book is local, so only a missing file is worth a word there.
    s.availability = !present      ? tr(STR_BO_FILE_MISSING)
                     : localOnly    ? ""
                     : local        ? tr(STR_BO_DOWNLOADED)
                     : fromSnapshot ? tr(STR_BO_CATALOG_ONLY)
                                    : tr(STR_BO_ONLINE);
    s.marked = marking && isSelected(*s.id);
    if (s.marked) s.status = std::string(tr(STR_BO_SELECTED)) + (s.status.empty() ? "" : " · " + s.status);
  }

  std::string notice = offline ? tr(STR_BO_OFFLINE) : listNotice;
  if (offline && fromSnapshot && !localOnly) {
    char buf[96];
    snprintf(buf, sizeof(buf), tr(STR_BO_OFFLINE_SNAPSHOT), offlineSavedDate.c_str());
    notice = buf;
    if (!snapshotStatus.complete) notice += std::string(" / ") + tr(STR_BO_SNAPSHOT_PARTIAL);
  }
  if (notice.empty() && !localOnly) {
    char buf[48];
    snprintf(buf, sizeof(buf), tr(STR_BO_LOCAL_COUNT), static_cast<unsigned>(localBookCount));
    notice = buf;
  }
  // Exact range of this screen in the whole list (server pages hold PAGE_SIZE books).
  const int offset = currentPage * CatalogClient::PAGE_SIZE;
  const std::string range =
      (itemCount() ? std::to_string(offset + first + 1) + "-" + std::to_string(offset + end) : std::string("0")) +
      " / " + std::to_string(total);

  // Front-button labels, in the physical order mapLabels() reports (it follows any remapping).
  const bool empty = itemCount() == 0;
  const char* backLabel = browseFocus >= 0              ? tr(STR_BO_KEY_BOOKS)
                          : selecting                   ? tr(STR_BO_SELECT_DONE)
                          : navigationHistory.empty()   ? tr(STR_BO_KEY_EXIT)
                                                        : tr(STR_BO_KEY_UP);
  const char* confirmLabel = browseFocus == 4            ? tr(STR_BO_TOOLS_SHORT)
                             : browseFocus >= 0          ? tr(STR_BO_KEY_APPLY)
                             : empty                     ? ""
                             : marking                   ? tr(STR_BO_KEY_MARK)
                                                         : tr(STR_BO_KEY_DETAIL);
  const char* previousLabel = browseFocus == 0            ? ""
                              : browseFocus > 0           ? tr(STR_BO_KEY_LEFT)
                              : selectorIndex == 0        ? tr(STR_BO_KEY_RAIL)
                                                          : tr(STR_BO_KEY_PREV);
  const char* nextLabel = browseFocus == 4               ? tr(STR_BO_KEY_BOOKS)
                          : browseFocus >= 0             ? tr(STR_BO_KEY_RIGHT)
                          : empty                        ? ""
                                                         : tr(STR_BO_KEY_NEXT);
  const auto keys = mappedInput.mapLabels(backLabel, confirmLabel, previousLabel, nextLabel);
  const char* extra = browseFocus == 4 ? tr(STR_BO_HINT_RAIL)
                      : browseFocus >= 0 ? tr(STR_BO_HINT_TABS)
                      : marking          ? tr(STR_BO_HINT_SELECTING)
                                         : tr(STR_BO_HINT_BOOKS);

  {
    std::vector<GfxRenderer::TextPrewarmRun> runs;
    runs.reserve(16 + 4 * MAX_VISIBLE);
    const auto add = [&runs](const char* value, Style style = EpdFontFamily::REGULAR) {
      if (value && value[0]) runs.push_back({UI_10_FONT_ID, value, style});
    };
    add(heading.c_str(), EpdFontFamily::BOLD);
    add(count);
    for (int i = 0; i < 4; ++i) add(tabLabel(i), EpdFontFamily::BOLD);
    add(summary.c_str());
    add(tr(STR_BO_TOOLS_SHORT), EpdFontFamily::BOLD);
    for (int i = 0; i < shownCount; ++i) {
      add(shown[i].title->c_str(), EpdFontFamily::BOLD);
      add(shown[i].authors->c_str());
      add(shown[i].availability);
      add(shown[i].status.c_str());
    }
    add(notice.c_str());
    for (const char* key : {keys.btn1, keys.btn2, keys.btn3, keys.btn4}) add(key, EpdFontFamily::BOLD);
    add(extra);
    renderer.prewarmTextRuns(runs);
  }

  // ---- Header: heading, battery, count ----------------------------------------------------------
  text(renderer, MARGIN, LY::HEADING_Y, heading, LY::HEADING_SIZE, L.headingWidth, 1, true);
  // Icon's right edge at the content edge; drawBatteryRight puts the percentage to its left.
  GUI.drawBatteryRight(renderer, Rect{L.right - metrics.batteryWidth, LY::BATTERY_Y, metrics.batteryWidth,
                                      metrics.batteryHeight},
                       true);
  textAligned(renderer, L.right - LY::COUNT_WIDTH, LY::COUNT_Y, LY::COUNT_WIDTH, count, LY::COUNT_SIZE, Align::Right);

  // ---- Status tabs: active filled, others framed, focus an outer ring ----------------------------
  int activeTab = -1;
  if (!localOnly)
    for (int i = 0; i < 4; ++i)
      if (currentQuery.readStatus == TABS[i]) activeTab = i;
  for (int i = 0; i < 4; ++i) {
    const int x = MARGIN + i * L.tabPitch;
    const bool active = i == activeTab;
    if (active) renderer.fillRect(x, LY::TAB_Y, L.tabWidth, LY::TAB_HEIGHT);
    else renderer.drawRect(x, LY::TAB_Y, L.tabWidth, LY::TAB_HEIGHT);
    if (browseFocus == i) outline(renderer, x - 4, LY::TAB_Y - 4, L.tabWidth + 8, LY::TAB_HEIGHT + 8, 2);
    textAligned(renderer, x + 6, LY::TAB_Y + (LY::TAB_HEIGHT - LY::TAB_TEXT_SIZE) / 2, L.tabTextWidth, tabLabel(i),
                LY::TAB_TEXT_SIZE, Align::Center, true, !active);
  }

  // ---- Tools rail: what is shown, and the Tools button -------------------------------------------
  text(renderer, MARGIN, LY::RAIL_Y + (LY::RAIL_HEIGHT - LY::RAIL_TEXT_SIZE) / 2, summary, LY::RAIL_TEXT_SIZE,
       L.railTextWidth);
  const bool toolsFocused = browseFocus == 4;
  if (toolsFocused) {
    renderer.fillRect(L.toolsX, LY::RAIL_Y, LY::TOOLS_WIDTH, LY::RAIL_HEIGHT);
    outline(renderer, L.toolsX - 4, LY::RAIL_Y - 4, LY::TOOLS_WIDTH + 8, LY::RAIL_HEIGHT + 8, 2);
  } else {
    outline(renderer, L.toolsX, LY::RAIL_Y, LY::TOOLS_WIDTH, LY::RAIL_HEIGHT, 2);
  }
  textAligned(renderer, L.toolsX + 4, LY::RAIL_Y + (LY::RAIL_HEIGHT - LY::RAIL_TEXT_SIZE) / 2, LY::TOOLS_WIDTH - 8,
              tr(STR_BO_TOOLS_SHORT), LY::RAIL_TEXT_SIZE, Align::Center, true, !toolsFocused);
  renderer.drawLine(MARGIN, LY::RULE_Y, L.right, LY::RULE_Y);

  // ---- Books -------------------------------------------------------------------------------------
  // Mark (while selecting) and status on one line of the metadata column.
  const auto statusLine = [&](const Shown& s, int x, int y, int width, int size) {
    if (marking) {
      markBox(renderer, x, y + (size - 15) / 2, s.marked);
      x += 21;
      width -= 21;
    }
    if (!s.status.empty()) text(renderer, x, y, s.status, size, width);
  };
  for (int slot = 0; slot < shownCount; ++slot) {
    const Shown& s = shown[slot];
    const bool selected = browseFocus == -1 && first + slot == selectorIndex;
    if (reading) {
      // Two reading cards: the cover at full thumbnail size, progress as a bar.
      const int y = LY::CONTENT_Y + slot * LY::CARD_PITCH;
      outline(renderer, MARGIN, y, L.content, LY::CARD_HEIGHT, selected ? 4 : 1);
      renderCover(*s.id, *s.title, *s.thumb, s.catalog, MARGIN + LY::CARD_COVER_X, y + LY::CARD_COVER_Y,
                  LY::CARD_COVER_W, LY::CARD_COVER_H);
      const int tx = MARGIN + LY::CARD_TEXT_X;
      const int lines = std::max(1, text(renderer, tx, y + 28, *s.title, 26, L.cardTextWidth, 2, true, true, 31));
      text(renderer, tx, y + 28 + lines * 31 + 6, *s.authors, 19, L.cardTextWidth);
      if (s.availability[0]) text(renderer, tx, y + 150, s.availability, 17, L.cardTextWidth);
      if (s.progress) progressBar(renderer, tx, y + 182, L.cardTextWidth, 9, s.progressPercent);
      statusLine(s, tx, y + 202, L.cardTextWidth, 19);
    } else if (view == View::Titles) {
      // Six rows: thumbnail, two-line title, author left and availability/state right.
      const int y = LY::CONTENT_Y + slot * LY::ROW_PITCH;
      if (selected) outline(renderer, MARGIN, y, L.content, LY::ROW_HEIGHT, 3);
      else if (slot + 1 < shownCount)
        renderer.drawLine(MARGIN + LY::ROW_TEXT_X, y + LY::ROW_PITCH - 2, L.right, y + LY::ROW_PITCH - 2);
      renderCover(*s.id, *s.title, *s.thumb, s.catalog, MARGIN + LY::ROW_THUMB_X, y + LY::ROW_THUMB_Y,
                  LY::ROW_THUMB_W, LY::ROW_THUMB_H);
      const int tx = MARGIN + LY::ROW_TEXT_X;
      text(renderer, tx, y + 8, *s.title, 21, L.rowTextWidth, 2, true, true, 25);
      text(renderer, tx, y + 62, *s.authors, 16, L.rowAuthorWidth);
      int metaX = tx + L.rowAuthorWidth + 12;
      int metaWidth = L.rowMetaWidth;
      if (marking) {
        markBox(renderer, metaX, y + 62, s.marked);
        metaX += 21;
        metaWidth -= 21;
      }
      std::string meta = s.availability;
      if (!s.status.empty()) meta += (meta.empty() ? std::string() : std::string(" · ")) + s.status;
      if (!meta.empty()) textAligned(renderer, metaX, y + 62, metaWidth, meta, 16, Align::Right);
    } else {
      // Default: 2 x 3 covers, metadata beside each cover, anchored to the cell's bottom.
      const int x = MARGIN + (slot % 2) * L.gridPitch;
      const int y = LY::CONTENT_Y + (slot / 2) * LY::GRID_PITCH_Y;
      if (selected) outline(renderer, x, y, L.gridCellWidth, LY::GRID_CELL_HEIGHT, 4);
      renderCover(*s.id, *s.title, *s.thumb, s.catalog, x + LY::GRID_COVER_X, y + LY::GRID_COVER_Y,
                  LY::GRID_COVER_W, LY::GRID_COVER_H);
      const int tx = x + LY::GRID_TEXT_X;
      const int lines = std::max(1, text(renderer, tx, y + 14, *s.title, 22, L.gridTextWidth, 3, true, true, 26));
      text(renderer, tx, y + 14 + lines * 26 + 4, *s.authors, 17, L.gridTextWidth);
      if (s.availability[0]) text(renderer, tx, y + 124, s.availability, 15, L.gridTextWidth);
      statusLine(s, tx, y + 143, L.gridTextWidth, 15);
      if (s.progress) progressBar(renderer, tx, y + 163, L.gridTextWidth, 5, s.progressPercent);
    }
  }
  if (empty) {
    const bool filtered = localOnly ? !localSearch.empty()
                                    : !currentQuery.searchText.empty() || !currentQuery.readStatus.empty();
    const char* message = localOnly && !filtered ? tr(STR_BO_NO_DOWNLOADS)
                          : filtered             ? tr(STR_BO_NO_MATCH)
                                                 : tr(STR_BO_EMPTY_LIST);
    textAligned(renderer, MARGIN + 20, LY::EMPTY_Y, L.emptyWidth, message, 26, Align::Center, true);
    if (filtered) textAligned(renderer, MARGIN + 20, LY::EMPTY_Y + 44, L.emptyWidth, tr(STR_BO_CHANGE_FILTER), 19,
                              Align::Center);
  }

  // ---- Footer: notice and exact range, the four front buttons, long Confirm and side keys -------
  if (!notice.empty()) text(renderer, MARGIN, LY::NOTICE_Y, notice, LY::NOTICE_SIZE, L.noticeWidth);
  textAligned(renderer, L.right - LY::RANGE_WIDTH, LY::NOTICE_Y, LY::RANGE_WIDTH, range, LY::NOTICE_SIZE,
              Align::Right);
  renderer.drawLine(MARGIN, LY::FOOTER_RULE_Y, L.right, LY::FOOTER_RULE_Y);
  const char* labels[] = {keys.btn1, keys.btn2, keys.btn3, keys.btn4};
  for (int i = 0; i < 4; ++i) {
    const int x = MARGIN + i * L.keyCellWidth;
    if (i > 0) renderer.drawLine(x, LY::KEYS_Y + 2, x, LY::KEYS_Y + LY::KEYS_SIZE - 2);
    if (labels[i] && labels[i][0])
      textAligned(renderer, x + 4, LY::KEYS_Y, L.keyCellWidth - 8, labels[i], LY::KEYS_SIZE, Align::Center, true);
  }
  text(renderer, MARGIN, LY::EXTRA_Y, extra, LY::EXTRA_SIZE, L.content);
  renderer.displayBuffer();
}
