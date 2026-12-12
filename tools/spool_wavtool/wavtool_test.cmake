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

# T1.02 #1 and #2: material running through both file edges (no --fade). The 440 Hz tone again, 66
# samples late with its earlier content before the start, as a plugin with 66 samples of latency
# writes it. Its half period is 54.5 samples, so the search is centred on 66 with --expect-lag.
wavtool(0 generate --out late.wav --rate 48000 --seconds 1 --sine 440:0.5 --delay 66 --format float32)
wavtool(0 compare --ref tone.wav --test late.wav --align subsample --expect-lag 66 --max-lag 50 --json late.json)
read_json(late late.json)
string(JSON lag GET "${late}" alignment lag)
expect_equal("latency 66, centred: lag" "${lag}" "66")
string(JSON exact GET "${late}" residual exact)
expect_equal("latency 66, centred: residual exact" "${exact}" "ON")
string(JSON expected GET "${late}" alignment expected_lag)
expect_equal("latency 66, centred: expected_lag" "${expected}" "66")
# Searched around 0 instead, the tone aligns one period (109.09 samples) early.
wavtool(0 compare --ref tone.wav --test late.wav --align subsample --max-lag 86 --json early.json)
read_json(early early.json)
string(JSON lag GET "${early}" alignment lag)
expect_between("latency 66, searched around 0: lag" "${lag}" -43.2 -43.0)
# --expect-lag is the centre of a --max-lag search.
wavtool(2 compare --ref tone.wav --test late.wav --align subsample --expect-lag 66)

# A 0.37-sample shift of a 100 Hz tone through both edges: it came out 0.018 off before the fix.
wavtool(0 generate --out low.wav --rate 48000 --seconds 1 --sine 100:0.5 --format float32)
wavtool(0 generate --out low-late.wav --rate 48000 --seconds 1 --sine 100:0.5 --delay 0.37 --format float32)
wavtool(0 compare --ref low.wav --test low-late.wav --align subsample --json low.json)
read_json(low low.json)
string(JSON lag GET "${low}" alignment lag)
expect_between("100 Hz through the edges, 0.37 late: lag" "${lag}" 0.36 0.38)
expect_between("100 Hz through the edges, 0.37 late: lag (fine)" "${lag}" 0.369999 0.370001)

wavtool(0 info click.wav --json info.json)
read_json(info info.json)
string(JSON complete GET "${info}" file header_complete)
expect_equal("info: header complete" "${complete}" "ON")
string(JSON format GET "${info}" file format)
expect_equal("info: format" "${format}" "int24")

# Errors: a missing file and an unknown option give exit code 2.
wavtool(2 compare --ref missing.wav --test b.wav)
wavtool(2 compare --ref a.wav --test b.wav --no-such-option 1)

# ---- print: the Deck's print of a file (PLAN T3.09, the harness's resample) ----
# Its bit-for-bit parity with the Deck's own file print is tests/flchecks' print_parity test; here the
# command itself: lengths, the three ways to give the speed, the 24-bit rule, and the refusals.

# 1 s at 48 kHz up from 140 to 150 BPM (15/14): ceil(48000 * 14 / 15) = 44,800 frames.
wavtool(0 print --in a.wav --out up.wav --from-bpm 140 --to-bpm 150 --json up.json)
read_json(up up.json)
string(JSON frames GET "${up}" output frames)
expect_equal("print 140 -> 150: frames" "${frames}" "44800")
string(JSON expected GET "${up}" expected_frames)
expect_equal("print 140 -> 150: expected frames" "${expected}" "44800")
string(JSON ratio GET "${up}" speed ratio)
expect_between("print 140 -> 150: ratio" "${ratio}" 1.07142857142 1.07142857143)
string(JSON cents GET "${up}" speed cents)
expect_between("print 140 -> 150: cents" "${cents}" 119.4428 119.4429)
string(JSON cents_text GET "${up}" speed cents_text)
string(JSON format GET "${up}" output format)
expect_equal("print 140 -> 150: format" "${format}" "float32")
string(JSON kernel GET "${up}" kernel)
expect_equal("print: kernel" "${kernel}" "print")
wavtool(0 info up.wav --json up-info.json)
read_json(upinfo up-info.json)
string(JSON complete GET "${upinfo}" file header_complete)
expect_equal("print 140 -> 150: header complete" "${complete}" "ON")
string(JSON rate GET "${upinfo}" file sample_rate)
expect_equal("print 140 -> 150: rate" "${rate}" "48000")
string(JSON channels GET "${upinfo}" file channels)
expect_equal("print 140 -> 150: channels" "${channels}" "2")

