// BookOrbit outer library at the X3 (528 px) and X4 Classic (480 px) portrait widths.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>

#include "BookOrbitLibraryLayout.h"

namespace {

using namespace bookorbit_library_layout;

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

// `code` with every // line comment removed (up to, not including, its newline). String and
// character literals are kept whole, so a "//" inside one is not taken for a comment.
std::string withoutLineComments(const std::string& code) {
  std::string out;
  out.reserve(code.size());
  char quote = 0;  // '"' or '\'' while inside a literal
  for (size_t i = 0; i < code.size(); ++i) {
    const char c = code[i];
    if (quote) {
      out += c;
      if (c == '\\' && i + 1 < code.size()) {
        out += code[++i];
      } else if (c == quote) {
        quote = 0;
      }
    } else if (c == '"' || c == '\'') {
      quote = c;
      out += c;
    } else if (c == '/' && i + 1 < code.size() && code[i + 1] == '/') {
      while (i + 1 < code.size() && code[i + 1] != '\n') ++i;
    } else {
      out += c;
    }
  }
  return out;
}

TEST(BookOrbitLibraryLayout, LineCommentStripperKeepsCodeAndLiterals) {
  EXPECT_EQ(withoutLineComments("a = 528;  // X3 528 px\nb = 1;"), "a = 528;  \nb = 1;");
  EXPECT_EQ(withoutLineComments("s = \"http://x\"; // 480\n"), "s = \"http://x\"; \n");
  EXPECT_EQ(withoutLineComments("c = '/'; d = \"\\\"//\"; // gone"), "c = '/'; d = \"\\\"//\"; ");
}

// The X3 portrait (528 x 792). Simulator geometry checks read these exact values.
TEST(BookOrbitLibraryLayout, X3Values) {
  const Layout l = forScreenWidth(528);
  EXPECT_EQ(l.width, 528);
  EXPECT_EQ(l.right, 508) << "battery icon's right edge, rules, last tab, Tools button";
  EXPECT_EQ(l.content, 488);
  EXPECT_EQ(l.headingWidth, 388);
  EXPECT_EQ(l.tabWidth, 116);
  EXPECT_EQ(l.tabPitch, 124);
  EXPECT_EQ(l.tabTextWidth, 104);
  EXPECT_EQ(l.toolsX, 420);
  EXPECT_EQ(l.railTextWidth, 388);
  EXPECT_EQ(l.gridCellWidth, 238);
  EXPECT_EQ(l.gridPitch, 250);
  EXPECT_EQ(l.gridTextWidth, 120);
  EXPECT_EQ(l.rowTextWidth, 408);
  EXPECT_EQ(l.rowAuthorWidth, 224);
  EXPECT_EQ(l.rowMetaWidth, 172);
  EXPECT_EQ(l.cardTextWidth, 324);
  EXPECT_EQ(l.emptyWidth, 448);
  EXPECT_EQ(l.noticeWidth, 344);
  EXPECT_EQ(l.keyCellWidth, 122);
}

// The X4 Classic portrait (480 x 800).
TEST(BookOrbitLibraryLayout, X4ClassicValues) {
  const Layout l = forScreenWidth(480);
  EXPECT_EQ(l.width, 480);
  EXPECT_EQ(l.right, 460);
  EXPECT_EQ(l.content, 440);
  EXPECT_EQ(l.headingWidth, 340);
  EXPECT_EQ(l.tabWidth, 104);
  EXPECT_EQ(l.tabPitch, 112);
  EXPECT_EQ(l.tabTextWidth, 92);
  EXPECT_EQ(l.toolsX, 372);
  EXPECT_EQ(l.railTextWidth, 340);
  EXPECT_EQ(l.gridCellWidth, 214);
  EXPECT_EQ(l.gridPitch, 226);
  EXPECT_EQ(l.gridTextWidth, 96);
  EXPECT_EQ(l.rowTextWidth, 360);
  EXPECT_EQ(l.rowAuthorWidth, 198);
  EXPECT_EQ(l.rowMetaWidth, 150);
  EXPECT_EQ(l.cardTextWidth, 276);
  EXPECT_EQ(l.emptyWidth, 400);
  EXPECT_EQ(l.noticeWidth, 296);
  EXPECT_EQ(l.keyCellWidth, 110);
}

// Every element ends inside the screen, columns never overlap, and text keeps a readable width.
void expectFits(const Layout& l) {
  const int w = l.width;
  SCOPED_TRACE(w);
  EXPECT_EQ(l.right, w - MARGIN);
  EXPECT_EQ(l.content, l.right - MARGIN);
  // Header: the heading stops where the battery icon and its percentage begin.
  EXPECT_EQ(MARGIN + l.headingWidth + HEADER_RIGHT_RESERVE, l.right);
  EXPECT_GE(l.headingWidth, 8 * HEADING_SIZE) << "eight 28 px heading characters";
  EXPECT_GE(l.right - COUNT_WIDTH, MARGIN);
  // Tabs: four boxes inside the content edge, the focus ring (4 px outside) inside the screen.
  const int lastTab = MARGIN + 3 * l.tabPitch;
  EXPECT_LE(lastTab + l.tabWidth, l.right);
  EXPECT_GE(MARGIN - 4, 12);
  EXPECT_LE(lastTab + l.tabWidth + 4, w - 12);
  EXPECT_EQ(l.tabPitch - l.tabWidth, TAB_GAP);
  EXPECT_LE(6 + l.tabTextWidth + 6, l.tabWidth);
  EXPECT_GE(l.tabTextWidth, 3 * TAB_TEXT_SIZE + 10) << "three 20 px CJK characters (閱讀中, 已讀完)";
  // Tools rail: summary left of the Tools button, which ends at the content edge.
  EXPECT_LT(MARGIN + l.railTextWidth, l.toolsX);
  EXPECT_EQ(l.toolsX + TOOLS_WIDTH, l.right);
  EXPECT_LE(l.toolsX + TOOLS_WIDTH + 4, w - 12) << "Tools focus ring";
  EXPECT_GE(TOOLS_WIDTH - 8, 2 * RAIL_TEXT_SIZE + 20) << "工具";
  // Cover grid: two cells, each with its cover left of the metadata column.
  const int x0 = MARGIN, x1 = MARGIN + l.gridPitch;
  EXPECT_LT(x0 + l.gridCellWidth, x1) << "cells do not touch";
  EXPECT_LE(x1 + l.gridCellWidth, l.right);
  EXPECT_LT(GRID_COVER_X + GRID_COVER_W, GRID_TEXT_X);
  EXPECT_EQ(GRID_TEXT_X + l.gridTextWidth + 10, l.gridCellWidth);
  EXPECT_GE(l.gridTextWidth, 4 * 22) << "four 22 px title characters per line";
  // Title rows.
  EXPECT_LE(MARGIN + ROW_TEXT_X + l.rowTextWidth, l.right);
  EXPECT_LT(ROW_THUMB_X + ROW_THUMB_W, ROW_TEXT_X);
  EXPECT_EQ(l.rowAuthorWidth + 12 + l.rowMetaWidth, l.rowTextWidth);
  EXPECT_GE(l.rowMetaWidth, 21 + 7 * 16) << "mark plus 線上 · 閱讀中 99%";
  // Reading cards.
  EXPECT_LT(CARD_COVER_X + CARD_COVER_W, CARD_TEXT_X);
  EXPECT_LE(MARGIN + CARD_TEXT_X + l.cardTextWidth, l.right - 16);
  EXPECT_GE(l.cardTextWidth, 6 * 26) << "six 26 px title characters per line";
  // Empty list and footer.
  EXPECT_LE(MARGIN + 20 + l.emptyWidth, l.right);
  EXPECT_LT(MARGIN + l.noticeWidth, l.right - RANGE_WIDTH);
  EXPECT_LE(4 * l.keyCellWidth, l.content);
  EXPECT_GE(l.keyCellWidth - 8, 4 * KEYS_SIZE) << "four-character key labels (回到書本)";
}

TEST(BookOrbitLibraryLayout, X4ClassicPortraitFitsInside480) { expectFits(forScreenWidth(480)); }

TEST(BookOrbitLibraryLayout, EveryWidthBetweenFitsAndOthersAreCapped) {
  for (int w = MIN_WIDTH; w <= DESIGN_WIDTH; ++w) expectFits(forScreenWidth(w));
  EXPECT_EQ(forScreenWidth(800).width, 528) << "landscape / larger: the design, left-aligned";
  EXPECT_EQ(forScreenWidth(800).right, 508);
  EXPECT_EQ(forScreenWidth(320).width, 480);
}

// The bands stack without overlap (including 4 px focus rings) and end inside the 792 px X3
// portrait, which also leaves the 800 px X4 Classic its bottom margin.
TEST(BookOrbitLibraryLayout, VerticalBandsStackInsideBothHeights) {
  EXPECT_LT(HEADING_Y + HEADING_SIZE, COUNT_Y);
  EXPECT_LT(COUNT_Y + COUNT_SIZE, TAB_Y - 4) << "tab focus ring";
  EXPECT_LE(TAB_Y + TAB_HEIGHT + 4, RAIL_Y - 4) << "tab and Tools focus rings (end-exclusive)";
  EXPECT_LT(RAIL_Y + RAIL_HEIGHT + 4, RULE_Y);
  EXPECT_LT(RULE_Y, CONTENT_Y);
  EXPECT_EQ(CONTENT_Y + GRID_ROWS * GRID_PITCH_Y, CONTENT_BOTTOM);
  EXPECT_EQ(CONTENT_Y + ROW_COUNT * ROW_PITCH, CONTENT_BOTTOM);
  EXPECT_EQ(CONTENT_Y + CARD_COUNT * CARD_PITCH, CONTENT_BOTTOM);
  EXPECT_LT(GRID_CELL_HEIGHT, GRID_PITCH_Y);
  EXPECT_LT(ROW_HEIGHT, ROW_PITCH);
  EXPECT_LT(CARD_HEIGHT, CARD_PITCH);
  // Covers inside their selection outlines (4 px grid/cards, 3 px rows).
  EXPECT_LE(GRID_COVER_Y + GRID_COVER_H, GRID_CELL_HEIGHT - 4);
  EXPECT_LE(ROW_THUMB_Y + ROW_THUMB_H, ROW_HEIGHT - 3);
  EXPECT_LE(CARD_COVER_Y + CARD_COVER_H, CARD_HEIGHT - 4);
  EXPECT_LE(CARD_COVER_W, 112) << "the catalog thumbnail is never enlarged";
  EXPECT_LE(CARD_COVER_H, 166);
  // Footer.
  EXPECT_LT(CONTENT_BOTTOM, NOTICE_Y);
  EXPECT_LT(NOTICE_Y + NOTICE_SIZE, FOOTER_RULE_Y);
  EXPECT_LT(FOOTER_RULE_Y, KEYS_Y);
  EXPECT_LE(KEYS_Y + KEYS_SIZE, EXTRA_Y);
  EXPECT_LE(EXTRA_Y + EXTRA_SIZE, DESIGN_HEIGHT - 4);
}

TEST(BookOrbitLibraryLayout, RenderLibraryDrawsFromTheScreenWidth) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto render = braced(view, view.find("void BookOrbitCatalogBrowserActivity::renderLibrary()"));
  ASSERT_FALSE(render.empty());
  EXPECT_NE(render.find("bookorbit_library_layout::forScreenWidth(renderer.getScreenWidth())"), std::string::npos);
  EXPECT_NE(render.find("Rect{L.right - metrics.batteryWidth, LY::BATTERY_Y"), std::string::npos);
  // No width-specific edge is left in the draw code (comments may name the two widths).
  const auto renderCode = withoutLineComments(render);
  for (const char* fixed : {"508", "488", "460", "440", "528", "480", ", 238", ", 214", " * 124", " * 250"}) {
    EXPECT_EQ(renderCode.find(fixed), std::string::npos) << fixed;
  }
  // Cover validity comes from the visible-page memo, never a per-redraw file validation.
  EXPECT_NE(render.find("catalogCoverLocked("), std::string::npos);
  EXPECT_EQ(render.find("->available("), std::string::npos);
  const auto cover = braced(view, view.find("void BookOrbitCatalogBrowserActivity::renderCover("));
  ASSERT_FALSE(cover.empty());
  EXPECT_EQ(cover.find("->available("), std::string::npos);
  // One batch of glyph reads for the whole screen.
  EXPECT_NE(render.find("prewarmTextRuns"), std::string::npos);
}

