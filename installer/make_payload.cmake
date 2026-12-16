# installer/make_payload.cmake: packs a plugin bundle for the installer (docs/design/installer.md, "How it is built").
#
#   cmake -D BUNDLE=<bundle dir> -D ZIP=<out.zip> -D MANIFEST=<out.txt> -P make_payload.cmake
#
# Writes MANIFEST, one line per file of the bundle, sorted:
#   <sha256> <size in bytes> <path from the bundle's parent, with forward slashes>
# and ZIP, the bundle zipped with its folder ("Spool Deck.vst3/Contents/..."). The installer checks the zip against the
# manifest when it starts, and every unpacked file against it before renaming anything into place. A bundle holding a
# symbolic link or an empty name is refused: the installer writes plain files only.

foreach(var BUNDLE ZIP MANIFEST)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "make_payload.cmake: -D ${var}=... is missing")
  endif()
endforeach()

get_filename_component(bundle "${BUNDLE}" ABSOLUTE)
if(NOT IS_DIRECTORY "${bundle}")
  message(FATAL_ERROR "make_payload.cmake: no bundle at ${bundle}")
endif()
get_filename_component(bundle_name "${bundle}" NAME)
get_filename_component(bundle_parent "${bundle}" DIRECTORY)
if(NOT bundle_name MATCHES "\\.vst3$")
  message(FATAL_ERROR "make_payload.cmake: ${bundle_name} is not a .vst3 bundle")
endif()

file(GLOB_RECURSE files LIST_DIRECTORIES false RELATIVE "${bundle_parent}" "${bundle}/*")
list(SORT files)
if(NOT files)
  message(FATAL_ERROR "make_payload.cmake: ${bundle} is empty")
endif()

set(lines "")
foreach(file IN LISTS files)
  if(IS_SYMLINK "${bundle_parent}/${file}")
    message(FATAL_ERROR "make_payload.cmake: ${file} is a symbolic link; the installer writes plain files only")
  endif()
  file(SHA256 "${bundle_parent}/${file}" hash)
  file(SIZE "${bundle_parent}/${file}" size)
  string(APPEND lines "${hash} ${size} ${file}\n")
endforeach()

get_filename_component(zip_dir "${ZIP}" DIRECTORY)
get_filename_component(manifest_dir "${MANIFEST}" DIRECTORY)
file(MAKE_DIRECTORY "${zip_dir}" "${manifest_dir}")

# Each written under a temporary name and renamed, so an interrupted run leaves no half-written payload that a later
# build would take as up to date.
file(REMOVE "${ZIP}.part")
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E tar cf "${ZIP}.part" --format=zip -- "${bundle_name}"
  WORKING_DIRECTORY "${bundle_parent}"
  RESULT_VARIABLE zipped)
if(NOT zipped EQUAL 0)
  message(FATAL_ERROR "make_payload.cmake: zipping ${bundle_name} failed (${zipped})")
endif()
file(WRITE "${MANIFEST}.part" "${lines}")
file(RENAME "${ZIP}.part" "${ZIP}")
file(RENAME "${MANIFEST}.part" "${MANIFEST}")
list(LENGTH files count)
message(STATUS "Installer payload: ${bundle_name}, ${count} files")
