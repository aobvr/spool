#!/bin/bash
# tools/test.sh <preset> [label] - the macOS counterpart of tools\test.cmd.
#
#   tools/test.sh dev           every test except the labels bench, fakehost-stress and matrix
#   tools/test.sh dev core      only the label core (likewise deck, fakehost-self, fakehost-deck, ...)
#
# dev and release mean the presets mac-dev and mac-release, as in tools/build.sh. Build first.

set -euo pipefail
. "$(cd "$(dirname "$0")" && pwd)/env.sh"

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
  spool_usage "usage: tools/test.sh <dev|release> [label]"
fi
preset="$(spool_preset_name "$1")"

cd "$spool_repo_root"
if [ $# -eq 1 ]; then
  ctest --preset "$preset" -LE "bench|fakehost-stress|matrix"
else
  ctest --preset "$preset" -L "^$2\$"
fi
