# tests/flchecks: the FL render checks harness, tools\fl-checks.ps1, and its own tests (PLAN T3.09; DESIGN 13.5).
# Nothing here runs FL: the renders are the FL session's. Label "flchecks".
#
#   spool_deckprint        the Deck's own file print outside FL, through the fake host library (deckprint.cpp).
#                          Built into <build>/tools beside spool_wavtool: fl-checks.ps1 runs it on FL's own file
#                          ("the file print of FL's own file matches it", 13.5) and print_parity uses it
#   flchecks.print_parity  spool_wavtool print (the harness's resample of FL's file) against the Deck's own file
#                          print of the same files: the same bytes (print_parity.cmake)
#   flchecks.selftest      tools\fl-checks.ps1's compare and report logic on WAV fixtures made in this build tree,
#                          with the render step replaced by a fake renderer, and its dry run and refusals
#                          (flchecks_selftest.ps1, fake-fl-render.ps1)
#
# Both tests need a development build (SPOOL_TEST_FEATURES: the Deck's SPOOL_TEST_PRINT hook). A tree that has not
# built spool_wavtool, spool_deckprint or the Deck skips them (exit code 77) instead of failing.

if(NOT TARGET spool_fakehost_lib OR NOT SPOOL_TEST_FEATURES)
  return()
endif()

add_executable(spool_deckprint deckprint.cpp)
target_link_libraries(spool_deckprint PRIVATE spool_fakehost_lib)
if(WIN32)
  target_link_libraries(spool_deckprint PRIVATE ole32)
endif()
set_target_properties(spool_deckprint PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SPOOL_TOOLS_OUTPUT_DIR}")
if(MSVC)
  target_compile_options(spool_deckprint PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
endif()

if(NOT TARGET SpoolDeck_VST3 OR NOT TARGET spool_wavtool)
  return()
endif()

set(_flchecks_bundle "$<TARGET_GENEX_EVAL:SpoolDeck_VST3,$<TARGET_PROPERTY:SpoolDeck_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>")

add_test(NAME flchecks.print_parity
  COMMAND "${CMAKE_COMMAND}"
          "-DWAVTOOL=$<TARGET_FILE:spool_wavtool>"
          "-DDECKPRINT=$<TARGET_FILE:spool_deckprint>"
          "-DBUNDLE=${_flchecks_bundle}"
          "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/print-parity"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/print_parity.cmake")
set_tests_properties(flchecks.print_parity PROPERTIES
  LABELS flchecks
  TIMEOUT 600
  SKIP_RETURN_CODE 77
  ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/logs")

# The FL render checks themselves (tools\fl-checks.ps1, FL64.exe /R) and their self-test are Windows PowerShell:
# not on macOS yet. print_parity above runs there.
if(NOT WIN32)
  message(STATUS "Spool: flchecks.selftest (tools\\fl-checks.ps1, Windows PowerShell) is not added on this platform; "
                 "the FL render checks are Windows-only for now")
  return()
endif()

# The 64-bit Windows PowerShell (Build Tools' CMake and CTest are 32-bit programs, for which System32 is SysWOW64;
# a 32-bit program reaches the real System32 as Sysnative), as tests/install does.
file(TO_CMAKE_PATH "$ENV{SystemRoot}" _flchecks_windows)
if(EXISTS "${_flchecks_windows}/Sysnative/WindowsPowerShell/v1.0/powershell.exe")
  set(_flchecks_powershell "${_flchecks_windows}/Sysnative/WindowsPowerShell/v1.0/powershell.exe")
else()
  set(_flchecks_powershell "${_flchecks_windows}/System32/WindowsPowerShell/v1.0/powershell.exe")
endif()

add_test(NAME flchecks.selftest
  COMMAND "${_flchecks_powershell}" -NoProfile -NonInteractive -ExecutionPolicy Bypass
          -File "${CMAKE_CURRENT_SOURCE_DIR}/flchecks_selftest.ps1"
          -WorkDir "${CMAKE_CURRENT_BINARY_DIR}/selftest"
          -BuildDir "${CMAKE_BINARY_DIR}"
          -DeckBundle "${_flchecks_bundle}")
set_tests_properties(flchecks.selftest PROPERTIES
  LABELS flchecks
  TIMEOUT 900
  SKIP_RETURN_CODE 77
  ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/logs")
