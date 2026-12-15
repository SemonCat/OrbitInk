// Phase 4 reader layout: paragraph indent, seven line spacings, grid table columns, and the
// black/white image dither. Parser, ParsedText and the pixel writer are production code; the
// renderer stub gives every glyph and space a fixed 10 px advance and a 20 px line.
#include <GfxRenderer.h>
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "Epub/Page.h"
#include "Epub/ParagraphIndent.h"
#include "Epub/ParsedText.h"
#include "Epub/TableColumnPlan.h"
#include "Epub/converters/DirectPixelWriter.h"
#include "Epub/parsers/ChapterHtmlSlimParser.h"
#include "src/ReaderLineSpacing.h"

namespace {

struct Laid {
  bool ok = false;
  std::vector<std::unique_ptr<Page>> pages;
};

Laid layOut(const std::string& source, const uint8_t indentMode, const int width = 200, const int height = 400,
            const bool extra = false, const float compression = 1.0f) {
  HalStorage::resetTestFiles();
  const std::string path = "/chapter.xhtml";
  HalStorage::registerTestFile(path, {source.begin(), source.end()});
  GfxRenderer renderer;
  Laid out;
  ChapterHtmlSlimParser parser(
      nullptr, path, renderer, 1, compression, extra, 1, width, height, false, false,
      [&](std::unique_ptr<Page> page, uint16_t, uint16_t) { out.pages.push_back(std::move(page)); }, false, "", "");
  parser.setParagraphIndentMode(indentMode);
  out.ok = parser.parseAndBuildPages();
  return out;
}

std::vector<const PageLine*> pageLines(const Laid& laid) {
  std::vector<const PageLine*> out;
  for (const auto& p : laid.pages)
    for (const auto& e : p->elements)
      if (e->getTag() == TAG_PageLine) out.push_back(static_cast<const PageLine*>(e.get()));
  return out;
}

std::string lineText(const PageLine& line) {
  std::string text;
  const auto& b = line.getBlock();
  for (uint16_t i = 0; i < b->wordCount(); ++i) text += b->wordText(i);
  return text;
}

// The text a reader would count characters in: every word of every line, in order.
std::string allText(const Laid& laid) {
  std::string text;
  for (const auto* line : pageLines(laid)) text += lineText(*line);
  return text;
}

int16_t firstWordX(const PageLine& line) { return line.getBlock()->wordXpos(0); }

const std::string kTwoParagraphs =
    "<html><body><p>一二三四五六七八九十一二三四五六七八九十一二三四</p><p>甲乙丙丁戊己庚辛壬癸</p></body></html>";

}  // namespace

// --- Paragraph indent policy -------------------------------------------------------------

TEST(ParagraphIndent, BookModeKeepsTheLegacyRules) {
  paragraph_indent::Inputs in;
  in.spaceWidth = 10;
  EXPECT_EQ(paragraph_indent::resolve(in), 30);  // three spaces, no extra paragraph spacing
  in.extraParagraphSpacing = true;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);
  in.cssDefined = true;
  in.cssIndent = 24;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);  // CSS indent dropped under extra spacing, as before
  in.extraParagraphSpacing = false;
  EXPECT_EQ(paragraph_indent::resolve(in), 24);
  in.cssIndent = -12;
  in.extraParagraphSpacing = true;
  EXPECT_EQ(paragraph_indent::resolve(in), -12);  // hanging indent always kept
}

TEST(ParagraphIndent, ExplicitModesOverrideDecorationButKeepHangingIndents) {
  paragraph_indent::Inputs in;
  in.spaceWidth = 6;
  in.emWidth = 28;
  in.cssDefined = true;
  in.cssIndent = 0;  // "noindent" class
  in.mode = paragraph_indent::TWO_EM;
  EXPECT_EQ(paragraph_indent::resolve(in), 56);
  in.mode = paragraph_indent::ONE_EM;
  EXPECT_EQ(paragraph_indent::resolve(in), 28);
  in.mode = paragraph_indent::NONE;
  in.cssIndent = 40;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);
  in.cssIndent = -20;
  for (const uint8_t mode : {paragraph_indent::NONE, paragraph_indent::ONE_EM, paragraph_indent::TWO_EM}) {
    in.mode = mode;
    EXPECT_EQ(paragraph_indent::resolve(in), -20);
  }
}