// Optional cover work never repaints per cover; one flush per visible page (or per slow-link
// interval), from optionalCoverStep() only.
TEST(BookOrbitLibraryLayout, CoverWorkIsBatched) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  for (const char* name : {"bool BookOrbitCatalogBrowserActivity::fetchVisibleCover()",
                           "bool BookOrbitCatalogBrowserActivity::deriveVisibleLocalCover()"}) {
    const auto body = braced(view, view.find(name));
    ASSERT_FALSE(body.empty()) << name;
    EXPECT_EQ(body.find("requestUpdate"), std::string::npos) << name;
    EXPECT_EQ(body.find("repaint"), std::string::npos) << name;
  }
  const auto step = braced(view, view.find("void BookOrbitCatalogBrowserActivity::optionalCoverStep()"));
  ASSERT_FALSE(step.empty());
  EXPECT_NE(step.find("visibleCoverWorkLeft()"), std::string::npos);
  EXPECT_NE(step.find("COVER_FLUSH_MS"), std::string::npos);
}

// Browsing never fetches the dashboard; only the explicit tool does.
TEST(BookOrbitLibraryLayout, DashboardOnlyFromItsTool) {
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto phase2 = source("/src/activities/browser/BookOrbitLibraryPhase2.cpp");
  EXPECT_EQ(activity.find("Dashboard("), std::string::npos);
  EXPECT_EQ(view.find("Dashboard("), std::string::npos);
  EXPECT_EQ(phase2.find("maybeRefreshDashboard"), std::string::npos);
  const auto open = braced(phase2, phase2.find("void BookOrbitCatalogBrowserActivity::openDashboard()"));
  ASSERT_FALSE(open.empty());
  EXPECT_NE(open.find("refreshDashboard();"), std::string::npos);
  // refreshDashboard() is defined once and called only from openDashboard().
  size_t calls = 0;
  for (size_t at = phase2.find("refreshDashboard()"); at != std::string::npos; at = phase2.find("refreshDashboard()", at + 1))
    ++calls;
  EXPECT_EQ(calls, 2u) << "definition + the call in openDashboard()";
}

