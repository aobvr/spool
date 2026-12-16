# tests/validation: pluginval and Steinberg's validator on this build tree's plugins (DESIGN 13.7,
# PLAN T1.12), through tools\validator.ps1 and tools\pluginval.ps1, and a self-test of the two.
#
#   validator.<plugin>   Steinberg's validator from the pinned VST3 SDK 3.8.1, with -e     label validator
#   pluginval.<plugin>   the pinned pluginval (tools\tools.lock) at strictness 10,
#                        headless (--skip-gui-tests)                                     label pluginval
#   validation.selftest  validation_selftest.ps1: the scripts' verdicts on failed runs,
#                        their runner and refusals, and both validators run end to end
#                        on a DLL that is not a VST3; pluginval.ps1 also end to end on
#                        spool_fake_pluginval, a stand-in for pluginval.exe
#                        (fake_pluginval.cpp)                                            labels validator and pluginval
#
# <plugin> is each plugin this tree builds: deck (SpoolDeck_VST3), and host (SpoolHost_VST3) once
# that target exists. A run writes into <build>/validation/<tool>-<Kind>, the scripts' default
# output folder, and the plugin's own log goes to the logs folder in it (SPOOL_LOG_DIR), never to
# %LOCALAPPDATA%\Spool.
#
# pluginval must have been fetched into .tools\pluginval first:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Fetch
# Without it the pluginval tests fail and say so. The GUI run (tools\pluginval.ps1 -WithGui) is not
# here: it opens windows on the desktop and is run by hand once per milestone (DESIGN 13.7).

if(NOT WIN32)
  # macOS: Steinberg's validator runs straight from ctest, and pluginval through tools/pluginval.sh with the pinned
  # macOS build (tools/tools-macos.lock; tools/fetch-tools.sh pluginval fetches it). Without it the pluginval tests
  # fail and say so, as on Windows. The PowerShell runners' self-test and its stand-in pluginval are Windows-only.
  # macOS also has bundle.<plugin> (label validator): the bundle's signature and exports, check_bundle.cmake.
  spool_add_vst3sdk()
  if(TARGET validator)
    add_custom_target(spool_validation_tools ALL)
    add_dependencies(spool_validation_tools validator)
  endif()
  foreach(_pair IN ITEMS "Deck;SpoolDeck_VST3" "Host;SpoolHost_VST3")
    list(GET _pair 0 _kind)
    list(GET _pair 1 _target)
    if(NOT TARGET ${_target})
      continue()
    endif()
    string(TOLOWER "${_kind}" _name)
    if(APPLE)
      # The bundle as it leaves the build: signed last, so codesign --verify --strict passes with moduleinfo.json in
      # it, and exporting only the VST3 entry points (check_bundle.cmake).
      add_test(NAME bundle.${_name}
        COMMAND "${CMAKE_COMMAND}" "-Dbundle=$<TARGET_BUNDLE_DIR:${_target}>" "-Dmodule=$<TARGET_FILE:${_target}>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/check_bundle.cmake")
      set_tests_properties(bundle.${_name} PROPERTIES LABELS validator TIMEOUT 120)
    endif()
    if(TARGET validator)
      add_test(NAME validator.${_name}
        COMMAND "$<TARGET_FILE:validator>" -e
                "$<TARGET_GENEX_EVAL:${_target},$<TARGET_PROPERTY:${_target},JUCE_PLUGIN_ARTEFACT_FILE>>")
      set_tests_properties(validator.${_name} PROPERTIES
        LABELS validator
        TIMEOUT 1200
        ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_BINARY_DIR}/validation/validator-${_kind}/logs")
    endif()
    add_test(NAME pluginval.${_name}
      COMMAND "${PROJECT_SOURCE_DIR}/tools/pluginval.sh" --build-dir "${CMAKE_BINARY_DIR}" --plugin ${_kind}
              --strictness 10 --quiet)
    set_tests_properties(pluginval.${_name} PROPERTIES
      LABELS pluginval
      TIMEOUT 2400
      ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_BINARY_DIR}/validation/pluginval-${_kind}/logs")
  endforeach()
  message(STATUS "Spool: validation.selftest (the PowerShell runners' self-test) is not added on this platform")
  return()
