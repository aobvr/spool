# cmake/deps.cmake - the pinned third-party dependencies (PLAN 2.1, DESIGN 12.1 and 12.3).
#
# Every dependency is fetched with FetchContent into FETCHCONTENT_BASE_DIR. The presets set that to
# <repo>/.deps, so every build tree (dev, release and any other) shares one download.
# Every configure checks that each fetched tree is checked out at the commit recorded below and
# stops if it is not. Do not change a recorded commit without the reviewer.
#
# Layout:
#   .deps/<name>-src       the fetched sources, shared by every build tree
#   .deps/<name>-subbuild  FetchContent's population sub-build and its stamps, also shared, so a
#                          second build tree sees the content as already populated
#   <build>/_deps/<name>-build
#                          the dependency's CMake binary directory, one per build tree, so two
#                          build trees never write the same object files
#
# The first configure must be connected (tools\build.cmd dev). Later configures may add
# -DFETCHCONTENT_FULLY_DISCONNECTED=ON, which skips FetchContent entirely; the commit checks and
# the JUCE patch step below still run.
#
# Populating only adds sources. A component that needs a dependency's targets asks for them:
#   spool_add_juce()           juce:: modules and juce_add_plugin (the top-level CMakeLists calls it)
#   spool_add_catch2()         Catch2::Catch2WithMain and catch_discover_tests (top level as well)
#   spool_add_vst3sdk()        the full VST3 SDK 3.8.1: sdk_hosting, validator, ... (the fake host)
#   spool_add_libsamplerate()  the target "samplerate" (reference converter, tests only)

include_guard(GLOBAL)

# ---------------------------------------------------------------------------------------------
# The pins
# ---------------------------------------------------------------------------------------------

# JUCE 9.0.7, released 2026-12-07. Fetched at its tag; the configure fails unless the tag's commit
# is the one named by the release record (checked against upstream on 2026-12-09: the tag is a
# lightweight tag on this commit).
set(SPOOL_JUCE_REPOSITORY "https://github.com/juce-framework/JUCE.git")
set(SPOOL_JUCE_TAG        "9.0.7")
set(SPOOL_JUCE_COMMIT     "ae9ad0d7bc5f7a96d11c69b23c1560132aadb99a")

# Steinberg VST3 SDK 3.8.1, the tag found with
#   git ls-remote --tags https://github.com/steinbergmedia/vst3sdk "v3.8.1*"
# on 2026-12-09 (a lightweight tag). Fetched at its commit, with the four submodules the fake host
# and the validator need. The submodule commits are those recorded by that superproject commit.
# Used only by the fake host and the validator, never linked into a plugin.
set(SPOOL_VST3SDK_REPOSITORY "https://github.com/steinbergmedia/vst3sdk.git")
set(SPOOL_VST3SDK_TAG        "v3.8.1_build_84")
set(SPOOL_VST3SDK_COMMIT     "3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96")
set(SPOOL_VST3SDK_SUBMODULES base cmake pluginterfaces public.sdk)
set(SPOOL_VST3SDK_SUBMODULE_COMMIT_base           "fcf9da0bd27a16f7f03773a3a39822f28f5c8477")
set(SPOOL_VST3SDK_SUBMODULE_COMMIT_cmake          "054c9143cbb8d47fc4694e473f2ee3b4d951a8f5")
set(SPOOL_VST3SDK_SUBMODULE_COMMIT_pluginterfaces "4f547e8e102b47de4a8b8aaf343c73b700786372")
set(SPOOL_VST3SDK_SUBMODULE_COMMIT_public.sdk     "586dc5e6c8012c3e4b01c79389375cbe96bdb1da")

# Catch2: the newest v3 tag on 2026-12-09 (annotated tag object
# 5010924c4d8e912e64fd64a11819eecacf572c06), fetched at its commit.
set(SPOOL_CATCH2_REPOSITORY "https://github.com/catchorg/Catch2.git")
set(SPOOL_CATCH2_TAG        "v3.16.1")
set(SPOOL_CATCH2_COMMIT     "08092139210881f01a34e60c5f2fd6afa0ea4024")

