// Reader layout settings x sync offsets (v36 integration). The real page builder lays the same
// chapter out under every paragraph-indent mode, all seven line spacings, extra paragraph spacing
// on and off, with a paragraph long enough to stream through the parser's soft flush and a grid
// table. Every laid-out line must name the code point the shared sync tokenizer
// (ChapterXPathResolverInternal.h) finds at the line's visible-text offset, and page starts must
// round-trip between the most different layouts. Indent and spacing are visual only: they may
// move line and page breaks, never an offset.
#include <GfxRenderer.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "ChapterXPathResolverInternal.h"
#include "Epub/Page.h"
#include "Epub/ParagraphIndent.h"
#include "Epub/parsers/ChapterHtmlSlimParser.h"
#include "src/ReaderLineSpacing.h"

namespace {
struct Laid {
  bool ok = false;
  std::vector<std::unique_ptr<Page>> pages;
};

struct Settings {
  uint8_t indent = paragraph_indent::BOOK;
  uint8_t spacing = reader_line_spacing::DEFAULT_INDEX;
  bool extra = false;
  int width = 160;
  int height = 220;
};

Laid layOut(const std::string& xhtml, const Settings& s) {
  HalStorage::resetTestFiles();
  const std::string path = "/chapter.xhtml";
  HalStorage::registerTestFile(path, {xhtml.begin(), xhtml.end()});
  GfxRenderer renderer;
  Laid out;
  ChapterHtmlSlimParser parser(
      nullptr, path, renderer, 1, reader_line_spacing::multiplier(s.spacing, false), s.extra, 1, s.width, s.height,
      false, false, [&](std::unique_ptr<Page> page, uint16_t, uint16_t) { out.pages.push_back(std::move(page)); }, false,
      "", "");
  parser.setParagraphIndentMode(s.indent);
  out.ok = parser.parseAndBuildPages();
  return out;
}

class CodepointAt final : public koxpath_detail::BoundedHtmlScanner {
 public:
  explicit CodepointAt(uint32_t target) : target_(target) {}
  uint32_t cp = 0;

 protected:
  void onVisibleCodepoint(uint32_t c, uint32_t offset) override {
    if (offset == target_) {
      cp = c;
      requestStop();
    }
  }

 private:
  uint32_t target_;
};

uint32_t tokenizerCodepoint(const std::string& xhtml, uint32_t offset) {
  CodepointAt s(offset);
  s.write(reinterpret_cast<const uint8_t*>(xhtml.data()), xhtml.size());
  s.finish();
  return s.cp;
}

uint32_t firstCodepoint(const char* s) {
  const auto* p = reinterpret_cast<const unsigned char*>(s);
  return utf8NextCodepoint(&p);
}

std::string chapter() {
  std::string body = "<h2>第二章　夏</h2>\n";
  for (int i = 0; i < 4; ++i) {
    body += "<p>段落" + std::to_string(i) + "：「春夏秋冬」東西南北，The quick brown fox.</p>\n";
  }
  // Over the parser's 750-word soft-flush threshold: the paragraph is laid out in several passes.
  std::string longParagraph;
  for (int i = 0; i < 820; ++i) longParagraph += (i % 37 == 0) ? "，" : "字";
  body += "<p>" + longParagraph + "</p>\n";
  body += "<table><tr><th>年份</th><th>事件</th></tr>"
          "<tr><td>一九四九</td><td>遷台與其後的長篇說明文字</td></tr>"
          "<tr><td>甲</td><td>乙丙丁</td></tr></table>\n";
  body += "<div>平面 div 段落開頭</div><h3>小節標題</h3><p>結尾段落。</p>\n";
  return "<?xml version='1.0' encoding='utf-8'?>\n<html><head><title>t</title></head>\n<body>\n" + body +
         "</body></html>";
}

// Every text line of every page: its recorded offset names its own first visible code point.
int checkLines(const std::string& x, const Laid& laid, const char* label) {
  int checked = 0;
  for (const auto& page : laid.pages) {
    for (const auto& e : page->elements) {
      if (e->getTag() != TAG_PageLine) continue;
      const auto& block = static_cast<const PageLine&>(*e).getBlock();
      if (block->wordCount() == 0) continue;
      // Long-paragraph continuation passes and grid-table cell lines included: none may lose it.
      EXPECT_NE(block->sourceOffset(), UINT32_MAX) << label << " line " << block->wordText(0);
      if (block->sourceOffset() == UINT32_MAX) continue;
      uint16_t w = 0;
      if (std::string(block->wordText(0)) == "\xe2\x80\xa2" && block->wordCount() > 1) w = 1;  // list bullet
      EXPECT_EQ(tokenizerCodepoint(x, block->sourceOffset()), firstCodepoint(block->wordText(w)))
          << label << " offset " << block->sourceOffset() << " word " << block->wordText(w);
      ++checked;
    }
  }
  return checked;
}

uint32_t pageStart(const Laid& l, size_t i) {
  uint32_t prev = 0;
  for (size_t k = 0; k <= i; ++k) {
    if (l.pages[k]->visibleTextOffset != UINT32_MAX) prev = l.pages[k]->visibleTextOffset;
  }
  return prev;
}

int pageFor(const Laid& l, uint32_t offset) {
  int found = 0;
  uint32_t prev = 0;
  for (size_t i = 0; i < l.pages.size(); ++i) {
    const uint32_t start = l.pages[i]->visibleTextOffset == UINT32_MAX ? prev : l.pages[i]->visibleTextOffset;
    if (start > offset) break;
    if (i == 0 || start > prev) found = static_cast<int>(i);
    prev = start;
  }
  return found;
}
}  // namespace

