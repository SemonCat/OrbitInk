# X4C early SD firmware recovery: the production decision header (hold detection, otadata plan,
# screen, input gate) plus source-order checks of the real boot path in src/main.cpp.
add_executable(X4cRecoveryTest X4cRecoveryTest.cpp)
target_include_directories(X4cRecoveryTest PRIVATE ${REPO_ROOT}/src)
target_link_libraries(X4cRecoveryTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_definitions(X4cRecoveryTest PRIVATE REPO_ROOT="${REPO_ROOT}")
# The one check that reads freeink-sdk-x4c is registered only when that submodule is initialized: an
# X3-only checkout may leave it uninitialized, an empty directory (docs/x4c-zh-tw-custom.md). Any
# initialized SDK, even one missing a file the check reads, registers it, so the failure shows.
file(GLOB X4C_SDK_ENTRIES "${REPO_ROOT}/freeink-sdk-x4c/*")
if(EXISTS "${REPO_ROOT}/freeink-sdk-x4c/.git" OR X4C_SDK_ENTRIES)
  set(X4C_SDK_INITIALIZED 1)
else()
  set(X4C_SDK_INITIALIZED 0)
endif()
target_compile_definitions(X4cRecoveryTest PRIVATE X4C_SDK_INITIALIZED=${X4C_SDK_INITIALIZED})
gtest_discover_tests(X4cRecoveryTest)
