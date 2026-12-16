#!/bin/bash
# tools/pluginval.sh - runs the pinned pluginval on one of Spool's built plugins on macOS, as tools\pluginval.ps1
# does on Windows (DESIGN 13.7; PLAN T1.12).
#
#   tools/pluginval.sh [--preset dev] [--plugin Deck] [--strictness 10]
#   tools/pluginval.sh --build-dir build/mac-dev --quiet
#   tools/pluginval.sh --fetch
#
#   --preset dev|release   the build tree build/mac-<preset>; default dev
#   --build-dir <dir>      another build tree instead
#   --plugin <kind>        Deck (default), or Host once it exists
#   --strictness <1..10>   pluginval's strictness level; default 10
#   --out <dir>            this run's folder; default <build>/validation/pluginval-<kind>. It is emptied at the start
#                          of a run, but only if an earlier run of this script made it
#   --timeout-minutes <n>  ends pluginval after this long; default 30
#   --quiet                prints only the summary (pluginval.log has everything)
#   --dry-run              makes every check and prints the command without running it
#   --fetch                only fetches the pinned pluginval (tools/fetch-tools.sh pluginval)
#
# Headless always (--skip-gui-tests): pluginval's editor tests open windows, which a run over SSH cannot, and which
# are a by-hand run at the Mac (pluginval --validate ... without --skip-gui-tests) as on Windows.
#
# pluginval is the copy in .tools/pluginval-macos that tools/tools-macos.lock pins: its SHA-256 is checked before every
# run and any other copy is refused. The plugin's own log goes to <out>/logs (SPOOL_LOG_DIR, unless the caller set
# it), and pluginval's options are cleared from the environment for the run, so only this command line decides.
#
# It passes when pluginval exits with 0 and its JSON report lists at least one test, all passed, at this strictness.
#
# Exit codes: 0 passed (or a dry run, or a fetch), 2 usage error, 3 refused (no build tree, bundle or pinned
# pluginval), 4 failed.

set -euo pipefail
. "$(cd "$(dirname "$0")" && pwd)/macos-common.sh"
spool_require_macos

preset=dev
build_dir=
plugin=Deck
strictness=10
out=
timeout_minutes=30
quiet=0
dry_run=0
usage="usage: tools/pluginval.sh [--preset dev|release | --build-dir <dir>] [--plugin Deck] [--strictness 1..10] [--out <dir>] [--timeout-minutes <n>] [--quiet] [--dry-run] | --fetch"
while [ $# -gt 0 ]; do
  case "$1" in
    --fetch) [ $# -eq 1 ] || spool_usage "--fetch only fetches pluginval; give it alone"; exec "$spool_tools_dir/fetch-tools.sh" pluginval ;;
    --preset) [ $# -ge 2 ] || spool_usage "$usage"; preset="$2"; shift 2 ;;
    --build-dir) [ $# -ge 2 ] || spool_usage "$usage"; build_dir="$2"; shift 2 ;;
    --plugin) [ $# -ge 2 ] || spool_usage "$usage"; plugin="$2"; shift 2 ;;
    --strictness) [ $# -ge 2 ] || spool_usage "$usage"; strictness="$2"; shift 2 ;;
    --out) [ $# -ge 2 ] || spool_usage "$usage"; out="$2"; shift 2 ;;
    --timeout-minutes) [ $# -ge 2 ] || spool_usage "$usage"; timeout_minutes="$2"; shift 2 ;;
    --quiet) quiet=1; shift ;;
    --dry-run) dry_run=1; shift ;;
    -h|--help) echo "$usage"; exit 0 ;;
    *) spool_usage "$usage" ;;
  esac
done
case "$strictness" in [1-9]|10) ;; *) spool_usage "--strictness must be 1 to 10, not '$strictness'" ;; esac
case "$timeout_minutes" in ''|*[!0-9]*) spool_usage "--timeout-minutes must be a number of minutes" ;; esac
case "$plugin" in
  Deck) suffix=deck ;;
  Host) suffix=host ;;
  *) spool_usage "--plugin must be Deck or Host, not '$plugin'" ;;
