# installer/: Spool's installer (docs/design/installer.md). A JUCE app that carries the Deck bundle this build made and
# installs it: "Spool Setup.exe" on Windows and "Install Spool.app" on macOS; for the development identity "Spool Dev
# Setup.exe" and "Install Spool Dev.app", installing "Spool Deck (dev)" into a "Spool Dev" folder.
#
#   spool_installer_payload  zips the Deck bundle and writes the manifest of its files (make_payload.cmake)
#   spool_installer_core     the logic and the window, with JUCE's modules compiled in once
#   SpoolInstaller           the app: core + Main.cpp + the payload (Windows resources, macOS Contents/Resources)
#   spool_installer_tests    tests/*.cpp, label "installer": installs into temporary folders with a test record, and
#                            draws every screen offscreen to <build>/snapshots/installer-*.png
#   installer.silent         label "installer": the built app run with --silent into a temporary folder and back out

if(NOT TARGET SpoolDeck_VST3)
  message(STATUS "Spool installer: no Deck in this build, so no installer")
  return()
endif()

if(SPOOL_IDENTITY STREQUAL "dev")
  set(installer_product "Spool Dev")
else()
  set(installer_product "Spool")
endif()
get_target_property(installer_plugin_name SpoolDeck JUCE_PLUGIN_NAME)
if(NOT installer_plugin_name)
  get_target_property(installer_plugin_name SpoolDeck JUCE_PRODUCT_NAME)
endif()
if(SPOOL_IDENTITY STREQUAL "dev")
  set(installer_bundle_id "com.spool.installer.dev")
else()
  set(installer_bundle_id "com.spool.installer")
endif()
if(APPLE)
  set(installer_app_name "Install ${installer_product}")
else()
  set(installer_app_name "${installer_product} Setup")
endif()

# ---- the payload ----

set(payload_dir "${CMAKE_CURRENT_BINARY_DIR}/payload")
set(payload_zip "${payload_dir}/payload.zip")
set(payload_manifest "${payload_dir}/manifest.txt")
if(APPLE)
  set(deck_bundle "$<TARGET_BUNDLE_DIR:SpoolDeck_VST3>")
else()
  # The module is <bundle>/Contents/x86_64-win/<name>.vst3.
  set(deck_bundle "$<TARGET_FILE_DIR:SpoolDeck_VST3>/../..")
endif()
add_custom_command(
  OUTPUT "${payload_zip}" "${payload_manifest}"
  COMMAND "${CMAKE_COMMAND}" "-DBUNDLE=${deck_bundle}" "-DZIP=${payload_zip}" "-DMANIFEST=${payload_manifest}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/make_payload.cmake"
  DEPENDS SpoolDeck_VST3 "${CMAKE_CURRENT_SOURCE_DIR}/make_payload.cmake"
  COMMENT "Packing the Deck bundle for the installer"
  VERBATIM)
add_custom_target(spool_installer_payload DEPENDS "${payload_zip}" "${payload_manifest}")

# ---- the core: logic and window, JUCE compiled in once ----

