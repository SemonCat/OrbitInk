cmake_minimum_required(VERSION 3.16)
project(crosspoint_reader_tests C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)

FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.17.0
)

set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

add_library(crosspoint_test_common INTERFACE)
target_include_directories(crosspoint_test_common INTERFACE
  ${REPO_ROOT}
  ${REPO_ROOT}/lib
)
target_compile_options(crosspoint_test_common INTERFACE
  -Wall
  -Wextra
  -pedantic
)

enable_testing()
include(GoogleTest)
add_subdirectory(battery_diagnostics)
add_subdirectory(x3_gauge_capacity)
add_subdirectory(x3_battery_guard)

add_subdirectory(streaming_json_parser)
add_subdirectory(release_json_parser)
add_subdirectory(ota_version)
add_subdirectory(differential_rounding)
add_subdirectory(hyphenation_eval)
add_subdirectory(utf8_compose)
add_subdirectory(opds_filename)
add_subdirectory(minibidi_arabic)
add_subdirectory(combining_marks)
add_subdirectory(credential_integrity)
add_subdirectory(cjk_traditional_chinese)
add_subdirectory(bmp_coverage_index)
add_subdirectory(zh_tw_custom_profile)
add_subdirectory(zh_tw_hq_font_pixel)
add_subdirectory(queued_turns)
add_subdirectory(idle_prewarm)
add_subdirectory(kosync_status)
add_subdirectory(sdcardfont_transient_release)
add_subdirectory(sdcard_glyph_cache)
add_subdirectory(kosync_release_ordering)
add_subdirectory(chapter_xpath_resolver)
add_subdirectory(visible_text_layout)
add_subdirectory(huge_book_index)
add_subdirectory(bookorbit_ownership)
add_subdirectory(kosync_protocol)
add_subdirectory(progress_debounce)
add_subdirectory(refresh_eligibility)
add_subdirectory(quick_resume_eligibility)
add_subdirectory(image_zip_hardening)
add_subdirectory(bookorbit_stats)
add_subdirectory(bookorbit_sync)
add_subdirectory(bookorbit_migration)
add_subdirectory(bookorbit_catalog)
add_subdirectory(bookorbit_library)
add_subdirectory(kosync_docid)
add_subdirectory(progress_pull_policy)
add_subdirectory(bookorbit_bookmark_sync)
add_subdirectory(http_redirect_policy)
add_subdirectory(bookmark_file)
add_subdirectory(sync_web_settings)
add_subdirectory(reader_build_window)
add_subdirectory(text_wrap)
add_subdirectory(library_index_delta)
add_subdirectory(css_cache_layout)
add_subdirectory(css_loader_oom_guard)
add_subdirectory(idle_baseline_latch)
add_subdirectory(dashboard_home_model)
add_subdirectory(dashboard_layout)
add_subdirectory(journal_layout)
add_subdirectory(bookorbit_setup)
add_subdirectory(dictionary)

add_subdirectory(epub_ports)

add_subdirectory(progress_sync_retry)
add_subdirectory(reading_sync_mode)
add_subdirectory(progress_mapper_chapter_safe)
add_subdirectory(secure_sync_transport)
add_subdirectory(firmware_update)
add_subdirectory(crash_report)
add_subdirectory(performance_repair)
add_subdirectory(sleep_policy)
add_subdirectory(wakeup_policy)
add_subdirectory(ble_page_turner)
add_subdirectory(vector_font_policy)
add_subdirectory(embedded_font)
add_subdirectory(embedded_font_sd)
add_subdirectory(screen_change_gate)
add_subdirectory(cp21_ux)
add_subdirectory(x4c_recovery)
add_subdirectory(cover_thumbs)
add_subdirectory(sleep_cover_panel)
add_subdirectory(bookorbit_library_layout)

# CrossPoint 2.1.0 lib/ImageOps (crosspoint-reader#4575): portable kernels, the C3 build with the
# kernels off and on, and the S3 wrappers against C models of the PIE routines (host only; the
# PIE assembly itself runs on the ESP32-S3).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME ImageOps COMMAND ${CMAKE_COMMAND} -E env "CXX=${CMAKE_CXX_COMPILER}"
  "CXX_COMPILER_ARG1=${CMAKE_CXX_COMPILER_ARG1}"
  ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/image_ops/run_image_ops.py)
