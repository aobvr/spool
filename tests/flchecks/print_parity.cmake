# flchecks.print_parity (PLAN T3.09): "spool_wavtool print" is the Deck's own file print, bit for bit.
#
#   cmake -DWAVTOOL=<spool_wavtool.exe> -DDECKPRINT=<spool_deckprint.exe> -DBUNDLE=<Spool Deck (dev).vst3>
#         -DWORK=<scratch dir> -P print_parity.cmake
#
# tools\fl-checks.ps1 compares the Deck's export print (the sidecar) with "FL's file resampled at the same speed with
# our reader" (PLAN T3.09 step 3), and that resample is spool_wavtool print. This test holds it to the Deck's own file
# print (DESIGN 6.8.2), run in the built Deck through the fake host by spool_deckprint: the same sources at the same
# speeds must give the same files, byte for byte (header included), and the same samples.
#
# The sources cover what the Deck decodes differently: 32-bit float (FL's export format, with content up to 23 kHz and
# no silence at the edges), 24-bit integer at 44.1 kHz, mono at 96 kHz, and a hot file for the 24-bit rule (trimmed,
# then written as float), plus --trim-db with the trim the Deck chose: as 24 bits the same file, and as 32-bit float
# (the harness's reference for a trimmed sidecar) the Deck's samples before their 24-bit rounding, within 1e-7. Byte
# for byte: 16 files; within the rounding: 2. The speeds are the harness's 140 -> 150 BPM, as
# the text spool_wavtool reports for it, and decimals that are exact in binary, so the request's text parses to the
# same double in the Deck. A build tree without the tools or the Deck skips the test (exit code 77).

foreach(var WAVTOOL DECKPRINT BUNDLE WORK)
  if(NOT ${var})
    message(FATAL_ERROR "usage: cmake -DWAVTOOL=<exe> -DDECKPRINT=<exe> -DBUNDLE=<bundle> -DWORK=<dir> -P print_parity.cmake")
  endif()
endforeach()

get_filename_component(_bundle_name "${BUNDLE}" NAME)
if(CMAKE_HOST_APPLE)
  # macOS: Contents/MacOS/<the bundle's name without .vst3> (JUCE's CFBundleExecutable).
  get_filename_component(_bundle_stem "${BUNDLE}" NAME_WLE)
  set(_module "${BUNDLE}/Contents/MacOS/${_bundle_stem}")
else()
  set(_module "${BUNDLE}/Contents/x86_64-win/${_bundle_name}")
endif()
foreach(needed "${WAVTOOL}" "${DECKPRINT}" "${_module}")
  if(NOT EXISTS "${needed}")
    message(STATUS "${needed} is not built in this tree: skipped")
    cmake_language(EXIT 77)
  endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# Runs a program; expects the exit code `expected`; leaves stdout in RUN_OUT.
