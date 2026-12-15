// Offset <-> XPointer tests for the shared visible-text rule (lib/Epub/Epub/VisibleText.h).
// The page builder records page starts in this unit; these tests pin the tokenizer side.
#include <gtest/gtest.h>

#include <optional>
#include <string>

#include "ChapterXPathResolverInternal.h"

namespace {
using koxpath_detail::BoundedOffsetXPathResolver;
using koxpath_detail::BoundedVisibleTextCounter;
using koxpath_detail::BoundedXPathOffsetResolver;
using koxpath_detail::ParsedXPointer;

std::string wrap(const std::string& body) { return "<html><head><title>標題</title></head><body>" + body + "</body></html>"; }

template <typename T>
void feed(T& scanner, const std::string& xhtml) {
  scanner.write(reinterpret_cast<const uint8_t*>(xhtml.data()), xhtml.size());
  scanner.finish();
}

std::string xpathAt(const std::string& xhtml, uint32_t offset) {
  BoundedOffsetXPathResolver r(offset);
  feed(r, xhtml);
  return r.hasMatch() ? r.getXPath() : "";
}

std::optional<uint32_t> offsetOf(const std::string& xhtml, const std::string& xpath) {
  ParsedXPointer p;
  if (!koxpath_detail::parseXPointer(xpath, p)) return std::nullopt;
  BoundedXPathOffsetResolver r(p);
  feed(r, xhtml);
  if (!r.hasMatch()) return std::nullopt;
  return r.offset();
}

uint32_t total(const std::string& xhtml) {
  BoundedVisibleTextCounter c;
  feed(c, xhtml);
  return c.totalVisibleChars();
}

constexpr char kRoot[] = "/body/DocFragment[1]/body";
}  // namespace

// The three structures from the plan's reproduction (mapper.cpp): page 2 of 3 starts at offset 4.
TEST(VisibleOffset, PlanReproductionCasesAnchorAtRealText) {
  EXPECT_EQ(xpathAt(wrap("<p>春夏秋冬</p><p>東西南北</p>"), 4), std::string(kRoot) + "/p[2]/text()[1].0");
  EXPECT_EQ(xpathAt(wrap("<div><span>春夏秋冬</span></div><div><span>東西南北</span></div>"), 4),
            std::string(kRoot) + "/div[2]/span[1]/text()[1].0");
  EXPECT_EQ(xpathAt(wrap("<p id='filepos1'></p><div><span>春夏秋冬</span></div><div><span>東西南北</span></div>"), 2),
            std::string(kRoot) + "/div[1]/span[1]/text()[1].2");
}

TEST(VisibleOffset, NonVisibleElementsAndHeadNeverCount) {
  const std::string x = wrap("<style>p{}</style><p>ab<script>var x=1;</script>c<ruby>漢<rp>(</rp><rt>かん</rt><rp>)</rp></ruby></p>");
  EXPECT_EQ(total(x), 6u);  // a b c 漢 か ん
  EXPECT_EQ(xpathAt(x, 2), std::string(kRoot) + "/p[1]/text()[2].0");
}

TEST(VisibleOffset, EntitiesAstralAndLineEndsCountAsDecodedCodepoints) {
  EXPECT_EQ(total(wrap("<p>a&amp;b&#x20000;&#12354;&nbsp;c</p>")), 7u);
  EXPECT_EQ(total(wrap("<p>a\r\nb\rc</p>")), 5u);  // a \n b \n c
  EXPECT_EQ(total(wrap("<p>𠀀𠀁</p>")), 2u);
  EXPECT_EQ(total(wrap("<p>x&unknownent;y</p>")), 2u + 12u);
  EXPECT_EQ(total(wrap("<p>a<![CDATA[<b>]]]>z</p>")), 6u);  // a < b > ] z
  EXPECT_EQ(total(wrap("<p>1 &gt; 0 > -1</p>")), 10u);
}