file(GLOB installer_core_sources CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
list(REMOVE_ITEM installer_core_sources "${CMAKE_CURRENT_SOURCE_DIR}/Main.cpp")

add_library(spool_installer_core STATIC
  ${installer_core_sources}
  "${PROJECT_SOURCE_DIR}/plugins/common/Style.cpp"
  "${PROJECT_SOURCE_DIR}/plugins/common/Style.h")
target_include_directories(spool_installer_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${PROJECT_SOURCE_DIR}/plugins")
target_link_libraries(spool_installer_core
  PRIVATE
    juce::juce_gui_basics
    juce::juce_cryptography
    SpoolDeckFonts
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
target_compile_definitions(spool_installer_core PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  SPOOL_INSTALLER_PRODUCT="${installer_product}"
  SPOOL_INSTALLER_PLUGIN_NAME="${installer_plugin_name}"
  SPOOL_INSTALLER_VERSION="${PROJECT_VERSION}"
  SPOOL_INSTALLER_PUBLISHER="${SPOOL_COMPANY_NAME}")
# The app and the tests take JUCE's include paths and definitions from the core instead of linking the modules again
# (which would compile them twice), as the Deck's tests do with its shared code.
target_include_directories(spool_installer_core INTERFACE $<TARGET_PROPERTY:spool_installer_core,INCLUDE_DIRECTORIES>)
target_compile_definitions(spool_installer_core INTERFACE $<TARGET_PROPERTY:spool_installer_core,COMPILE_DEFINITIONS>)
if(MSVC)
  target_compile_options(spool_installer_core PRIVATE /W4 /permissive- /Zc:__cplusplus)
endif()

# ---- the app ----

juce_add_gui_app(SpoolInstaller
  PRODUCT_NAME "${installer_app_name}"
  VERSION "${PROJECT_VERSION}"
  COMPANY_NAME "${SPOOL_COMPANY_NAME}"
  BUNDLE_ID "${installer_bundle_id}"
  ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/icon.png"
  NEEDS_CURL FALSE
  NEEDS_WEB_BROWSER FALSE)
target_sources(SpoolInstaller PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Main.cpp")
target_link_libraries(SpoolInstaller PRIVATE spool_installer_core)
add_dependencies(SpoolInstaller spool_installer_payload)

if(WIN32)
  target_link_libraries(SpoolInstaller PRIVATE dwmapi)  # the night title bar (Main.cpp)
  # The payload as two RCDATA resources (Payload::embedded); the program is rebuilt when either changes.
  file(TO_CMAKE_PATH "${payload_zip}" rc_zip)
  file(TO_CMAKE_PATH "${payload_manifest}" rc_manifest)
  set(payload_rc "${CMAKE_CURRENT_BINARY_DIR}/payload.rc")
  file(WRITE "${payload_rc}.in"
    "SPOOL_PAYLOAD_ZIP RCDATA \"${rc_zip}\"\nSPOOL_PAYLOAD_MANIFEST RCDATA \"${rc_manifest}\"\n")
  configure_file("${payload_rc}.in" "${payload_rc}" COPYONLY)
  target_sources(SpoolInstaller PRIVATE "${payload_rc}")
  set_source_files_properties("${payload_rc}" PROPERTIES OBJECT_DEPENDS "${payload_zip};${payload_manifest}")
elseif(APPLE)
  # The payload in Contents/Resources, then an ad-hoc signature over the finished app (as the plugins get one).
  target_sources(SpoolInstaller PRIVATE "${payload_zip}" "${payload_manifest}")
  set_source_files_properties("${payload_zip}" "${payload_manifest}" PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources
    GENERATED TRUE)
  add_custom_command(TARGET SpoolInstaller POST_BUILD
    COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:SpoolInstaller>"
    VERBATIM)
endif()

# ---- tests ----

file(GLOB installer_test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h")
if(installer_test_sources)
  include(Catch)
  # Maps a file as a host maps a module, for the loaded check's test (tests/helper/hold.cpp).
  add_executable(spool_installer_hold "${CMAKE_CURRENT_SOURCE_DIR}/tests/helper/hold.cpp")
  add_executable(spool_installer_tests ${installer_test_sources})
  target_link_libraries(spool_installer_tests PRIVATE spool_installer_core Catch2::Catch2WithMain)
  add_dependencies(spool_installer_tests spool_installer_payload spool_installer_hold)
  target_compile_definitions(spool_installer_tests PRIVATE
    SPOOL_INSTALLER_TEST_HOLDER="$<TARGET_FILE:spool_installer_hold>"
    SPOOL_INSTALLER_TEST_PAYLOAD_ZIP="${payload_zip}"
    SPOOL_INSTALLER_TEST_PAYLOAD_MANIFEST="${payload_manifest}"
    SPOOL_INSTALLER_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/installer-test-out"
    SPOOL_INSTALLER_SNAPSHOT_DIR="${CMAKE_BINARY_DIR}/snapshots")
  if(MSVC)
    target_compile_options(spool_installer_tests PRIVATE /W4 /permissive- /Zc:__cplusplus)
  endif()
  catch_discover_tests(spool_installer_tests
    TEST_PREFIX "installer."
    PROPERTIES LABELS installer TIMEOUT 600
      ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/installer-test-out/logs")

  add_test(NAME installer.silent
    COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:SpoolInstaller>" "-DMANIFEST=${payload_manifest}"
            "-DPRODUCT=${installer_product}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/installer-test-out/silent"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/silent_run.cmake")
  set_tests_properties(installer.silent PROPERTIES LABELS installer TIMEOUT 300
    ENVIRONMENT "SPOOL_LOG_DIR=${CMAKE_CURRENT_BINARY_DIR}/installer-test-out/logs")
endif()