// The refresh runs in the frame of the Confirm release that opened it, whose edges an input
// backend may keep latched across gpio.update(). Only a new press of a key that is still held
// stops it; no release edge or aggregate edge does.
TEST(BookOrbitLibraryLayout, DashboardRefreshStopsOnlyOnANewHeldPress) {
  const auto phase2 = source("/src/activities/browser/BookOrbitLibraryPhase2.cpp");
  const auto refresh = braced(phase2, phase2.find("void BookOrbitCatalogBrowserActivity::refreshDashboard()"));
  ASSERT_FALSE(refresh.empty());
  const auto poll = braced(refresh, refresh.find("bool pressed()"));
  ASSERT_FALSE(poll.empty());
  for (const char* never : {"wasReleased", "wasAnyReleased", "wasAnyPressed", "getHeldTime"})
    EXPECT_EQ(poll.find(never), std::string::npos) << never;
  EXPECT_NE(poll.find("{B::Back, B::Confirm, B::Left, B::Right, B::Up, B::Down}"), std::string::npos);
  EXPECT_NE(poll.find("a_.mappedInput.wasPressed(b) && a_.mappedInput.isPressed(b)"), std::string::npos);
  EXPECT_LT(poll.find("if (stopped) return true;"), poll.find("gpio.update();"))
      << "the stopping edge is kept for the dashboard screen";
  // The cache fallback and the offline skip come before any request, and the stopping Confirm's
  // later release is consumed.
  EXPECT_LT(refresh.find("if (offline || !linkUp() ||"), refresh.find("BookOrbitDashboard::refresh("));
  EXPECT_NE(refresh.find("if (source.stopped) consumeConfirm = mappedInput.isPressed(MappedInputManager::Button::Confirm);"),
            std::string::npos);
}

