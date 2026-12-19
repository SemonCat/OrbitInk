# The REAL SdCardFont.cpp with the SD/Arduino host stubs of sdcardfont_transient_release and a fake
# PSRAM allocator (FontPsram.h): the X4C interval allowance and the cross-page glyph cache.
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
