#pragma once

// Horizontal geometry of the BookOrbit outer library (BookOrbitCatalogBrowserActivity::renderLibrary)
// for the screen it is drawn on. The design is the X3's 528 px portrait; the X4 Classic's portrait is
// 480 px. Every value is the 528 px design value minus the width given up (d = 528 - width), split
// where two columns or four tabs share it, so at 528 each one is exactly the X3 constant it replaces
// (test/bookorbit_library_layout checks that) and at 480 everything ends inside 20 px of margin.
// Wider screens are capped at 528 (the layout keeps its left alignment); narrower than 480 is not a
// supported portrait and is clamped. Vertical geometry is unchanged (792 <= both heights).
namespace bookorbit_library_layout {

constexpr int DESIGN_WIDTH = 528;  // X3 portrait
constexpr int MIN_WIDTH = 480;     // X4 Classic portrait
constexpr int MARGIN = 20;

struct Layout {
  int width = DESIGN_WIDTH;
  int right = DESIGN_WIDTH - MARGIN;  // content right edge (rules, battery icon's right side)
  // Header
  int headingWidth = 360;
  int countX = 400, countWidth = 108;
  // Status tabs: four boxes, x = 20 + i * tabPitch
  int tabPitch = 124, tabWidth = 112, tabTextWidth = 100;
  // Scope / view rail
  int scopeWidth = 300, railX = 330, railWidth = 178, railOutlineWidth = 496;
  // Reading cards (cover 112 x 166 at x 34, text at x 166)
  int cardWidth = 488, cardTextWidth = 326, barWidth = 309;
  // Title rows (cover 44 x 65 at x 29, text at x 86)
  int rowWidth = 488, rowTitleWidth = 410, rowAuthorWidth = 210, rowStatusX = 310, rowStatusWidth = 188;
  // Cover grid, two columns (cover 85 x 135 at x + 10, text at x + 105)
  int gridPitch = 250, gridCellWidth = 238, gridTextWidth = 127;
  // Empty list, footer
  int emptyWidth = 448;
  int noticeWidth = 285, rangeX = 345, rangeWidth = 163, hintWidth = 488;
};

constexpr int clampWidth(const int screenWidth) {
  return screenWidth < MIN_WIDTH ? MIN_WIDTH : screenWidth > DESIGN_WIDTH ? DESIGN_WIDTH : screenWidth;
}

constexpr Layout forScreenWidth(const int screenWidth) {
  const int w = clampWidth(screenWidth);
  const int d = DESIGN_WIDTH - w;
  const int quarter = (d + 3) / 4, half = (d + 1) / 2;  // shares rounded up: never past the edge
  Layout l;
  l.width = w;
  l.right = w - MARGIN;
  l.headingWidth = 360 - d;
  l.countX = 400 - d;
  l.tabPitch = 124 - quarter;
  l.tabWidth = 112 - quarter;
  l.tabTextWidth = 100 - quarter;
  l.scopeWidth = 300 - d;
  l.railX = 330 - d;
  l.railOutlineWidth = 496 - d;
  l.cardWidth = 488 - d;
  l.cardTextWidth = 326 - d;
  l.barWidth = 309 - d;
  l.rowWidth = 488 - d;
  l.rowTitleWidth = 410 - d;
  l.rowAuthorWidth = 210 - d;
  l.rowStatusX = 310 - d;
  l.gridPitch = 250 - half;
  l.gridCellWidth = 238 - half;
  l.gridTextWidth = 127 - half;
  l.emptyWidth = 448 - d;
  l.noticeWidth = 285 - d;
  l.rangeX = 345 - d;
  l.hintWidth = 488 - d;
  return l;
}

}  // namespace bookorbit_library_layout
