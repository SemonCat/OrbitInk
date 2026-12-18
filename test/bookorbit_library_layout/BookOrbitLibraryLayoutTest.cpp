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

TEST(BookOrbitLibraryLayout, X3KeepsEveryOriginalConstant) {
  const Layout l = forScreenWidth(528);
  EXPECT_EQ(l.width, 528);
  EXPECT_EQ(l.right, 508) << "battery icon's right edge and every rule";
  EXPECT_EQ(l.headingWidth, 360);
  EXPECT_EQ(l.countX, 400);
  EXPECT_EQ(l.countWidth, 108);
  EXPECT_EQ(l.tabPitch, 124);
  EXPECT_EQ(l.tabWidth, 112);
  EXPECT_EQ(l.tabWidth + 6, 118) << "tab focus outline";
  EXPECT_EQ(l.tabTextWidth, 100);
  EXPECT_EQ(l.scopeWidth, 300);
  EXPECT_EQ(l.railX, 330);
  EXPECT_EQ(l.railWidth, 178);
  EXPECT_EQ(l.railOutlineWidth, 496);
  EXPECT_EQ(l.cardWidth, 488);
  EXPECT_EQ(l.cardTextWidth, 326);
  EXPECT_EQ(l.barWidth, 309);
  EXPECT_EQ(l.barWidth - 2, 307) << "progress fill";
  EXPECT_EQ(l.rowWidth, 488);
  EXPECT_EQ(l.rowTitleWidth, 410);
  EXPECT_EQ(l.rowAuthorWidth, 210);
  EXPECT_EQ(l.rowStatusX, 310);
  EXPECT_EQ(l.rowStatusWidth, 188);
  EXPECT_EQ(l.gridPitch, 250);
  EXPECT_EQ(l.gridCellWidth, 238);
  EXPECT_EQ(l.gridTextWidth, 127);
  EXPECT_EQ(l.emptyWidth, 448);
  EXPECT_EQ(l.noticeWidth, 285);
  EXPECT_EQ(l.rangeX, 345);
  EXPECT_EQ(l.rangeWidth, 163);
  EXPECT_EQ(l.hintWidth, 488);
}

// Every element ends inside the screen, columns never overlap, and text keeps a readable width.
void expectFits(const Layout& l) {
  const int w = l.width;
  SCOPED_TRACE(w);
  EXPECT_EQ(l.right, w - MARGIN);
  // Header: wordmark 20..320, battery icon (<= 16 px) right-aligned at l.right with its
  // percentage to its left; at least 80 px between them for "100%" in the small font.
  EXPECT_GE(l.right - 16 - (20 + 300), 80);
  EXPECT_LE(l.right, w);
  EXPECT_LT(20 + l.headingWidth, l.countX);
  EXPECT_LE(l.countX + l.countWidth, l.right);
  // Tabs: last box and its focus outline (x - 3, width + 6) inside; gaps keep outlines apart.
  const int lastTab = 20 + 3 * l.tabPitch;
  EXPECT_LE(lastTab - 3 + l.tabWidth + 6, l.right);
  EXPECT_GE(l.tabPitch - l.tabWidth, 12);
  EXPECT_LE(12 + l.tabTextWidth, l.tabWidth);
  EXPECT_GE(l.tabTextWidth, 3 * 22 + 10) << "three 22 px CJK characters (閱讀中, 已讀完)";
  // Scope / view rail.
  EXPECT_LT(20 + l.scopeWidth, l.railX);
  EXPECT_LE(l.railX + l.railWidth, l.right);
  EXPECT_LE(16 + l.railOutlineWidth, w - 12);
  // Reading card: cover at 34..146, text and progress bar inside the card.
  EXPECT_LE(20 + l.cardWidth, l.right);
  EXPECT_LE(166 + l.cardTextWidth, 20 + l.cardWidth - 8);
  EXPECT_LE(166 + l.barWidth, 20 + l.cardWidth - 8);
  EXPECT_GE(l.cardTextWidth, 6 * 28) << "six 28 px title characters per line";
  // Title rows.
  EXPECT_LE(20 + l.rowWidth, l.right);
  EXPECT_LE(86 + l.rowTitleWidth, l.right);
  EXPECT_LT(86 + l.rowAuthorWidth, l.rowStatusX);
  EXPECT_LE(l.rowStatusX + l.rowStatusWidth, l.right);
  // Cover grid: two cells and their text columns.
  const int x0 = 20, x1 = 20 + l.gridPitch;
  EXPECT_LT(x0 + l.gridCellWidth, x1) << "cells do not touch";
  EXPECT_LE(x1 + l.gridCellWidth, l.right);
  EXPECT_LE(x1 + 105 + l.gridTextWidth, x1 + l.gridCellWidth);
  EXPECT_GE(l.gridTextWidth, 4 * 22 + 10) << "second column: four 22 px title characters per line";
  // Empty list and footer.
  EXPECT_LE(40 + l.emptyWidth, l.right);
  EXPECT_LT(20 + l.noticeWidth, l.rangeX);
  EXPECT_LE(l.rangeX + l.rangeWidth, l.right);
  EXPECT_LE(20 + l.hintWidth, l.right);
}

TEST(BookOrbitLibraryLayout, X4ClassicPortraitFitsInside480) {
  const Layout l = forScreenWidth(480);
  EXPECT_EQ(l.width, 480);
  EXPECT_EQ(l.right, 460) << "battery and rules no longer at x 508";
  expectFits(l);
}

TEST(BookOrbitLibraryLayout, EveryWidthBetweenFitsAndOthersAreCapped) {
  for (int w = MIN_WIDTH; w <= DESIGN_WIDTH; ++w) expectFits(forScreenWidth(w));
  EXPECT_EQ(forScreenWidth(800).width, 528) << "landscape / larger: the design, left-aligned";
  EXPECT_EQ(forScreenWidth(800).right, 508);
  EXPECT_EQ(forScreenWidth(320).width, 480);
}

TEST(BookOrbitLibraryLayout, RenderLibraryDrawsFromTheScreenWidth) {
  const auto view = source("/src/activities/browser/BookOrbitLibraryView.cpp");
  const auto render = braced(view, view.find("void BookOrbitCatalogBrowserActivity::renderLibrary()"));
  ASSERT_FALSE(render.empty());
  EXPECT_NE(render.find("bookorbit_library_layout::forScreenWidth(renderer.getScreenWidth())"), std::string::npos);
  EXPECT_NE(render.find("Rect{L.right - metrics.batteryWidth, 16"), std::string::npos);
  // No 528-design right edge or full-width constant is left in the draw code.
  for (const char* fixed : {"508", "488", "496", ", 448", ", 410", ", 326", ", 309", "307", " * 124", " * 250",
                            ", 238,", ", 127", ", 178", ", 163", ", 360", "400, 66", "330, 161", "310, y", "345, 701"}) {
    EXPECT_EQ(render.find(fixed), std::string::npos) << fixed;
  }
}

}  // namespace