esac

# ---- the pinned pluginval ----

version="$(spool_lock_value pluginval version)"
exe="$spool_repo_root/.tools/pluginval-macos/$(spool_lock_value pluginval exe)"
exe_sha="$(spool_lock_value pluginval exe_sha256)"
[ "$exe_sha" != PENDING ] || spool_refuse "tools/tools-macos.lock has no exe_sha256 for pluginval yet; fetch it and record the value fetch-tools.sh prints"
[ -x "$exe" ] || spool_refuse "pluginval $version is not in .tools/pluginval-macos; run tools/pluginval.sh --fetch"
got="$(spool_sha256 "$exe")"
[ "$got" = "$exe_sha" ] || spool_refuse "$exe has SHA-256 $got, not the $exe_sha tools/tools-macos.lock pins; delete .tools/pluginval-macos and fetch again"

# ---- the build tree and the bundle ----

if [ -z "$build_dir" ]; then
  build_dir="$spool_repo_root/build/$(spool_preset_name "$preset")"
fi
build_dir="$(cd "$build_dir" 2>/dev/null && pwd)" || spool_refuse "no build tree at $build_dir; run tools/build.sh first"
[ -f "$build_dir/CMakeCache.txt" ] || spool_refuse "$build_dir is not a configured build tree (no CMakeCache.txt)"
identity="$(sed -n 's/^SPOOL_IDENTITY:[A-Z]*=//p' "$build_dir/CMakeCache.txt")"
build_type="$(sed -n 's/^CMAKE_BUILD_TYPE:[A-Z]*=//p' "$build_dir/CMakeCache.txt")"
want_id="com.spool.$suffix"
[ "$identity" = dev ] && want_id="$want_id.dev"
bundle=
while IFS= read -r -d '' b; do
  id="$(plutil -extract CFBundleIdentifier raw -o - "$b/Contents/Info.plist" 2>/dev/null || true)"
  if [ "$id" = "$want_id" ]; then
    [ -z "$bundle" ] || spool_refuse "more than one $plugin bundle in $build_dir: $bundle and $b"
    bundle="$b"
  fi
done < <(find "$build_dir/plugins" -type d -name '*.vst3' -path "*_artefacts/$build_type/VST3/*" -prune -print0 2>/dev/null)
[ -n "$bundle" ] || spool_refuse "no $plugin bundle ($want_id) in $build_dir; build it first (tools/build.sh $preset)"
module="$bundle/Contents/MacOS/$(plutil -extract CFBundleExecutable raw -o - "$bundle/Contents/Info.plist")"
[ -f "$module" ] || spool_refuse "$bundle has no module binary $module; build it first"

# ---- the run ----

