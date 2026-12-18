// Page builder <-> sync tokenizer agreement, and cross-layout round trips. Layout A and B differ
// in viewport (like X3 vs X4C, or a font-size change); a page start on one must land on the page
// of the other that shows the same text.
#include <GfxRenderer.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "ChapterXPathResolverInternal.h"
#include "Epub/Page.h"
#include "Epub/parsers/ChapterHtmlSlimParser.h"

namespace {
struct Layout {
  bool ok = false;
  std::vector<std::unique_ptr<Page>> pages;
};

Layout build(const std::string& xhtml, int width, int height, bool hyphenate = false, bool focus = false) {
  HalStorage::resetTestFiles();
  const std::string path = "/chapter.xhtml";
  HalStorage::registerTestFile(path, {xhtml.begin(), xhtml.end()});
  GfxRenderer renderer;
  Layout out;
  ChapterHtmlSlimParser parser(
      nullptr, path, renderer, 1, 1.0f, false, 1, width, height, hyphenate, focus,
      [&](std::unique_ptr<Page> page, uint16_t, uint16_t) { out.pages.push_back(std::move(page)); }, false, "", "");
  out.ok = parser.parseAndBuildPages();
  return out;
}

const TextBlock* firstLine(const Page& page) {
  for (const auto& e : page.elements)
    if (e->getTag() == TAG_PageLine) return static_cast<const PageLine&>(*e).getBlock().get();
  return nullptr;
}

uint32_t firstCodepoint(const char* s) {
  const auto* p = reinterpret_cast<const unsigned char*>(s);
  return utf8NextCodepoint(&p);
}

// Code point the tokenizer sees at a raw visible offset.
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

std::string toXPath(const std::string& xhtml, uint32_t offset) {
  koxpath_detail::BoundedOffsetXPathResolver r(offset);
  r.write(reinterpret_cast<const uint8_t*>(xhtml.data()), xhtml.size());
  r.finish();
  return r.hasMatch() ? r.getXPath() : "";
}

uint32_t fromXPath(const std::string& xhtml, const std::string& xpath) {
  koxpath_detail::ParsedXPointer p;
  EXPECT_TRUE(koxpath_detail::parseXPointer(xpath, p)) << xpath;
  koxpath_detail::BoundedXPathOffsetResolver r(p);
  r.write(reinterpret_cast<const uint8_t*>(xhtml.data()), xhtml.size());
  r.finish();
  EXPECT_TRUE(r.hasMatch()) << xpath;
  return r.offset();
}

// Section's lookup rule (visibletext::PagePicker, used by Section::getPageForVisibleTextOffset):
// last page whose start <= offset; text-less pages carry the previous start, flagged.
int pageFor(const Layout& l, uint32_t offset) {
  visibletext::PagePicker picker(offset);
  uint32_t prev = 0;
  for (size_t i = 0; i < l.pages.size(); ++i) {
    const bool text = l.pages[i]->visibleTextOffset != UINT32_MAX;
    const uint32_t start = text ? std::max(prev, l.pages[i]->visibleTextOffset) : prev;
    if (picker.feed(text ? start : (start | visibletext::NO_TEXT_FLAG), static_cast<uint16_t>(i))) break;
    prev = start;
  }
  return picker.found ? picker.best : 0;
}
}  // namespace

namespace {
std::string sampleChapter() {
  std::string body = "<h1>第一章　春夏</h1>\n  <p id='empty'></p>\n";
  for (int i = 0; i < 12; ++i) {
    body += "  <p>段落" + std::to_string(i) + "：「春夏秋冬」，東西&amp;南北&#x20000;。The quick brown fox jumps.</p>\n";
    body += "  <div><span>甲乙丙丁戊己庚辛</span>&nbsp;<em>壬癸</em></div>\n";
    if (i % 4 == 0) body += "  <ul>\n    <li>項目一</li>\n    <li>項目　二 three four five</li>\n  </ul>\n";
    if (i % 5 == 0) body += "  <h2>小節</h2><hr/>\n";
  }
  // Real EPUB chapters declare the XHTML DTD; Expat then passes &nbsp; to the default handler.
  return "<?xml version='1.0' encoding='utf-8'?>\n<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" "
         "\"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">\n<html><head><title>標題</title><style>p{}</style></head>\n<body>\n" +
         body + "</body></html>";
}

uint32_t pageStart(const Layout& l, size_t i) {
  uint32_t prev = 0;
  for (size_t k = 0; k <= i; ++k) {
    if (l.pages[k]->visibleTextOffset != UINT32_MAX) prev = l.pages[k]->visibleTextOffset;
  }
  return prev;
}
}  // namespace

