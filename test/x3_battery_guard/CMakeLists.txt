add_executable(X3BatteryGuardTest
  X3BatteryGuardTest.cpp
  ${REPO_ROOT}/lib/hal/X3Battery.cpp
  ${REPO_ROOT}/lib/hal/X3BatteryGuard.cpp)
# The gauge model from x3_gauge_capacity; the rest are battery_diagnostics stubs.
target_include_directories(X3BatteryGuardTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../x3_gauge_capacity/stubs ${CMAKE_CURRENT_SOURCE_DIR}/../battery_diagnostics/stubs
  ${REPO_ROOT}/lib/hal)
target_link_libraries(X3BatteryGuardTest PRIVATE crosspoint_test_common GTest::gtest_main)
target_compile_options(X3BatteryGuardTest PRIVATE -UNDEBUG)
target_compile_definitions(X3BatteryGuardTest PRIVATE X3_BATTERY_GUARD_HOST_TEST=1 REPO_ROOT="${REPO_ROOT}")
gtest_discover_tests(X3BatteryGuardTest)