TEST(ParagraphIndent, NeverIndentsContinuationCenteredOrSuppressedLines) {
  paragraph_indent::Inputs in;
  in.mode = paragraph_indent::TWO_EM;
  in.spaceWidth = 10;
  in.emWidth = 30;
  in.firstLine = false;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);
  in.firstLine = true;
  in.naturalAlign = false;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);
  in.naturalAlign = true;
  in.suppressed = true;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);
  in.mode = paragraph_indent::BOOK;
  EXPECT_EQ(paragraph_indent::resolve(in), 0);
}

TEST(ParagraphIndent, EmFallsBackToFourSpacesWhenTheFontHasNoIdeographicSpace) {
  EXPECT_EQ(paragraph_indent::effectiveEm(28, 7), 28);
  EXPECT_EQ(paragraph_indent::effectiveEm(0, 7), 28);
  EXPECT_EQ(paragraph_indent::effectiveEm(7, 7), 28);  // a replacement glyph no wider than a space
}

// --- Indent through the real parser and line breaker -------------------------------------

TEST(ParagraphIndent, EveryModeKeepsTheSameTextInTheSameOrder) {
  const auto bookLaid = layOut(kTwoParagraphs, paragraph_indent::BOOK);
  ASSERT_TRUE(bookLaid.ok);
  const std::string book = allText(bookLaid);
  ASSERT_FALSE(book.empty());
  for (const uint8_t mode : {paragraph_indent::NONE, paragraph_indent::ONE_EM, paragraph_indent::TWO_EM}) {
    const auto laid = layOut(kTwoParagraphs, mode);
    ASSERT_TRUE(laid.ok);
    // Character offsets into the visible text are what progress and bookmarks are counted in:
    // the indent must move pixels only, never insert, drop or reorder a character.
    EXPECT_EQ(allText(laid), book) << "mode " << int(mode);
  }
}

TEST(ParagraphIndent, ModesMoveOnlyTheFirstLineOfEachParagraph) {
  const auto none = layOut(kTwoParagraphs, paragraph_indent::NONE);
  const auto two = layOut(kTwoParagraphs, paragraph_indent::TWO_EM);
  const auto noneLines = pageLines(none);
  const auto twoLines = pageLines(two);
  ASSERT_GE(noneLines.size(), 3u);
  ASSERT_GE(twoLines.size(), 3u);
  EXPECT_EQ(firstWordX(*noneLines[0]), 0);
  // Stub: U+3000 measures 10 px = one space, so the em falls back to four spaces (40 px).
  EXPECT_EQ(firstWordX(*twoLines[0]), 80);
  EXPECT_EQ(firstWordX(*twoLines[1]), 0);  // the paragraph's second line is not indented
  // The second paragraph starts indented again.
  const std::string second = "甲乙丙丁戊己庚辛壬癸";
  bool sawSecond = false;
  for (const auto* line : twoLines) {
    if (lineText(*line).rfind("甲", 0) == 0) {
      EXPECT_EQ(firstWordX(*line), 80);
      sawSecond = true;
    }
  }
  EXPECT_TRUE(sawSecond);
}

TEST(ParagraphIndent, StreamedLongParagraphIndentsOnlyItsFirstLine) {
  // Long enough to pass the parser's soft flush threshold, which lays the paragraph out in
  // several passes: only the first pass may indent.
  std::string body;
  for (int i = 0; i < 900; ++i) body += "字";
  const auto laid = layOut("<html><body><p>" + body + "</p></body></html>", paragraph_indent::ONE_EM, 200, 4000);
  ASSERT_TRUE(laid.ok);
  const auto lines = pageLines(laid);
  ASSERT_GT(lines.size(), 10u);
  int indented = 0;
  for (const auto* line : lines)
    if (firstWordX(*line) != 0) ++indented;
  EXPECT_EQ(indented, 1);
  EXPECT_EQ(firstWordX(*lines[0]), 40);
  EXPECT_EQ(allText(laid), body);
}