function(run expected)
  execute_process(COMMAND ${ARGN}
    WORKING_DIRECTORY "${WORK}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  if(NOT rc STREQUAL "${expected}")
    message(FATAL_ERROR "${ARGN}\nexited ${rc}, expected ${expected}\n${out}\n${err}")
  endif()
  set(RUN_OUT "${out}" PARENT_SCOPE)
endfunction()

function(expect_equal what value expected)
  if(NOT value STREQUAL expected)
    message(FATAL_ERROR "${what} = '${value}', expected '${expected}'")
  endif()
  message(STATUS "${what} = ${value}")
endfunction()

# The Deck's prints of one source: spool_deckprint, then the jobs of its result file, in the request's order.
# Sets <prefix>_FILES, <prefix>_STATUS and <prefix>_TRIM (the trim in tenths of a dB) as lists.
function(deck_print prefix source project speeds format overs)
  run(0 "${DECKPRINT}" --bundle "${BUNDLE}" --source "${WORK}/${source}" --folder "${WORK}/deck" --project ${project}
        --speeds "${speeds}" --format ${format} --overs ${overs} --result "${WORK}/${project}-result.txt"
        --log-dir "${WORK}/logs")
  file(STRINGS "${WORK}/${project}-result.txt" jobs REGEX "^job\t")
  set(files "")
  set(states "")
  set(trims "")
  foreach(job IN LISTS jobs)
    string(REGEX MATCH "\tfile=([^\t]*)" _ "${job}")
    list(APPEND files "${CMAKE_MATCH_1}")
    string(REGEX MATCH "\tstatus=([^\t]*)" _ "${job}")
    list(APPEND states "${CMAKE_MATCH_1}")
    string(REGEX MATCH "\ttrimTenthsDb=([^\t]*)" _ "${job}")
    list(APPEND trims "${CMAKE_MATCH_1}")
  endforeach()
  set(${prefix}_FILES "${files}" PARENT_SCOPE)
  set(${prefix}_STATUS "${states}" PARENT_SCOPE)
  set(${prefix}_TRIM "${trims}" PARENT_SCOPE)
endfunction()

# The Deck's print and the tool's must be the same file and the same samples.
function(expect_same what deck_file tool_file)
  file(TO_CMAKE_PATH "${deck_file}" deck_file)
  if(NOT EXISTS "${deck_file}")
    message(FATAL_ERROR "${what}: the Deck's print ${deck_file} does not exist")
  endif()
  file(SHA256 "${deck_file}" deck_hash)
  file(SHA256 "${tool_file}" tool_hash)
  if(NOT deck_hash STREQUAL tool_hash)
    execute_process(COMMAND "${WAVTOOL}" diff --a "${deck_file}" --b "${tool_file}" OUTPUT_VARIABLE diff_out ERROR_VARIABLE diff_err)
    message(FATAL_ERROR "${what}: the tool's print differs from the Deck's\n  Deck: ${deck_file} (${deck_hash})\n"
                        "  tool: ${tool_file} (${tool_hash})\n${diff_out}${diff_err}")
  endif()
  run(0 "${WAVTOOL}" diff --a "${deck_file}" --b "${tool_file}")
  file(SIZE "${tool_file}" bytes)
  message(STATUS "${what}: the same ${bytes} bytes (SHA-256 ${tool_hash})")
endfunction()

# ---- the sources ----
run(0 "${WAVTOOL}" generate --out float.wav --rate 48000 --seconds 6 --channels 2 --random-partials 64 --max-hz 23000
      --noise 0.02 --format float32 --seed 11)
run(0 "${WAVTOOL}" generate --out int24.wav --rate 44100 --seconds 4 --channels 2 --random-partials 48 --format int24
      --seed 12)
run(0 "${WAVTOOL}" generate --out mono96.wav --rate 96000 --seconds 3 --channels 1 --random-partials 48 --max-hz 40000
      --format float32 --seed 13)
run(0 "${WAVTOOL}" generate --out hot.wav --rate 48000 --seconds 3 --channels 2 --sine 997:1.3 --random-partials 16
      --rms 0.1 --format float32 --seed 14)

# The harness's speed, 140 -> 150 BPM, as the text the tool reports for it.
run(0 "${WAVTOOL}" print --in float.wav --out tool-bpm.wav --from-bpm 140 --to-bpm 150 --json tool-bpm.json)
file(READ "${WORK}/tool-bpm.json" report)
string(JSON bpm_cents GET "${report}" speed cents_text)
message(STATUS "140 -> 150 BPM is ${bpm_cents} c")

# ---- 32-bit float, both directions and the ends of the range ----
set(float_speeds "${bpm_cents}" 112.5 -96.25 1200 -2400 2400)
string(REPLACE ";" "," float_list "${float_speeds}")
deck_print(FLOAT float.wav float "${float_list}" float32 trim)
list(LENGTH FLOAT_FILES count)
expect_equal("float32 source: the Deck's prints" "${count}" "6")
set(i 0)
foreach(speed IN LISTS float_speeds)
  list(GET FLOAT_STATUS ${i} status)
  expect_equal("float32 source, ${speed} c: the Deck's status" "${status}" "done")
  run(0 "${WAVTOOL}" print --in float.wav --out "tool/float-${i}.wav" --cents ${speed})
  list(GET FLOAT_FILES ${i} deck_file)
  expect_same("float32 source, ${speed} c" "${deck_file}" "${WORK}/tool/float-${i}.wav")
  math(EXPR i "${i} + 1")
endforeach()
# The BPM pair itself gives the same file as its cents text.
list(GET FLOAT_FILES 0 deck_file)
expect_same("float32 source, --from-bpm 140 --to-bpm 150" "${deck_file}" "${WORK}/tool-bpm.wav")

# ---- 24-bit integer at 44.1 kHz, and mono at 96 kHz ----
deck_print(INT24 int24.wav int24 "112.5,-96.25" float32 trim)
set(i 0)
foreach(speed 112.5 -96.25)
  run(0 "${WAVTOOL}" print --in int24.wav --out "tool/int24-${i}.wav" --cents ${speed})
  list(GET INT24_FILES ${i} deck_file)
  expect_same("int24 source at 44.1 kHz, ${speed} c" "${deck_file}" "${WORK}/tool/int24-${i}.wav")
  math(EXPR i "${i} + 1")
endforeach()
deck_print(MONO mono96.wav mono96 "-1200,700" float32 trim)
set(i 0)
foreach(speed -1200 700)
  run(0 "${WAVTOOL}" print --in mono96.wav --out "tool/mono96-${i}.wav" --cents ${speed})
  list(GET MONO_FILES ${i} deck_file)
  expect_same("mono source at 96 kHz, ${speed} c" "${deck_file}" "${WORK}/tool/mono96-${i}.wav")
  math(EXPR i "${i} + 1")
endforeach()

# ---- the 24-bit rule on a hot source: trimmed (and the same trim given), or written as float ----
deck_print(TRIM hot.wav hot-trim "112.5,-96.25" int24 trim)
set(i 0)
foreach(speed 112.5 -96.25)
  list(GET TRIM_TRIM ${i} tenths)
  if(NOT tenths GREATER 0)
    message(FATAL_ERROR "hot source, ${speed} c: the Deck did not trim (trimTenthsDb ${tenths})")
  endif()
  run(0 "${WAVTOOL}" print --in hot.wav --out "tool/hot-trim-${i}.wav" --cents ${speed} --format int24 --overs trim)
  list(GET TRIM_FILES ${i} deck_file)
  expect_same("hot source, ${speed} c, 24-bit trimmed by ${tenths} tenths of a dB" "${deck_file}" "${WORK}/tool/hot-trim-${i}.wav")
  math(EXPR whole "${tenths} / 10")
  math(EXPR tenth "${tenths} % 10")
  run(0 "${WAVTOOL}" print --in hot.wav --out "tool/hot-given-${i}.wav" --cents ${speed} --format int24 --trim-db ${whole}.${tenth})
  expect_same("hot source, ${speed} c, --trim-db ${whole}.${tenth}" "${deck_file}" "${WORK}/tool/hot-given-${i}.wav")
  # The harness's resample for a sidecar whose name states this trim: the same trim on 32-bit float output, which is
  # the Deck's 24-bit print before its rounding. They differ by at most half a 24-bit step (2^-24) plus float's own
  # rounding (2^-25 below full scale): under 1e-7.
  run(0 "${WAVTOOL}" print --in hot.wav --out "tool/hot-given-float-${i}.wav" --cents ${speed} --trim-db ${whole}.${tenth})
  file(TO_CMAKE_PATH "${deck_file}" deck_path)
  run(1 "${WAVTOOL}" diff --a "${deck_path}" --b "${WORK}/tool/hot-given-float-${i}.wav" --json "${WORK}/hot-given-float-${i}.json")
  file(READ "${WORK}/hot-given-float-${i}.json" report)
  string(JSON largest GET "${report}" max_abs_difference)
  string(JSON extra GET "${report}" length_difference)
  if(NOT largest LESS 0.0000001 OR NOT extra EQUAL 0)
    message(FATAL_ERROR "hot source, ${speed} c, --trim-db ${whole}.${tenth} as 32-bit float: ${largest} from the Deck's 24-bit "
                        "print at most (expected under 1e-7), lengths ${extra} frames apart")
  endif()
  message(STATUS "hot source, ${speed} c, --trim-db ${whole}.${tenth} as 32-bit float: within ${largest} of the Deck's 24-bit print")
  math(EXPR i "${i} + 1")
endforeach()
deck_print(OVERS hot.wav hot-float "112.5" int24 float)
run(0 "${WAVTOOL}" print --in hot.wav --out "tool/hot-float.wav" --cents 112.5 --format int24 --overs float --json hot-float.json)
file(READ "${WORK}/hot-float.json" report)
string(JSON format GET "${report}" output format)
expect_equal("hot source, overs float: the tool's format" "${format}" "float32")
list(GET OVERS_FILES 0 deck_file)
expect_same("hot source, 112.5 c, 24-bit asked, written as float" "${deck_file}" "${WORK}/tool/hot-float.wav")

message(STATUS "print parity: spool_wavtool print is the Deck's file print, byte for byte (16 files); its float trims are the Deck's 24-bit trims before rounding (2)")
