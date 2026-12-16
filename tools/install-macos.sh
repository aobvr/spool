#!/bin/bash
# tools/install-macos.sh - installs the development build's VST3 bundles on macOS, the way tools\install.ps1 does on
# Windows (DESIGN 12.4), for the dev identity only.
#
#   tools/install-macos.sh [--preset dev] [--dry-run]
#       installs build/mac-dev's bundles into ~/Library/Audio/Plug-Ins/VST3/Spool Dev
#   tools/install-macos.sh --remove [--dry-run]
#       removes the installed bundles, with the same checks
#
#   --preset dev        the build tree build/mac-<preset> (dev is the only identity installed here)
#   --build-dir <dir>   another build tree instead, such as a lane's
#   --destination <dir> another folder instead of ~/Library/Audio/Plug-Ins/VST3/Spool Dev (for tests)
#   --dry-run           makes every check and lists every action without doing any
#
# What it guarantees:
#   - It refuses, changing nothing, while FL Studio (OsxFL) or Ableton Live runs, and while any process has an
#     installed module it would replace or remove mapped (lsof lists every process that maps the file).
#   - A scanner never meets a half-copied bundle: each bundle is copied beside its place as <name>.vst3.tmp-<id>
#     (ditto, which keeps the bundle's signature and links), checked file by file (SHA-256) and with codesign, and
#     only then renamed into place. An installed bundle is first renamed to <name>.vst3.old-<id> and deleted once
#     the new one is in; if a rename fails, the old one is put back.
#   - One run at a time works in a folder (a lock folder made with mkdir), leftovers of an interrupted run are
#     reported and refused rather than guessed at, and an installed bundle that is a link is never replaced.
#
# The release identity is not installed by this script yet: a release for other Macs needs a Developer ID signature
# and notarisation (README "Build on macOS").
#
# Exit codes: 0 done (or a dry run that would go ahead), 2 usage error, 3 refused (nothing was changed), 4 failed.

set -euo pipefail
. "$(cd "$(dirname "$0")" && pwd)/macos-common.sh"
spool_require_macos

preset=dev
build_dir=
destination="$HOME/Library/Audio/Plug-Ins/VST3/Spool Dev"
dry_run=0
remove=0
usage="usage: tools/install-macos.sh [--preset dev | --build-dir <dir>] [--destination <dir>] [--remove] [--dry-run]"
while [ $# -gt 0 ]; do
  case "$1" in
    --preset) [ $# -ge 2 ] || spool_usage "$usage"; preset="$2"; shift 2 ;;
    --build-dir) [ $# -ge 2 ] || spool_usage "$usage"; build_dir="$2"; shift 2 ;;
    --destination) [ $# -ge 2 ] || spool_usage "$usage"; destination="$2"; shift 2 ;;
    --remove) remove=1; shift ;;
    --dry-run) dry_run=1; shift ;;
    -h|--help) echo "$usage"; exit 0 ;;
    *) spool_usage "$usage" ;;
  esac
done

if [ -z "$build_dir" ]; then
  build_dir="$spool_repo_root/build/$(spool_preset_name "$preset")"