TEST(ParagraphIndent, TableCellsAreNeverIndented) {
  const std::string table =
      "<html><body><table><tr><td>左欄文字</td><td>右欄文字</td></tr></table></body></html>";
  for (const uint8_t mode : {paragraph_indent::BOOK, paragraph_indent::TWO_EM}) {
    const auto laid = layOut(table, mode, 300, 200);
    ASSERT_TRUE(laid.ok);
    for (const auto* line : pageLines(laid)) EXPECT_EQ(firstWordX(*line), 0) << "mode " << int(mode);
  }
}

// --- Seven line spacings ------------------------------------------------------------------

TEST(ReaderLineSpacing, LegacyValuesKeepTheirExactMultipliers) {
  // Before: serif/SD Tight .95, Normal 1.0, Wide 1.1, Extra Wide 1.2; sans .90/.95/1.0/1.05.
  constexpr float oldSerif[] = {0.95f, 1.0f, 1.1f, 1.2f};
  constexpr float oldSans[] = {0.90f, 0.95f, 1.0f, 1.05f};
  for (unsigned legacy = 0; legacy < 4; ++legacy) {
    const uint8_t index = reader_line_spacing::fromLegacy(legacy);
    EXPECT_FLOAT_EQ(reader_line_spacing::multiplier(index, false), oldSerif[legacy]);
    EXPECT_FLOAT_EQ(reader_line_spacing::multiplier(index, true), oldSans[legacy]);
    EXPECT_EQ(reader_line_spacing::toLegacy(index), legacy);  // round trip for a downgrade
  }
  EXPECT_EQ(reader_line_spacing::fromLegacy(1), reader_line_spacing::DEFAULT_INDEX);
  EXPECT_EQ(reader_line_spacing::fromLegacy(9), reader_line_spacing::DEFAULT_INDEX);
}

TEST(ReaderLineSpacing, SevenStrictlyIncreasingStepsAndSafeClamps) {
  for (const bool sans : {false, true}) {
    for (unsigned i = 1; i < reader_line_spacing::COUNT; ++i) {
      EXPECT_LT(reader_line_spacing::multiplier(i - 1, sans), reader_line_spacing::multiplier(i, sans));
    }
    EXPECT_FLOAT_EQ(reader_line_spacing::multiplier(200, sans),
                    reader_line_spacing::multiplier(reader_line_spacing::DEFAULT_INDEX, sans));
  }
  EXPECT_EQ(reader_line_spacing::toLegacy(0), 0);
  EXPECT_EQ(reader_line_spacing::toLegacy(5), 3);
  EXPECT_EQ(reader_line_spacing::toLegacy(6), 3);
}

TEST(ReaderLineSpacing, SpacingMovesPageBreaksButNotText) {
  std::string body;
  for (int i = 0; i < 6; ++i) body += "<p>一二三四五六七八九十一二三四五六七八九十</p>";
  const std::string html = "<html><body>" + body + "</body></html>";
  const auto tight = layOut(html, 0, 100, 200, false, reader_line_spacing::multiplier(0, false));
  const auto widest = layOut(html, 0, 100, 200, false, reader_line_spacing::multiplier(6, false));
  ASSERT_TRUE(tight.ok);
  ASSERT_TRUE(widest.ok);
  EXPECT_EQ(allText(tight), allText(widest));
  EXPECT_GT(widest.pages.size(), tight.pages.size());
}

// --- Grid table columns --------------------------------------------------------------------

TEST(TableColumnPlan, ContentThatFitsKeepsItsWidthPlusAnEqualShare) {
  const uint16_t natural[] = {40, 100, 60};
  uint16_t widths[3] = {};
  table_column_plan::plan(natural, 3, 300, widths);
  EXPECT_EQ(widths[0], 73);
  EXPECT_EQ(widths[1], 133);
  EXPECT_EQ(widths[2], 94);  // takes the rounding remainder
  EXPECT_EQ(widths[0] + widths[1] + widths[2], 300);
}

