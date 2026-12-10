# End-to-end test of spool_wavtool, run by ctest (tools/spool_wavtool/CMakeLists.txt):
#   cmake -DWAVTOOL=<spool_wavtool.exe> -DWORK=<scratch dir> -P wavtool_test.cmake
# It makes its own WAV files with "generate", runs every command on them, and checks the exit codes
# and the JSON reports.

if(NOT WAVTOOL OR NOT WORK)
  message(FATAL_ERROR "usage: cmake -DWAVTOOL=<exe> -DWORK=<dir> -P wavtool_test.cmake")
endif()

# A build tree that has not built the tool (a build of only some targets) skips this test
# instead of failing it: exit code 77 is the test's SKIP_RETURN_CODE.
if(NOT EXISTS "${WAVTOOL}")
  message(STATUS "spool_wavtool is not built in this tree (${WAVTOOL}): skipped")
  cmake_language(EXIT 77)
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# Runs the tool; expects the exit code `expected`; leaves stdout in WAVTOOL_OUT.
function(wavtool expected)
  execute_process(COMMAND "${WAVTOOL}" ${ARGN}
    WORKING_DIRECTORY "${WORK}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  if(NOT rc STREQUAL "${expected}")
    message(FATAL_ERROR "spool_wavtool ${ARGN}\nexited ${rc}, expected ${expected}\n${out}\n${err}")
  endif()
  set(WAVTOOL_OUT "${out}" PARENT_SCOPE)
endfunction()

function(read_json var file)
  if(NOT EXISTS "${WORK}/${file}")
    message(FATAL_ERROR "${file} was not written")
  endif()
  file(READ "${WORK}/${file}" text)
  set(${var} "${text}" PARENT_SCOPE)
endfunction()

# Fails unless lo < value < hi (CMake compares numbers as doubles).
function(expect_between what value lo hi)
  if(NOT (value GREATER lo AND value LESS hi))
    message(FATAL_ERROR "${what} = ${value}, expected between ${lo} and ${hi}")
  endif()
  message(STATUS "${what} = ${value} (between ${lo} and ${hi})")
endfunction()

function(expect_equal what value expected)
  if(NOT value STREQUAL expected)
    message(FATAL_ERROR "${what} = '${value}', expected '${expected}'")
  endif()
  message(STATUS "${what} = ${value}")
endfunction()

# Two stereo files of broadband material, the second 0.37 samples late.
set(material --rate 48000 --seconds 1 --channels 2 --random-partials 48 --fade 4096 --format float32 --seed 7)
wavtool(0 generate --out a.wav ${material})
wavtool(0 generate --out b.wav ${material} --delay 0.37)
file(COPY_FILE "${WORK}/a.wav" "${WORK}/a-copy.wav")

# PLAN 2.3: compare --ref a.wav --test b.wav --lowpass 18000 --align subsample --json out.json
wavtool(0 compare --ref a.wav --test b.wav --lowpass 18000 --align subsample --json out.json)
read_json(report out.json)
string(JSON lag GET "${report}" alignment lag)
expect_between("compare: alignment lag" "${lag}" 0.369999 0.370001)
string(JSON exact GET "${report}" residual exact)
expect_equal("compare: residual exact" "${exact}" "OFF")
string(JSON rms GET "${report}" residual rms_dbfs)
expect_between("compare: residual rms dBFS" "${rms}" -400 -100)
string(JSON taps GET "${report}" lowpass taps)
expect_between("compare: low-pass taps" "${taps}" 100 400)
string(JSON channels LENGTH "${report}" channels)
expect_equal("compare: channels" "${channels}" "2")
string(JSON pass GET "${report}" pass)
expect_equal("compare: pass" "${pass}" "ON")
string(JSON format GET "${report}" reference format)
expect_equal("compare: reference format" "${format}" "float32")

# Identical files: the residual is at the -inf floor, written as null.
wavtool(0 compare --ref a.wav --test a-copy.wav --lowpass 18000 --align subsample --json same.json)
read_json(same same.json)
string(JSON exact GET "${same}" residual exact)
expect_equal("identical: residual exact" "${exact}" "ON")
string(JSON type TYPE "${same}" residual rms_dbfs)
expect_equal("identical: rms_dbfs type" "${type}" "NULL")
string(JSON lag GET "${same}" alignment lag)
expect_equal("identical: lag" "${lag}" "0")

# A threshold that is not met: exit code 1 and "pass": false.
wavtool(1 compare --ref a.wav --test b.wav --max-rms-db -60 --json fail.json)
read_json(fail fail.json)
string(JSON pass GET "${fail}" pass)
expect_equal("threshold: pass" "${pass}" "OFF")

# A 440 Hz tone with a -60 dBFS click at frame 30000.
wavtool(0 generate --out tone.wav --rate 48000 --seconds 1 --sine 440:0.5 --format float32)
wavtool(0 generate --out click.wav --rate 48000 --seconds 1 --sine 440:0.5 --click 30000:-60 --format int24)
wavtool(0 fundamental tone.wav --json fundamental.json)
read_json(fundamental fundamental.json)
string(JSON hz GET "${fundamental}" hz)
expect_between("fundamental: Hz (0.01 cent = 0.00254 Hz)" "${hz}" 439.99746 440.00254)
wavtool(0 clicks click.wav --json clicks.json)
read_json(clicks clicks.json)
string(JSON count GET "${clicks}" count)
expect_equal("clicks: count" "${count}" "1")
string(JSON frame GET "${clicks}" clicks 0 frame)
expect_between("clicks: frame" "${frame}" 29998 30002)
wavtool(0 clicks tone.wav --json none.json)
read_json(none none.json)
string(JSON count GET "${none}" count)
expect_equal("clicks on a clean tone: count" "${count}" "0")

wavtool(0 info click.wav --json info.json)
read_json(info info.json)
string(JSON complete GET "${info}" file header_complete)
expect_equal("info: header complete" "${complete}" "ON")
string(JSON format GET "${info}" file format)
expect_equal("info: format" "${format}" "int24")

# Errors: a missing file and an unknown option give exit code 2.
wavtool(2 compare --ref missing.wav --test b.wav)
wavtool(2 compare --ref a.wav --test b.wav --no-such-option 1)

message(STATUS "spool_wavtool end-to-end test passed")
