# Spool Deck: the effect for the Master, a bus or a track (DESIGN 6.6 to 6.8). Its names and codes
# come from SPOOL_IDENTITY through spool_add_plugin() (cmake/SpoolPlugin.cmake).
#
# Every .cpp and .h in this directory is part of the plugin; add files, not CMake lines. The shared
# plugin code in plugins/common is linked once that component exists (target spool_plugin_common).

file(GLOB SPOOL_DECK_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

spool_add_plugin(SpoolDeck KIND Deck)

target_sources(SpoolDeck PRIVATE ${SPOOL_DECK_FILES})

if(TARGET spool_plugin_common)
  target_link_libraries(SpoolDeck PRIVATE spool_plugin_common)
endif()
