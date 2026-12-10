# plugins/probe: the logging probe of DESIGN 13.2 (PLAN T1.13), development identity only (the top
# level skips this directory for the release identity).
#
#   spool_probe_support    support/: JUCE-free code shared by both plugins and the tests: the
#                          lock-free event queue and capture FIFO, the click grid and detector, the
#                          log writer thread, the WAV writer and the Win32 helpers
#   SpoolProbeInstrument   "Spool Probe Instrument (dev)" (Sprb), a generator
#   SpoolProbeEffect       "Spool Probe Effect (dev)" (Sprf), an effect
#                          Both are built from the *.cpp and *.h in this directory, with JUCE's
#                          JucePlugin_IsSynth telling them apart, and neither links spool_core.
#   spool_probe_tests      tests/probe_tests.cpp: unit tests of spool_probe_support, ctest label "probe"
#   spool_probe_<kind>_tests
#                          tests/processor_tests.cpp, linked with each plugin's shared code: the
#                          processor driven in-process (delay, clicks, detector, capture, state,
#                          window), label "probe"
#
# More ctest tests with the label "probe":
#   probe.validator.<kind>       Steinberg's validator (-e) loads each probe and drives it through
#                                every VST3 call, logging to <build>/plugins/probe/validator-logs
#   probe.report.validator-logs  tools\probe-report.py reads those logs and checks them
#   probe.report.selftest        tools\probe-report.py's self-test on synthetic logs and WAVs, which it
#                                writes to a temporary folder inside <build>/plugins/probe/report-selftest
# Python runs with -I (isolated from the user's environment) and -B (no bytecode is written, so no
# __pycache__ appears beside the tool; -I would ignore PYTHONDONTWRITEBYTECODE).
#
# The plugins log to %LOCALAPPDATA%\Spool\probe, or to %SPOOL_PROBE_DIR% when it is set.

file(GLOB SPOOL_PROBE_SUPPORT_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/support/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/support/*.h")

add_library(spool_probe_support STATIC ${SPOOL_PROBE_SUPPORT_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/ProbeParams.h")
target_include_directories(spool_probe_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(spool_probe_support PUBLIC cxx_std_20)
target_link_libraries(spool_probe_support PUBLIC user32)
if(MSVC)
  target_compile_options(spool_probe_support PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
endif()

file(GLOB SPOOL_PROBE_PLUGIN_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

foreach(kind IN ITEMS Instrument Effect)
  spool_add_plugin(SpoolProbe${kind} KIND Probe${kind} NO_CORE)
  target_sources(SpoolProbe${kind} PRIVATE ${SPOOL_PROBE_PLUGIN_FILES})
  target_link_libraries(SpoolProbe${kind} PRIVATE spool_probe_support)
endforeach()

# Unit tests of the support code.
include(Catch)

add_executable(spool_probe_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/probe_tests.cpp")
target_link_libraries(spool_probe_tests PRIVATE spool_probe_support Catch2::Catch2WithMain)
target_compile_definitions(spool_probe_tests PRIVATE
  SPOOL_PROBE_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/probe-test-out")
if(MSVC)
  target_compile_options(spool_probe_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
endif()
catch_discover_tests(spool_probe_tests
  TEST_PREFIX "probe."
  PROPERTIES LABELS probe)

# The processor itself, driven in-process through a fake play head, once per plugin: each test
# executable links that plugin's JUCE shared code, as JUCE's own VST3 wrapper does. JUCE's include
# paths and definitions are taken from the shared-code target rather than by linking the JUCE
# modules again, which would compile their sources a second time.
foreach(kind IN ITEMS Instrument Effect)
  add_executable(spool_probe_${kind}_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/processor_tests.cpp")
  target_link_libraries(spool_probe_${kind}_tests PRIVATE SpoolProbe${kind} Catch2::Catch2WithMain)
  target_include_directories(spool_probe_${kind}_tests PRIVATE
    $<TARGET_PROPERTY:SpoolProbe${kind},INCLUDE_DIRECTORIES>)
  target_compile_definitions(spool_probe_${kind}_tests PRIVATE
    $<TARGET_PROPERTY:SpoolProbe${kind},COMPILE_DEFINITIONS>
    SPOOL_PROBE_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/probe-test-out")
  catch_discover_tests(spool_probe_${kind}_tests
    TEST_PREFIX "probe."
    PROPERTIES LABELS probe)
endforeach()

# Steinberg's validator on both probes: the one place their VST3 side runs before FL does. The
# validator comes from the pinned SDK (spool_add_vst3sdk() adds it once per build tree) and is
# built with the unit tests, so a plain build leaves the label runnable.
spool_add_vst3sdk()
set(SPOOL_PROBE_VALIDATOR_LOGS "${CMAKE_CURRENT_BINARY_DIR}/validator-logs")

if(TARGET validator)
  add_dependencies(spool_probe_tests validator)

  add_test(NAME probe.validator-logs.clean
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${SPOOL_PROBE_VALIDATOR_LOGS}")
  set_tests_properties(probe.validator-logs.clean PROPERTIES
    LABELS probe
    FIXTURES_SETUP probe_validator_clean)

  foreach(kind IN ITEMS Instrument Effect)
    get_target_property(bundle SpoolProbe${kind}_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
    add_test(NAME probe.validator.${kind}
      COMMAND $<TARGET_FILE:validator> -e "${bundle}")
    set_tests_properties(probe.validator.${kind} PROPERTIES
      LABELS probe
      ENVIRONMENT "SPOOL_PROBE_DIR=${SPOOL_PROBE_VALIDATOR_LOGS}"
      FIXTURES_REQUIRED probe_validator_clean
      FIXTURES_SETUP probe_validator_logs)
  endforeach()
endif()

find_package(Python3 3.12 COMPONENTS Interpreter)

if(Python3_Interpreter_FOUND)
  set(SPOOL_PROBE_REPORT "${PROJECT_SOURCE_DIR}/tools/probe-report.py")

  add_test(NAME probe.report.selftest
    COMMAND "${Python3_EXECUTABLE}" -I -B "${SPOOL_PROBE_REPORT}" selftest
            --dir "${CMAKE_CURRENT_BINARY_DIR}/report-selftest")
  set_tests_properties(probe.report.selftest PROPERTIES LABELS probe)

  if(TARGET validator)
    add_test(NAME probe.report.validator-logs
      COMMAND "${Python3_EXECUTABLE}" -I -B "${SPOOL_PROBE_REPORT}" check "${SPOOL_PROBE_VALIDATOR_LOGS}"
              --kinds instrument,effect
              --events construct,prepare,release,reset,nonrt,block,getState,setState,param,layout,hostName,destruct)
    set_tests_properties(probe.report.validator-logs PROPERTIES
      LABELS probe
      FIXTURES_REQUIRED probe_validator_logs)
  endif()
else()
  message(STATUS "Python 3.12 not found: the probe-report tests are not added")
endif()
