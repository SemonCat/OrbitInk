add_executable(zh_tw_hq_font_pixel_tests ZhTwHqFontPixelTest.cpp ZhTwHqFontPixelFixesTest.cpp)
target_include_directories(zh_tw_hq_font_pixel_tests PRIVATE ${REPO_ROOT}/lib/CustomZhTwProfile)
target_compile_definitions(zh_tw_hq_font_pixel_tests PRIVATE CROSSFADE_CUSTOM_ZH_TW=1 REPO_ROOT="${REPO_ROOT}")
target_link_libraries(zh_tw_hq_font_pixel_tests PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(zh_tw_hq_font_pixel_tests)

# The X4C zh-TW build's registry and reader sizes with the KaiPixel files on the card.
add_executable(KaiPixelRegistryTest
  KaiPixelRegistryTest.cpp
  KaiPixelSizesTest.cpp
  ${REPO_ROOT}/lib/EpdFont/SdCardFontRegistry.cpp
  ${REPO_ROOT}/lib/EpdFont/EmbeddedFontAsset.cpp
  ${REPO_ROOT}/src/ReaderFontSizes.cpp
)
target_include_directories(KaiPixelRegistryTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../vector_font_policy/host_stubs
  ${REPO_ROOT}/lib/EpdFont
  ${REPO_ROOT}/lib/CustomZhTwProfile
  ${REPO_ROOT}/src
)
target_compile_definitions(KaiPixelRegistryTest PRIVATE
  ORBITINK_VECTOR_FONTS=1 BOARD_HAS_PSRAM=1 CROSSFADE_CUSTOM_ZH_TW=1 ORBITINK_TARGET_X4C=1)
target_link_libraries(KaiPixelRegistryTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(KaiPixelRegistryTest)
