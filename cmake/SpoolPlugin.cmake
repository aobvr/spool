# cmake/SpoolPlugin.cmake - plugin identities and the one way to add a plugin (DESIGN 12.3, 12.4).
#
# A build tree builds one identity, chosen by SPOOL_IDENTITY (the presets set it):
#   dev      "Spool Deck (dev)", code Sddv, "Spool Host (dev)", code Shdv. All testing uses these.
#            Installed only to C:\VST\VST3\Spool Dev by tools\install.ps1 -Identity dev.
#   release  "Spool Deck", code Sdck, "Spool Host", code Shst. Installed only by a milestone's
#            release task. Release codes, class IDs and parameter IDs never change once released.
#
#   spool_add_plugin(<target> KIND <kind> [NO_CORE])
#
# adds a JUCE VST3 plugin target with the identity of <kind> under SPOOL_IDENTITY: names, the four-
# letter codes, bundle ID, VST3 categories, and instrument or effect. The plugin links spool_core and
# juce_audio_processors; the component adds its own sources and further JUCE modules with
# target_sources() and target_link_libraries(). NO_CORE leaves spool_core out: the probe measures
# the host, not Spool, so it builds whatever state spool_core is in. The bus layout is the
# processor's own code. The bundle is built at
#   <build>/<component>/<target>_artefacts/<config>/VST3/<product name>.vst3
# with its PDB beside it in every build type (see "PDBs" below), and nothing is copied anywhere
# else: COPY_PLUGIN_AFTER_BUILD stays FALSE, and installing is tools\install.ps1's job (tools/install-macos.sh on
# macOS, where the dev bundle is named without parentheses: "Spool Deck dev.vst3", see below).
# VST3_AUTO_MANIFEST stays on: after linking, JUCE 9.0.7 writes Contents\Resources\moduleinfo.json
# with a helper compiled from the plugin's definitions (it no longer loads the module; on macOS the
# bundle is signed after it, see "post-build steps" below). Hosts'
# scanners still create plugins only to read them, so no plugin may write a file in its
# constructor (DESIGN 11.4 rule 8).
#
# Kinds (DESIGN 12.3). Plugin codes have exactly one capital letter, the first.
#   Kind              release name / code      dev name / code
#   Host              Spool Host / Shst        Spool Host (dev) / Shdv
#   Deck              Spool Deck / Sdck        Spool Deck (dev) / Sddv
#   ProbeInstrument   -                        Spool Probe Instrument (dev) / Sprb
#   ProbeEffect       -                        Spool Probe Effect (dev) / Sprf
#   TestSynth         -                        Spool TestSynth (dev) / Stsy
#   SlowLoadSynth     -                        Spool SlowLoadSynth (dev) / Ssls
#   CrashSynth        -                        Spool CrashSynth (dev) / Scrs
#   LoopSampler       -                        Spool LoopSampler (dev) / Slps
# The probe and the fixtures exist only for the dev identity.
#
# Compile definitions every Spool plugin gets:
#   SPOOL_IDENTITY_DEV       1 for the dev identity, 0 for release
#   SPOOL_TEST_FEATURES      1 when SPOOL_TEST_FEATURES is ON (SPOOL_TEST_AUTOLOAD, fixtures,
#                            allocation counter), else 0
#   SPOOL_FILE_LOGGER        1 for the dev identity: the plugin installs a file logger, so JUCE's
#                            assertions, logged by JUCE_LOG_ASSERTIONS=1, become log lines in FL
#   JUCE_LOG_ASSERTIONS      1 for the dev identity
#   JUCE_VST3_CAN_REPLACE_VST2=0, JUCE_WEB_BROWSER=0, JUCE_USE_CURL=0

include_guard(GLOBAL)

set(SPOOL_IDENTITY "dev" CACHE STRING "Plugin identity: dev (the test identity) or release")
set_property(CACHE SPOOL_IDENTITY PROPERTY STRINGS dev release)
if(NOT SPOOL_IDENTITY MATCHES "^(dev|release)$")
  message(FATAL_ERROR "SPOOL_IDENTITY must be dev or release, not '${SPOOL_IDENTITY}'")
endif()

option(SPOOL_TEST_FEATURES "Build the test-only features (SPOOL_TEST_AUTOLOAD, fixtures, allocation counter)" ON)
if(SPOOL_IDENTITY STREQUAL "release" AND SPOOL_TEST_FEATURES)
  message(FATAL_ERROR "The release identity never carries the test features; configure it with "
                      "SPOOL_TEST_FEATURES=OFF (the release preset does)")
endif()

