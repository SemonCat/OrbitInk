# Account ownership of local reading events through the REAL persistence path: progress.bin via
# EpubReaderUtils/ProgressFile/ProgressRecord, and the sync state store (claims, partitions).
# Storage is epub_ports' in-memory HalStorage (with write-failure injection).
add_executable(BookOrbitOwnershipTest
  BookOrbitOwnershipTest.cpp
  OwnerStub.cpp
  ${REPO_ROOT}/src/util/BookOrbitSyncStateStore.cpp
  ${REPO_ROOT}/src/util/PageStartRecord.cpp
  ${REPO_ROOT}/lib/KOReaderSync/BookOrbitSyncState.cpp
  ${REPO_ROOT}/lib/FsHelpers/FsHelpers.cpp
)
target_include_directories(BookOrbitOwnershipTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/host_stubs
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/test/epub_ports/host_stubs
  ${REPO_ROOT}/test/performance_repair/host_stubs
  ${REPO_ROOT}/lib/FsHelpers ${REPO_ROOT}/lib/KOReaderSync ${REPO_ROOT}/src/util ${REPO_ROOT}/src)
target_link_libraries(BookOrbitOwnershipTest PRIVATE crosspoint_test_common GTest::gtest_main ArduinoJson)
gtest_discover_tests(BookOrbitOwnershipTest)
