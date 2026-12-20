add_executable(ReadingSyncModeTest
  ReadingSyncModeTest.cpp
  ${REPO_ROOT}/src/CrossPointState.cpp
)
target_include_directories(ReadingSyncModeTest PRIVATE
  ${REPO_ROOT}/test/progress_sync_retry/host_stubs
  ${REPO_ROOT}/test/kosync_protocol/host_stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/hal
  ${REPO_ROOT}/src/util
  ${REPO_ROOT}/lib/KOReaderSync
)
target_compile_definitions(ReadingSyncModeTest PRIVATE REPO_ROOT="${REPO_ROOT}")
target_link_libraries(ReadingSyncModeTest PRIVATE crosspoint_test_common GTest::gtest_main ArduinoJson)
gtest_discover_tests(ReadingSyncModeTest)
