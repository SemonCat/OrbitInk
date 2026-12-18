# Cover thumbnails: the production policy headers (thumbnail state, metadata source, picture
# source, progressive JPEG size gate) plus source checks of the Home / BookOrbit list wiring.
add_executable(CoverThumbsTest CoverThumbsTest.cpp)
target_include_directories(CoverThumbsTest PRIVATE ${REPO_ROOT}/src ${REPO_ROOT}/lib/JpegToBmpConverter)
target_link_libraries(CoverThumbsTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_definitions(CoverThumbsTest PRIVATE REPO_ROOT="${REPO_ROOT}")
gtest_discover_tests(CoverThumbsTest)
