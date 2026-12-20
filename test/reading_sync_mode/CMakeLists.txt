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

# The real ProgressSyncRetry.cpp (and CrossPointState.cpp) over host stores and RTC words.
add_executable(ReadingSyncRetryFlowTest
  RetryFlowTest.cpp
  ${REPO_ROOT}/src/util/ProgressSyncRetry.cpp
  ${REPO_ROOT}/src/CrossPointState.cpp
)
target_include_directories(ReadingSyncRetryFlowTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/retry_stubs
  ${REPO_ROOT}/test/kosync_protocol/host_stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/util
  ${REPO_ROOT}/lib/KOReaderSync
)
target_link_libraries(ReadingSyncRetryFlowTest PRIVATE crosspoint_test_common GTest::gtest_main ArduinoJson)
gtest_discover_tests(ReadingSyncRetryFlowTest)

# lib/hal/X4cTimerWake.cpp as the X4C image compiles it, over recorded GPIO/Wire/gauge stand-ins.
add_executable(X4cTimerWakeTest
  X4cTimerWakeTest.cpp
  ${REPO_ROOT}/lib/hal/X4cTimerWake.cpp
)
target_include_directories(X4cTimerWakeTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/x4c_stubs
  ${REPO_ROOT}/lib/hal
)
target_compile_definitions(X4cTimerWakeTest PRIVATE ORBITINK_TARGET_X4C=1)
target_link_libraries(X4cTimerWakeTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(X4cTimerWakeTest)

# The real ReadingResumeSync::run() and ProgressSyncNetwork batch over host Wi-Fi, buttons, heap.
add_executable(ResumeCompareTest
  ResumeCompareTest.cpp
  ${REPO_ROOT}/src/util/ReadingResumeSync.cpp
  ${REPO_ROOT}/src/util/ProgressSyncNetwork.cpp
)
target_include_directories(ResumeCompareTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/resume_stubs
  ${REPO_ROOT}/test/performance_repair/sync_stubs
  ${REPO_ROOT}/src/util
  ${REPO_ROOT}/lib/KOReaderSync
  ${REPO_ROOT}/lib/hal
)
target_link_libraries(ResumeCompareTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(ResumeCompareTest)
