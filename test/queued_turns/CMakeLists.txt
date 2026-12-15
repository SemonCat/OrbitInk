# CrossPoint 2.1.0 test/queued_turns (crosspoint-reader#4428), MIT License. Pure header logic.
add_executable(QueuedTurnsTest QueuedTurnsTest.cpp)
target_include_directories(QueuedTurnsTest PRIVATE ${REPO_ROOT}/src)
target_compile_definitions(QueuedTurnsTest PRIVATE REPO_ROOT="${REPO_ROOT}")
target_link_libraries(QueuedTurnsTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(QueuedTurnsTest)

add_executable(ReaderIntegrationSourceTest ReaderIntegrationSourceTest.cpp)
target_compile_definitions(ReaderIntegrationSourceTest PRIVATE REPO_ROOT="${REPO_ROOT}")
target_link_libraries(ReaderIntegrationSourceTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(ReaderIntegrationSourceTest)
