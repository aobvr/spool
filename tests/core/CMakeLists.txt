# Unit tests for spool_core (DESIGN 13.3), on Catch2.
#
#   *.cpp        -> spool_core_tests, every test case registered with ctest under the label "core"
#   bench_*.cpp  -> spool_core_bench, label "bench" (left out of the default test run)
#
# Add test files, not CMake lines. Both executables link spool_core, Catch2's main, spool_testaudio
# once libs/spool_testaudio exists, and libsamplerate (the reference converter, as "samplerate").

include(Catch)
spool_add_libsamplerate()

file(GLOB SPOOL_CORE_TEST_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
set(SPOOL_CORE_BENCH_FILES ${SPOOL_CORE_TEST_FILES})
list(FILTER SPOOL_CORE_TEST_FILES EXCLUDE REGEX "/bench_[^/]*\\.cpp$")
list(FILTER SPOOL_CORE_BENCH_FILES INCLUDE REGEX "/bench_[^/]*\\.cpp$")

function(spool_core_test_executable target label)
  target_link_libraries(${target} PRIVATE spool_core Catch2::Catch2WithMain samplerate)
  if(TARGET spool_testaudio)
    target_link_libraries(${target} PRIVATE spool_testaudio)
  endif()
  target_compile_definitions(${target} PRIVATE SPOOL_EXPECTED_VERSION="${PROJECT_VERSION}")
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
  endif()
  catch_discover_tests(${target}
    TEST_PREFIX "${label}."
    PROPERTIES LABELS ${label})
endfunction()

add_executable(spool_core_tests ${SPOOL_CORE_TEST_FILES})
spool_core_test_executable(spool_core_tests core)

# The benches time threads and the system with Win32 (GetThreadTimes, GetSystemTimes) and are not
# ported to macOS yet.
if(SPOOL_CORE_BENCH_FILES AND APPLE)
  message(STATUS "Spool: spool_core_bench (label bench) uses Win32 timing and is not built on macOS yet")
elseif(SPOOL_CORE_BENCH_FILES)
  add_executable(spool_core_bench ${SPOOL_CORE_BENCH_FILES})
  spool_core_test_executable(spool_core_bench bench)
endif()
