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