TEST(VisibleTextLayout, PageStartsNameTheSameCodepointAsTheSyncTokenizer) {
  const std::string x = sampleChapter();
  struct Spec {
    int w, h;
    bool hyphenate, focus;
  };
  for (const Spec spec : {Spec{120, 100, false, false}, Spec{300, 180, false, false}, Spec{90, 120, true, true}}) {
    const auto layout = build(x, spec.w, spec.h, spec.hyphenate, spec.focus);
    ASSERT_TRUE(layout.ok);
    ASSERT_GT(layout.pages.size(), 4u);
    for (const auto& page : layout.pages) {
      const TextBlock* line = firstLine(*page);
      if (!line) continue;
      ASSERT_NE(page->visibleTextOffset, UINT32_MAX);
      uint16_t word = 0;
      if (std::string(line->wordText(0)) == "\xe2\x80\xa2" && line->wordCount() > 1) word = 1;  // synthetic bullet
      EXPECT_EQ(tokenizerCodepoint(x, page->visibleTextOffset), firstCodepoint(line->wordText(word)))
          << "offset " << page->visibleTextOffset << " word " << line->wordText(word);
    }
  }
}

TEST(VisibleTextLayout, CrossLayoutRoundTripLandsOnThePageShowingTheText) {
  const std::string x = sampleChapter();
  const auto a = build(x, 120, 100);
  const auto b = build(x, 300, 180);
  ASSERT_TRUE(a.ok && b.ok);
  ASSERT_NE(a.pages.size(), b.pages.size());
  for (const auto* pair : {&a, &b}) {
    const Layout& from = *pair;
    const Layout& to = pair == &a ? b : a;
    int lastTarget = -1;
    for (size_t i = 0; i < from.pages.size(); ++i) {
      if (from.pages[i]->visibleTextOffset == UINT32_MAX) continue;
      const uint32_t start = from.pages[i]->visibleTextOffset;
      const std::string xp = toXPath(x, start);
      ASSERT_FALSE(xp.empty());
      const uint32_t back = fromXPath(x, xp);
      EXPECT_EQ(back, start) << xp;
      const int target = pageFor(to, back);
      const uint32_t lo = pageStart(to, target);
      const uint32_t hi = target + 1 < static_cast<int>(to.pages.size()) ? pageStart(to, target + 1) : UINT32_MAX;
      EXPECT_LE(lo, back);
      EXPECT_TRUE(back < hi || lo == hi) << "page " << target << " [" << lo << "," << hi << ") misses " << back;
      EXPECT_GE(target, lastTarget);  // forward pages never map backwards
      lastTarget = target;
    }
  }
}

TEST(VisibleTextLayout, OffsetsIgnoreLayoutOnlyDifferences) {
  const std::string x = sampleChapter();
  const auto a = build(x, 120, 100);
  const auto b = build(x, 300, 180);
  // Same chapter, same unit: the last page start of a layout is within the chapter's text either way.
  koxpath_detail::BoundedVisibleTextCounter c;
  c.write(reinterpret_cast<const uint8_t*>(x.data()), x.size());
  c.finish();
  EXPECT_LT(pageStart(a, a.pages.size() - 1), c.totalVisibleChars());
  EXPECT_LT(pageStart(b, b.pages.size() - 1), c.totalVisibleChars());
  EXPECT_EQ(a.pages.front()->visibleTextOffset, b.pages.front()->visibleTextOffset);
}

// Review 810e8e7 (below threshold): a chapter opening with a full-page image has its first text on
// page 1, at offset 0 like the image page's carried start. The text page wins the tie; a mid-
// chapter image page still loses to the text page before it.
TEST(VisibleTextPagePicker, EqualStartsPreferTheFirstPageWithText) {
  using visibletext::NO_TEXT_FLAG;
  const auto pick = [](const std::vector<uint32_t>& entries, uint32_t target) {
    visibletext::PagePicker picker(target);
    for (size_t i = 0; i < entries.size(); ++i)
      if (picker.feed(entries[i], static_cast<uint16_t>(i))) break;
    return picker.found ? static_cast<int>(picker.best) : -1;
  };
  const std::vector<uint32_t> leadingImage{0 | NO_TEXT_FLAG, 0, 40, 90};
  EXPECT_EQ(pick(leadingImage, 0), 1);
  EXPECT_EQ(pick(leadingImage, 39), 1);
  EXPECT_EQ(pick(leadingImage, 40), 2);
  const std::vector<uint32_t> midImage{0, 40, 40 | NO_TEXT_FLAG, 90};
  EXPECT_EQ(pick(midImage, 40), 1);
  EXPECT_EQ(pick(midImage, 89), 1);
  EXPECT_EQ(pick(midImage, 95), 3);
  const std::vector<uint32_t> onlyImages{0 | NO_TEXT_FLAG, 0 | NO_TEXT_FLAG};
  EXPECT_EQ(pick(onlyImages, 0), 0);
  EXPECT_EQ(pick({}, 5), -1);
}
