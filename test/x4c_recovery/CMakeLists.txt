# X4C early SD firmware recovery: the production decision header (hold detection, otadata plan,
# screen, input gate) plus source-order checks of the real boot path in src/main.cpp.
add_executable(X4cRecoveryTest X4cRecoveryTest.cpp)
target_include_directories(X4cRecoveryTest PRIVATE ${REPO_ROOT}/src)
target_link_libraries(X4cRecoveryTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_definitions(X4cRecoveryTest PRIVATE REPO_ROOT="${REPO_ROOT}")
gtest_discover_tests(X4cRecoveryTest)