# The same speed as cents (the text the report gives) makes the same file, byte for byte.
wavtool(0 print --in a.wav --out up-cents.wav --cents "${cents_text}")
file(SHA256 "${WORK}/up.wav" up_hash)
file(SHA256 "${WORK}/up-cents.wav" up_cents_hash)
expect_equal("print: --cents ${cents_text} gives the bytes of --from-bpm 140 --to-bpm 150" "${up_cents_hash}" "${up_hash}")

# Down from 150 to 140 (14/15): ceil(48000 * 15 / 14) = 51,429 frames; a ratio as given.
wavtool(0 print --in a.wav --out down.wav --from-bpm 150 --to-bpm 140 --json down.json)
read_json(down down.json)
string(JSON frames GET "${down}" output frames)
expect_equal("print 150 -> 140: frames" "${frames}" "51429")
wavtool(0 print --in a.wav --out ratio.wav --ratio 1.0714285714285714 --json ratio.json)
read_json(ratio_report ratio.json)
string(JSON frames GET "${ratio_report}" output frames)
expect_equal("print --ratio 15/14: frames" "${frames}" "44800")

# It resamples: a 440 Hz tone printed at 15/14 sounds at 471.428571 Hz (within 0.01 cent: 0.00272 Hz).
wavtool(0 print --in tone.wav --out tone-up.wav --from-bpm 140 --to-bpm 150)
wavtool(0 fundamental tone-up.wav --begin 4800 --end 40000 --json tone-up.json)
read_json(toneup tone-up.json)
string(JSON hz GET "${toneup}" hz)
expect_between("print 140 -> 150: 440 Hz becomes (Hz)" "${hz}" 471.42585 471.43130)

# The 24-bit rule, as the Deck's file print applies it: a hot file (peaks of 1.4) is trimmed by the
# overshoot (3.0 dB here), or written as 32-bit float with --overs float; --trim-db gives a trim as stated.
wavtool(0 generate --out hot.wav --rate 48000 --seconds 1 --channels 2 --sine 440:1.4 --format float32)
wavtool(0 print --in hot.wav --out hot-trim.wav --cents 100 --format int24 --overs trim --json hot-trim.json)
read_json(hottrim hot-trim.json)
string(JSON format GET "${hottrim}" output format)
expect_equal("print int24, trim: format" "${format}" "int24")
string(JSON tenths GET "${hottrim}" trim_tenths_db)
expect_between("print int24, trim: tenths of a dB" "${tenths}" 29 40)
string(JSON peak GET "${hottrim}" peak)
expect_between("print int24, trim: peak as written" "${peak}" 0.9 1.0)
wavtool(0 info hot-trim.wav --json hot-trim-info.json)
read_json(hottriminfo hot-trim-info.json)
string(JSON format GET "${hottriminfo}" file format)
expect_equal("print int24, trim: file format" "${format}" "int24")
wavtool(0 print --in hot.wav --out hot-float.wav --cents 100 --format int24 --overs float --json hot-float.json)
read_json(hotfloat hot-float.json)
string(JSON format GET "${hotfloat}" output format)
expect_equal("print int24, overs float: format" "${format}" "float32")
string(JSON clip GET "${hotfloat}" clip_db)
expect_between("print int24, overs float: clip dB" "${clip}" 2.0 4.0)
wavtool(0 print --in hot.wav --out hot-given.wav --cents 100 --format int24 --trim-db 3.5 --json hot-given.json)
read_json(hotgiven hot-given.json)
string(JSON tenths GET "${hotgiven}" trim_tenths_db)
expect_equal("print --trim-db 3.5: tenths" "${tenths}" "35")

