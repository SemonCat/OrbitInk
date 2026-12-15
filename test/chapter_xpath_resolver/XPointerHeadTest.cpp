// CREngine DOM 20260812 indexed XPointer heads (CrossPoint #4688).
#include <gtest/gtest.h>

#include <string>

#include "ChapterXPathResolverInternal.h"
#include "XPointerHead.h"

using xpointerhead::classify;
using xpointerhead::Form;
using xpointerhead::interpret;

TEST(XPointerHead, IndexedBodyStepsAreReadAsThePlainHead) {
  EXPECT_EQ(interpret("/body[1]/DocFragment[2]/body[1]/p[3]/text()[1].4"), "/body/DocFragment[2]/body/p[3]/text()[1].4");
  EXPECT_EQ(interpret("/body[1]/DocFragment[2]/body[1]"), "/body/DocFragment[2]/body");
  EXPECT_EQ(interpret("/body[1]/DocFragment[2]/body[1]/"), "/body/DocFragment[2]/body/");
  EXPECT_EQ(interpret("/body/DocFragment[7]/body[1]/div/p[1]/text().0"), "/body/DocFragment[7]/body/div/p[1]/text().0");
  EXPECT_EQ(interpret("/body[1]/DocFragment[7]/body/div[2]"), "/body/DocFragment[7]/body/div[2]");
  EXPECT_EQ(interpret("/body[1]/DocFragment[3]"), "/body/DocFragment[3]");
  EXPECT_EQ(interpret("/body[1]/DocFragment[3].0"), "/body/DocFragment[3].0");
  std::string plain;
  EXPECT_EQ(classify("/body[1]/DocFragment[2]/body[1]", plain), Form::Indexed);
  EXPECT_EQ(classify("/body/DocFragment[2]/body", plain), Form::Plain);
}

TEST(XPointerHead, OnlyTheTwoBodyStepsChangeAndPlainFormsAreUntouched) {
  // [1] on other nodes is meaningful and stays exactly as written.
  EXPECT_EQ(interpret("/body[1]/DocFragment[1]/body[1]/div[1]/section[1]/p[1]/text()[1].0"),
            "/body/DocFragment[1]/body/div[1]/section[1]/p[1]/text()[1].0");
  for (const char* p : {"/body/DocFragment[2]/body/p[3]/text()[1].4", "/body/DocFragment[2]/body",
                        "/body/DocFragment[12]", "/body/DocFragment/body/p/text().2"}) {
    EXPECT_EQ(interpret(p), p);
  }
  // A body element named inside the chapter is not the head.
  EXPECT_EQ(interpret("/body/DocFragment[2]/body/div[1]/body[1]"), "/body/DocFragment[2]/body/div[1]/body[1]");
  // Not an XPointer at all: unchanged (callers map by percentage as before).
  EXPECT_EQ(interpret("not-an-xpath"), "not-an-xpath");
  EXPECT_EQ(interpret(""), "");
  EXPECT_EQ(interpret("/bodyx/DocFragment[2]"), "/bodyx/DocFragment[2]");
}

TEST(XPointerHead, MalformedHeadsAreRejectedNotTrusted) {
  for (const char* bad : {"/body[2]/DocFragment[2]/body", "/body[1]/DocFragment[2]/body[2]/p[1]",
                          "/body[01]/DocFragment[2]/body", "/body[1]/DocFragment[02]/body", "/body[1]/DocFragment[0]",
                          "/body[1]/DocFragment[x]/body", "/body[1]/DocFragment[]/body", "/body[1]/DocFragment[2",
                          "/body[1]/DocFragment[999999]/body", "/body[1]/DocFragment[2]/bodyx", "/body[1]/Doc",
                          "/body[1]/DocFragment/body", "/body[]/DocFragment[2]/body", "/body[1"}) {
    std::string plain;
    EXPECT_EQ(classify(bad, plain), Form::Malformed) << bad;
    EXPECT_EQ(interpret(bad), "") << bad;
  }
}

TEST(XPointerHead, ResolverParsesTheIndexedFormIntoTheSameTarget) {
  koxpath_detail::ParsedXPointer a, b;
  ASSERT_TRUE(koxpath_detail::parseXPointer("/body[1]/DocFragment[2]/body[1]/p[3]/text()[1].4", a));
  ASSERT_TRUE(koxpath_detail::parseXPointer("/body/DocFragment[2]/body/p[3]/text()[1].4", b));
  EXPECT_EQ(a.docFragment, 2);
  EXPECT_EQ(a.stepCount, b.stepCount);
  EXPECT_STREQ(a.steps[0].name, "p");
  EXPECT_EQ(a.steps[0].index, 3);
  EXPECT_EQ(a.textNode, b.textNode);
  EXPECT_EQ(a.charOffset, b.charOffset);
  EXPECT_FALSE(koxpath_detail::parseXPointer("/body[2]/DocFragment[2]/body/p[3]", a));
}