TEST(TableColumnPlan, OverfullRowsAreClampedAroundTheEqualShare) {
  const uint16_t natural[] = {20, 2000};
  uint16_t widths[2] = {};
  table_column_plan::plan(natural, 2, 300, widths);
  // share 150: [75, 300] clamp -> 75 and 300, scaled to 300 px.
  EXPECT_EQ(widths[0], 60);
  EXPECT_EQ(widths[1], 240);
  EXPECT_EQ(table_column_plan::columnX(widths, 2, 1, false), 60);
  EXPECT_EQ(table_column_plan::columnX(widths, 2, 0, true), 240);
  EXPECT_EQ(table_column_plan::columnX(widths, 2, 1, true), 0);
}

TEST(TableColumnPlan, LaterRowsReuseTheFirstRowsColumns) {
  const auto laid = layOut(
      "<html><body><table><tr><th>年</th><th>事件說明欄位</th></tr>"
      "<tr><td>一九四九</td><td>短</td></tr></table></body></html>",
      paragraph_indent::BOOK, 300, 300);
  ASSERT_TRUE(laid.ok);
  const auto lines = pageLines(laid);
  ASSERT_EQ(lines.size(), 4u);
  // Header: "年" 10 px + padding 8 = 18, "事件說明欄位" 60 + 8 = 68; leftover 214 / 2 = 107 each.
  // Column 2 starts at 18 + 107 = 125 (+4 padding) on both rows.
  EXPECT_EQ(lines[1]->xPos, lines[3]->xPos);
  EXPECT_EQ(lines[1]->xPos, 129);
  EXPECT_EQ(lineText(*lines[2]), "一九四九");
  EXPECT_EQ(lineText(*lines[3]), "短");
}

TEST(TableColumnPlan, HeaderCellsCenterUnlessTheBookAligns) {
  const auto laid =
      layOut("<html><body><table><tr><th>標題</th><th>標題</th></tr></table></body></html>", 0, 300, 200);
  ASSERT_TRUE(laid.ok);
  const auto lines = pageLines(laid);
  ASSERT_EQ(lines.size(), 2u);
  // 150 px column, 142 px text width, 20 px of text: centered at (142 - 20) / 2 = 61.
  EXPECT_EQ(firstWordX(*lines[0]), 61);
  EXPECT_EQ(lines[0]->getBlock()->getBlockStyle().alignment, CssTextAlign::Center);
}

// --- Black/white image dither ---------------------------------------------------------------

TEST(BwImageDither, OrderedCellKeepsToneWithoutGray) {
  int inked[4] = {};
  for (uint8_t value = 0; value < 4; ++value)
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 2; ++x) inked[value] += bwDitherInk(value, x, y) ? 1 : 0;
  EXPECT_EQ(inked[0], 4);
  EXPECT_EQ(inked[1], 3);
  EXPECT_EQ(inked[2], 1);
  EXPECT_EQ(inked[3], 0);
}

TEST(BwImageDither, GrayPassesLeaveADitheredImageUntouched) {
  GfxRenderer renderer;
  renderer.orientation = GfxRenderer::LandscapeCounterClockwise;
  renderer.ditherBw = true;
  renderer.clearScreen(0xFF);
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.setRenderMode(mode);
    DirectPixelWriter pw;
    pw.init(renderer);
    pw.beginRow(0);
    for (int x = 0; x < 8; ++x) pw.writePixel(x, 1);
    EXPECT_EQ(renderer.framebuffer[0], 0xFF);
  }
  renderer.setRenderMode(GfxRenderer::BW);
  DirectPixelWriter pw;
  pw.init(renderer);
  pw.beginRow(0);
  // Light gray inks one pixel in four: the even columns of even rows (Bayer threshold 0).
  for (int x = 0; x < 8; ++x) pw.writePixel(x, 2);
  EXPECT_EQ(renderer.framebuffer[0], 0x55);
  pw.beginRow(1);
  for (int x = 0; x < 8; ++x) pw.writePixel(x, 2);
  EXPECT_EQ(renderer.framebuffer[99], 0xFF);
}
