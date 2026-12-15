// Regression for the plan's reproduction (/tmp/openclaw/orbitink-position.XscO/mapper.cpp):
// ProgressMapper::toSavedProgress on page 2 of 3 with no paragraph index. On 5c88962 the div/span
// chapters produced only the chapter root and the empty-<p> chapter pointed at the empty <p>.
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "ProgressMapper.h"

namespace {
constexpr char kRoot[] = "/body/DocFragment[1]/body";

SavedProgressPosition middlePage(const std::string& body) {
  const std::string x = "<html><body>" + body + "</body></html>";
  auto epub = std::make_shared<Epub>(std::vector<std::string>{x}, std::vector<size_t>{x.size()});
  return ProgressMapper::toSavedProgress(epub, CrossPointPosition{0, 1, 3});
}
}  // namespace

TEST(VisibleAnchorRegression, TwoParagraphsKeepCrossPointAnchor) {
  const auto p = middlePage("<p>春夏秋冬</p><p>東西南北</p>");
  EXPECT_NEAR(p.percentage, 0.5f, 0.0001f);
  EXPECT_EQ(p.xpath, std::string(kRoot) + "/p[1]/text()[1].4");
}

TEST(VisibleAnchorRegression, DivSpanChapterAnchorsAtTextNotChapterRoot) {
  const auto p = middlePage("<div><span>春夏秋冬</span></div><div><span>東西南北</span></div>");
  EXPECT_NEAR(p.percentage, 0.5f, 0.0001f);
  EXPECT_EQ(p.xpath, std::string(kRoot) + "/div[1]/span[1]/text()[1].4");
}

TEST(VisibleAnchorRegression, LeadingEmptyParagraphIsNotTheAnchor) {
  const auto p = middlePage("<p id='filepos1'></p><div><span>春夏秋冬</span></div><div><span>東西南北</span></div>");
  EXPECT_NEAR(p.percentage, 0.5f, 0.0001f);
  EXPECT_EQ(p.xpath, std::string(kRoot) + "/div[1]/span[1]/text()[1].4");
}

TEST(VisibleAnchorRegression, HeadingsAndListsOnlyChapterAnchorsAtText) {
  const auto p = middlePage("<h2>一二三四</h2><ul><li>五六七八</li></ul>");
  EXPECT_EQ(p.xpath, std::string(kRoot) + "/h2[1]/text()[1].4");
}

namespace {
// One chapter; device A (X3-like) and device B (X4C-like) paginate it differently.
// Visible offsets: 甲乙丙丁 0-3, \n 4, 戊己庚辛 5-8, \n 9, 壬癸子丑 10-13, \n 14, 寅卯辰巳 15-18.
const std::string kChapter =
    "<html><body><h1>甲乙丙丁</h1>\n<div><span>戊己庚辛</span></div>\n<p>壬癸子丑</p>\n<ul><li>寅卯辰巳</li></ul></body></html>";
const std::vector<uint32_t> kStartsA{0, 7, 12};           // 3 pages
const std::vector<uint32_t> kStartsB{0, 3, 6, 10, 16};    // 5 pages

std::shared_ptr<Epub> deviceBook(const std::vector<uint32_t>& starts) {
  auto epub = std::make_shared<Epub>(std::vector<std::string>{kChapter}, std::vector<size_t>{kChapter.size()});
  epub->setCachedPageCount(0, static_cast<uint16_t>(starts.size()));
  epub->setPageStarts(0, starts);
  return epub;
}

SavedProgressPosition upload(const std::shared_ptr<Epub>& epub, int page, const std::vector<uint32_t>& starts) {
  CrossPointPosition pos{0, page, static_cast<int>(starts.size())};
  pos.visibleTextOffset = starts[page];
  pos.hasVisibleTextOffset = true;
  return ProgressMapper::toSavedProgress(epub, pos);
}

int pageOn(const std::vector<uint32_t>& starts, uint32_t offset) {
  int page = 0;
  for (size_t i = 0; i < starts.size(); ++i)
    if (starts[i] <= offset) page = static_cast<int>(i);
  return page;
}
}  // namespace

TEST(VisibleAnchorCrossLayout, EveryPageStartRoundTripsBothWays) {
  GfxRenderer renderer;
  for (const auto* from : {&kStartsA, &kStartsB}) {
    const auto& to = from == &kStartsA ? kStartsB : kStartsA;
    auto source = deviceBook(*from);
    auto target = deviceBook(to);
    for (int page = 1; page < static_cast<int>(from->size()); ++page) {
      const auto saved = upload(source, page, *from);
      ASSERT_NE(saved.xpath.find("/text()["), std::string::npos) << saved.xpath;
      const auto mapped = ProgressMapper::toCrossPoint(target, saved, renderer);
      EXPECT_EQ(mapped.spineIndex, 0);
      EXPECT_EQ(mapped.totalPages, static_cast<int>(to.size()));
      ASSERT_TRUE(mapped.hasVisibleTextOffset);
      EXPECT_EQ(mapped.visibleTextOffset, (*from)[page]) << saved.xpath;  // the same code point
      EXPECT_EQ(mapped.pageNumber, pageOn(to, (*from)[page])) << saved.xpath;
    }
  }
}

TEST(VisibleAnchorCrossLayout, DeliberateRereadMapsBackwardNotToTheFurthestPage) {
  GfxRenderer renderer;
  auto a = deviceBook(kStartsA);
  auto b = deviceBook(kStartsB);
  const auto later = ProgressMapper::toCrossPoint(b, upload(a, 2, kStartsA), renderer);
  const auto reread = ProgressMapper::toCrossPoint(b, upload(a, 1, kStartsA), renderer);
  EXPECT_EQ(later.pageNumber, 3);
  EXPECT_EQ(reread.pageNumber, 2);
}

TEST(VisibleAnchorCrossLayout, PreV35CacheWithoutLutStaysInChapterAndKeepsTheOffset) {
  GfxRenderer renderer;
  auto a = deviceBook(kStartsA);
  auto old = std::make_shared<Epub>(std::vector<std::string>{kChapter}, std::vector<size_t>{kChapter.size()});
  old->setCachedPageCount(0, 4);
  const auto mapped = ProgressMapper::toCrossPoint(old, upload(a, 2, kStartsA), renderer);
  EXPECT_EQ(mapped.spineIndex, 0);
  EXPECT_EQ(mapped.totalPages, 4);
  EXPECT_GE(mapped.pageNumber, 0);
  EXPECT_LT(mapped.pageNumber, 4);
  EXPECT_TRUE(mapped.hasVisibleTextOffset);
  EXPECT_EQ(mapped.visibleTextOffset, 12u);
}
