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

// Review 810e8e7 #1: a page that starts at the first character of a direct <body> child that is
// not p/li (a flat-div paragraph, a mid-chapter heading) is pushed as ".../div[3]/text()[1].0".
// It must map to the page showing that text, never be taken for the chapter start.
namespace {
// Offsets: 一二三四 0-3, \n 4, 五六七八 5-8, \n 9, 九十甲乙 10-13, \n 14, 小節 15-16, \n 17, 丙丁戊己 18-21.
const std::string kFlat =
    "<html><body><div>一二三四</div>\n<div>五六七八</div>\n<div>九十甲乙</div>\n<h3>小節</h3>\n"
    "<div>丙丁戊己</div></body></html>";
const std::vector<uint32_t> kFlatA{0, 10, 15};          // page 1 starts at div[3], page 2 at the h3
const std::vector<uint32_t> kFlatB{0, 5, 10, 15, 18};

std::shared_ptr<Epub> flatBook(const std::vector<uint32_t>& starts) {
  auto epub = std::make_shared<Epub>(std::vector<std::string>{kFlat}, std::vector<size_t>{kFlat.size()});
  epub->setCachedPageCount(0, static_cast<uint16_t>(starts.size()));
  epub->setPageStarts(0, starts);
  return epub;
}
}  // namespace

TEST(VisibleAnchorCrossLayout, LaterSiblingAndHeadingPageStartsAreNotChapterStarts) {
  GfxRenderer renderer;
  auto a = flatBook(kFlatA);
  auto b = flatBook(kFlatB);
  CrossPointPosition div3{0, 1, 3};
  div3.visibleTextOffset = 10;
  div3.hasVisibleTextOffset = true;
  const auto atDiv = ProgressMapper::toSavedProgress(a, div3);
  EXPECT_EQ(atDiv.xpath, std::string(kRoot) + "/div[3]/text()[1].0");
  EXPECT_FALSE(ProgressMapper::isChapterStart(b, atDiv));
  const auto mappedDiv = ProgressMapper::toCrossPoint(b, atDiv, renderer);
  EXPECT_EQ(mappedDiv.pageNumber, 2);
  EXPECT_EQ(mappedDiv.visibleTextOffset, 10u);

  CrossPointPosition heading{0, 2, 3};
  heading.visibleTextOffset = 15;
  heading.hasVisibleTextOffset = true;
  const auto atHeading = ProgressMapper::toSavedProgress(a, heading);
  EXPECT_EQ(atHeading.xpath, std::string(kRoot) + "/h3[1]/text()[1].0");
  EXPECT_FALSE(ProgressMapper::isChapterStart(b, atHeading));
  EXPECT_EQ(ProgressMapper::toCrossPoint(b, atHeading, renderer).pageNumber, 3);

  // Round trip B -> A for every page start lands on the page showing the same text.
  for (int page = 1; page < static_cast<int>(kFlatB.size()); ++page) {
    CrossPointPosition pos{0, page, static_cast<int>(kFlatB.size())};
    pos.visibleTextOffset = kFlatB[page];
    pos.hasVisibleTextOffset = true;
    const auto saved = ProgressMapper::toSavedProgress(b, pos);
    EXPECT_FALSE(ProgressMapper::isChapterStart(a, saved)) << saved.xpath;
    EXPECT_EQ(ProgressMapper::toCrossPoint(a, saved, renderer).pageNumber, pageOn(kFlatA, kFlatB[page])) << saved.xpath;
  }
}

TEST(VisibleAnchorCrossLayout, TheFirstElementsOwnStartIsStillAChapterStart) {
  auto b = flatBook(kFlatB);
  // Older CrossPoint and KOReader chapter-start forms: still chapter starts, and the first
  // child's own start resolves to offset 0.
  for (const char* xp : {"/body/DocFragment[1]/body", "/body/DocFragment[1]/body/div/text().0",
                         "/body/DocFragment[1]/body/div[1]/text()[1].0", "/body/DocFragment[1].0"}) {
    EXPECT_TRUE(ProgressMapper::isChapterStart(b, {xp, 0.0f})) << xp;
  }
  for (const char* xp : {"/body/DocFragment[1]/body/div[2]/text()[1].0", "/body/DocFragment[1]/body/div[3]/text().0",
                         "/body/DocFragment[1]/body/h3/text().0"}) {
    EXPECT_FALSE(ProgressMapper::isChapterStart(b, {xp, 0.0f})) << xp;
  }
}
