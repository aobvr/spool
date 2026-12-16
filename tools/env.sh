# tools/env.sh - the macOS counterpart of tools\env.cmd. Source it (". tools/env.sh"); tools/build.sh
# and tools/test.sh do. It puts the pinned CMake and Ninja (tools/tools-macos.lock, fetched by
# tools/fetch-tools.sh into ~/.local/spool-tools) first on PATH and stops unless they are the pinned
# versions. The compiler is Apple clang from the Command Line Tools; full Xcode is not needed.

. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/macos-common.sh"

spool_require_macos

spool_env_home="$(spool_tools_home)"
spool_env_cmake_bin="$spool_env_home/$(spool_lock_value cmake dir)/$(spool_lock_value cmake bin)"
spool_env_ninja_dir="$spool_env_home/$(spool_lock_value ninja dir)"

if [ ! -x "$spool_env_cmake_bin/cmake" ] || [ ! -x "$spool_env_ninja_dir/ninja" ]; then
  spool_refuse "CMake or Ninja is not in $spool_env_home; run tools/fetch-tools.sh cmake ninja first"
fi
if ! xcrun --find clang++ > /dev/null 2>&1; then
  spool_refuse "no clang++: install the Command Line Tools (xcode-select --install)"
fi

PATH="$spool_env_cmake_bin:$spool_env_ninja_dir:$PATH"
export PATH

spool_env_cmake_version="$(cmake --version | head -n 1 | awk '{ print $3 }')"
spool_env_ninja_version="$(ninja --version)"
if [ "$spool_env_cmake_version" != "$(spool_lock_value cmake version)" ]; then
  spool_refuse "cmake on PATH is $spool_env_cmake_version, not the pinned $(spool_lock_value cmake version)"
fi
if [ "$spool_env_ninja_version" != "$(spool_lock_value ninja version)" ]; then
  spool_refuse "ninja on PATH is $spool_env_ninja_version, not the pinned $(spool_lock_value ninja version)"
fi
