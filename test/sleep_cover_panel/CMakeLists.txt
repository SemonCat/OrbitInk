# Panel-aware unfiltered EPUB sleep covers: the panel-level quantizer and Atkinson ditherer, the
# real PNG converter, and Epub's versioned, atomically written cover cache on the in-memory
# HalStorage. JPEGDEC is not a host dependency; the test records the JPEG converter's calls.
# SleepCoverFrameTest: the X3 Contrast tone and ditherer, the Contrast cover, and the X3 sleep
# frame cache (src/util/SleepCoverFrame.cpp) on the same in-memory HalStorage.
add_executable(SleepCoverPanelTest
  SleepCoverPanelTest.cpp
  SleepCoverFrameTest.cpp
  ${REPO_ROOT}/src/util/SleepCoverFrame.cpp
  ${REPO_ROOT}/lib/GfxRenderer/BitmapHelpers.cpp
  ${REPO_ROOT}/lib/PngToBmpConverter/PngToBmpConverter.cpp
  ${REPO_ROOT}/lib/FsHelpers/FsHelpers.cpp
  ${REPO_ROOT}/lib/Epub/Epub.cpp
  ${REPO_ROOT}/lib/Epub/Epub/BookMetadataCache.cpp
  ${REPO_ROOT}/lib/Epub/Epub/parsers/ContainerParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/parsers/ContentOpfParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/parsers/TocNavParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/parsers/TocNcxParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/css/CssParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/css/CssCacheLayout.cpp
  ${REPO_ROOT}/lib/ZipFile/ZipFile.cpp
  ${REPO_ROOT}/lib/miniz/src/InflateStream.cpp
  ${REPO_ROOT}/lib/miniz/src/miniz_impl.c
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
  ${REPO_ROOT}/lib/expat/xmlparse.c
  ${REPO_ROOT}/lib/expat/xmlrole.c
  ${REPO_ROOT}/lib/expat/xmltok.c
)
target_include_directories(SleepCoverPanelTest PRIVATE
  stubs
  ${REPO_ROOT}/test/performance_repair/host_stubs
  # The real Epub and FsHelpers before the epub_ports stubs of the same names.
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/Epub ${REPO_ROOT}/lib/Epub/Epub/converters
  ${REPO_ROOT}/test/epub_ports/host_stubs
  ${REPO_ROOT}/lib/JpegToBmpConverter ${REPO_ROOT}/lib/PngToBmpConverter
  ${REPO_ROOT}/lib/ZipFile ${REPO_ROOT}/lib/miniz/src
  ${REPO_ROOT}/lib/Serialization ${REPO_ROOT}/lib/Memory ${REPO_ROOT}/lib/Utf8
  ${REPO_ROOT}/lib/EpdFont ${REPO_ROOT}/lib/expat ${REPO_ROOT}/lib/XmlParserUtils
  ${REPO_ROOT}/src/util ${REPO_ROOT}/src
  # Last, after every stub: only for BitmapHelpers.h and Bitmap.h.
  ${REPO_ROOT}/lib/GfxRenderer
)
target_compile_definitions(SleepCoverPanelTest PRIVATE XML_GE=0 XML_CONTEXT_BYTES=0 REPO_ROOT="${REPO_ROOT}")
target_compile_options(SleepCoverPanelTest PRIVATE
  "$<$<COMPILE_LANGUAGE:CXX>:-include;${REPO_ROOT}/test/epub_ports/host_stubs/Arduino.h>"
  -ffunction-sections -fdata-sections)
if(APPLE)
  target_link_options(SleepCoverPanelTest PRIVATE -Wl,-dead_strip)
else()
  target_link_options(SleepCoverPanelTest PRIVATE -Wl,--gc-sections)
endif()
target_link_libraries(SleepCoverPanelTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(SleepCoverPanelTest)
