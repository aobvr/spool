# tools/env.sh - the macOS counterpart of tools\env.cmd. Source it from bash or zsh (". tools/env.sh");
# tools/build.sh and tools/test.sh do. It puts the pinned CMake and Ninja (tools/tools-macos.lock, fetched by
# tools/fetch-tools.sh into ~/.local/spool-tools) first on PATH, and fails (status 3, the shell is left
# open) unless they are the pinned versions. The compiler is Apple clang from the Command Line Tools; full
# Xcode is not needed.

if [ -n "${BASH_VERSION:-}" ]; then
  spool_env_here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
else
  eval 'spool_env_here="$(cd "$(dirname "${(%):-%x}")" && pwd)"'
fi
. "$spool_env_here/macos-common.sh"

spool_env_setup() {
  if [ "$(uname -s)" != Darwin ]; then
    echo "refused: tools/env.sh is for macOS; on Windows use tools\\env.cmd" >&2
    return 3
  fi
  local home cmake_bin ninja_dir cmake_version ninja_version
  home="$(spool_tools_home)"
  cmake_bin="$home/$(spool_lock_value cmake dir)/$(spool_lock_value cmake bin)"
  ninja_dir="$home/$(spool_lock_value ninja dir)"
  if [ ! -x "$cmake_bin/cmake" ] || [ ! -x "$ninja_dir/ninja" ]; then
    echo "refused: CMake or Ninja is not in $home; run tools/fetch-tools.sh cmake ninja first" >&2
    return 3
  fi
  if ! xcrun --find clang++ > /dev/null 2>&1; then
    echo "refused: no clang++; install the Command Line Tools (xcode-select --install)" >&2
    return 3
  fi
  cmake_version="$("$cmake_bin/cmake" --version | head -n 1 | awk '{ print $3 }')"
  ninja_version="$("$ninja_dir/ninja" --version)"
  if [ "$cmake_version" != "$(spool_lock_value cmake version)" ]; then
    echo "refused: $cmake_bin/cmake is $cmake_version, not the pinned $(spool_lock_value cmake version)" >&2
    return 3
  fi
  if [ "$ninja_version" != "$(spool_lock_value ninja version)" ]; then
    echo "refused: $ninja_dir/ninja is $ninja_version, not the pinned $(spool_lock_value ninja version)" >&2
    return 3
  fi
  case ":$PATH:" in
    *":$cmake_bin:$ninja_dir:"*) ;;
    *) PATH="$cmake_bin:$ninja_dir:$PATH"; export PATH ;;
  esac
}

spool_env_setup
