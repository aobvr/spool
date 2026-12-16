# Tests of tools\install.ps1 and tools\common.ps1 (PLAN T1.11; DESIGN 12.4), label "install".
#
#   install.selftest    synthetic build trees made in this folder of the build tree: the usage
#                       errors, the dry run, dev installs and reinstalls, the probe, removal,
#                       leftovers of an interrupted run, build tree refusals, release archives,
#                       rollbacks, and the refusal while a dummy process holds a copy of an
#                       installed module (directly and through a junction)
#   install.build_tree  this build tree's own bundles installed into a folder of this build tree,
#                       reinstalled, and refused while a dummy process holds the installed module
#
# Nothing is installed into the VST3 folder: every install these tests make has its destination
# (and its archive folder) under ${CMAKE_CURRENT_BINARY_DIR}. The synthetic trees carry their own
# CMakeCache.txt, so a real install of this build tree never finds their bundles.
#
# These are tests of the Windows PowerShell installer. On macOS tools/install-macos.sh installs, and
# has no ctest tests yet.

if(APPLE)
  message(STATUS "Spool: tests/install tests tools\\install.ps1 (Windows PowerShell) and is not added on macOS")
  return()
endif()

# The 64-bit Windows PowerShell: only it can read the module lists of 64-bit hosts. The CMake and
# CTest of Build Tools 2022 are 32-bit programs, for which Windows redirects System32 to the 32-bit
# SysWOW64; a 32-bit program reaches the real System32 as Sysnative. (install_tests.ps1 also starts
# itself again in the 64-bit PowerShell if it finds itself in the 32-bit one.)
file(TO_CMAKE_PATH "$ENV{SystemRoot}" _spool_windows)
if(EXISTS "${_spool_windows}/Sysnative/WindowsPowerShell/v1.0/powershell.exe")
  set(SPOOL_WINDOWS_POWERSHELL "${_spool_windows}/Sysnative/WindowsPowerShell/v1.0/powershell.exe")
else()
  set(SPOOL_WINDOWS_POWERSHELL "${_spool_windows}/System32/WindowsPowerShell/v1.0/powershell.exe")
endif()
set(SPOOL_INSTALL_TESTS
  "${SPOOL_WINDOWS_POWERSHELL}" -NoProfile -NonInteractive -ExecutionPolicy Bypass
  -File "${CMAKE_CURRENT_SOURCE_DIR}/install_tests.ps1")

add_test(NAME install.selftest
  COMMAND ${SPOOL_INSTALL_TESTS} -WorkDir "${CMAKE_CURRENT_BINARY_DIR}/selftest")
set_tests_properties(install.selftest PROPERTIES LABELS install TIMEOUT 900)

if(TARGET SpoolDeck_VST3)
  add_test(NAME install.build_tree
    COMMAND ${SPOOL_INSTALL_TESTS} -WorkDir "${CMAKE_CURRENT_BINARY_DIR}/build_tree"
            -BuildDir "${CMAKE_BINARY_DIR}" -Identity ${SPOOL_IDENTITY} -Version ${CMAKE_PROJECT_VERSION})
  set_tests_properties(install.build_tree PROPERTIES LABELS install TIMEOUT 600)
endif()
