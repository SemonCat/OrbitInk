# Render-task idle next-page preload: the pure decisions in src/activities/reader/IdlePrewarmPolicy.h
# and source contracts for its wiring (render task, render lock, cancellation, no drawing).
add_executable(IdlePrewarmTest IdlePrewarmTest.cpp)
target_include_directories(IdlePrewarmTest PRIVATE ${REPO_ROOT}/src/activities/reader ${REPO_ROOT}/lib/CustomZhTwProfile)
target_compile_definitions(IdlePrewarmTest PRIVATE REPO_ROOT="${REPO_ROOT}" CROSSFADE_CUSTOM_ZH_TW=1)
target_link_libraries(IdlePrewarmTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(IdlePrewarmTest)
