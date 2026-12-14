add_executable(X3GaugeCapacityTest
  X3GaugeCapacityTest.cpp
  ${REPO_ROOT}/lib/hal/X3Battery.cpp
  ${REPO_ROOT}/lib/hal/X3BatteryGuard.cpp
  ${REPO_ROOT}/src/util/BatteryDiagnostics.cpp)
# Local stubs/Wire.h models the gauge; the rest are shared with battery_diagnostics.
target_include_directories(X3GaugeCapacityTest PRIVATE
  stubs ${CMAKE_CURRENT_SOURCE_DIR}/../battery_diagnostics/stubs ${REPO_ROOT}/lib/hal ${REPO_ROOT}/src/util)
target_link_libraries(X3GaugeCapacityTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_options(X3GaugeCapacityTest PRIVATE -UNDEBUG)
gtest_discover_tests(X3GaugeCapacityTest)
