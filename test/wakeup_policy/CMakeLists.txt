add_executable(WakeupPolicyTest WakeupPolicyTest.cpp)
target_include_directories(WakeupPolicyTest PRIVATE ${REPO_ROOT}/lib/hal)
target_link_libraries(WakeupPolicyTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(WakeupPolicyTest)