[ -n "$out" ] || out="$build_dir/validation/pluginval-$plugin"
case "$out" in /*) ;; *) out="$PWD/$out" ;; esac
log_dir="${SPOOL_LOG_DIR:-$out/logs}"
args=(validate --strictness-level "$strictness" --skip-gui-tests --output-dir "$out"
      --json-results "$out/results.json" --junit-xml "$out/results.xml" "$bundle")

echo "pluginval $version at strictness $strictness, headless (--skip-gui-tests), on $(basename "$bundle") ($identity identity, $build_type)"
echo "  bundle     $bundle"
echo "  pluginval  $exe (SHA-256 matches tools/tools-macos.lock)"
echo "  output     $out"
echo "  env        SPOOL_LOG_DIR=$log_dir$( [ -n "${SPOOL_LOG_DIR:-}" ] && echo " (set by the caller)" )"
if [ "$dry_run" = 1 ]; then
  echo "  would run  $exe ${args[*]}"
  exit 0
fi

# The folder is emptied only if a run of this script made it (its marker file is there).
if [ -d "$out" ]; then
  [ -f "$out/.spool-pluginval" ] || spool_refuse "$out exists and was not made by this script; give another --out"
  find "$out" -mindepth 1 -delete
fi
mkdir -p "$out" "$log_dir"
: > "$out/.spool-pluginval"
{
  echo "command: $exe ${args[*]}"
  echo "started: $(date '+%Y-%m-%d %H:%M:%S')"
  echo "environment: SPOOL_LOG_DIR=$log_dir"
} > "$out/command.txt"

# pluginval 2.0 reads each of its options from an environment variable too (the names tools\pluginval.ps1 lists).
for name in CONFIG VALIDATE STRICTNESS_LEVEL TIMEOUT_MS REPEAT RANDOMISE VERBOSE SKIP_GUI_TESTS SAMPLE_RATES \
            BLOCK_SIZES DATA_FILE OUTPUT_DIR OUTPUT_FILENAME JUNIT_XML JSON_RESULTS DISABLED_TESTS RANDOM_SEED RTCHECK \
            PLUGIN RECORD_MISSING; do
  unset "$name"
done
export SPOOL_LOG_DIR="$log_dir"

# In its own process group, so a timeout ends pluginval and whatever it started.
set +e
set -m
if [ "$quiet" = 1 ]; then
  "$exe" "${args[@]}" > "$out/pluginval.log" 2>&1 &
else
  "$exe" "${args[@]}" 2>&1 | tee "$out/pluginval.log" &
fi
pid=$!
set +m
deadline=$(( $(date +%s) + timeout_minutes * 60 ))
timed_out=0
while kill -0 "$pid" 2>/dev/null; do
  if [ "$(date +%s)" -ge "$deadline" ]; then
    timed_out=1
    kill -TERM -- "-$pid" 2>/dev/null
    sleep 5
    kill -KILL -- "-$pid" 2>/dev/null
    break
  fi
  sleep 1
done
wait "$pid"
code=$?
set -e

verdict="$(/usr/bin/python3 -I - "$out/results.json" "$strictness" <<'PY'
import json, sys
path, strictness = sys.argv[1], sys.argv[2]
try:
    report = json.load(open(path))
except Exception as e:
    print("PROBLEM it wrote no readable JSON report (%s)" % e)
    sys.exit(0)
s = report.get("summary") or {}
tests, passed, failed, errors = (int(s.get(k, 0)) for k in ("tests", "passed", "failed", "errors"))
print("COUNTS %d of %d tests passed, %d failed, %d errors" % (passed, tests, failed, errors))
if tests < 1:
    print("PROBLEM its report lists no test")
if failed or errors or passed != tests:
    print("PROBLEM its report says %d of %d passed, %d failed, %d errors" % (passed, tests, failed, errors))
for t in report.get("tests") or []:
    if t and t.get("status") != "passed":
        print("PROBLEM %s: %s %s" % (t.get("status"), t.get("name"), " / ".join(str(m) for m in (t.get("messages") or [])[:5])))
level = str((report.get("properties") or {}).get("strictness_level", ""))
if level != strictness:
    print("PROBLEM its report gives strictness level '%s', not %s" % (level, strictness))
PY
)"
problems="$(printf '%s\n' "$verdict" | sed -n 's/^PROBLEM //p')"
counts="$(printf '%s\n' "$verdict" | sed -n 's/^COUNTS //p')"
[ "$timed_out" = 0 ] || problems="$(printf 'it ran past %s minutes and was ended\n%s' "$timeout_minutes" "$problems")"
[ "$code" = 0 ] || problems="$(printf 'it exited with %s\n%s' "$code" "$problems")"
problems="$(printf '%s\n' "$problems" | sed '/^$/d')"

{
  if [ -z "$problems" ]; then echo "PASSED: $counts"; else echo "FAILED: ${counts:-no report}"; printf '  %s\n' "$problems"; fi
} | tee "$out/summary.txt"
[ -z "$problems" ] || exit 4