set(SPOOL_COMPANY_NAME "Spool")
set(SPOOL_MANUFACTURER_CODE "Spol")

# PDBs. WER LocalDumps are on for every program on this PC, so a crash of a host with a Spool plugin
# leaves a dump, and a dump can be symbolised only with the PDB of the module it names (rev-host
# H10). RelWithDebInfo (the dev preset) compiles with /Zi and links with /DEBUG by CMake's default.
# Release keeps its PDBs the same way: everything is compiled with /Zi too (debug information only;
# the code is the same), and each plugin module is linked with /DEBUG:FULL (a self-contained PDB,
# never a FASTLINK one) beside its bundle, with /OPT:REF /OPT:ICF /INCREMENTAL:NO restated because
# /DEBUG would otherwise turn them off. The shipped module stays as optimised as without a PDB and
# only gains a debug directory naming its PDB, by its file name alone (/PDBALTPATH:%_PDB%), so the
# build path and the Windows user name in it do not travel with a release module; a debugger finds
# the PDB through its symbol path (the GUID in the record still has to match). tools\install.ps1
# never installs a PDB; a release archive keeps them in releases\<version>\symbols.
if(MSVC)
  add_compile_options("$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>")
endif()

# <kind>: <release code> <dev code> <base product name> <bundle id suffix> <role>
#   A release code of "-" marks a kind that exists only for the dev identity.
#   role: instrument, sampler or effect.
set(_SPOOL_KIND_Host            "Shst;Shdv;Spool Host;host;instrument")
set(_SPOOL_KIND_Deck            "Sdck;Sddv;Spool Deck;deck;effect")
set(_SPOOL_KIND_ProbeInstrument "-;Sprb;Spool Probe Instrument;probe.instrument;instrument")
set(_SPOOL_KIND_ProbeEffect     "-;Sprf;Spool Probe Effect;probe.effect;effect")
set(_SPOOL_KIND_TestSynth       "-;Stsy;Spool TestSynth;fixture.testsynth;instrument")
set(_SPOOL_KIND_SlowLoadSynth   "-;Ssls;Spool SlowLoadSynth;fixture.slowloadsynth;instrument")
set(_SPOOL_KIND_CrashSynth      "-;Scrs;Spool CrashSynth;fixture.crashsynth;instrument")
set(_SPOOL_KIND_LoopSampler     "-;Slps;Spool LoopSampler;fixture.loopsampler;sampler")