# libsamplerate 0.2.2 (annotated tag object b9c20b93660c3683fda12e3c2a01f0021bf96c56), fetched at
# its commit. The reference converter for tests only.
set(SPOOL_LIBSAMPLERATE_REPOSITORY "https://github.com/libsndfile/libsamplerate.git")
set(SPOOL_LIBSAMPLERATE_TAG        "0.2.2")
set(SPOOL_LIBSAMPLERATE_COMMIT     "c96f5e3de9c4488f4e6c97f59f5245f22fda22f7")

# The one JUCE patch (DESIGN 6.5.3). T2.03 writes it; while it is empty it is skipped.
set(SPOOL_JUCE_PATCH_FILE "${CMAKE_CURRENT_LIST_DIR}/patches/juce-9.0.7-spool.patch")

# ---------------------------------------------------------------------------------------------
# Declarations
# ---------------------------------------------------------------------------------------------

include(FetchContent)
find_package(Git REQUIRED)

# Keep FetchContent's population sub-build (the behaviour before CMake 3.30). Its stamps then live
# beside the shared sources in FETCHCONTENT_BASE_DIR. With CMP0168 NEW they would live in each
# build tree, and a second build tree's first connected configure would delete and re-clone the
# shared sources under the first.
if(POLICY CMP0168)
  cmake_policy(SET CMP0168 OLD)
endif()

# Notes on the options used for every dependency:
# - Full clones, no GIT_SHALLOW: with CMake's shallow clone only branch tips are fetched, so a
#   checkout of a tag or commit that is not a branch tip would fail on a clean clone.
# - core.autocrlf=false keeps each working tree byte for byte as upstream whatever the user's
#   global git setting, so the commit checks and the JUCE patch see the same files everywhere.
# - SOURCE_SUBDIR names a directory that does not exist, so FetchContent_MakeAvailable populates
#   without adding the project; the spool_add_*() functions add it with a per-tree binary dir.
FetchContent_Declare(juce
  GIT_REPOSITORY "${SPOOL_JUCE_REPOSITORY}"
  GIT_TAG        "${SPOOL_JUCE_TAG}"
  GIT_CONFIG     core.autocrlf=false
  SOURCE_SUBDIR  spool-populate-only)

FetchContent_Declare(vst3sdk
  GIT_REPOSITORY "${SPOOL_VST3SDK_REPOSITORY}"
  GIT_TAG        "${SPOOL_VST3SDK_COMMIT}"
  GIT_SUBMODULES ${SPOOL_VST3SDK_SUBMODULES}
  GIT_CONFIG     core.autocrlf=false
  SOURCE_SUBDIR  spool-populate-only)

FetchContent_Declare(catch2
  GIT_REPOSITORY "${SPOOL_CATCH2_REPOSITORY}"
  GIT_TAG        "${SPOOL_CATCH2_COMMIT}"
  GIT_CONFIG     core.autocrlf=false
  SOURCE_SUBDIR  spool-populate-only)

FetchContent_Declare(libsamplerate
  GIT_REPOSITORY "${SPOOL_LIBSAMPLERATE_REPOSITORY}"
  GIT_TAG        "${SPOOL_LIBSAMPLERATE_COMMIT}"
  GIT_CONFIG     core.autocrlf=false
  SOURCE_SUBDIR  spool-populate-only)

# ---------------------------------------------------------------------------------------------
# Checks
# ---------------------------------------------------------------------------------------------