size_t count(const std::string& text, const std::string& needle) {
  size_t n = 0;
  for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
  return n;
}

// Long Confirm is measured from Confirm's own press edge and decided on its release; Back leaves
// the library only at its entry level.
TEST(BookOrbitLibraryLayout, BrowseKeysWiring) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto input = braced(view, view.find("void BookOrbitCatalogBrowserActivity::handleBrowseInput()"));
  ASSERT_FALSE(input.empty());
  // Never the aggregate GPIO held time: a previous key can start it.
  EXPECT_EQ(input.find("getHeldTime"), std::string::npos);
  // The press edge records the time; it is the only press edge used, and nothing acts on it.
  EXPECT_EQ(count(input, "wasPressed("), 1u);
  const auto press = input.find("if (mappedInput.wasPressed(B::Confirm)) {");
  const auto release = input.find("if (mappedInput.wasReleased(B::Confirm)) {");
  ASSERT_NE(press, std::string::npos);
  ASSERT_NE(release, std::string::npos);
  EXPECT_LT(press, release) << "a press and release in the same frame measure as a short press";
  const auto pressBody = braced(input, press);
  EXPECT_NE(pressBody.find("confirmDown = true;"), std::string::npos);
  EXPECT_NE(pressBody.find("confirmDownAt = now;"), std::string::npos);
  for (const char* never : {"openTools", "activateSelected", "toggleSelected", "changeTab", "repaint"})
    EXPECT_EQ(pressBody.find(never), std::string::npos) << never;
  // The release: measured from that edge, state cleared, an unseen press does nothing, long opens
  // the tools before any book action.
  const auto releaseBody = braced(input, release);
  EXPECT_NE(releaseBody.find("seen && now - confirmDownAt >= LONG_CONFIRM_MS"), std::string::npos);
  EXPECT_LT(releaseBody.find("confirmDown = false;"), releaseBody.find("if (!seen) return;"));
  EXPECT_LT(releaseBody.find("if (!seen) return;"), releaseBody.find("openTools"));
  EXPECT_LT(releaseBody.find("else if (held) openTools();"), releaseBody.find("toggleSelected("));
  EXPECT_LT(releaseBody.find("else if (held) openTools();"), releaseBody.find("activateSelected()"));
  EXPECT_NE(releaseBody.find("return;"), std::string::npos);
  // Every other acting key cancels a held Confirm.
  EXPECT_EQ(count(input, "confirmDown = false;"), 6u) << "Confirm's release + Back, Down, Up, Right, Left";
  // Reset on entry and whenever the book browse is not the current screen.
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  const auto enter = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::onEnter()"));
  EXPECT_NE(enter.find("confirmDown = false;"), std::string::npos);
  const auto loop = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::loop()"));
  EXPECT_NE(loop.find("if (state != BrowserState::BROWSING || !isBookBrowse()) confirmDown = false;"),
            std::string::npos);
  // An interrupted cover transfer hands its key edge to the same handler in the same turn.
  const auto first = loop.find("handleBrowseInput();");
  const auto step = loop.find("optionalCoverStep();", first);
  const auto again = loop.find("handleBrowseInput();", step);
  ASSERT_NE(first, std::string::npos);
  ASSERT_NE(step, std::string::npos);
  ASSERT_NE(again, std::string::npos);
  EXPECT_NE(loop.substr(step, again - step).find("if (optionalInterrupted)"), std::string::npos);
  const auto back = braced(view, view.find("void BookOrbitCatalogBrowserActivity::backFromBrowse()"));
  ASSERT_FALSE(back.empty());
  EXPECT_NE(back.find("navigationHistory.empty()"), std::string::npos);
  EXPECT_NE(back.find("goBackOrHome()"), std::string::npos);
  EXPECT_EQ(back.find("openTools"), std::string::npos) << "short Back no longer opens the tools";
}

