# installer.silent (installer/CMakeLists.txt): the built installer run without its window, as a script would.
#
#   cmake -D PROGRAM=<installer> -D MANIFEST=<manifest.txt> -D WORK=<folder> -D PRODUCT=<name> -P silent_run.cmake
#
# Installs into WORK/VST3/<PRODUCT> with a record file (so the real uninstall key and Apps list are never touched), checks
# every file against the manifest, installs again over it, removes it, and checks the exit codes and what is left.

foreach(var PROGRAM MANIFEST WORK PRODUCT)
  if(NOT DEFINED ${var})
    message(FATAL_ERROR "silent_run.cmake: -D ${var}=... is missing")
  endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
set(folder "${WORK}/VST3/${PRODUCT}")
set(record "${WORK}/record.json")

function(run expected)
  execute_process(COMMAND "${PROGRAM}" ${ARGN} RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 240)
  message(STATUS "${PROGRAM} ${ARGN}\n  exit ${code}: ${out}${err}")
  if(NOT code STREQUAL "${expected}")
    message(FATAL_ERROR "expected exit ${expected}, got ${code}")
  endif()
endfunction()

function(check_installed)
  file(STRINGS "${MANIFEST}" lines)
  foreach(line IN LISTS lines)
    string(REGEX MATCH "^([0-9a-f]+) ([0-9]+) (.+)$" ok "${line}")
    if(NOT ok)
      message(FATAL_ERROR "manifest line not understood: ${line}")
    endif()
    set(hash "${CMAKE_MATCH_1}")
    set(path "${CMAKE_MATCH_3}")
    if(NOT EXISTS "${folder}/${path}")
      message(FATAL_ERROR "missing after the install: ${folder}/${path}")
    endif()
    file(SHA256 "${folder}/${path}" got)
    if(NOT got STREQUAL hash)
      message(FATAL_ERROR "differs from the build: ${folder}/${path}")
    endif()
  endforeach()
  file(GLOB leftovers "${folder}/*.tmp-*" "${folder}/*.old-*")
  if(leftovers)
    message(FATAL_ERROR "left beside the bundle: ${leftovers}")
  endif()
endfunction()

run(2 --silent --dest relative/path)                      # usage errors change nothing
run(2 --dest "${folder}" --record-file "${record}")         # --record-file only with --silent
if(EXISTS "${folder}")
  message(FATAL_ERROR "a usage error made ${folder}")
endif()

run(0 --silent --dest "${folder}" --record-file "${record}")
check_installed()
if(NOT EXISTS "${record}")
  message(FATAL_ERROR "no record at ${record}")
endif()

run(0 --silent --dest "${folder}" --record-file "${record}")   # again, over itself
check_installed()

run(0 --silent --uninstall --record-file "${record}")
if(EXISTS "${folder}")
  message(FATAL_ERROR "${folder} is still there after the removal")
endif()
if(EXISTS "${record}")
  message(FATAL_ERROR "the record is still there after the removal")
endif()
message(STATUS "installer.silent: install, reinstall and remove all as expected")
