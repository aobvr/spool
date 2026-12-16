#!/bin/bash
# tools/build.sh <preset> [targets...] - the macOS counterpart of tools\build.cmd.
#
#   tools/build.sh dev                      configures and builds build/mac-dev
#   tools/build.sh dev SpoolDeck_VST3       only the named targets
#   tools/build.sh release
#
# dev and release are the Windows preset names; on macOS they mean the presets mac-dev and
# mac-release (CMakePresets.json), whose trees are build/mac-dev and build/mac-release. The build
# runs SPOOL_JOBS jobs at once (default 4, at most 6: each clang++ of a JUCE module takes about 1 GB).
# A long build keeps the Mac awake with caffeinate, e.g.
#
#   mkdir -p build && nohup caffeinate -i tools/build.sh dev > build/build-dev.log 2>&1 &
#
# which keeps the log in build/, where git does not list it.

set -euo pipefail
. "$(cd "$(dirname "$0")" && pwd)/env.sh"

if [ $# -lt 1 ]; then
  spool_usage "usage: tools/build.sh <dev|release> [targets...]"
fi
preset="$(spool_preset_name "$1")"
shift

jobs="${SPOOL_JOBS:-4}"
case "$jobs" in
  ''|*[!0-9]*) spool_usage "SPOOL_JOBS must be a number, not '$jobs'" ;;
esac
if [ "$jobs" -lt 1 ]; then jobs=1; fi
if [ "$jobs" -gt 6 ]; then jobs=6; fi

cd "$spool_repo_root"
cmake --preset "$preset"
if [ $# -eq 0 ]; then
  cmake --build --preset "$preset" -j "$jobs"
else
  cmake --build --preset "$preset" -j "$jobs" --target "$@"
fi