# --trim-db with 32-bit float output (no --format): the harness's reference for a sidecar whose name states a
# 24-bit trim. It is the untrimmed float print (hot-float.wav, the same frames) times 10^(-35 / 200): the residual
# against it is 1 - 10^(-35 / 200) of it, -9.58624 dB. And it is the 24-bit trimmed print before that print's
# rounding: they differ by at most half a 24-bit step (2^-24) plus float's own rounding (2^-25 below full scale),
# under 1e-7.
wavtool(0 print --in hot.wav --out hot-given-float.wav --cents 100 --trim-db 3.5 --json hot-given-float.json)
read_json(hotgivenfloat hot-given-float.json)
string(JSON format GET "${hotgivenfloat}" output format)
expect_equal("print --trim-db 3.5, float32: format" "${format}" "float32")
string(JSON tenths GET "${hotgivenfloat}" trim_tenths_db)
expect_equal("print --trim-db 3.5, float32: tenths" "${tenths}" "35")
wavtool(0 compare --ref hot-float.wav --test hot-given-float.wav --align none --json hot-given-gain.json)
read_json(hotgivengain hot-given-gain.json)
string(JSON exact GET "${hotgivengain}" residual exact)
expect_equal("print --trim-db 3.5, float32: equal to the untrimmed print (it must not be)" "${exact}" "OFF")
string(JSON rms GET "${hotgivengain}" residual rms_dbr)
expect_between("print --trim-db 3.5, float32: residual against the untrimmed print (dBr)" "${rms}" -9.5872 -9.5852)
string(JSON peak GET "${hotgivengain}" residual peak_dbr)
expect_between("print --trim-db 3.5, float32: peak residual against the untrimmed print (dBr)" "${peak}" -9.5872 -9.5852)
wavtool(1 diff --a hot-given.wav --b hot-given-float.wav --json hot-given-diff.json)
read_json(hotgivendiff hot-given-diff.json)
string(JSON largest GET "${hotgivendiff}" max_abs_difference)
expect_between("print --trim-db 3.5: float32 against the 24-bit print, largest difference" "${largest}" -1 0.0000001)
string(JSON compared GET "${hotgivendiff}" compared frames)
string(JSON given_frames GET "${hotgiven}" output frames)
expect_equal("print --trim-db 3.5: float32 against the 24-bit print, frames compared" "${compared}" "${given_frames}")
string(JSON extra GET "${hotgivendiff}" length_difference)
expect_equal("print --trim-db 3.5: float32 against the 24-bit print, length difference" "${extra}" "0")

# Refusals, as the Deck's: a speed of exactly 0 c ("nothing to print at 1.00x"), beyond +/-2400 c; and
# the command's own: an output that exists (prints never overwrite), no speed or two speeds, --overs
# without --format int24. Nothing is written for any of them.
wavtool(2 print --in a.wav --out zero.wav --cents 0)
wavtool(2 print --in a.wav --out far.wav --cents 2500)
wavtool(2 print --in a.wav --out up.wav --cents 100)
file(SHA256 "${WORK}/up.wav" up_hash_after)
expect_equal("print onto an existing file: the file is unchanged" "${up_hash_after}" "${up_hash}")
wavtool(2 print --in a.wav --out none.wav)
wavtool(2 print --in a.wav --out two.wav --cents 100 --ratio 1.1)
wavtool(2 print --in a.wav --out overs.wav --cents 100 --overs trim)
foreach(refused zero.wav far.wav none.wav two.wav overs.wav)
  if(EXISTS "${WORK}/${refused}")
    message(FATAL_ERROR "a refused print wrote ${refused}")
  endif()
endforeach()