TEST(VisibleOffset, WhitespaceTargetsCarryForwardToNextText) {
  const std::string x = wrap("<p>ab</p>\n  <p>cd</p>");
  // offsets: a0 b1 \n2 sp3 sp4 c5
  EXPECT_EQ(xpathAt(x, 2), std::string(kRoot) + "/p[2]/text()[1].0");
  EXPECT_EQ(xpathAt(x, 99), "");
  BoundedOffsetXPathResolver r(3);
  feed(r, x);
  EXPECT_EQ(r.anchoredOffset(), 5u);
}

TEST(VisibleOffset, EmptyParagraphAndElementOnlyPointersResolveToNextText) {
  const std::string x = wrap("<p id='a'></p><div><span>春夏</span></div>");
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]"), 0u);
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/div[1]"), 0u);
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[9]"), std::nullopt);
}

TEST(VisibleOffset, ListsHeadingsAndNestedInlineRoundTrip) {
  const std::string x = wrap(
      "<h1>第一章　開始</h1><ul><li>甲、乙</li><li>丙<em>丁</em>戊</li></ul>"
      "<blockquote><p>「你好！」<b>他說</b>。</p></blockquote><p>…最後一行。</p>");
  const uint32_t n = total(x);
  ASSERT_GT(n, 20u);
  for (uint32_t o = 0; o < n; ++o) {
    const std::string xp = xpathAt(x, o);
    ASSERT_FALSE(xp.empty()) << o;
    EXPECT_EQ(offsetOf(x, xp), o) << xp;
  }
  EXPECT_EQ(xpathAt(x, 9), std::string(kRoot) + "/ul[1]/li[2]/text()[1].0");
  EXPECT_EQ(xpathAt(x, 10), std::string(kRoot) + "/ul[1]/li[2]/em[1]/text()[1].0");
  EXPECT_EQ(xpathAt(x, 11), std::string(kRoot) + "/ul[1]/li[2]/text()[2].0");
}

// Pointers written by KOReader/BookOrbit omit [1] indices and may use other spellings.
TEST(VisibleOffset, InboundCrengineSpellingsResolve) {
  const std::string x = wrap("<div><p>abc</p><p>de<i>f</i>gh</p></div>");
  EXPECT_EQ(offsetOf(x, "/body/DocFragment[1]/body/div/p[2]/text().1"), 4u);
  EXPECT_EQ(offsetOf(x, "/body/DocFragment[1]/body/DIV/p[2]/text()[2].1"), 7u);
  EXPECT_EQ(offsetOf(x, "/body/DocFragment/body/div/p/text().2"), 2u);
  EXPECT_EQ(offsetOf(x, "/body/DocFragment[1]/body/div/p[2].1"), 4u);  // element-level offset
}

TEST(VisibleOffset, PastEndPointersClampInsideTheirTextNode) {
  const std::string x = wrap("<p>春夏秋冬</p><p>東西南北</p>");
  // CrossPoint's inclusive progress anchor names the end of p[1]: stay on 冬, not 東.
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]/text()[1].4"), 3u);
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]/text()[1].400"), 3u);
  // Missing text node: first text of the element.
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[2]/text()[5].0"), 4u);
}

TEST(VisibleOffset, MalformedOrForeignPointersAreRejected) {
  ParsedXPointer p;
  EXPECT_FALSE(koxpath_detail::parseXPointer("", p));
  EXPECT_FALSE(koxpath_detail::parseXPointer("/body/DocFragment[0]/body", p));
  EXPECT_FALSE(koxpath_detail::parseXPointer("/body/DocFragment[2]/body/p[x]", p));
  EXPECT_FALSE(koxpath_detail::parseXPointer("/body/DocFragment[2]/body/p[1]/text()[1].5junk", p));
  std::string deep = "/body/DocFragment[1]/body";
  for (int i = 0; i < koxpath_detail::MAX_XPATH_DEPTH + 1; ++i) deep += "/div";
  EXPECT_FALSE(koxpath_detail::parseXPointer(deep, p));
  ASSERT_TRUE(koxpath_detail::parseXPointer("/body/DocFragment[3]/body/p[2]/text()[1].7", p));
  EXPECT_EQ(p.docFragment, 3);
  EXPECT_EQ(p.stepCount, 1);
  EXPECT_EQ(p.textNode, 1);
  EXPECT_EQ(p.charOffset, 7u);
}

