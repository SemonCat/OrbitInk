# OrbitInk Kai from the SD card: the REAL format header, EmbeddedEpdFont.cpp, EmbeddedFontAsset.cpp
# and EmbeddedFontSdAsset.cpp over the in-memory SD stub of sdcardfont_transient_release, with
# synthetic assets from the packer core. ORBITINK_EMBEDDED_FONT_ASSET (the pinned .oief) adds the
# glyph-for-glyph check of the real font.
set(SDCF_STUBS ${CMAKE_CURRENT_SOURCE_DIR}/../sdcardfont_transient_release/host_stubs)
add_executable(EmbeddedFontSdTest
  EmbeddedFontSdTest.cpp
  ${REPO_ROOT}/lib/EpdFont/EmbeddedEpdFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EmbeddedFontAsset.cpp
  ${REPO_ROOT}/lib/EpdFont/EmbeddedFontSdAsset.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFontFamily.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_include_directories(EmbeddedFontSdTest PRIVATE
  ${SDCF_STUBS}
  ${REPO_ROOT}/lib/EpdFont
  ${REPO_ROOT}/scripts/embedded_font
  ${REPO_ROOT}/lib/Utf8
)
target_link_libraries(EmbeddedFontSdTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(EmbeddedFontSdTest)
