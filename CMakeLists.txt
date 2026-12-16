# Spool: varispeed for FL Studio 2026 (docs/DESIGN.md, docs/PLAN.md).
#
# Configure and build with the presets (tools\build.cmd dev, tools\test.cmd dev core). The presets
# choose Ninja, the build type, the plugin identity, the shared .deps download directory and the
# static C runtime.

cmake_minimum_required(VERSION 3.22)

# The MSVC runtime comes from CMAKE_MSVC_RUNTIME_LIBRARY; the presets ask for the static /MT one
# (DESIGN 12.1), so no plugin depends on the host's copy of msvcp140.dll.
cmake_policy(SET CMP0091 NEW)

project(Spool VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Floating point as MSVC does it (/fp:precise, no /fp:contract): a * b + c is a multiply and an add, each
# rounded, never one fused multiply-add. Clang's default (-ffp-contract=on) fuses them where it can, and its
# constant folder fuses them even for a target without FMA instructions, so the same expression could give
# a different last bit in a test than in the library. Spool's results are compared bit for bit across runs
# and platforms, so no compiler contracts.
if(NOT MSVC)
  add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>")
endif()

enable_testing()

include(deps)         # the pinned dependencies, fetched into .deps and checked on every configure
include(SpoolPlugin)  # the plugin identities (SPOOL_IDENTITY) and spool_add_plugin()

spool_add_juce()
spool_add_catch2()
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")  # include(Catch): catch_discover_tests

if(APPLE)
  # The macOS presets (mac-dev, mac-release) build x86_64 for macOS 13.3 and later. 13.3 is the floor
  # libc++ sets for float std::to_chars and std::format, which spool_core uses; an older target fails
  # to compile there, so say why here instead.
  if(NOT CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 13.3)
    message(FATAL_ERROR "Spool on macOS needs CMAKE_OSX_DEPLOYMENT_TARGET 13.3 or later (it is "
                        "'${CMAKE_OSX_DEPLOYMENT_TARGET}'); configure with the mac-dev or mac-release preset "
                        "(tools/build.sh dev)")
  endif()
  message(STATUS "Spool ${PROJECT_VERSION}: identity ${SPOOL_IDENTITY}, test features ${SPOOL_TEST_FEATURES}, "
                 "macOS ${CMAKE_OSX_DEPLOYMENT_TARGET} and later, ${CMAKE_OSX_ARCHITECTURES}")
else()
  message(STATUS "Spool ${PROJECT_VERSION}: identity ${SPOOL_IDENTITY}, test features ${SPOOL_TEST_FEATURES}, "
                 "runtime ${CMAKE_MSVC_RUNTIME_LIBRARY}")
endif()

# The components. Each one that exists is added; each owns its CMakeLists.txt, collects its own
# sources with file(GLOB ... CONFIGURE_DEPENDS) and declares its own ctest tests and labels, so a
# task adds files inside its own directories and never edits this file.
#
# Libraries come first and tests last, so a component can test for the targets of the ones before
# it with if(TARGET ...). The probe is a development tool and is never built for the release
# identity. On macOS some components are not built yet; each says so in a status line, from here or
# from its own CMakeLists.txt.
# Where the command-line tools (spool_wavtool, spool_keytool, spool_deckprint) are built: <build>/tools on
# Windows, as the docs give them (build\dev\tools\spool_wavtool.exe). Elsewhere a program has no .exe, and
# <build>/tools/spool_wavtool is already the tool's own CMake binary folder, so they go to <build>/bin, beside
# the VST3 SDK's validator.
if(WIN32)
  set(SPOOL_TOOLS_OUTPUT_DIR "${CMAKE_BINARY_DIR}/tools")
else()
  set(SPOOL_TOOLS_OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin")
endif()

set(SPOOL_COMPONENTS
  libs/spool_core
  libs/spool_testaudio
  plugins/common
  plugins/deck
  plugins/probe
  installer
  tools/spool_wavtool
  tools/spool_keytool
  tests/core
  tests/fakehost
  tests/install
  tests/validation
  tests/flchecks)

foreach(component IN LISTS SPOOL_COMPONENTS)
  if(component STREQUAL "plugins/probe" AND NOT SPOOL_IDENTITY STREQUAL "dev")
    continue()
  endif()
  if(component STREQUAL "plugins/probe" AND APPLE)
    message(STATUS "Spool: the probe (plugins/probe) measures FL Studio on Windows through Win32 and is not built on macOS")
    continue()
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${component}/CMakeLists.txt")
    add_subdirectory(${component})
  endif()
endforeach()
