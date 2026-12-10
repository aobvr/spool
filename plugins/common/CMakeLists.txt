# plugins/common: the code both plugins share (DESIGN 12.2). Now the settings store (6.11, 11.3), the log (11.3),
# the session's render-notification flag and the export texts (Notifications, 6.8.4; its Windows notifications are
# MS3's), a sequence lock for the audio thread's status (6.11), the development builds' allocation counter (7.8), and
# the strip: its view-model (StripModel, 8.1 to 8.5), widgets and rows (StripControls, StripRows) and the key row
# (KeyView, 9.1), which the Deck's window uses and the Host's (MS2) will. Crash markers join it in MS2.
#
# spool_plugin_common is an INTERFACE library: its sources are compiled into each plugin's own JUCE shared-code
# target (SpoolDeck now, SpoolHost in MS2) with that plugin's JUCE modules and definitions, so JUCE's module
# sources are never compiled twice. plugins/deck links it when it exists.
#
# Every .cpp and .h in this directory is part of it: add files, not CMake lines. Include its headers as
# "common/<Name>.h".

file(GLOB SPOOL_PLUGIN_COMMON_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

add_library(spool_plugin_common INTERFACE)
target_sources(spool_plugin_common INTERFACE ${SPOOL_PLUGIN_COMMON_FILES})
target_include_directories(spool_plugin_common INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/..")