function(spool_add_plugin target)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "NO_CORE" "KIND" "")
  if(ARG_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "spool_add_plugin(${target}): unexpected arguments ${ARG_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT DEFINED _SPOOL_KIND_${ARG_KIND})
    message(FATAL_ERROR "spool_add_plugin(${target}): unknown KIND '${ARG_KIND}'")
  endif()

  list(GET _SPOOL_KIND_${ARG_KIND} 0 release_code)
  list(GET _SPOOL_KIND_${ARG_KIND} 1 dev_code)
  list(GET _SPOOL_KIND_${ARG_KIND} 2 base_name)
  list(GET _SPOOL_KIND_${ARG_KIND} 3 bundle_suffix)
  list(GET _SPOOL_KIND_${ARG_KIND} 4 role)

  if(SPOOL_IDENTITY STREQUAL "release")
    if(release_code STREQUAL "-")
      message(FATAL_ERROR "spool_add_plugin(${target}): ${ARG_KIND} exists only for the dev identity")
    endif()
    set(code "${release_code}")
    set(product "${base_name}")
    set(bundle_id "com.spool.${bundle_suffix}")
    set(is_dev 0)
  else()
    set(code "${dev_code}")
    set(product "${base_name} (dev)")
    set(bundle_id "com.spool.${bundle_suffix}.dev")
    set(is_dev 1)
  endif()

  if(role STREQUAL "effect")
    set(is_synth FALSE)
    set(needs_midi FALSE)
    if(ARG_KIND STREQUAL "Deck")
      set(categories Fx "Pitch Shift")
    else()
      set(categories Fx)
    endif()
  else()
    set(is_synth TRUE)
    set(needs_midi TRUE)
    if(role STREQUAL "sampler")
      set(categories Instrument Sampler)
    elseif(ARG_KIND STREQUAL "ProbeInstrument")
      set(categories Instrument)
    else()
      set(categories Instrument Synth)
    endif()
  endif()

  # On macOS JUCE 9.0.7 runs some of a VST3's post-build steps (removing and writing moduleinfo.json) through /bin/sh
  # with only the spaces of the bundle's path escaped, so the parentheses of "Spool Deck (dev).vst3" end the build
  # with a shell syntax error. There the bundle is named without them, "Spool Deck dev.vst3"; the name hosts show
  # (PLUGIN_NAME, JucePlugin_Name) is "Spool Deck (dev)" as on Windows. Windows keeps PRODUCT_NAME alone.
  set(name_args PRODUCT_NAME "${product}")
  if(APPLE)
    string(REGEX REPLACE "[()]" "" bundle_name "${product}")
    set(name_args PRODUCT_NAME "${bundle_name}" PLUGIN_NAME "${product}")
  endif()

  juce_add_plugin(${target}
    ${name_args}
    COMPANY_NAME             "${SPOOL_COMPANY_NAME}"
    BUNDLE_ID                "${bundle_id}"
    PLUGIN_MANUFACTURER_CODE "${SPOOL_MANUFACTURER_CODE}"
    PLUGIN_CODE              "${code}"
    FORMATS                  VST3
    IS_SYNTH                 ${is_synth}
    NEEDS_MIDI_INPUT         ${needs_midi}
    NEEDS_MIDI_OUTPUT        FALSE
    IS_MIDI_EFFECT           FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES          ${categories}
    NEEDS_CURL               FALSE
    NEEDS_WEB_BROWSER        FALSE
    COPY_PLUGIN_AFTER_BUILD  FALSE
    VST3_AUTO_MANIFEST       TRUE)

  target_compile_definitions(${target} PUBLIC
    SPOOL_IDENTITY_DEV=${is_dev}
    SPOOL_TEST_FEATURES=$<BOOL:${SPOOL_TEST_FEATURES}>
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
  if(is_dev)
    target_compile_definitions(${target} PUBLIC JUCE_LOG_ASSERTIONS=1 SPOOL_FILE_LOGGER=1)
  else()
    target_compile_definitions(${target} PUBLIC SPOOL_FILE_LOGGER=0)
  endif()
  if(ARG_KIND STREQUAL "Host")
    target_compile_definitions(${target} PUBLIC JUCE_PLUGINHOST_VST3=1)
  endif()

  if(NOT ARG_NO_CORE)
    target_link_libraries(${target} PRIVATE spool_core)
  endif()
  target_link_libraries(${target}
    PRIVATE
      juce::juce_audio_processors
    PUBLIC
      juce::juce_recommended_config_flags
      juce::juce_recommended_warning_flags)

  # RelWithDebInfo links incrementally by default, and the linker's .ilk file (about 90 MB) would
  # sit inside the bundle, which tools\install.ps1 copies whole. The PDB stays beside the bundle
  # (JUCE's PDB_OUTPUT_DIRECTORY), in Release too ("PDBs" above).
  # macOS: a bundle exports every global symbol it does not hide, and spool_core and the libwebp code JUCE compiles in
  # are built with default visibility, so the module would export hundreds of them: spool_core's functions, its
  # typeinfo as weak symbols (which dyld merges across images, a dev and a release Deck in one host among them) and
  # the allocation counter's operator new and delete (plugins/common/AllocationCounter.cpp), which dyld could hand to
  # other images or replace with the C++ library's. The module exports what a DLL exports on Windows, the VST3 entry
  # points and nothing else: GetPluginFactory, and bundleEntry and bundleExit, which macOS hosts call around it.
  # Everything else stays inside the module, and its own calls bind to its own code at link time. The validator
  # label's bundle.<plugin> test checks the list (tests/validation/check_bundle.cmake).
  if(APPLE)
    target_link_options(${target}_VST3 PRIVATE
      "LINKER:-exported_symbol,_GetPluginFactory"
      "LINKER:-exported_symbol,_bundleEntry"
      "LINKER:-exported_symbol,_bundleExit")
  endif()

  # macOS: JUCE 9.0.7 adds three post-build steps to a VST3 in this order: the ad-hoc signature (only when the old
  # one no longer verifies), then removing moduleinfo.json, then writing it again. So the seal is made before the
  # manifest exists, or over the previous build's manifest, and a clean build's bundle fails codesign --verify ("a
  # sealed resource is missing or invalid"). Post-build steps run in the order they are added, so this one, added
  # after juce_add_plugin, signs the finished bundle last, on every link. A failed signature fails the build.
  if(APPLE)
    add_custom_command(TARGET ${target}_VST3 POST_BUILD
      COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:${target}_VST3>"
      VERBATIM)
  endif()

  if(MSVC)
    target_link_options(${target}_VST3 PRIVATE /INCREMENTAL:NO
      $<$<CONFIG:Release>:/DEBUG:FULL> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
      $<$<CONFIG:Release>:/PDBALTPATH:%_PDB%>)
  endif()
endfunction()
