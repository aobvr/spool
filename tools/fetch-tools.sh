#!/bin/bash
# tools/fetch-tools.sh [cmake] [ninja] [pluginval]
#
# Fetches the tools tools/tools-macos.lock pins (all of them when none is named) and checks each one
# against the lock. A tool already in place with the pinned hash is left alone. macOS only.
#
#   CMake  -> ~/.local/spool-tools/<dir>        (SPOOL_TOOLS_HOME overrides ~/.local/spool-tools)
#   Ninja  -> ~/.local/spool-tools/<dir>/ninja
#   pluginval -> .tools/pluginval-macos/pluginval.app
#
# Exit codes: 0 every named tool is in place, 2 usage error, 3 refused (a download or file does not
# match the lock, or this is not macOS).

set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
. "$here/macos-common.sh"

spool_require_macos

wanted=("$@")
if [ ${#wanted[@]} -eq 0 ]; then
  wanted=(cmake ninja pluginval)
fi
for tool in "${wanted[@]}"; do
  case "$tool" in
    cmake|ninja|pluginval) ;;
    *) echo "usage: tools/fetch-tools.sh [cmake] [ninja] [pluginval]" >&2; exit 2 ;;
  esac
done

# Downloads the section's url to <dest> and keeps it only if its size and SHA-256 match the lock.
download_checked() {
  local section="$1" dest="$2"
  local url size sha
  url="$(spool_lock_value "$section" url)"
  size="$(spool_lock_value "$section" size)"
  sha="$(spool_lock_value "$section" sha256)"
  case "$url" in https://*) ;; *) spool_refuse "[$section] url is not an https address: $url" ;; esac
  rm -f "$dest.part"
  echo "  download   $url"
  # curl sets no quarantine flag, so nothing here asks Gatekeeper about the files.
  curl --proto '=https' --tlsv1.2 -fsSL --retry 2 --max-time 1200 -o "$dest.part" "$url" \
    || { rm -f "$dest.part"; spool_refuse "the download of $url failed"; }
  local got_size got_sha
  got_size="$(wc -c < "$dest.part" | tr -d ' ')"
  got_sha="$(spool_sha256 "$dest.part")"
  if [ "$got_size" != "$size" ] || [ "$got_sha" != "$sha" ]; then
    rm -f "$dest.part"
    spool_refuse "the download is $got_size bytes with SHA-256 $got_sha, but tools/tools-macos.lock pins $size bytes with SHA-256 $sha; it was deleted"
  fi
  mv "$dest.part" "$dest"
  echo "  archive    $got_size bytes, SHA-256 $got_sha (matches tools/tools-macos.lock)"
}

# Unpacks a checked archive into a new folder next to <target>, then renames it into place.
# <kind> is tar or zip.
unpack_into_place() {
  local kind="$1" archive="$2" target="$3"
  local staging="$target.part-$$"
  if [ -e "$target" ]; then
    spool_refuse "$target exists but is not the pinned copy; move it away and fetch again"
  fi
  mkdir "$staging"
  if [ "$kind" = tar ]; then
    tar -xzf "$archive" -C "$staging"
  else
    # ditto keeps the app bundle's symbolic links and extended attributes as the zip holds them.
    ditto -x -k "$archive" "$staging"
  fi
  mv "$staging" "$target"
}

