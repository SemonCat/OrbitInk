# Embedded zh-TW font ("OrbitInk Kai"): the REAL format/codec/scaler headers, EmbeddedEpdFont.cpp
# and EmbeddedFontAsset.cpp (built WITHOUT the toggle: no asset linked), plus the packer core.
# The private asset is only read when ORBITINK_EMBEDDED_FONT_ASSET is set at test time.
add_executable(EmbeddedFontTest
  EmbeddedFontTest.cpp
  ${REPO_ROOT}/lib/EpdFont/EmbeddedEpdFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EmbeddedFontAsset.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFont.cpp
  ${REPO_ROOT}/lib/EpdFont/EpdFontFamily.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_include_directories(EmbeddedFontTest PRIVATE
  ${REPO_ROOT}/test/epub_ports/host_stubs
  ${REPO_ROOT}/lib/EpdFont
  ${REPO_ROOT}/lib/EpdFont/scripts/embedded_font
  ${REPO_ROOT}/lib/Utf8
)
target_compile_definitions(EmbeddedFontTest PRIVATE REPO_ROOT="${REPO_ROOT}")
target_link_libraries(EmbeddedFontTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(EmbeddedFontTest)
