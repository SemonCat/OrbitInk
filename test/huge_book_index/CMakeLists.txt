# Long-book indexing (CrossPoint #3733) and ZIP central-directory lookup (#3955), against the REAL
# BookMetadataCache.cpp and ZipFile.cpp over epub_ports' in-memory HalStorage. Synthetic stored
# ZIPs are built in the test; allocation peaks are measured with a counting operator new.
set(EPUB_PORTS_STUBS ${CMAKE_CURRENT_SOURCE_DIR}/../epub_ports/host_stubs)
set(HUGE_BOOK_SOURCES
  ${REPO_ROOT}/lib/Epub/Epub/BookMetadataCache.cpp
  ${REPO_ROOT}/lib/ZipFile/ZipFile.cpp
  ${REPO_ROOT}/lib/miniz/src/InflateStream.cpp
  ${REPO_ROOT}/lib/miniz/src/miniz_impl.c
  ${REPO_ROOT}/lib/FsHelpers/FsHelpers.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp
)
set(HUGE_BOOK_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/host_stubs ${REPO_ROOT}/lib/Epub ${REPO_ROOT}/lib/Epub/Epub ${EPUB_PORTS_STUBS} ${REPO_ROOT}/lib/ZipFile
  ${REPO_ROOT}/lib/miniz/src ${REPO_ROOT}/lib/Memory ${REPO_ROOT}/lib/Serialization ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/Utf8 ${CMAKE_CURRENT_SOURCE_DIR}/../performance_repair/host_stubs)

add_executable(HugeBookIndexTest HugeBookIndexTest.cpp ${HUGE_BOOK_SOURCES})
target_include_directories(HugeBookIndexTest PRIVATE ${HUGE_BOOK_INCLUDES})
target_compile_options(HugeBookIndexTest PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-include;${EPUB_PORTS_STUBS}/Arduino.h>")
target_link_libraries(HugeBookIndexTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(HugeBookIndexTest)

# Benchmark driver (not a ctest): same workload, prints one result line per run.
add_executable(HugeBookIndexBench HugeBookIndexBench.cpp ${HUGE_BOOK_SOURCES})
target_include_directories(HugeBookIndexBench PRIVATE ${HUGE_BOOK_INCLUDES})
target_compile_options(HugeBookIndexBench PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-include;${EPUB_PORTS_STUBS}/Arduino.h>")
target_link_libraries(HugeBookIndexBench PRIVATE crosspoint_test_common)