// The keyboard cancels on Back's press; the library acts on releases. The cancelled search swallows
// that Back's release, so it neither leaves the books nor goes Home (simulator flow `search-cancel`).
TEST(BookOrbitLibraryLayout, SearchCancelSwallowsTheHeldBack) {
  const auto activity = source("/src/activities/browser/BookOrbitCatalogBrowserActivity.cpp");
  const auto search = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::launchSearch()"));
  ASSERT_FALSE(search.empty());
  const auto confirmed = search.find("if (!result.isCancelled) {");
  ASSERT_NE(confirmed, std::string::npos);
  const auto cancelled = braced(search, search.find("} else {", confirmed) + 1);
  ASSERT_FALSE(cancelled.empty());
  EXPECT_NE(cancelled.find("consumeBackIfHeld();"), std::string::npos);
  EXPECT_LT(cancelled.find("consumeBackIfHeld();"), cancelled.find("requestUpdate();"));
  EXPECT_EQ(braced(search, confirmed).find("consumeBackIfHeld"), std::string::npos)
      << "a completed search was confirmed, not cancelled by Back";
  // The swallow is decided on Back's level now and runs before any screen's Back handling.
  const auto phase2 = source("/src/activities/browser/BookOrbitLibraryPhase2.cpp");
  const auto held = braced(phase2, phase2.find("void BookOrbitCatalogBrowserActivity::consumeBackIfHeld()"));
  EXPECT_NE(held.find("consumeBack = mappedInput.isPressed(MappedInputManager::Button::Back);"), std::string::npos);
  const auto loop = braced(activity, activity.find("void BookOrbitCatalogBrowserActivity::loop()"));
  const auto swallow = loop.find("if (consumeBack && mappedInput.wasReleased(MappedInputManager::Button::Back)) {");
  ASSERT_NE(swallow, std::string::npos);
  EXPECT_LT(swallow, loop.find("if (state == BrowserState::TOOLS) {"));
  EXPECT_LT(swallow, loop.find("handleBrowseInput();"));
}

}  // namespace