# Fails the configure unless <dir> is a git checkout whose HEAD is <expected>.
function(_spool_check_head what dir expected)
  if(NOT EXISTS "${dir}/.git")
    message(FATAL_ERROR
      "${what}: ${dir} is not a git checkout. The first configure must be a connected one "
      "(tools\\build.cmd dev), without FETCHCONTENT_FULLY_DISCONNECTED.")
  endif()
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${dir}" rev-parse HEAD
    OUTPUT_VARIABLE head
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${what}: git rev-parse HEAD failed in ${dir}: ${err}")
  endif()
  if(NOT head STREQUAL expected)
    message(FATAL_ERROR
      "${what}: ${dir} is at commit ${head}, but cmake/deps.cmake pins ${expected}. "
      "Stop and report this. Do not change the pinned commit without the reviewer.")
  endif()
endfunction()

function(_spool_check_dependencies)
  FetchContent_GetProperties(juce SOURCE_DIR juce_src)
  _spool_check_head("JUCE ${SPOOL_JUCE_TAG}" "${juce_src}" "${SPOOL_JUCE_COMMIT}")

  FetchContent_GetProperties(vst3sdk SOURCE_DIR sdk_src)
  _spool_check_head("VST3 SDK ${SPOOL_VST3SDK_TAG}" "${sdk_src}" "${SPOOL_VST3SDK_COMMIT}")
  foreach(sub IN LISTS SPOOL_VST3SDK_SUBMODULES)
    # The pinned superproject commit records each submodule's commit; the recorded value here must
    # agree with it, and the checked-out submodule must be at it.
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${sdk_src}" rev-parse "HEAD:${sub}"
      OUTPUT_VARIABLE recorded
      RESULT_VARIABLE rc
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
    if(NOT rc EQUAL 0 OR NOT recorded STREQUAL "${SPOOL_VST3SDK_SUBMODULE_COMMIT_${sub}}")
      message(FATAL_ERROR
        "VST3 SDK submodule ${sub}: the pinned SDK commit records '${recorded}', but "
        "cmake/deps.cmake records '${SPOOL_VST3SDK_SUBMODULE_COMMIT_${sub}}'. Stop and report this.")
    endif()
    _spool_check_head("VST3 SDK submodule ${sub}" "${sdk_src}/${sub}" "${recorded}")
  endforeach()

  FetchContent_GetProperties(catch2 SOURCE_DIR catch2_src)
  _spool_check_head("Catch2 ${SPOOL_CATCH2_TAG}" "${catch2_src}" "${SPOOL_CATCH2_COMMIT}")

  FetchContent_GetProperties(libsamplerate SOURCE_DIR lsr_src)
  _spool_check_head("libsamplerate ${SPOOL_LIBSAMPLERATE_TAG}" "${lsr_src}" "${SPOOL_LIBSAMPLERATE_COMMIT}")
endfunction()

# Applies cmake/patches/juce-9.0.7-spool.patch to the shared JUCE tree once, and again only when the
# patch changes. A copy of the applied patch is kept inside the JUCE checkout's .git directory, so
# it goes away with the checkout; a changed patch first reverses the old copy, then applies the new
# one. "git apply" leaves HEAD alone, so the commit check above still holds. An empty or missing
# patch file means "no patch".
function(_spool_apply_juce_patch juce_src)
  set(applied "${juce_src}/.git/spool-applied.patch")
  set(new_size 0)
  if(EXISTS "${SPOOL_JUCE_PATCH_FILE}")
    file(SIZE "${SPOOL_JUCE_PATCH_FILE}" new_size)
  endif()
  if(new_size EQUAL 0 AND NOT EXISTS "${applied}")
    return()
  endif()

  if(EXISTS "${applied}")
    file(SHA256 "${applied}" old_hash)
    set(new_hash "")
    if(new_size GREATER 0)
      file(SHA256 "${SPOOL_JUCE_PATCH_FILE}" new_hash)
    endif()
    if(old_hash STREQUAL new_hash)
      return()
    endif()
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${juce_src}" apply --reverse "${applied}"
      RESULT_VARIABLE rc
      ERROR_VARIABLE  err)
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR
        "Could not reverse the previously applied JUCE patch in ${juce_src}: ${err}\n"
        "Delete .deps/juce-src and .deps/juce-subbuild and run a connected configure to fetch JUCE again.")
    endif()
    file(REMOVE "${applied}")
    message(STATUS "Spool: reversed the previous JUCE patch")
  endif()

  if(new_size GREATER 0)
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${juce_src}" apply --check "${SPOOL_JUCE_PATCH_FILE}"
      RESULT_VARIABLE rc
      ERROR_VARIABLE  err)
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "The JUCE patch ${SPOOL_JUCE_PATCH_FILE} does not apply to ${juce_src}: ${err}")
    endif()
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${juce_src}" apply "${SPOOL_JUCE_PATCH_FILE}"
      RESULT_VARIABLE rc
      ERROR_VARIABLE  err)
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "Applying the JUCE patch ${SPOOL_JUCE_PATCH_FILE} failed: ${err}")
    endif()
    file(COPY_FILE "${SPOOL_JUCE_PATCH_FILE}" "${applied}")
    message(STATUS "Spool: applied ${SPOOL_JUCE_PATCH_FILE}")
  endif()
