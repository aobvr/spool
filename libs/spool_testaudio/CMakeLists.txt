# spool_testaudio: the measurement code shared by the tests and the test tools (DESIGN 12.2, 13.3,
# 13.5; PLAN T1.02). WAV I/O, residuals, the 18 kHz measurement low-pass, sub-sample alignment,
# fundamental estimation, click detection and sideband measurement. Plain C++20 with no framework
# types and no dependency on spool_core; never linked into a plugin.
#
# Every .cpp and .h in this directory is part of the library and every .cpp in tests\ is part of its
# test executable: add files, not CMake lines. Include the headers as "spool_testaudio/<Name>.h".
#
#   spool_testaudio        the static library (alias spool::testaudio)
#   spool_testaudio_tests  its Catch2 tests, each registered with ctest as "testaudio.<name>" under
#                          the label "core", so tools\test.cmd dev core runs them

file(GLOB SPOOL_TESTAUDIO_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

add_library(spool_testaudio STATIC ${SPOOL_TESTAUDIO_SOURCES})
add_library(spool::testaudio ALIAS spool_testaudio)

target_include_directories(spool_testaudio PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_features(spool_testaudio PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(spool_testaudio PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
else()
  target_compile_options(spool_testaudio PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# The tests.
include(Catch)

file(GLOB SPOOL_TESTAUDIO_TEST_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h")

add_executable(spool_testaudio_tests ${SPOOL_TESTAUDIO_TEST_FILES})
target_link_libraries(spool_testaudio_tests PRIVATE spool_testaudio Catch2::Catch2WithMain)
# The file-writing tests' scratch directory (tests\TestHelpers.h), in this build tree, so running
# the test executable by hand from any directory writes nothing there.
target_compile_definitions(spool_testaudio_tests PRIVATE
  "SPOOL_TESTAUDIO_SCRATCH=\"${CMAKE_CURRENT_BINARY_DIR}/testaudio-scratch\"")
if(MSVC)
  target_compile_options(spool_testaudio_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
endif()

catch_discover_tests(spool_testaudio_tests
  TEST_PREFIX "testaudio."
  PROPERTIES LABELS core)
