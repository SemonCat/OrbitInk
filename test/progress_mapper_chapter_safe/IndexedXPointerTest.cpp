// CrossPoint #4688: KOReader (CREngine DOM 20260812) and Kobalt send "/body[1]/DocFragment[N]/body[1]".
// Reproduces the parent probe (cp21/probe.tmp): a chapter-2 start at 1% stayed in chapter 1 on
// 1260499 while the plain form went to chapter 2.
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "ProgressMapper.h"

namespace {
const std::vector<std::string> kBook = {
    "<html><body><p>front front front front</p><p>front again</p></body></html>",
    "<html><body><div><p>alpha alpha</p><p>bravo bravo</p><p>charlie charlie</p></div></body></html>",
    "<html><body><p>delta</p></body></html>",
};
std::shared_ptr<Epub> book() { return std::make_shared<Epub>(kBook, std::vector<size_t>{900, 50, 50}); }
}  // namespace

TEST(IndexedXPointer, ChapterStartAtOnePercentGoesToTheNamedChapterLikeThePlainForm) {
  auto epub = book();
  GfxRenderer renderer;
  for (const char* xp : {"/body/DocFragment[2]/body", "/body[1]/DocFragment[2]/body[1]"}) {
    const SavedProgressPosition pos{xp, 0.01f};
    EXPECT_EQ(ProgressMapper::targetSpine(epub, pos), 1) << xp;
    EXPECT_TRUE(ProgressMapper::isChapterStart(epub, pos)) << xp;
    const auto mapped = ProgressMapper::toCrossPoint(epub, pos, renderer);
    EXPECT_EQ(mapped.spineIndex, 1) << xp;
    EXPECT_EQ(mapped.pageNumber, 0) << xp;
  }
}

TEST(IndexedXPointer, InteriorPositionMapsToTheSamePageAsThePlainForm) {
  auto epub = book();
  epub->setCachedPageCount(1, 9);
  GfxRenderer renderer;
  const auto plain = ProgressMapper::toCrossPoint(
      epub, {"/body/DocFragment[2]/body/div/p[2]/text()[1].3", 0.10f}, renderer);
  const auto indexed = ProgressMapper::toCrossPoint(
      epub, {"/body[1]/DocFragment[2]/body[1]/div[1]/p[2]/text()[1].3", 0.10f}, renderer);
  EXPECT_EQ(plain.spineIndex, 1);
  EXPECT_EQ(indexed.spineIndex, plain.spineIndex);
  EXPECT_EQ(indexed.pageNumber, plain.pageNumber);
  EXPECT_EQ(indexed.totalPages, plain.totalPages);
  EXPECT_EQ(indexed.hasParagraphIndex, plain.hasParagraphIndex);
  EXPECT_EQ(indexed.paragraphIndex, plain.paragraphIndex);
  EXPECT_FALSE(ProgressMapper::isChapterStart(epub, {"/body[1]/DocFragment[2]/body[1]/div[1]/p[2]/text()[1].3", 0.1f}));
}

TEST(IndexedXPointer, ZeroOffsetFirstElementIsAChapterStartInBothForms) {
  auto epub = book();
  for (const char* xp : {"/body/DocFragment[2]/body/div/text().0", "/body[1]/DocFragment[2]/body[1]/div[1]/text()[1].0"}) {
    EXPECT_TRUE(ProgressMapper::isChapterStart(epub, {xp, 0.5f})) << xp;
  }
}

TEST(IndexedXPointer, MalformedHeadFallsBackToPercentageInsteadOfTrustingAChapter) {
  auto epub = book();
  epub->setCachedPageCount(2, 3);
  GfxRenderer renderer;
  const SavedProgressPosition bad{"/body[2]/DocFragment[2]/body[1]", 0.99f};
  EXPECT_EQ(ProgressMapper::targetSpine(epub, bad), 2);  // by percentage, not "chapter 2"
  EXPECT_FALSE(ProgressMapper::isChapterStart(epub, bad));
  EXPECT_EQ(ProgressMapper::toCrossPoint(epub, bad, renderer).spineIndex, 2);
}

TEST(IndexedXPointer, TheCallersStringIsNotRewritten) {
  auto epub = book();
  GfxRenderer renderer;
  const SavedProgressPosition pos{"/body[1]/DocFragment[2]/body[1]", 0.01f};
  ProgressMapper::toCrossPoint(epub, pos, renderer);
  EXPECT_EQ(pos.xpath, "/body[1]/DocFragment[2]/body[1]");  // wire identity kept
}
