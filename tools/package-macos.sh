#!/bin/bash
# tools/package-macos.sh [--build-dir <dir>] - makes the macOS download of a release (docs/design/installer.md):
#
#   dist/Spool-<version>-macOS.dmg   a compressed disk image holding "Install Spool.app"
#
# from build/mac-release (tools/build.sh release first; the installer app carries the Deck bundle of the same build).
# The app's ad-hoc signature is checked before it goes in, the image is checked with hdiutil verify, and its SHA-256 is
# printed. Nothing is signed with a Developer ID or notarised, so macOS asks the user to allow the app once (System
# Settings > Privacy & Security > Open Anyway).
#
# Exit codes: 0 done, 2 usage error, 3 refused (no app, or its signature does not verify), 4 failed.

set -euo pipefail
. "$(cd "$(dirname "$0")" && pwd)/macos-common.sh"
spool_require_macos

build_dir="$spool_repo_root/build/mac-release"
usage="usage: tools/package-macos.sh [--build-dir <dir>]"
while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir) [ $# -ge 2 ] || spool_usage "$usage"; build_dir="$2"; shift 2 ;;
    -h|--help) echo "$usage"; exit 0 ;;
    *) spool_usage "$usage" ;;
  esac
done

app="$build_dir/installer/SpoolInstaller_artefacts/Release/Install Spool.app"
[ -d "$app" ] || spool_refuse "no installer app at $app (build the release first: tools/build.sh release)"
codesign --verify --strict "$app" || spool_refuse "$app does not pass codesign --verify"
version="$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$app/Contents/Info.plist")"
case "$version" in
  [0-9]*.[0-9]*.[0-9]*) ;;
  *) spool_refuse "the app's version '$version' is not x.y.z" ;;
esac

dist="$spool_repo_root/dist"
image="$dist/Spool-$version-macOS.dmg"
stage="$(mktemp -d "${TMPDIR:-/tmp}/spool-package.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
mkdir -p "$dist"
# ditto keeps the bundle's signature, links and modes as they are.
ditto "$app" "$stage/Install Spool.app"
rm -f "$image"
if ! hdiutil create -quiet -volname "Spool $version" -srcfolder "$stage" -format UDZO -fs HFS+ "$image"; then
  echo "failed: hdiutil create" >&2
  exit 4
fi
if ! hdiutil verify -quiet "$image"; then
  echo "failed: hdiutil verify $image" >&2
  exit 4
fi
echo "$image"
echo "sha256 $(spool_sha256 "$image")"