TEST(VisibleOffset, ProgressModeMatchesCrossPointForThePlanTable) {
  BoundedOffsetXPathResolver r(4, BoundedOffsetXPathResolver::Mode::Inclusive);
  feed(r, wrap("<p>春夏秋冬</p><p>東西南北</p>"));
  EXPECT_EQ(r.getXPath(), std::string(kRoot) + "/p[1]/text()[1].4");
  BoundedOffsetXPathResolver d(4, BoundedOffsetXPathResolver::Mode::Inclusive);
  feed(d, wrap("<p id='filepos1'></p><div><span>春夏秋冬</span></div><div><span>東西南北</span></div>"));
  EXPECT_EQ(d.getXPath(), std::string(kRoot) + "/div[1]/span[1]/text()[1].4");
}

// XPointers use CREngine units (BookOrbit v3.11.0 chapter-text-index.ts emitRun); page caches keep
// raw offsets. The conversion happens only at the XPointer boundary, both ways.
TEST(VisibleOffset, AsciiWhitespaceRunsFoldToOneEngineCodepoint) {
  const std::string x = wrap("<p>甲   乙丙</p>");
  EXPECT_EQ(xpathAt(x, 4), std::string(kRoot) + "/p[1]/text()[1].2");
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]/text()[1].2"), 4u);
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]/text()[1].1"), 4u);  // the folded space: next drawn char
}

TEST(VisibleOffset, WhitespaceOnlyRunsAreNotTextNodes) {
  const std::string x = wrap("<p>  <b>甲</b>乙</p>");
  EXPECT_EQ(xpathAt(x, 3), std::string(kRoot) + "/p[1]/text()[1].0");
  EXPECT_EQ(xpathAt(x, 2), std::string(kRoot) + "/p[1]/b[1]/text()[1].0");
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]/text()[1].0"), 3u);
}

TEST(VisibleOffset, LeadingSpaceCountsOnceUnicodeSpacesAndAstralCountEach) {
  const std::string x = wrap("<p>\n    甲　　乙&nbsp;𠀀丙</p>");
  // raw: \n0 sp1-4 甲5 　6 　7 乙8 nbsp9 𠀀10 丙11; engine: ws0 甲1 　2 　3 乙4 nbsp5 𠀀6 丙7
  EXPECT_EQ(xpathAt(x, 0), std::string(kRoot) + "/p[1]/text()[1].1");
  EXPECT_EQ(xpathAt(x, 8), std::string(kRoot) + "/p[1]/text()[1].4");
  EXPECT_EQ(xpathAt(x, 11), std::string(kRoot) + "/p[1]/text()[1].7");
  for (uint32_t raw : {5u, 6u, 7u, 8u, 9u, 10u, 11u}) {
    EXPECT_EQ(offsetOf(x, xpathAt(x, raw)), raw) << raw;
  }
}

TEST(VisibleOffset, CommentSplitsRunsLikeTheDom) {
  const std::string x = wrap("<p>甲<!-- note -->乙</p>");
  EXPECT_EQ(xpathAt(x, 1), std::string(kRoot) + "/p[1]/text()[2].0");
  EXPECT_EQ(offsetOf(x, std::string(kRoot) + "/p[1]/text()[2].0"), 1u);
}

TEST(VisibleOffset, IndentedMarkupRoundTripsEveryDrawnCodepoint) {
  const std::string x = wrap("\n  <div>\n    <p>第一  段\t文字</p>\n    <p>  第二<em> 段 </em>  完</p>\n  </div>\n");
  const uint32_t n = total(x);
  for (uint32_t o = 0; o < n; ++o) {
    BoundedOffsetXPathResolver r(o);
    feed(r, x);
    if (!r.hasMatch()) continue;
    EXPECT_EQ(offsetOf(x, r.getXPath()), r.anchoredOffset()) << o << " " << r.getXPath();
  }
}