endfunction()

# ---------------------------------------------------------------------------------------------
# Population: download once, then check. Serialised by a lock in FETCHCONTENT_BASE_DIR, because
# several build trees share it and may configure at the same time.
# ---------------------------------------------------------------------------------------------

function(_spool_populate_dependencies)
  file(MAKE_DIRECTORY "${FETCHCONTENT_BASE_DIR}")
  file(LOCK "${FETCHCONTENT_BASE_DIR}/spool-deps.lock" GUARD FUNCTION TIMEOUT 3600
       RESULT_VARIABLE lock_result)
  if(NOT lock_result EQUAL 0)
    message(FATAL_ERROR "Could not lock ${FETCHCONTENT_BASE_DIR}/spool-deps.lock: ${lock_result}")
  endif()
  FetchContent_MakeAvailable(juce vst3sdk catch2 libsamplerate)
  _spool_check_dependencies()
  FetchContent_GetProperties(juce SOURCE_DIR juce_src)
  _spool_apply_juce_patch("${juce_src}")
endfunction()

_spool_populate_dependencies()

# <name>_SOURCE_DIR for the including scope.
FetchContent_GetProperties(juce)
FetchContent_GetProperties(vst3sdk)
FetchContent_GetProperties(catch2)
FetchContent_GetProperties(libsamplerate)

# ---------------------------------------------------------------------------------------------
# Adding a dependency's CMake project to this build (each at most once, from any directory)
# ---------------------------------------------------------------------------------------------

function(spool_add_juce)
  get_property(added GLOBAL PROPERTY SPOOL_JUCE_ADDED)
  if(added)
    return()
  endif()
  set_property(GLOBAL PROPERTY SPOOL_JUCE_ADDED TRUE)
  FetchContent_GetProperties(juce SOURCE_DIR src)
  add_subdirectory("${src}" "${CMAKE_BINARY_DIR}/_deps/juce-build" EXCLUDE_FROM_ALL)
endfunction()

function(spool_add_catch2)
  get_property(added GLOBAL PROPERTY SPOOL_CATCH2_ADDED)
  if(added)
    return()
  endif()
  set_property(GLOBAL PROPERTY SPOOL_CATCH2_ADDED TRUE)
  FetchContent_GetProperties(catch2 SOURCE_DIR src)
  add_subdirectory("${src}" "${CMAKE_BINARY_DIR}/_deps/catch2-build" EXCLUDE_FROM_ALL)
endfunction()

