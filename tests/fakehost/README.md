# The fake host

A scripted, headless, raw VST3 host for Spool's plugin tests (DESIGN 13.1 and 13.4, PLAN T1.03). It is built on the Steinberg VST3 SDK 3.8.1 hosting helpers and never links JUCE: the configure stops, naming the path, if any of the three programs, or anything they link or compile in, is a JUCE target. It loads a built `.vst3` bundle the way FL does and controls every call:

- the `ProcessContext` and its flags;
- block sizes, including 0 and 1, and the flush calls;
- the thread that makes each lifecycle and state call.

## The programs

The scenarios are Catch2 test cases. One program is built under three names:

| Program | Use |
|---|---|
| `spool_fakehost.exe` | Runs by hand: `spool_fakehost --plugin <bundle> --scenario <name> [--out <dir>]` |
| `FLFakeHost.exe` | The same program under a name that starts with "FL". A JUCE plugin then takes its FL Studio code paths. The scenario `smoke.fl paths` shows that it does |
| `spool_fakehost_tests.exe` | The same program again, registered with ctest |

The fake host's own options are listed below. Everything else goes to Catch2 (`-s`, `--reporter`, a test name or a `[tag]`):

- `--plugin <bundle>`: the bundle under test, for every name a scenario asks for.
- `--bundle <name>=<bundle>`: one named bundle.
- `--scenario <name>`: run this scenario (a test name, a wildcard or a tag expression).
- `--out <dir>`: with `--scenario`, where scenarios write their files. Without `--scenario`, `--out` is Catch2's report file, which ctest's test discovery needs.
- `--out-dir <dir>`: the same as `--out`, with or without `--scenario`.
- `--list`: list the scenarios and their tags.

```
build\dev\tests\fakehost\spool_fakehost.exe --plugin "build\dev\plugins\deck\SpoolDeck_artefacts\RelWithDebInfo\VST3\Spool Deck (dev).vst3" --scenario smoke --out build\dev\fakehost-out
build\dev\tests\fakehost\FLFakeHost.exe --plugin "<the same bundle>" --scenario "[fakehost-deck]"
```

A scenario asks for a bundle by name (`scenario::requireBundle("deck")`). The name is resolved in this order:

1. `--bundle deck=...`
2. `--plugin`
3. the environment variable `SPOOL_FAKEHOST_DECK`
4. this build tree's own bundle

The defaults come from `SPOOL_FAKEHOST_BUNDLES` in `CMakeLists.txt`, which holds `deck` (SpoolDeck_VST3) and `host` (SpoolHost_VST3, once it exists). Add a pair there when a scenario needs a new plugin or fixture. A pair whose target does not exist is skipped.

A bundle folder counts only with its module binary in it, `<bundle>\Contents\x86_64-win\<bundle file name>`, which is what the SDK loads (a module file on its own is accepted too). JUCE's configure makes the bundle folder long before a build puts the module there, so in a tree that has not built the plugin the scenario fails at `requireBundle` with the missing path and the hint, instead of at `load()` with a bare `false`.

**Logs.** The development plugins log to `SPOOL_LOG_DIR`, else to `%LOCALAPPDATA%\Spool\logs` (plugins/common/Log.h). Before any scenario runs, the program sets `SPOOL_LOG_DIR` to `<out>\logs` when it is unset or empty, and makes a relative value absolute, since the plugins ignore a relative folder. `<out>` is `--out` (with `--scenario`) or `--out-dir`, made absolute, else `<build>\tests\fakehost\out`. An absolute value is kept: ctest sets its own, `<build>\tests\fakehost\logs`. So a run by hand keeps the logs in its output folder, never in `%LOCALAPPDATA%`.

Building any of the three programs also builds Steinberg's `validator.exe` from the same SDK build, into `<build>\bin`.

## ctest

`spool_fakehost_tests.exe` is registered as `fakehost.<test name>`. `FLFakeHost.exe` is registered as `flfakehost.<test name>`, for every test that is not a self-test, so each scenario also runs under the FL name. The labels are the Catch2 tags:

| Tag | Label | What |
|---|---|---|
| `[fakehost-deck]` | `fakehost-deck` | Deck scenarios (13.4, Spool Deck), and the smoke scenarios |
| `[fakehost-host]` | `fakehost-host` | Host scenarios (13.4, Spool Host) |
| `[fakehost-stress]` | `fakehost-stress` | Long runs, such as the 10^8-iteration gate stress of 13.4 h. `tools\test.cmd`'s default run leaves them out |
| `[fakehost-self]` | `fakehost-self` | The harness's own tests, against an in-process plugin. No bundle is needed |

