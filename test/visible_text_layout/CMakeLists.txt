# Cross-checks the two sides of the shared visible-text offset (lib/Epub/Epub/VisibleText.h):
# the REAL page builder (ChapterHtmlSlimParser + Expat + ParsedText) and the REAL bounded
# XPath tokenizer (ChapterXPathResolverInternal.h), on two different layouts of one chapter.
# Reuses epub_ports' host stubs (deterministic renderer metrics, in-memory storage).
set(EPUB_PORTS_STUBS ${CMAKE_CURRENT_SOURCE_DIR}/../epub_ports/host_stubs)
add_executable(VisibleTextLayoutTest
  VisibleTextLayoutTest.cpp
  IndentSpacingOffsetTest.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../epub_ports/HostImageStubs.cpp
  ${REPO_ROOT}/lib/Epub/Epub/parsers/ChapterHtmlSlimParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/ParsedText.cpp
  ${REPO_ROOT}/lib/Epub/Epub/htmlEntities.cpp
  ${REPO_ROOT}/lib/Epub/Epub/blocks/TextBlock.cpp
  ${REPO_ROOT}/lib/Epub/Epub/css/CssParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/css/CssCacheLayout.cpp
  ${REPO_ROOT}/lib/Epub/Epub/hyphenation/Hyphenator.cpp
  ${REPO_ROOT}/lib/Epub/Epub/hyphenation/LanguageRegistry.cpp
  ${REPO_ROOT}/lib/Epub/Epub/hyphenation/LiangHyphenation.cpp
  ${REPO_ROOT}/lib/Epub/Epub/hyphenation/HyphenationCommon.cpp
  ${REPO_ROOT}/lib/Epub/Epub/converters/ImageDimsProbe.cpp
  ${REPO_ROOT}/lib/Epub/Epub/converters/ImageToFramebufferDecoder.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
  ${REPO_ROOT}/lib/MiniBidi/minibidi.c
  ${REPO_ROOT}/lib/MiniBidi/BidiUtils.cpp
  ${REPO_ROOT}/lib/expat/xmlparse.c
  ${REPO_ROOT}/lib/expat/xmlrole.c
  ${REPO_ROOT}/lib/expat/xmltok.c
)
target_include_directories(VisibleTextLayoutTest PRIVATE ${EPUB_PORTS_STUBS}
  ${REPO_ROOT}/lib/Epub ${REPO_ROOT}/lib/EpdFont ${REPO_ROOT}/lib/Utf8 ${REPO_ROOT}/lib/KOReaderSync
  ${REPO_ROOT}/lib/MiniBidi ${REPO_ROOT}/lib/XmlParserUtils ${REPO_ROOT}/lib/expat
  ${REPO_ROOT}/lib/Memory ${REPO_ROOT}/lib/Serialization ${REPO_ROOT}/src/util)
target_compile_options(VisibleTextLayoutTest PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-include;${EPUB_PORTS_STUBS}/Arduino.h>")
target_compile_definitions(VisibleTextLayoutTest PRIVATE XML_GE=0 XML_CONTEXT_BYTES=0)
target_link_libraries(VisibleTextLayoutTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(VisibleTextLayoutTest)