# ---- diff: exact sample equality over the frames both files have ----
wavtool(0 diff --a a.wav --b a-copy.wav --json diff-same.json)
read_json(diffsame diff-same.json)
string(JSON identical GET "${diffsame}" identical)
expect_equal("diff identical: identical" "${identical}" "ON")
string(JSON count GET "${diffsame}" differing_frames)
expect_equal("diff identical: differing frames" "${count}" "0")
string(JSON type TYPE "${diffsame}" first_differing_frame)
expect_equal("diff identical: first differing frame" "${type}" "NULL")

# One sample apart, at frame 30000: found exactly, and gone with --skip-start past it.
wavtool(0 generate --out tone-click.wav --rate 48000 --seconds 1 --sine 440:0.5 --click 30000:-60 --format float32)
wavtool(1 diff --a tone.wav --b tone-click.wav --json diff-click.json)
read_json(diffclick diff-click.json)
string(JSON identical GET "${diffclick}" identical)
expect_equal("diff click: identical" "${identical}" "OFF")
string(JSON first GET "${diffclick}" first_differing_frame)
expect_equal("diff click: first differing frame" "${first}" "30000")
string(JSON last GET "${diffclick}" last_differing_frame)
expect_equal("diff click: last differing frame" "${last}" "30000")
string(JSON count GET "${diffclick}" differing_frames)
expect_equal("diff click: differing frames" "${count}" "1")
string(JSON largest GET "${diffclick}" max_abs_difference)
expect_between("diff click: largest difference (-60 dBFS)" "${largest}" 0.00099 0.00101)
wavtool(0 diff --a tone.wav --b tone-click.wav --skip-start 30001 --json diff-skip.json)
read_json(diffskip diff-skip.json)
string(JSON begin GET "${diffskip}" compared begin)
expect_equal("diff --skip-start: compared from" "${begin}" "30001")

# Every channel is compared: in a stereo pair that differs in the right channel only (one sample at
# frame 30000), the difference is found there, and the left channel alone would call them identical.
wavtool(0 generate --out stereo.wav --rate 48000 --seconds 1 --channels 2 --sine 440:0.5 --format float32)
wavtool(0 generate --out stereo-right-click.wav --rate 48000 --seconds 1 --channels 2 --sine 440:0.5 --click 30000:-60:1 --format float32)
wavtool(1 diff --a stereo.wav --b stereo-right-click.wav --json diff-right.json)
read_json(diffright diff-right.json)
string(JSON identical GET "${diffright}" identical)
expect_equal("diff, right channel only: identical" "${identical}" "OFF")
string(JSON first GET "${diffright}" first_differing_frame)
expect_equal("diff, right channel only: first differing frame" "${first}" "30000")
string(JSON last GET "${diffright}" last_differing_frame)
expect_equal("diff, right channel only: last differing frame" "${last}" "30000")
string(JSON count GET "${diffright}" differing_frames)
expect_equal("diff, right channel only: differing frames" "${count}" "1")
string(JSON channel GET "${diffright}" max_abs_difference_channel)
expect_equal("diff, right channel only: channel of the largest difference" "${channel}" "1")
# A click channel outside the file is refused.
wavtool(2 generate --out stereo-bad-click.wav --rate 48000 --seconds 1 --channels 2 --sine 440:0.5 --click 30000:-60:2)

# Lengths may differ: the frames both have are compared, and the difference is reported.
wavtool(0 generate --out tone-long.wav --rate 48000 --frames 48066 --sine 440:0.5 --format float32)
wavtool(0 diff --a tone.wav --b tone-long.wav --json diff-long.json)
read_json(difflong diff-long.json)
string(JSON extra GET "${difflong}" length_difference)
expect_equal("diff: length difference (b - a)" "${extra}" "66")
string(JSON frames GET "${difflong}" compared frames)
expect_equal("diff: compared frames" "${frames}" "48000")

# Different rates or channel counts cannot be compared: exit code 2.
wavtool(0 generate --out tone-44k.wav --rate 44100 --seconds 1 --sine 440:0.5 --format float32)
wavtool(2 diff --a tone.wav --b tone-44k.wav)
wavtool(2 diff --a tone.wav --b a.wav)

message(STATUS "spool_wavtool end-to-end test passed")
