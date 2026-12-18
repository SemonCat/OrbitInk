# CrossPoint 2.1 UX ports (UI font policy, Controls grouping, landscape side buttons, percent
# keypad, About SD space): the pure decision headers each feature is built on. Header-only: no
# renderer, no SD, no settings singleton.
add_executable(Cp21UxTest
  Cp21UxTest.cpp
)
target_include_directories(Cp21UxTest PRIVATE
  ${REPO_ROOT}/src
)
target_link_libraries(Cp21UxTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
target_compile_definitions(Cp21UxTest PRIVATE REPO_ROOT="${REPO_ROOT}")
gtest_discover_tests(Cp21UxTest)