fetch_cmake() {
  local version dir bin home target stamp sha
  version="$(spool_lock_value cmake version)"
  dir="$(spool_lock_value cmake dir)"
  bin="$(spool_lock_value cmake bin)"
  sha="$(spool_lock_value cmake sha256)"
  home="$(spool_tools_home)"
  target="$home/$dir"
  stamp="$target/.spool-fetched"
  echo "CMake $version, pinned in tools/tools-macos.lock"
  if [ -f "$stamp" ] && [ "$(cat "$stamp")" = "sha256 $sha" ] && [ -x "$target/$bin/cmake" ]; then
    echo "  in place   $target (fetched from the pinned archive); nothing to do"
    return
  fi
  if [ -e "$target" ]; then
    spool_refuse "$target exists but was not fetched from the pinned archive; move it away and fetch again"
  fi
  mkdir -p "$home/downloads"
  local archive="$home/downloads/$(basename "$(spool_lock_value cmake url)")"
  download_checked cmake "$archive"
  unpack_into_place tar "$archive" "$target.unpacked"
  # The archive holds one top folder, <dir>.
  if [ ! -x "$target.unpacked/$dir/$bin/cmake" ]; then
    spool_refuse "the archive does not hold $dir/$bin/cmake"
  fi
  mv "$target.unpacked/$dir" "$target"
  rmdir "$target.unpacked"
  echo "sha256 $sha" > "$stamp"
  rm -f "$archive"
  echo "  in place   $target ($("$target/$bin/cmake" --version | head -n 1)); the archive was deleted"
}

fetch_ninja() {
  local version dir exe exe_sha home target
  version="$(spool_lock_value ninja version)"
  dir="$(spool_lock_value ninja dir)"
  exe="$(spool_lock_value ninja exe)"
  exe_sha="$(spool_lock_value ninja exe_sha256)"
  home="$(spool_tools_home)"
  target="$home/$dir"
  echo "Ninja $version, pinned in tools/tools-macos.lock"
  if [ -x "$target/$exe" ] && [ "$(spool_sha256 "$target/$exe")" = "$exe_sha" ]; then
    echo "  in place   $target/$exe (SHA-256 matches); nothing to do"
    return
  fi
  mkdir -p "$home/downloads"
  local archive="$home/downloads/$(basename "$(spool_lock_value ninja url)")"
  download_checked ninja "$archive"
  unpack_into_place zip "$archive" "$target"
  local got
  got="$(spool_sha256 "$target/$exe")"
  if [ "$got" != "$exe_sha" ]; then
    spool_refuse "$target/$exe has SHA-256 $got, but tools/tools-macos.lock pins $exe_sha; delete $target and fetch again"
  fi
  chmod +x "$target/$exe"
  rm -f "$archive"
  echo "  in place   $target/$exe (ninja $("$target/$exe" --version)); the archive was deleted"
}

fetch_pluginval() {
  local version exe exe_sha target
  version="$(spool_lock_value pluginval version)"
  exe="$(spool_lock_value pluginval exe)"
  exe_sha="$(spool_lock_value pluginval exe_sha256)"
  target="$repo/.tools/pluginval-macos"
  echo "pluginval $version, pinned in tools/tools-macos.lock"
  if [ "$exe_sha" != PENDING ] && [ -x "$target/$exe" ] && [ "$(spool_sha256 "$target/$exe")" = "$exe_sha" ]; then
    echo "  in place   $target/$exe (SHA-256 matches); nothing to do"
    return
  fi
  mkdir -p "$repo/.tools"
  local archive="$repo/.tools/$(basename "$(spool_lock_value pluginval url)")"
  download_checked pluginval "$archive"
  unpack_into_place zip "$archive" "$target"
  if [ ! -f "$target/$exe" ]; then
    spool_refuse "the archive does not hold $exe"
  fi
  local got
  got="$(spool_sha256 "$target/$exe")"
  rm -f "$archive"
  if [ "$exe_sha" = PENDING ]; then
    echo "  in place   $target/$exe"
    echo "  exe_sha256 is PENDING in tools/tools-macos.lock. Record this value there before the first run:"
    echo "             exe_sha256 = $got"
    return
  fi
  if [ "$got" != "$exe_sha" ]; then
    spool_refuse "$target/$exe has SHA-256 $got, but tools/tools-macos.lock pins $exe_sha; delete $target and fetch again"
  fi
  echo "  in place   $target/$exe (SHA-256 matches); the archive was deleted"
}

for tool in "${wanted[@]}"; do
  "fetch_$tool"
done