TEST(IndentSpacingOffsets, EveryLineNamesTheTokenizersCodepointInEveryLayout) {
  const std::string x = chapter();
  int layouts = 0;
  for (const uint8_t indent : {paragraph_indent::BOOK, paragraph_indent::NONE, paragraph_indent::ONE_EM,
                               paragraph_indent::TWO_EM}) {
    for (uint8_t spacing = 0; spacing < reader_line_spacing::COUNT; ++spacing) {
      for (const bool extra : {false, true}) {
        const auto laid = layOut(x, {indent, spacing, extra});
        ASSERT_TRUE(laid.ok);
        const std::string label = "indent " + std::to_string(indent) + " spacing " + std::to_string(spacing) +
                                  (extra ? " extra" : "");
        EXPECT_GT(checkLines(x, laid, label.c_str()), 40) << label;
        // The table's cells were laid out as a grid, and the long paragraph streamed.
        bool sawCell = false;
        for (const auto& page : laid.pages)
          for (const auto& e : page->elements)
            if (e->getTag() == TAG_PageLine &&
                std::string(static_cast<const PageLine&>(*e).getBlock()->wordText(0)) == "\xe4\xb9\x99")  // 乙
              sawCell = true;
        EXPECT_TRUE(sawCell) << label;
        ++layouts;
      }
    }
  }
  EXPECT_EQ(layouts, 4 * 7 * 2);
}

TEST(IndentSpacingOffsets, PageStartsAreMonotoneAndTheSameTextAcrossIndentModes) {
  const std::string x = chapter();
  for (const uint8_t indent : {paragraph_indent::BOOK, paragraph_indent::TWO_EM}) {
    const auto laid = layOut(x, {indent, 6, true});
    ASSERT_TRUE(laid.ok);
    uint32_t last = 0;
    for (size_t i = 0; i < laid.pages.size(); ++i) {
      const uint32_t start = pageStart(laid, i);
      EXPECT_GE(start, last) << "page " << i;
      last = start;
    }
  }
  // Same width and spacing, indent off vs two characters: the first page starts at the same text.
  const auto none = layOut(x, {paragraph_indent::NONE});
  const auto two = layOut(x, {paragraph_indent::TWO_EM});
  ASSERT_TRUE(none.ok && two.ok);
  EXPECT_EQ(none.pages.front()->visibleTextOffset, two.pages.front()->visibleTextOffset);
}