To run them:

- `cmd /c tools\test.cmd dev fakehost-deck`
- or `ctest --test-dir build\<dir> -L fakehost` for every fake-host label.

In a build tree that has not built the Deck (the lanes), point a scenario at a bundle with `SPOOL_FAKEHOST_DECK=<bundle>`.

## Writing a scenario

Add a `.cpp` file to `scenarios\`. Do not add CMake lines: the directory is globbed. Give the test case a tag from the table above. Keep commas and square brackets out of the name, because ctest passes the name to Catch2 as a test spec. Use the 13.4 numbering, for example `deck.3` or `host.h`.

```cpp
#include "Scenario.h"

#include <catch2/catch_test_macros.hpp>

using namespace spool::fakehost;

TEST_CASE("deck.example", "[fakehost-deck]")
{
    FakeHost host({.readBackAfterValuesChanged = true});      // ParamRecorder in Live's model
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Setup setup{.sampleRate = 48000.0, .maxBlock = 512};
    REQUIRE(host.prepare(setup));
    host.params().clear();  // load() has already made a values-changed notice and a read-back

    const auto transport = Transport(setup.sampleRate).tempo(150.0).loop(0.0, 16.0).play();
    const auto blocks = BlockPlan::flLike(transport, 10 * 48000).withRandomSplits(0.25, 7).flushEvery(64);
    const auto threads = ThreadPlan().getState(100, CallThread::worker(0)).repeatedUntil(900)
                                     .setState(1000, CallThread::message()).waited();
    const auto run = host.run({.transport = &transport, .blocks = blocks, .threads = threads,
                               .input = InputSource::sine(440.0, 0.5)});
    INFO(host.report());
    CHECK(run.ok());
    CHECK(run.scheduled[0].overlappedProcess);
    CHECK(host.params().offMessageThread() == 0);
    CHECK(host.juceAssertions() == 0);
    host.unload();
    CHECK(host.errors().empty());
}
```

`scenarios\smoke.cpp` is the working template. `smoke.threads` there uses all four builders in under 30 lines.

Clear the ParamRecorder (`host.params().clear()`) after `load()` and `prepare()` when a scenario checks what a run made the controller do. `load()` gives the controller the component's state, and a JUCE controller answers that with `restartComponent(kParamValuesChanged)`, followed by Live's read-back when that model is on. Left in the recorder, these satisfy `restarts(...) >= 1` and `!readBacks().empty()` whatever the run does.

`INFO(host.report())` makes a failure print every call, error, debug line and parameter event. `scenario::saveOutput(run, rate, file)` and `scenario::saveReport(host, file)` write the output WAV and the report into `scenario::outputDir("<name>")`, which is `<out>\<program>\<name>`.

## The pieces

### FakeHost

**`load(bundle)`** does these steps:

1. Loads the bundle with `VST3::Hosting::Module`.
2. Creates the first audio module class through the factory, giving it the host context (`IHostApplication`, which also makes `IMessage`s).
3. Initialises the component and the controller.
4. Connects them through `ConnectionProxy` objects, which drop messages sent off the message thread.
5. Installs the ParamRecorder.
6. Gives the controller the component's state.

**`attach(component, controller)`** does the same for objects made in-process. The self-tests use it.

**Lifecycle calls:**

- `configureBuses(setup)`: stereo or mono on the main buses, and activates the first event input.
- `setupProcessing(setup)`.
- `setActive(bool)`.
- `setProcessing(bool)`.
- `prepare(setup)`: all four in that order.
- `release()`.
- `unload()`.

**State:** `getState()` and `setState(state)` move both the component's and the controller's streams. JUCE controllers write no stream of their own.

Every call is recorded in `calls()` with its thread, its result, and whether a `process()` call ran at the same time. A result a host would not accept is added to `errors()`.

`run()` adds these to `errors()` as well:

- a failed `process()` (any call kind);
- a non-finite output sample on the main output bus (`RunResult::nonFiniteSamples` counts them);
- a block larger than `maxSamplesPerBlock`. The call is still made.

Each of these detectors has a self-test in which the mock plugin misbehaves once and the run must report exactly one error.

**Debug output.** `debugOutput()` holds this process's `OutputDebugString` lines, captured in-process by a vectored exception handler. The system-wide DBWIN buffer is not used, so no other process (FL included) is touched. Dev builds log JUCE's assertions this way (`JUCE_LOG_ASSERTIONS=1`), and `juceAssertions()` counts them. A plugin that installs its own JUCE logger (T1.09's file logger) must also pass the lines to `Logger::outputDebugString` for the fake host to see them.

**Message thread.** A FakeHost belongs to the thread that made it, its message thread. `run()` must be called there. While a run is going, that thread pumps window messages, so a JUCE plugin's timers and asynchronous updates are delivered. `idle(ms)` pumps for a while outside a run.

**Watchdog.** A call that has not returned after `HostOptions::hangTimeout` (60 s by default) ends the process with exit code 3, after printing every call still in flight. A deadlock therefore fails its test instead of hanging ctest. Set `hangTimeout` to 0 to debug a scenario in a debugger.

### Transport

The timeline is the run's sample count: sample 0 is the first sample the host processes.

- **Tempo:** `tempo(bpm)`, `tempoStep(at, bpm)` and `tempoRamp(from, to, bpm)` (linear in samples). Give them in time order.
- **Position:** while playing, the position advances by tempo(n) / 60 / sampleRate quarter notes at sample n. This is the DSP review's model of FL. It is computed in closed form from the last jump, so it never drifts.
- **Play state:** `play(at)`, `stop(at)`, `seek(at, ppq)` and `startAt(ppq)`.
- **Loop:** `loop(start, end, LoopReport)`. The position wraps when it reaches `end` from below. The range is reported always, after the first wrap (FL's "send loop position"), or never (FL's pattern mode).
- **Reporting:**
  - `timeSignature(n, d)`;
  - `quantisePpq(96)` (PPQ rounded down to ticks);
  - `clearFlags(mask)` and `addFlags(mask)` on `ProcessContext::state`;
  - `continuousTimeZero()` (FL's `continousTimeSamples` of 0).

A block reports the state at its first sample. `projectTimeSamples` is derived from the PPQ and the tempo, so it jumps when the tempo changes, as Live's does. `Run::transport = nullptr` passes no `ProcessContext` at all.

### BlockPlan

**Plans:**

- `fixed(total, n)`;
- `flLike(transport, total, ticksPerBeat = 96, bufferSize = 512, splitAtJumps = true, from = 0)`;
- `random(total, min, max, seed)`;
- `singleSamples(total)`;
- `fromSizes(sizes)`.

**Changes:**

- `withRandomSplits(p, seed)`;
- `splitAt(positions)`;
- `flushEvery(n, kind)`;
- `insert(index, call)`;
- `repeat(times)`.

**Call kinds:**

| Kind | `numSamples` | Audio buses | Host time advances |
|---|---|---|---|
| `Audio` | > 0 | all | yes |
| `Flush` | 0 | none | no |
| `EmptyWithBuses` | 0 | all | no |
| `NoBuses` | > 0 | none | no |

`NoBuses` is the call reported from Live (DESIGN 10.2).

FL-like edges fall on the first sample whose position has reached a tick, and on every buffer edge of the timeline. spool_testaudio's `flLikeBlocks()` (the review's floating-point model, used by the core tests) agrees, except where a tick falls exactly on a sample: there it puts the edge one sample later. That happens 13 times in the review's 851-block ramp.

### ThreadPlan

**Where `process()` runs:**

- `processOnAudioThread()` (the default);
- `processOnMessageThread()`, as in an offline render on FL's main thread;
- `processOnRotatingThreads(k)`: successive calls from k threads in turn, never two at once, as FL's multithreaded mixer does.

**Scheduled calls:**

- `getState`, `setState`, `setupProcessing`, `setActive`, `setProcessing`, or `call(label, fn)` for anything else;
- each made just before a given call of the BlockPlan (its index), on `CallThread::message()`, `CallThread::audio()` (between two blocks) or `CallThread::worker(n)`.

By default a scheduled call runs while `process()` carries on. `waited()` makes the audio thread wait for it. `repeatedUntil(i)` repeats it until `process()` reaches call i, which keeps it overlapping `process()` for a stretch of blocks.

`pause(i, ms)` leaves a gap in the `process()` calls.

`run.scheduled` records each call's thread, how many times it ran, and whether a `process()` call ran during it.

Do not use Catch2 assertions inside `call()` functions. They may run on another thread. Record a problem with `host.error()` and check `run.errors` afterwards.

### ParamRecorder

The host's `IComponentHandler` and `IComponentHandler2`, at `host.params()`. It records the following, with the calling thread:

- `beginEdit`, `performEdit` and `endEdit`;
- `restartComponent`;
- `setDirty` and `requestOpenEditor`;
- group edits.

With `HostOptions::readBackAfterValuesChanged` (Live's model), every `restartComponent(kParamValuesChanged)` is followed by a read-back of every parameter from the controller, in `readBacks()`. A host also forwards each `performEdit` to the processor: it arrives in the next `process()` call at offset 0 (`HostOptions::forwardEdits`).

### Run

`host.run({...})` takes:

- the transport, the BlockPlan and the ThreadPlan;
- `input`: `InputSource::sine`, `buffer`, `generator` or silence, addressed by timeline sample;
- `automation`: `ParamPoint{sample, id, value}`;
- `notes`: `NoteEvent{sample, on, channel, pitch, velocity, noteId}`;
- `pace`: `Pace::realTime(speed)`, or as fast as possible;
- `startSample`: where the run starts on the timeline, so a second run can continue the first.

**When points and notes arrive.** An audio call delivers every point and note before its end, at its offset. A flush call delivers those at or before its position, at offset 0.

**The result** holds:

- the main output bus;
- one `BlockRecord` per call (kind, length, start, PPQ, tempo, flags, result, thread, timing);
- the scheduled-call records;
- the parameter changes the processor reported;
- the run's errors.

## Self-tests and the in-process plugin

`selftest\MockPlugin.h` is a VST3 plugin made in-process from the SDK's `AudioEffect` and `EditController`. It records every call with its thread, passes the audio through, and has switches that make threading tests deterministic:

- hold a `process()` call until a `getState` has started;
- make `getState` or `setActive` slow.

Other switches make it misbehave on request, at a chosen `process()` call:

- return `kResultFalse` (`failProcessAt`);
- write a NaN or an infinity over the first sample of output channel 0 (`nonFiniteAt`, `nonFiniteValue`).

`selftest\*.cpp` check the harness itself with it:

- the Transport against the review's model;
- FL-like plans against exact integer arithmetic;
- contexts, flush calls, automation and notes, as delivered;
- worker overlap, waited and repeated calls, rotating threads, the message thread and offline mode;
- the run's error detectors: a failed call, a non-finite sample and a block above `maxSamplesPerBlock`;
- the ParamRecorder and Live's read-back;
- state, streams and the debug capture;
- the watchdog, which the program checks by running itself on a hidden test case.

`selftest\program_test.cpp` runs the program itself on hidden test cases too. It checks that a run by hand sets `SPOOL_LOG_DIR` as described under "Logs", for `--out` absolute, relative or absent, for `--out-dir`, and for an empty, relative or absolute value. It also checks that a scenario on a bundle without its module binary says so.

The hidden child test cases skip unless their parent test runs them, since a wildcard such as `selftest.*` selects hidden test cases too.

## Known limits

- 32-bit float processing only, and at most two channels on each main bus.
- Scheduled calls must not change the bus layout during a run: the host's buffers are sized at the start of the run.
- The tempo is a function of the run's samples, not of the song position. A tempo change that should coincide with a loop wrap is scheduled at the wrap's sample (`transport.jumps()` lists them).
- There are no editor windows: `requestOpenEditor` is recorded and refused.

## On macOS

The same scenarios and self-tests run on macOS (`tools/test.sh dev fakehost-deck`), with these differences:

- The FL-flavoured program is `OsxFLFakeHost`, registered as `flfakehost.<test name>` as on Windows. JUCE takes a host for FL Studio on macOS only when its program's name contains "OsxFL", FL's own name there.
- The module binary is `<bundle>/Contents/MacOS/<bundle name without .vst3>`, the SDK's `module_mac.mm` loads it, and the dev Deck's bundle is `Spool Deck dev.vst3`.
- The message thread must be the process's main thread, because JUCE posts its messages to the main run loop. The host pumps that run loop where Windows pumps window messages, and a `FakeHost` made on another thread stops with a message.
- Debug output is what JUCE and Spool's logs write to stderr. While a host lives, stderr is a pipe, and a reader thread records each line and passes it on. The writing thread is not known there, so every line's `thread` is `stderr`.
- Without a `SPOOL_LOG_DIR`, the development plugins log to `~/Library/Logs/Spool`.
- `deck.12` does not check that the module unloads, and warns that it does not. macOS never unloads an image that holds Objective-C classes, and every JUCE plugin does. Its check that no thread is left looks at the module's own threads, the ones named "Spool ..." or "JUCE v..." that were not there before the load, rather than at a count of all threads, which libdispatch's pool changes by itself.
