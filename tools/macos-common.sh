# tools/macos-common.sh - helpers shared by the tools/*.sh scripts. Source it; it runs nothing.
#
#   spool_require_macos        stops (exit 3) unless this is macOS
#   spool_refuse <text>        prints "refused: <text>" and exits with 3
#   spool_usage <text>         prints the usage text and exits with 2
#   spool_tools_home           where CMake and Ninja live (~/.local/spool-tools, or SPOOL_TOOLS_HOME)
#   spool_lock_value <section> <key>
#                              a value from tools/tools-macos.lock; stops if it is missing
#   spool_sha256 <file>        the file's SHA-256, lower case
#   spool_preset_name <preset> the macOS preset for tools/build.sh's argument: dev -> mac-dev,
#                              release -> mac-release (mac-dev and mac-release are taken as they are)
#
# Written for the bash 3.2 that macOS ships as /bin/bash; it can also be sourced from zsh, the Mac's login shell.

if [ -n "${BASH_VERSION:-}" ]; then
  spool_tools_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
else
  eval 'spool_tools_dir="$(cd "$(dirname "${(%):-%x}")" && pwd)"'
fi
spool_repo_root="$(cd "$spool_tools_dir/.." && pwd)"

spool_refuse() {
  echo "refused: $*" >&2
  exit 3
}

spool_usage() {
  echo "$*" >&2
  exit 2
}

spool_require_macos() {
  if [ "$(uname -s)" != Darwin ]; then
    spool_refuse "this script is for macOS; on Windows use the tools\\*.cmd and tools\\*.ps1 scripts"
  fi
}

spool_tools_home() {
  echo "${SPOOL_TOOLS_HOME:-$HOME/.local/spool-tools}"
}

spool_lock_value() {
  local section="$1" key="$2" value
  value="$(awk -v want="$section" -v key="$key" '
    { sub(/\r$/, "") }
    /^[ \t]*#/ || /^[ \t]*$/ { next }
    /^\[.*\][ \t]*$/ { s = $0; gsub(/^\[|\][ \t]*$/, "", s); in_section = (s == want); next }
    in_section {
      eq = index($0, "=")
      if (eq == 0) next
      k = substr($0, 1, eq - 1); v = substr($0, eq + 1)
      gsub(/^[ \t]+|[ \t]+$/, "", k); gsub(/^[ \t]+|[ \t]+$/, "", v)
      if (k == key) { print v; exit }
    }' "$spool_tools_dir/tools-macos.lock")"
  if [ -z "$value" ]; then
    spool_refuse "tools/tools-macos.lock has no '$key' in [$section]"
  fi
  echo "$value"
}

spool_sha256() {
  shasum -a 256 "$1" | awk '{ print $1 }'
}

spool_preset_name() {
  case "$1" in
    dev|release) echo "mac-$1" ;;
    mac-dev|mac-release) echo "$1" ;;
    *) spool_usage "unknown preset '$1': use dev or release (the macOS presets mac-dev and mac-release)" ;;
  esac
}