endif()

# The 64-bit Windows PowerShell. Build Tools' CMake and CTest are 32-bit programs, for which Windows
# redirects System32 to the 32-bit SysWOW64; a 32-bit program reaches the real System32 as Sysnative.
file(TO_CMAKE_PATH "$ENV{SystemRoot}" _spool_windows)
if(EXISTS "${_spool_windows}/Sysnative/WindowsPowerShell/v1.0/powershell.exe")
  set(_spool_validation_powershell "${_spool_windows}/Sysnative/WindowsPowerShell/v1.0/powershell.exe")
else()
  set(_spool_validation_powershell "${_spool_windows}/System32/WindowsPowerShell/v1.0/powershell.exe")
endif()
set(_spool_validation_run "${_spool_validation_powershell}" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File)

# Steinberg's validator: the SDK's target "validator" (<build>/bin/validator.exe). The fake host and
# the probe add the SDK too; this is the same one. Built with everything else, so the label runs
# after a plain build.
spool_add_vst3sdk()

# The self-test's stand-in for pluginval.exe: what tools\pluginval.ps1 starts in the self-test's
# copy of the scripts, so the script is tested end to end without pluginval or a plugin.
add_executable(spool_fake_pluginval fake_pluginval.cpp)
target_compile_features(spool_fake_pluginval PRIVATE cxx_std_20)

if(TARGET validator)
  add_custom_target(spool_validation_tools ALL)
  add_dependencies(spool_validation_tools validator spool_fake_pluginval)
endif()

# The plugins to validate: tools\common.ps1's kind name and the module target.
set(_spool_validation_plugins
  Deck SpoolDeck_VST3
  Host SpoolHost_VST3)

set(_pairs ${_spool_validation_plugins})
while(_pairs)
  list(POP_FRONT _pairs _kind _target)
  if(NOT TARGET ${_target})
    continue()
  endif()
  string(TOLOWER "${_kind}" _name)

  if(TARGET validator)
    add_test(NAME validator.${_name}
      COMMAND ${_spool_validation_run} "${PROJECT_SOURCE_DIR}/tools/validator.ps1"
              -BuildDir "${CMAKE_BINARY_DIR}" -Plugin ${_kind} -Validator "$<TARGET_FILE:validator>" -Quiet)
    set_tests_properties(validator.${_name} PROPERTIES
      LABELS validator
      TIMEOUT 1200
      ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_BINARY_DIR}/validation/validator-${_kind}/logs")
  endif()

  add_test(NAME pluginval.${_name}
    COMMAND ${_spool_validation_run} "${PROJECT_SOURCE_DIR}/tools/pluginval.ps1"
            -BuildDir "${CMAKE_BINARY_DIR}" -Plugin ${_kind} -Strictness 10 -Quiet)
  set_tests_properties(pluginval.${_name} PROPERTIES
    LABELS pluginval
    TIMEOUT 2400
    ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_BINARY_DIR}/validation/pluginval-${_kind}/logs")
endwhile()

set(_spool_selftest_args -WorkDir "${CMAKE_CURRENT_BINARY_DIR}/selftest"
                         -FakePluginval "$<TARGET_FILE:spool_fake_pluginval>")
if(TARGET validator)
  list(APPEND _spool_selftest_args -Validator "$<TARGET_FILE:validator>")
endif()
add_test(NAME validation.selftest
  COMMAND ${_spool_validation_run} "${CMAKE_CURRENT_SOURCE_DIR}/validation_selftest.ps1" ${_spool_selftest_args})
set_tests_properties(validation.selftest PROPERTIES
  LABELS "validator;pluginval"
  TIMEOUT 600)
