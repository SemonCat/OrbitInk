add_executable(BatteryDiagnosticsTest
  BatteryDiagnosticsTest.cpp
  ${REPO_ROOT}/lib/hal/X3Battery.cpp
  ${REPO_ROOT}/lib/hal/X3BatteryGuard.cpp
  ${REPO_ROOT}/src/util/BatteryDiagnostics.cpp)
target_include_directories(BatteryDiagnosticsTest PRIVATE
  stubs ${REPO_ROOT}/lib/hal ${REPO_ROOT}/src/util)
target_link_libraries(BatteryDiagnosticsTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_options(BatteryDiagnosticsTest PRIVATE -UNDEBUG)
gtest_discover_tests(BatteryDiagnosticsTest)
