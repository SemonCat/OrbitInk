# Built twice: X3 (no vector fonts) and X4C (ORBITINK_VECTOR_FONTS + BOARD_HAS_PSRAM). The X4C
# build only exercises pure code and discovery; FreeType itself is device-only.
foreach(variant X3 X4C)
  add_executable(VectorFontPolicyTest${variant}
    VectorFontPolicyTest.cpp
    ${REPO_ROOT}/lib/EpdFont/SdCardFontRegistry.cpp
    ${REPO_ROOT}/lib/EpdFont/EmbeddedFontAsset.cpp
  )
  target_include_directories(VectorFontPolicyTest${variant} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/host_stubs ${REPO_ROOT}/lib/EpdFont)
  target_link_libraries(VectorFontPolicyTest${variant} PRIVATE crosspoint_test_common GTest::gtest_main)
  gtest_discover_tests(VectorFontPolicyTest${variant} TEST_PREFIX "${variant}.")
endforeach()
target_compile_definitions(VectorFontPolicyTestX4C PRIVATE ORBITINK_VECTOR_FONTS=1 BOARD_HAS_PSRAM=1)
