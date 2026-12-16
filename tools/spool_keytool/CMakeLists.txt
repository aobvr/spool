# spool_keytool: the Deck's whole-file key analysis from the command line (PLAN T3.06), for tools\rekordbox-compare.py.
# It links the Deck's shared code, so it runs the Deck's own AnalysisService (decoders, mixdown, spool::analysis), and
# is built to <build>\tools\spool_keytool.exe:
#
#   build\dev\tools\spool_keytool.exe analyse --json keys.json a.wav b.flac
#
# On macOS it is build/mac-dev/bin/spool_keytool (SPOOL_TOOLS_OUTPUT_DIR in the top-level CMakeLists.txt).
#
# Its test, "keytool.rekordbox_compare" (label "deck"), runs rekordbox_compare_test.py: fixtures made in the build
# tree (synthetic WAVs and a rekordbox-style XML), never the user's rekordbox data. It is skipped (exit code 77) in
# a build tree that has not built the tool, and not added without Python.

if(NOT TARGET SpoolDeck)
  return()
endif()

add_executable(spool_keytool main.cpp)
target_link_libraries(spool_keytool PRIVATE SpoolDeck)
target_include_directories(spool_keytool PRIVATE
  "${CMAKE_SOURCE_DIR}/plugins/deck"
  $<TARGET_PROPERTY:SpoolDeck,INCLUDE_DIRECTORIES>)
target_compile_definitions(spool_keytool PRIVATE $<TARGET_PROPERTY:SpoolDeck,COMPILE_DEFINITIONS>)
set_target_properties(spool_keytool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SPOOL_TOOLS_OUTPUT_DIR}")
if(MSVC)
  target_compile_options(spool_keytool PRIVATE /W4 /permissive- /Zc:__cplusplus)
  target_link_options(spool_keytool PRIVATE /SUBSYSTEM:CONSOLE)
endif()

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME keytool.rekordbox_compare
    COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/rekordbox_compare_test.py"
            --keytool "$<TARGET_FILE:spool_keytool>"
            --script "${CMAKE_SOURCE_DIR}/tools/rekordbox-compare.py"
            --work "${CMAKE_CURRENT_BINARY_DIR}/rekordbox-compare-test")
  set_tests_properties(keytool.rekordbox_compare PROPERTIES LABELS deck SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
