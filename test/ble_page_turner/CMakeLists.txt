# The REAL lib/BlePageTurner runtime and policy against a scripted radio (FakeRadio.cpp).
add_executable(BlePageTurnerTest
  BlePageTurnerTest.cpp
  BleSettingsRowsTest.cpp
  FakeRadio.cpp
  ${REPO_ROOT}/lib/BlePageTurner/src/Runtime.cpp
)
target_include_directories(BlePageTurnerTest PRIVATE
  ${REPO_ROOT}/lib/BlePageTurner/include
  ${REPO_ROOT}/lib/BlePageTurner/src
  ${REPO_ROOT}/src/activities/settings
)
target_compile_definitions(BlePageTurnerTest PRIVATE BLETURNER_TESTING=1)
target_link_libraries(BlePageTurnerTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(BlePageTurnerTest)
