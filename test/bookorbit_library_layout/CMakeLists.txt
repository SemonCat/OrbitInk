# BookOrbit outer library geometry: the production header at the X3 (528) and X4 Classic (480)
# portrait widths, plus a source check that renderLibrary() draws from it.
add_executable(BookOrbitLibraryLayoutTest BookOrbitLibraryLayoutTest.cpp)
target_include_directories(BookOrbitLibraryLayoutTest PRIVATE ${REPO_ROOT}/src/activities/browser)
target_link_libraries(BookOrbitLibraryLayoutTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_definitions(BookOrbitLibraryLayoutTest PRIVATE REPO_ROOT="${REPO_ROOT}")
gtest_discover_tests(BookOrbitLibraryLayoutTest)
