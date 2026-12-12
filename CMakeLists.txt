# Spool: varispeed for FL Studio 2026 (docs/DESIGN.md, docs/PLAN.md).
#
# Configure and build with the presets (tools\build.cmd dev, tools\test.cmd dev core). The presets
# choose Ninja, the build type, the plugin identity, the shared .deps download directory and the
# static C runtime.

cmake_minimum_required(VERSION 3.22)

# The MSVC runtime comes from CMAKE_MSVC_RUNTIME_LIBRARY; the presets ask for the static /MT one
# (DESIGN 12.1), so no plugin depends on the host's copy of msvcp140.dll.
cmake_policy(SET CMP0091 NEW)

project(Spool VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

enable_testing()

include(deps)         # the pinned dependencies, fetched into .deps and checked on every configure
include(SpoolPlugin)  # the plugin identities (SPOOL_IDENTITY) and spool_add_plugin()

spool_add_juce()
spool_add_catch2()
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")  # include(Catch): catch_discover_tests

message(STATUS "Spool ${PROJECT_VERSION}: identity ${SPOOL_IDENTITY}, test features ${SPOOL_TEST_FEATURES}, "
               "runtime ${CMAKE_MSVC_RUNTIME_LIBRARY}")

# The components. Each one that exists is added; each owns its CMakeLists.txt, collects its own
# sources with file(GLOB ... CONFIGURE_DEPENDS) and declares its own ctest tests and labels, so a
# task adds files inside its own directories and never edits this file.
#
# Libraries come first and tests last, so a component can test for the targets of the ones before
# it with if(TARGET ...). The probe is a development tool and is never built for the release
# identity.
set(SPOOL_COMPONENTS
  libs/spool_core
  libs/spool_testaudio
  plugins/common
  plugins/deck
  plugins/probe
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
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${component}/CMakeLists.txt")
    add_subdirectory(${component})
  endif()
endforeach()