function(spool_add_vst3sdk)
  get_property(added GLOBAL PROPERTY SPOOL_VST3SDK_ADDED)
  if(added)
    return()
  endif()
  set_property(GLOBAL PROPERTY SPOOL_VST3SDK_ADDED TRUE)
  # PLAN 2.1, with the option names of SDK 3.8.1: SMTG_ADD_VST3_PLUGINS_SAMPLES and
  # SMTG_ADD_VST3_HOSTING_SAMPLES are now SMTG_ENABLE_VST3_PLUGIN_EXAMPLES and
  # SMTG_ENABLE_VST3_HOSTING_EXAMPLES. The validator target is built whatever the hosting switch
  # says. With no plug-in examples and no plug-in link, the SDK never puts anything in the VST3 folder.
  set(SMTG_ENABLE_VSTGUI_SUPPORT OFF)
  set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF)
  set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON)
  set(SMTG_RUN_VST_VALIDATOR OFF)
  set(SMTG_CREATE_PLUGIN_LINK OFF)
  # The static C runtime, as in the rest of the build. The SDK adds /MD to its Release targets
  # unless this is on, which would not link with the /MT fake host in the release preset.
  set(SMTG_USE_STATIC_CRT ON)
  # macOS with the Command Line Tools and no Xcode: the SDK asks xcodebuild for Xcode's version and stops without
  # one ("XCode 9 or newer is required"). The Command Line Tools' version stands in for it (16.4 is the toolchain of
  # Xcode 16.4). The SDK uses it only for Xcode-generator attributes and a plug-in signing step, and this build uses
  # neither (Ninja, no SDK plug-ins). It builds for CMAKE_OSX_ARCHITECTURES, not the SDK's universal default.
  if(APPLE AND NOT DEFINED ENV{XCODE_VERSION})
    execute_process(COMMAND xcodebuild -version RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(NOT rc EQUAL 0)
      execute_process(COMMAND pkgutil --pkg-info=com.apple.pkg.CLTools_Executables
                      OUTPUT_VARIABLE clt ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
      if(NOT clt MATCHES "version: ([0-9]+\\.[0-9]+)")
        message(FATAL_ERROR "Neither Xcode nor the Command Line Tools were found; install the Command Line Tools "
                            "(xcode-select --install)")
      endif()
      set(ENV{XCODE_VERSION} "${CMAKE_MATCH_1}")
      set(XCODE_VERSION "${CMAKE_MATCH_1}")
      message(STATUS "Spool: no Xcode; the VST3 SDK is told the Command Line Tools' version, ${CMAKE_MATCH_1}")
    endif()
  endif()
  if(APPLE)
    set(SMTG_BUILD_UNIVERSAL_BINARY OFF)
  endif()
  FetchContent_GetProperties(vst3sdk SOURCE_DIR src)
  add_subdirectory("${src}" "${CMAKE_BINARY_DIR}/_deps/vst3sdk-build" EXCLUDE_FROM_ALL)
endfunction()

function(spool_add_libsamplerate)
  get_property(added GLOBAL PROPERTY SPOOL_LIBSAMPLERATE_ADDED)
  if(added)
    return()
  endif()
  set_property(GLOBAL PROPERTY SPOOL_LIBSAMPLERATE_ADDED TRUE)
  # libsamplerate 0.2.2 asks for cmake_minimum_required(VERSION 3.1..3.18). The two dots are not
  # CMake's range syntax, so it runs with 3.1 policies (CMake prints a deprecation warning for that,
  # which is harmless), and option() would then clear the normal variables below and turn its own
  # tests on in this build's ctest. CMP0077 NEW makes option() honour them. The setting stays inside
  # this function, so only libsamplerate sees it.
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(BUILD_TESTING OFF)
  set(LIBSAMPLERATE_EXAMPLES OFF)
  set(LIBSAMPLERATE_INSTALL OFF)
  FetchContent_GetProperties(libsamplerate SOURCE_DIR src)
  add_subdirectory("${src}" "${CMAKE_BINARY_DIR}/_deps/libsamplerate-build" EXCLUDE_FROM_ALL)
endfunction()
