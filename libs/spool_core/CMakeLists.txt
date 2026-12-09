# spool_core: the shared engine (DESIGN 6.12). Plain C++20 with no framework types, so the plugins
# and the tests share it and it can be tested without a plugin. Warnings are errors (DESIGN 12.3).
#
# Every .cpp and .h in this directory is part of the library; add files, not CMake lines.
# Include its headers as "spool_core/<Name>.h".

file(GLOB SPOOL_CORE_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")

add_library(spool_core STATIC ${SPOOL_CORE_SOURCES})
add_library(spool::core ALIAS spool_core)

target_include_directories(spool_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_features(spool_core PUBLIC cxx_std_20)
target_compile_definitions(spool_core PRIVATE SPOOL_VERSION_STRING="${PROJECT_VERSION}")

if(MSVC)
  target_compile_options(spool_core PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
else()
  target_compile_options(spool_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