TEST(IndentSpacingOffsets, PageStartsRoundTripBetweenTheMostDifferentLayouts) {
  const std::string x = chapter();
  const auto a = layOut(x, {paragraph_indent::BOOK, 0, false, 160, 220});
  const auto b = layOut(x, {paragraph_indent::TWO_EM, 6, true, 240, 300});
  ASSERT_TRUE(a.ok && b.ok);
  ASSERT_NE(a.pages.size(), b.pages.size());
  for (const auto* pair : {&a, &b}) {
    const Laid& from = *pair;
    const Laid& to = pair == &a ? b : a;
    for (size_t i = 0; i < from.pages.size(); ++i) {
      if (from.pages[i]->visibleTextOffset == UINT32_MAX) continue;
      const uint32_t start = from.pages[i]->visibleTextOffset;
      koxpath_detail::BoundedOffsetXPathResolver toXp(start);
      toXp.write(reinterpret_cast<const uint8_t*>(x.data()), x.size());
      toXp.finish();
      ASSERT_TRUE(toXp.hasMatch());
      koxpath_detail::ParsedXPointer parsed;
      ASSERT_TRUE(koxpath_detail::parseXPointer(toXp.getXPath(), parsed)) << toXp.getXPath();
      koxpath_detail::BoundedXPathOffsetResolver back(parsed);
      back.write(reinterpret_cast<const uint8_t*>(x.data()), x.size());
      back.finish();
      ASSERT_TRUE(back.hasMatch()) << toXp.getXPath();
      EXPECT_EQ(back.offset(), start) << toXp.getXPath();
      const int target = pageFor(to, back.offset());
      const uint32_t lo = pageStart(to, target);
      const uint32_t hi = target + 1 < static_cast<int>(to.pages.size()) ? pageStart(to, target + 1) : UINT32_MAX;
      EXPECT_LE(lo, back.offset());
      EXPECT_TRUE(back.offset() < hi || lo == hi) << "page " << target << " misses " << back.offset();
    }
  }
}

// Review 810e8e7 #1, real layout side: flat-div chapters and mid-chapter headings really produce
// page starts at a later body child's first character (".../div[k]/text()[1].0", k > 1). The
// mapper side (ProgressMapperChapterSafeTest, VisibleAnchorCrossLayout.LaterSibling...) maps
// that shape to the page showing the text instead of the chapter start.
TEST(IndentSpacingOffsets, RealLayoutsProduceLaterSiblingZeroOffsetPageStarts) {
  std::string body;
  for (int i = 0; i < 30; ++i) body += "<div>平面段落" + std::to_string(i) + "春夏秋冬東西南北</div>\n";
  body += "<h3>小節</h3>\n<div>結尾</div>\n";
  const std::string x =
      "<?xml version='1.0' encoding='utf-8'?>\n<html><head><title>t</title></head>\n<body>\n" + body + "</body></html>";
  const auto laid = layOut(x, {paragraph_indent::BOOK, reader_line_spacing::DEFAULT_INDEX, true, 160, 120});
  ASSERT_TRUE(laid.ok);
  int laterSiblingStarts = 0;
  for (size_t i = 1; i < laid.pages.size(); ++i) {
    const uint32_t start = laid.pages[i]->visibleTextOffset;
    if (start == UINT32_MAX) continue;
    koxpath_detail::BoundedOffsetXPathResolver r(start);
    r.write(reinterpret_cast<const uint8_t*>(x.data()), x.size());
    r.finish();
    ASSERT_TRUE(r.hasMatch());
    const std::string xp = r.getXPath();
    if (xp.size() > 3 && xp.compare(xp.size() - 2, 2, ".0") == 0 && xp.find("/div[1]/") == std::string::npos &&
        xp.find("/p[") == std::string::npos) {
      ++laterSiblingStarts;
    }
  }
  EXPECT_GT(laterSiblingStarts, 0);
}