fi
case "$destination" in /*) ;; *) destination="$PWD/$destination" ;; esac
run_id="$(date +%Y%m%d%H%M%S)-$$"

say() { printf '  %-10s %s\n' "$1" "$2"; }
act() {
  # act <label> <text> <command...>: prints the action, and runs it unless this is a dry run.
  local label="$1" text="$2"
  shift 2
  if [ "$dry_run" = 1 ]; then
    say "would $label" "$text"
  else
    say "$label" "$text"
    "$@"
  fi
}

# ---- the build tree and its bundles ----

if [ "$remove" = 0 ]; then
  [ -f "$build_dir/CMakeCache.txt" ] || spool_refuse "$build_dir is not a configured build tree (no CMakeCache.txt); run tools/build.sh dev"
  identity="$(sed -n 's/^SPOOL_IDENTITY:[A-Z]*=//p' "$build_dir/CMakeCache.txt")"
  build_type="$(sed -n 's/^CMAKE_BUILD_TYPE:[A-Z]*=//p' "$build_dir/CMakeCache.txt")"
  if [ "$identity" != dev ]; then
    spool_refuse "$build_dir builds the '$identity' identity; this script installs the dev identity only"
  fi
  bundles=()
  while IFS= read -r -d '' b; do bundles+=("$b"); done < <(find "$build_dir/plugins" -type d -name '*.vst3' -path "*_artefacts/$build_type/VST3/*" -prune -print0 2>/dev/null)
  [ ${#bundles[@]} -gt 0 ] || spool_refuse "no VST3 bundle in $build_dir/plugins; build it first (tools/build.sh dev)"
fi

echo "Spool install (dev identity) $( [ "$remove" = 1 ] && echo "removal " )into $destination$( [ "$dry_run" = 1 ] && echo ", dry run" )"
[ "$remove" = 1 ] || say "build" "$build_dir ($build_type)"

check_bundle() {
  # check_bundle <bundle>: a complete, signed dev bundle; prints its executable's name.
  local b="$1" id exe
  id="$(plutil -extract CFBundleIdentifier raw -o - "$b/Contents/Info.plist" 2>/dev/null)" || spool_refuse "$b has no readable Info.plist"
  case "$id" in com.spool.*.dev) ;; *) spool_refuse "$b is '$id', not a Spool development bundle (com.spool.*.dev)" ;; esac
  exe="$(plutil -extract CFBundleExecutable raw -o - "$b/Contents/Info.plist" 2>/dev/null)" || spool_refuse "$b's Info.plist names no executable"
  [ -f "$b/Contents/MacOS/$exe" ] || spool_refuse "$b has no Contents/MacOS/$exe (a configure makes the folder; only a build puts the module in it)"
  file -b "$b/Contents/MacOS/$exe" | grep -q 'Mach-O.*bundle' || spool_refuse "$b/Contents/MacOS/$exe is not a Mach-O bundle"
  [ -f "$b/Contents/Resources/moduleinfo.json" ] || spool_refuse "$b has no Contents/Resources/moduleinfo.json"
  # The build signs each bundle last, after JUCE writes its moduleinfo.json (cmake/SpoolPlugin.cmake). A bundle built
  # before that was signed too early: building again does nothing while nothing changed, so say how to sign it.
  local why
  if ! why="$(codesign --verify --strict "$b" 2>&1)"; then
    spool_refuse "$b's signature does not verify (codesign --verify --strict: $(printf '%s\n' "$why" | tail -n 1)). Sign it again with: codesign --force --sign - \"$b\""
  fi
  echo "$exe"
}

# ---- what would stop it ----

for host in OsxFL Live; do
  if pgrep -x "$host" > /dev/null; then
    spool_refuse "$( [ "$host" = OsxFL ] && echo "FL Studio" || echo "Ableton Live" ) is running; close it first, so it neither holds nor half-scans a bundle"
  fi
done
if [ -L "$destination" ]; then
  spool_refuse "$destination is a link; it is never followed"
fi
leftovers=()
if [ -d "$destination" ]; then
  while IFS= read -r -d '' f; do leftovers+=("$f"); done < <(find "$destination" -maxdepth 1 \( -name '*.vst3.tmp-*' -o -name '*.vst3.old-*' -o -name '.spool-install.lock' \) -print0)
fi
if [ ${#leftovers[@]} -gt 0 ]; then
  printf '  leftover   %s\n' "${leftovers[@]}" >&2
  spool_refuse "$destination holds what an interrupted run left (above). If no install runs now, look at them: an .old- bundle may be the only copy of the installed one"
fi

# Every process that maps this file (a host that has the module loaded).
holders() {
  lsof -t -- "$1" 2>/dev/null | sort -u | paste -sd ' ' - || true
}

# The installed bundles this run would replace or remove.
targets=()
if [ "$remove" = 1 ]; then
  if [ -d "$destination" ]; then
    while IFS= read -r -d '' b; do targets+=("$b"); done < <(find "$destination" -maxdepth 1 -type d -name '*.vst3' -print0)
  fi
  [ ${#targets[@]} -gt 0 ] || { say "nothing" "no bundle is installed in $destination"; exit 0; }
else
  for b in "${bundles[@]}"; do
    exe="$(check_bundle "$b")"
    say "bundle" "$b"
    targets+=("$destination/$(basename "$b")")
  done
fi
for t in "${targets[@]}"; do
  [ -e "$t" ] || continue
  [ -L "$t" ] && spool_refuse "$t is a link; it is never replaced or followed"
  exe="$(plutil -extract CFBundleExecutable raw -o - "$t/Contents/Info.plist" 2>/dev/null || basename "$t" .vst3)"
  pids="$(holders "$t/Contents/MacOS/$exe")"
  if [ -n "$pids" ]; then
    spool_refuse "$t/Contents/MacOS/$exe is loaded by process $pids ($(ps -o comm= -p ${pids%% *} 2>/dev/null)); close it first"
  fi
done

# ---- the run ----

lock="$destination/.spool-install.lock"
if [ "$dry_run" = 0 ]; then
  mkdir -p "$destination"
  mkdir "$lock" 2>/dev/null || spool_refuse "another install is running in $destination ($lock exists)"
  trap 'rmdir "$lock" 2>/dev/null || true' EXIT
fi

same_files() {
  # same_files <a> <b>: the same relative paths with the same SHA-256, links included as links.
  (cd "$1" && find . \( -type f -o -type l \) | LC_ALL=C sort | while IFS= read -r f; do
     if [ -L "$f" ]; then echo "link $f $(readlink "$f")"; else echo "file $f $(shasum -a 256 "$f" | cut -d' ' -f1)"; fi
   done) > "$destination/.spool-install.lock/a.txt"
  (cd "$2" && find . \( -type f -o -type l \) | LC_ALL=C sort | while IFS= read -r f; do
     if [ -L "$f" ]; then echo "link $f $(readlink "$f")"; else echo "file $f $(shasum -a 256 "$f" | cut -d' ' -f1)"; fi
   done) > "$destination/.spool-install.lock/b.txt"
  cmp -s "$destination/.spool-install.lock/a.txt" "$destination/.spool-install.lock/b.txt"
  local same=$?
  rm -f "$destination/.spool-install.lock/a.txt" "$destination/.spool-install.lock/b.txt"
  return $same
}

if [ "$remove" = 1 ]; then
  for t in "${targets[@]}"; do
    act "remove" "$t" mv "$t" "$t.old-$run_id"
    [ "$dry_run" = 1 ] || rm -rf "$t.old-$run_id"
  done
  say "done" "$( [ "$dry_run" = 1 ] && echo "nothing was changed (dry run)" || echo "removed; rescan plugins in the host to forget them")"
  exit 0
fi

[ -d "$destination" ] || act "mkdir" "$destination" mkdir -p "$destination"
staged=()
for b in "${bundles[@]}"; do
  name="$(basename "$b")"
  tmp="$destination/$name.tmp-$run_id"
  act "copy" "$name -> $tmp" ditto "$b" "$tmp"
  if [ "$dry_run" = 0 ]; then
    if ! same_files "$b" "$tmp" || ! codesign --verify --strict "$tmp" 2>/dev/null; then
      rm -rf "$tmp"
      echo "failed: the copy of $name does not match the build, or its signature does not verify; nothing was installed" >&2
      exit 4
    fi
    say "verified" "$tmp (every file's SHA-256, codesign)"
  fi
  staged+=("$name")
done

swapped=()
undo() {
  for name in "${swapped[@]}"; do
    rm -rf "$destination/$name"
    [ -d "$destination/$name.old-$run_id" ] && mv "$destination/$name.old-$run_id" "$destination/$name"
  done
}
for name in "${staged[@]}"; do
  target="$destination/$name"
  if [ -e "$target" ]; then
    act "aside" "$name -> $name.old-$run_id" mv "$target" "$target.old-$run_id" || { undo; echo "failed: could not move $target aside; put back what was swapped" >&2; exit 4; }
  fi
  act "install" "$target" mv "$destination/$name.tmp-$run_id" "$target" || {
    [ -d "$target.old-$run_id" ] && mv "$target.old-$run_id" "$target"
    undo
    echo "failed: could not rename the new $name into place; the old bundles are back" >&2
    exit 4
  }
  swapped+=("$name")
done
for name in "${staged[@]}"; do
  if [ -d "$destination/$name.old-$run_id" ]; then
    act "delete" "$name.old-$run_id (the bundle it replaced)" rm -rf "$destination/$name.old-$run_id"
  fi
done
if [ "$dry_run" = 1 ]; then
  say "done" "nothing was changed (dry run)"
else
  say "done" "installed; in FL Studio, rescan plugins (Options > Manage plugins > Find installed plugins) to see Spool Deck (dev)"
fi
