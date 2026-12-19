# The REAL SdCardFont.cpp with the SD/Arduino host stubs of sdcardfont_transient_release and a fake
# PSRAM allocator (SdFontPsram.h): the X4C interval allowance and the cross-page glyph cache.
set(SDCF_STUBS ${CMAKE_CURRENT_SOURCE_DIR}/../sdcardfont_transient_release/host_stubs)
add_executable(SdGlyphCacheTest
  SdGlyphCacheTest.cpp
  ${REPO_ROOT}/lib/EpdFont/SdCardFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFontFamily.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_include_directories(SdGlyphCacheTest PRIVATE
  ${SDCF_STUBS}
  ${REPO_ROOT}/lib/EpdFont
  ${REPO_ROOT}/lib/Utf8
)
target_compile_options(SdGlyphCacheTest PRIVATE -include ${SDCF_STUBS}/ArduinoStub.h)
target_link_libraries(SdGlyphCacheTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(SdGlyphCacheTest)

# The SDK's FontPsram.h and SdFontPsram.h in one translation unit, in both include orders. Needs the
# freeink-sdk-x4c submodule (skipped when it is not checked out, like the other X4C SDK checks).
set(FREEINK_FONT_INCLUDE ${REPO_ROOT}/freeink-sdk-x4c/libs/font/FreeInkFont/include)
if(EXISTS ${FREEINK_FONT_INCLUDE}/FontPsram.h)
  foreach(order SdFirst SdkFirst)
    add_executable(PsramHeadersTest${order} PsramHeadersTest.cpp)
    if(order STREQUAL "SdFirst")
      target_include_directories(PsramHeadersTest${order} PRIVATE ${REPO_ROOT}/lib/EpdFont ${FREEINK_FONT_INCLUDE})
    else()
      target_include_directories(PsramHeadersTest${order} PRIVATE ${FREEINK_FONT_INCLUDE} ${REPO_ROOT}/lib/EpdFont)
    endif()
    target_link_libraries(PsramHeadersTest${order} PRIVATE crosspoint_test_common GTest::gtest_main)
    gtest_discover_tests(PsramHeadersTest${order} TEST_PREFIX "${order}.")
  endforeach()
endif()
