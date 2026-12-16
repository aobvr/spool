# tests/validation/check_bundle.cmake - a built VST3 bundle on macOS, checked as it leaves the build (the validator
# label's bundle.<plugin> tests):
#
#   - Contents/Resources/moduleinfo.json is there: JUCE writes it after linking;
#   - codesign --verify --strict passes, so the signature seals every file of the bundle, the manifest included
#     (cmake/SpoolPlugin.cmake signs the bundle last; tools/install-macos.sh refuses a bundle that fails this);
#   - the module exports the VST3 entry points and nothing else: GetPluginFactory, bundleEntry and bundleExit
#     (nm -gU, the defined global symbols).
#
#   cmake -Dbundle=<the .vst3 folder> -Dmodule=<its Mach-O module> -P check_bundle.cmake

foreach(_var bundle module)
  if(NOT DEFINED ${_var})
    message(FATAL_ERROR "check_bundle.cmake: -D${_var}=... is missing")
  endif()
endforeach()

set(_failures "")

if(NOT EXISTS "${bundle}/Contents/Resources/moduleinfo.json")
  list(APPEND _failures "${bundle} has no Contents/Resources/moduleinfo.json")
endif()

execute_process(COMMAND codesign --verify --strict --verbose=2 "${bundle}"
  RESULT_VARIABLE _result OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
string(STRIP "${_out}" _out)
message(STATUS "codesign --verify --strict --verbose=2:\n${_out}")
if(NOT _result EQUAL 0)
  list(APPEND _failures "the bundle's signature does not verify (codesign --verify --strict, above)")
endif()

execute_process(COMMAND nm -gU "${module}"
  RESULT_VARIABLE _result OUTPUT_VARIABLE _symbols ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
  list(APPEND _failures "nm -gU could not read ${module}: ${_error}")
else()
  # "<address> <type> <name>" per line; the name is the last field.
  string(REGEX REPLACE "\n$" "" _symbols "${_symbols}")
  string(REPLACE "\n" ";" _lines "${_symbols}")
  set(_exported "")
  foreach(_line IN LISTS _lines)
    string(REGEX REPLACE "^.* " "" _name "${_line}")
    if(NOT _name STREQUAL "")
      list(APPEND _exported "${_name}")
    endif()
  endforeach()
  list(SORT _exported)
  list(LENGTH _exported _count)
  message(STATUS "exported symbols (${_count}): ${_exported}")
  set(_expected _GetPluginFactory _bundleEntry _bundleExit)
  list(SORT _expected)
  if(NOT _exported STREQUAL _expected)
    list(APPEND _failures "the module exports ${_count} symbols; it should export only ${_expected}")
  endif()
endif()

if(_failures)
  list(JOIN _failures "\n  " _text)
  message(FATAL_ERROR "${bundle}:\n  ${_text}")
endif()
message(STATUS "${bundle}: signed and sealed, moduleinfo.json in place, exports only the VST3 entry points")
