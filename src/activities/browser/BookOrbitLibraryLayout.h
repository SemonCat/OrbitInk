#pragma once

// Geometry of the BookOrbit outer library (BookOrbitCatalogBrowserActivity::renderLibrary) on the two
// supported portraits: the X3's 528 x 792 and the X4 Classic's 480 x 800. Horizontal values come from
// the clamped screen width; vertical bands are fixed and end inside 792 px, so both heights share them
// (the X4 Classic keeps 8 px more bottom margin). Wider screens are capped at 528 and keep the left
// alignment; narrower than 480 is clamped. test/bookorbit_library_layout checks every width from 480
// to 528, the exact X3 and X4 Classic values and the vertical stacking.
namespace bookorbit_library_layout {

constexpr int DESIGN_WIDTH = 528;   // X3 portrait
constexpr int MIN_WIDTH = 480;      // X4 Classic portrait
constexpr int DESIGN_HEIGHT = 792;  // the smaller of the two portrait heights
constexpr int MARGIN = 20;

// ---- Vertical bands (top edges, px) -------------------------------------------------------------
// Header: heading on the left; battery, and the book count under it, right-aligned.
constexpr int HEADING_Y = 12, HEADING_SIZE = 28;
constexpr int BATTERY_Y = 14;
constexpr int COUNT_Y = 44, COUNT_SIZE = 17;
// Four status tabs.
constexpr int TAB_Y = 66, TAB_HEIGHT = 36, TAB_TEXT_SIZE = 20;
// Tools rail: the active sort and view on the left, the Tools button on the right.
constexpr int RAIL_Y = 110, RAIL_HEIGHT = 32, RAIL_TEXT_SIZE = 18;
constexpr int RULE_Y = 150;
// Book area: three grid rows, six title rows or two reading cards, each filling 156..708.
constexpr int CONTENT_Y = 156, CONTENT_BOTTOM = 708;
constexpr int GRID_ROWS = 3, GRID_PITCH_Y = 184, GRID_CELL_HEIGHT = 176;
constexpr int GRID_COVER_X = 8, GRID_COVER_Y = 21, GRID_COVER_W = 90, GRID_COVER_H = 134, GRID_TEXT_X = 108;
constexpr int ROW_COUNT = 6, ROW_PITCH = 92, ROW_HEIGHT = 88;
constexpr int ROW_THUMB_X = 8, ROW_THUMB_Y = 5, ROW_THUMB_W = 52, ROW_THUMB_H = 78, ROW_TEXT_X = 72;
constexpr int CARD_COUNT = 2, CARD_PITCH = 276, CARD_HEIGHT = 262;
constexpr int CARD_COVER_X = 16, CARD_COVER_Y = 48, CARD_COVER_W = 112, CARD_COVER_H = 166, CARD_TEXT_X = 148;
constexpr int EMPTY_Y = 300;
// Footer: notice and exact range, rule, the four front-button labels, the extra key line.
constexpr int NOTICE_Y = 714, NOTICE_SIZE = 17;
constexpr int FOOTER_RULE_Y = 738;
constexpr int KEYS_Y = 746, KEYS_SIZE = 18;
constexpr int EXTRA_Y = 770, EXTRA_SIZE = 15;

// ---- Horizontal ----------------------------------------------------------------------------------
constexpr int TAB_GAP = 8, GRID_GAP = 12;
constexpr int HEADER_RIGHT_RESERVE = 100;  // battery icon and percentage beside the heading
constexpr int COUNT_WIDTH = 160, TOOLS_WIDTH = 88, RANGE_WIDTH = 132;

struct Layout {
  int width = DESIGN_WIDTH;
  int right = DESIGN_WIDTH - MARGIN;  // content right edge: battery icon, rules, last tab, Tools button
  int content = DESIGN_WIDTH - 2 * MARGIN;
  int headingWidth = 0;
  int tabWidth = 0, tabPitch = 0, tabTextWidth = 0;  // tab i at x = MARGIN + i * tabPitch
  int toolsX = 0, railTextWidth = 0;                 // Tools button: toolsX .. right
  int gridCellWidth = 0, gridPitch = 0, gridTextWidth = 0;
  int rowTextWidth = 0, rowAuthorWidth = 0, rowMetaWidth = 0;
  int cardTextWidth = 0;
  int emptyWidth = 0;
  int noticeWidth = 0;
  int keyCellWidth = 0;
};

constexpr int clampWidth(const int screenWidth) {
  return screenWidth < MIN_WIDTH ? MIN_WIDTH : screenWidth > DESIGN_WIDTH ? DESIGN_WIDTH : screenWidth;
}

constexpr Layout forScreenWidth(const int screenWidth) {
  const int w = clampWidth(screenWidth);
  Layout l;
  l.width = w;
  l.right = w - MARGIN;
  l.content = l.right - MARGIN;
  l.headingWidth = l.content - HEADER_RIGHT_RESERVE;
  l.tabWidth = (l.content - 3 * TAB_GAP) / 4;
  l.tabPitch = l.tabWidth + TAB_GAP;
  l.tabTextWidth = l.tabWidth - 12;
  l.toolsX = l.right - TOOLS_WIDTH;
  l.railTextWidth = l.toolsX - 12 - MARGIN;
  l.gridCellWidth = (l.content - GRID_GAP) / 2;
  l.gridPitch = l.gridCellWidth + GRID_GAP;
  l.gridTextWidth = l.gridCellWidth - GRID_TEXT_X - 10;
  l.rowTextWidth = l.content - ROW_TEXT_X - 8;
  l.rowAuthorWidth = l.rowTextWidth * 11 / 20;
  l.rowMetaWidth = l.rowTextWidth - l.rowAuthorWidth - 12;
  l.cardTextWidth = l.content - CARD_TEXT_X - 16;
  l.emptyWidth = l.content - 40;
  l.noticeWidth = l.content - RANGE_WIDTH - 12;
  l.keyCellWidth = l.content / 4;
  return l;
}

}  // namespace bookorbit_library_layout
