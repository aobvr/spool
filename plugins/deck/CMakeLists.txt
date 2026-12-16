# Spool Deck: the effect for the Master, a bus or a track (DESIGN 6.6 to 6.8). Its names and codes
# come from SPOOL_IDENTITY through spool_add_plugin() (cmake/SpoolPlugin.cmake).
#
# Every .cpp and .h in this directory is part of the plugin; add files, not CMake lines. The shared
# plugin code in plugins/common is linked once that component exists (target spool_plugin_common).
#
#   SpoolDeck         the plugin's JUCE shared code; SpoolDeck_VST3 is the module
#   spool_deck_tests  tests/*.cpp, linked with the shared code and driven in-process (no host): the Print
#                     service and the settings store now, the processor and the view-model in later tasks.
#                     Each test case is registered with ctest as "deck.<name>", label "deck"

file(GLOB SPOOL_DECK_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

spool_add_plugin(SpoolDeck KIND Deck)

target_sources(SpoolDeck PRIVATE ${SPOOL_DECK_FILES})

# Print decodes dropped WAV, AIFF, FLAC and MP3 files with JUCE's readers (DESIGN 6.8.2). Those four are the
# formats offered, so the other codecs JUCE would compile (Ogg Vorbis, Opus, Windows Media) are left out.
target_link_libraries(SpoolDeck PRIVATE juce::juce_audio_formats)
target_compile_definitions(SpoolDeck PUBLIC
  JUCE_USE_FLAC=1
  JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_USE_OGGVORBIS=0
  JUCE_USE_OPUS=0
  JUCE_USE_WINDOWS_MEDIA_FORMAT=0)

if(TARGET spool_plugin_common)
  target_link_libraries(SpoolDeck PRIVATE spool_plugin_common)
endif()

# The editor's fonts (docs/design/deck-style.md; PLAN T3.07): Inter 400/500/600 and Instrument Sans 700, each family
# with its SIL OFL licence, embedded as binary data (DeckStyle.cpp). Without the TTFs the editor draws in Segoe UI.
file(GLOB SPOOL_DECK_FONT_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/fonts/*.ttf")
if(SPOOL_DECK_FONT_FILES)
  file(GLOB SPOOL_DECK_FONT_LICENCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/fonts/*OFL.txt")
  juce_add_binary_data(SpoolDeckFonts HEADER_NAME SpoolDeckFonts.h NAMESPACE SpoolDeckFonts
    SOURCES ${SPOOL_DECK_FONT_FILES} ${SPOOL_DECK_FONT_LICENCES})
  set_target_properties(SpoolDeckFonts PROPERTIES POSITION_INDEPENDENT_CODE ON)
  target_link_libraries(SpoolDeck PRIVATE SpoolDeckFonts)
  target_compile_definitions(SpoolDeck PRIVATE SPOOL_DECK_FONTS=1)
else()
  message(STATUS "Spool Deck: no TTF files in plugins/deck/fonts; the editor falls back to Segoe UI")
  target_compile_definitions(SpoolDeck PRIVATE SPOOL_DECK_FONTS=0)
endif()

# In-process tests, as plugins/probe does: the test executable links the shared code, and takes JUCE's include
# paths and definitions from it rather than linking the JUCE modules again (which would compile them twice).
file(GLOB SPOOL_DECK_TEST_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h")

if(SPOOL_DECK_TEST_FILES)
  include(Catch)
  add_executable(spool_deck_tests ${SPOOL_DECK_TEST_FILES})
  target_link_libraries(spool_deck_tests PRIVATE SpoolDeck Catch2::Catch2WithMain)
  if(TARGET spool_testaudio)
    target_link_libraries(spool_deck_tests PRIVATE spool_testaudio)
  endif()
  target_include_directories(spool_deck_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    $<TARGET_PROPERTY:SpoolDeck,INCLUDE_DIRECTORIES>)
  # The window's offscreen snapshots (tests/tab_layout_test.cpp, and the live walks of tests/editor_test.cpp and
  # tests/editor_v2_test.cpp) go to <build>/snapshots as tabs-*.png, for a look without FL.
  target_compile_definitions(spool_deck_tests PRIVATE
    $<TARGET_PROPERTY:SpoolDeck,COMPILE_DEFINITIONS>
    SPOOL_DECK_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/deck-test-out"
    SPOOL_DECK_SNAPSHOT_DIR="${CMAKE_BINARY_DIR}/snapshots")
  if(MSVC)
    target_compile_options(spool_deck_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
  endif()
  # The processor's log (plugins/common/Log.h) stays in this build tree.
  catch_discover_tests(spool_deck_tests
    TEST_PREFIX "deck."
    PROPERTIES LABELS deck TIMEOUT 600 ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/deck-test-out/logs")
endif()
