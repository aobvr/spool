# spool_wavtool: the command-line tool over spool_testaudio (PLAN T1.02 and 2.3). It is built to
# <build>\tools\spool_wavtool.exe, the path PLAN 2.3 gives:
#
#   build\dev\tools\spool_wavtool.exe compare --ref a.wav --test b.wav --lowpass 18000 --align subsample --json out.json
#
# On macOS it is build/mac-dev/bin/spool_wavtool (SPOOL_TOOLS_OUTPUT_DIR in the top-level CMakeLists.txt).
#
# Its end-to-end test (wavtool_test.cmake) runs under ctest as "wavtool.end_to_end" with the label
# "core": it generates files with the tool, compares them, and checks the JSON report. In a build
# tree that has not built the tool it is skipped (exit code 77), not failed.
#
# "print" (PLAN T3.09) is the Deck's print of a file, made with spool_core's print code; "diff" is
# exact sample equality. tests/flchecks holds "print" to the Deck's own file print, bit for bit.

add_executable(spool_wavtool main.cpp)
# spool_core for "print": the Deck's own print code (print::Resampler, print::PrintFile), PLAN T3.09.
target_link_libraries(spool_wavtool PRIVATE spool_testaudio spool_core)
set_target_properties(spool_wavtool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SPOOL_TOOLS_OUTPUT_DIR}")
if(MSVC)
  target_compile_options(spool_wavtool PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
endif()

add_test(NAME wavtool.end_to_end
  COMMAND "${CMAKE_COMMAND}"
          "-DWAVTOOL=$<TARGET_FILE:spool_wavtool>"
          "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/wavtool-test"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/wavtool_test.cmake")
set_tests_properties(wavtool.end_to_end PROPERTIES LABELS core SKIP_RETURN_CODE 77)
