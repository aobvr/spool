<#
.SYNOPSIS
  The FL render checks of the Deck's export print and of its EFFECT-role render (DESIGN 13.5; PLAN T3.09): renders
  the test projects with FL's command line, finds FL's WAV, the Deck's print and the Deck's log of each, compares
  them, and writes a report.

.DESCRIPTION
  Ask the user first, and run it only after they have saved and closed FL Studio: it renders through FL's command
  line (tools\fl-render.ps1), which refuses while FL64.exe runs and never closes FL. FL's windows show during each
  render ("Rendering: 1/4"); they must not be closed. On this PC Windows PowerShell's execution policy is Restricted,
  so give it -ExecutionPolicy Bypass for the run (nothing is changed):

    powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3 -DryRun
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-checks.ps1 -Set ms3 -Recheck build\fl-checks\ms3-20261212-101500

  -Set           the set of checks in tests\fl\expect.json. ms3 is the only one: the 13.5 rows "Print, neutral
                 Master", "Print, Master fader automated", "No render notification" and "EFFECT role, Leave
                 remainder" (the ms2 rows, equivalence and cold start, were parked with the Host on 2026-12-11)
  -Preset        the build tree that holds tools\spool_wavtool.exe and tools\spool_deckprint.exe: build\<preset>
                 (dev). -BuildDir names a tree instead
  -Out           the run's folder; default build\fl-checks\<set>-<yyyymmdd-hhmmss>
  -Expect        the thresholds file; default tests\fl\expect.json
  -ProjectDir    the folder of the test projects; default the set's project_dir (tests\fl)
  -PrintRoot     the folders the Deck's prints may go to, instead of the set's print_roots (see "The Deck's print")
  -DeckBundle    the Deck for the file-print check; default the -Preset tree's Spool Deck (dev).vst3
  -Recheck       checks the renders of an earlier run again (that run's folder) without rendering: the report
                 goes to a new checks-<time> folder in it. For thresholds changed after a run
  -DryRun        makes every check, says what it would render and compare, and renders, compares and writes
                 nothing. The renderer's own dry run (fl-render.ps1 -DryRun) runs too
  -RenderScript  the renderer, called as fl-render.ps1 is (-Project, -Out, -SampleRate, -DryRun); default
                 tools\fl-render.ps1. Only the self-test (tests\flchecks) gives another, a fake that writes WAV
                 fixtures; with it the FL check below is skipped
  -FlProcessName the process that must not be running, FL64 (the self-test names another)
  -DefaultLogDir where the development Deck logs when SPOOL_LOG_DIR does not reach FL's process:
                 %LOCALAPPDATA%\Spool\logs (plugins\common\Log.h). A log that appears or grows there during a
                 render is taken as that render's when its own folder has none, with a note (read only)

  What it does, in order:
    1. Reads the set. Refuses while a test project is missing: they are built from scratch with desktop control
       at the FL session (PLAN T3.09 step 1), never from the user's own projects or template; expect.json says
       what each must hold. Refuses without spool_wavtool.exe in the build tree, and while FL runs.
    2. Renders each project with fl-render.ps1 (-SampleRate from the set) into <out>\<project>\<project>.wav. For
       each render it lists the prints under the print roots before and after, and points SPOOL_LOG_DIR at
       <out>\<project>\logs, so the development Deck in FL's process logs there. render.json records it all. If
       the renderer refuses (FL was opened meanwhile), the remaining projects are not rendered.
    3. Runs the set's checks (below) in <out>\checks and writes report.md and report.json there.

  The Deck in the test projects. A command-line render loads each project fresh, so the Deck comes back as 11.2
  reopens it: saved in THRU, with its print arming off; saved in TAPE without restoreTape, in THRU waiting for its
  resume button, its arming suspended until the button is pressed, which a render cannot do. Either way it prints
  nothing and plays no TAPE. So the projects are saved with TAPE engaged and restoreTape on (expect.json's holds
  lines), and each Deck project's first check (log_reopened) reads the Deck's "state restored" line in the render's
  log. Where no print appeared, the sidecar checks quote that line's reason too. One project is saved in THRU on
  purpose: the reference of the EFFECT row (effect_playout_thru), whose render must be the original. The
  slowed_original check reads that from the same line of its log, and compares nothing without it.

  The Deck's print (the sidecar). A command-line render has no project name in FL's window title (M28): the title
  reads "FL Studio 2026", then "Rendering: 1/4". So a Deck whose project field is empty names its print "untitled"
  and puts it in <print folder>\untitled\, and a Deck whose field is set uses that name. The harness does not depend
  on either. Its rule: the sidecar of a render is the one complete print (a .wav that is not a .partial.wav) that
  appeared under the print roots during that render, absent from the listing taken just before it and present just
  after. Names are never read to find it. Where several appeared (another Deck printing meanwhile), the one in the
  folder of the project's print_project is taken if it is the only one there; otherwise the check fails and lists
  them. A new .partial.wav alone is PRINT INCOMPLETE. The print roots are the set's print_roots: the test projects'
  own print folder ({repo}\build\fl-checks\prints, set in each test project's Deck) and {deck_default}, where a Deck
  without its own folder prints (settings.json's printFolder, else Documents\Spool\Prints), so a project saved
  without its folder still works. A trim in the sidecar's name ("[24b -2.3dB]") is applied to the resample it is
  compared with.

  The checks (kinds in expect.json):
    log_reopened         the development Deck's log in the render: its last "state restored" line says it reopened
                         in TAPE (saved in TAPE with restoreTape on), not in THRU (saved in THRU) or in THRU waiting
                         for its resume button (saved in TAPE without restoreTape). Without it the sidecar checks
                         find no print, and the no-notify row's FL file would pass for nothing (no TAPE head)
    identical            FL's file of one project against another's: every sample equal over the frames both
                         have (spool_wavtool diff), and the length difference reported against the expected one.
                         "Print, neutral Master": the project with the Deck against the same project with the Deck
                         removed (print_nodeck.flp); FL's file must be the original, the held speed never in it
    sidecar              the sidecar against FL's file resampled at the project's speed by spool_wavtool print (the
                         Deck's own print code, bit for bit: tests\flchecks print_parity), compared with
                         spool_wavtool compare --lowpass 18000 --align subsample: the residual below the thresholds
                         (dB relative to the resample), the head aligned (|lag| within max_abs_lag), the sidecar
                         complete and of the expected length
    sidecar_fade         the same before the Master fader's fade, and a large residual in the fade: the print is
                         taken before the fader, so it differs exactly there
    file_print           the Deck's own file print of FL's file (spool_deckprint: the built Deck in the fake host,
                         outside FL) against the same resample: identical. "The file print of FL's own file matches"
    log_detector         the development Deck's log in FL's render names the render detector the set expects
    head_then_identical  FL's file of one project against another's: equal after the head (the late detector's up
                         to 2 s of TAPE output, 6.8.4), and where the head's difference ends
    sidecar_info         whether a sidecar appeared, with its length (information only)
    log_playout          the development Deck's log in an EFFECT-role render says that the stop at the song's end
                         began a play-out ("the transport stopped at w=X in the EFFECT render: TAPE plays out N s of
                         slowed audio, then stops") and that the Deck played it to its end: a "state ... -> STOPPED
                         at w=Y" line, Y after X, before the "render ended" line. N is the expected length, and
                         (Y - X) / the render's sample rate agrees with N. Its failures are told apart: no play-out
                         line (the Deck did not play out), no STOPPED line before the render's end (the host ended
                         the render during the play-out), N out of range, the STOPPED line not N s after the stop.
                         A log that stops after the STOPPED line, with no "render ended" line, passes with a note:
                         the STOPPED line N s after the stop is the play-out's end
    slowed_original      FL's file of an EFFECT-role render against FL's file of a reference project, the same
                         project with the Deck in THRU, slowed at the project's speed by spool_wavtool print and
                         compared with spool_wavtool compare --lowpass 16000 --align subsample. First, FL's file runs
                         at least min_extra_seconds past the reference's end; otherwise "the slowed backlog was cut",
                         the fault this row is for. Then the residual below the thresholds, the lag the Deck's
                         latency slowed (latency_frames x (1 / r - 1), within max_lag_error), and the length that of
                         the slowed reference. The reference must be a THRU render: its Deck's log says "state
                         restored: THRU", or nothing is compared

  Not checked here, but at the FL session: the Print panel's pre-fader line (fade row; 8.7) and the late
  detector's sticky note (no-notify row), both in the Deck's window, and the MS3 manual checklist. That no "slowed
  audio were cut" note follows a play-out (EFFECT row; 6.8.4) is for the Deck's window too, after an export from
  FL's window: a command-line render shows none, and until it is seen there it rests on the fake-host scenario
  deck.19.

  Exit codes: 0 every required check passed; 1 a check failed or could not run (report.md says which); 2 usage
  error; 3 refused (a test project is missing, FL is running, a tool is not built); 4 failed (an error).
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$Set,
  [string]$Preset = 'dev',
  [string]$BuildDir,
  [string]$Out,
  [string]$Expect,
  [string]$ProjectDir,
  [string[]]$PrintRoot,
  [string]$DeckBundle,
  [string]$Recheck,
  [switch]$DryRun,
  [string]$RenderScript,
  [string]$FlProcessName = 'FL64',
  [string]$DefaultLogDir
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

$Invariant = [System.Globalization.CultureInfo]::InvariantCulture
$KnownKinds = @('log_reopened', 'identical', 'sidecar', 'sidecar_fade', 'file_print', 'log_detector', 'head_then_identical', 'sidecar_info',
                'log_playout', 'slowed_original')
# The development Deck's log lines (plugins\deck\Processor.cpp): logEvent's RenderStarted, and setStateInformation's
# "state restored" line. expect.json's log section may give others.
$DefaultDetectedPattern = 'render detected by (?<detector>.+?) at w='
$DefaultRestoredPattern = 'state restored: (?<mode>TAPE|THRU)(?<resume> \(reopened in THRU, resume offered\))?, speed (?<speed>[-+]?[0-9.]+) c'
# logEvent's PlayOut, State (into STOPPED) and RenderEnded, for log_playout. w counts the Deck's input samples.
$DefaultPlayoutPattern = 'the transport stopped at w=(?<w>[0-9]+) in the EFFECT render: TAPE plays out (?<seconds>[0-9.]+) s of slowed audio, then stops'
$DefaultStoppedPattern = 'state (?<from>.+?) -> STOPPED at w=(?<w>[0-9]+)'
$DefaultEndedPattern = 'render ended \((?<detector>.+?)\) at w=(?<w>[0-9]+)'
$script:ChecksFailed = $false

# ------------------------------------------------------------------------------------------------
# Small helpers

# A member of a parsed JSON object, or $Default when it is absent or null.
function Get-JsonValue {
  param($Object, [Parameter(Mandatory = $true)][string]$Name, $Default = $null)
  if ($null -eq $Object) { return $Default }
  $p = $Object.PSObject.Properties[$Name]
  if ($null -eq $p -or $null -eq $p.Value) { return $Default }
  return $p.Value
}

function Read-JsonFile {
  param([Parameter(Mandatory = $true)][string]$Path)
  return ([System.IO.File]::ReadAllText($Path, [System.Text.Encoding]::UTF8) | ConvertFrom-Json)
}

function Write-TextFile {
  param([Parameter(Mandatory = $true)][string]$Path, [Parameter(Mandatory = $true)][AllowEmptyString()][string]$Text)
  [System.IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding $false))
}

function Format-Number {
  param($Value, [string]$Format = 'G17')
  if ($null -eq $Value) { return 'null' }
  return ([double]$Value).ToString($Format, $Invariant)
}

function Format-Db {
  param($Value)
  if ($null -eq $Value) { return '-inf' }
  return ([double]$Value).ToString('0.00', $Invariant)
}

# Runs a program and returns its exit code and output; never throws for what it writes to stderr (Windows
# PowerShell turns native stderr into errors when it is redirected).
function Invoke-NativeTool {
  param([Parameter(Mandatory = $true)][string]$Exe, [string[]]$Arguments = @(), [string]$LogFile)
  $previous = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  try {
    $lines = @(& $Exe @Arguments 2>&1 | ForEach-Object { [string]$_ })
    $code = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $previous
  }
  $text = $lines -join "`r`n"
  if ($LogFile) {
    $quoted = @($Arguments | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } })
    $entry = "> `"$Exe`" $($quoted -join ' ')`r`n$text`r`n(exit $code)`r`n`r`n"
    [System.IO.File]::AppendAllText($LogFile, $entry, (New-Object System.Text.UTF8Encoding $false))
  }
  return [pscustomobject]@{ Code = $code; Text = $text }
}

# {repo}, {documents} and {deck_default} in a configured path. {deck_default} is where a Deck without its own
# print folder prints: settings.json's printFolder (%APPDATA%\Spool\settings.json, read only), else the Deck's
# default, Documents\Spool\Prints (PrintService::defaultPrintFolder).
function Get-DeckDefaultPrintRoot {
  $settings = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'Spool\settings.json'
  if (Test-Path -LiteralPath $settings -PathType Leaf) {
    try {
      $folder = Get-JsonValue (Read-JsonFile $settings) 'printFolder'
      if ($folder -and [System.IO.Path]::IsPathRooted([string]$folder)) { return [string]$folder }
    } catch {
      # An unreadable settings file: the Deck falls back to its default too.
    }
  }
  return (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Spool\Prints')
}

function Expand-SpoolPathTokens {
  param([Parameter(Mandatory = $true)][string]$Text)
  $t = $Text.Replace('{repo}', $SpoolRepoRoot).Replace('{documents}', [Environment]::GetFolderPath('MyDocuments'))
  if ($t.Contains('{deck_default}')) { $t = $t.Replace('{deck_default}', (Get-DeckDefaultPrintRoot)) }
  if (-not [System.IO.Path]::IsPathRooted($t)) { $t = Join-Path $SpoolRepoRoot $t }
  return (ConvertTo-SpoolFullPath $t)
}

# Every .wav under the print roots (recursively), by full path: its size and last write time.
function Get-PrintListing {
  param([string[]]$Roots)
  $listing = @{}
  foreach ($root in $Roots) {
    if (-not (Test-Path -LiteralPath $root -PathType Container)) { continue }
    foreach ($f in @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter '*.wav' -ErrorAction SilentlyContinue)) {
      $listing[$f.FullName] = [pscustomobject]@{ Bytes = $f.Length; Written = $f.LastWriteTimeUtc.ToString('o') }
    }
  }
  return $listing
}

# The prints that appeared between two listings: complete prints and .partial.wav files apart.
function Compare-PrintListing {
  param([hashtable]$Before, [hashtable]$After)
  $prints = New-Object System.Collections.Generic.List[object]
  $partials = New-Object System.Collections.Generic.List[object]
  foreach ($path in @($After.Keys | Sort-Object)) {
    if ($Before.ContainsKey($path)) { continue }
    $item = [pscustomobject]@{ path = $path; bytes = $After[$path].Bytes; written = $After[$path].Written }
    if ($path -like '*.partial.wav') { $partials.Add($item) } else { $prints.Add($item) }
  }
  return [pscustomobject]@{ Prints = $prints.ToArray(); Partials = $partials.ToArray() }
}

# Every .log directly in a folder, by full path: its size and last write time.
function Get-LogListing {
  param([string]$Folder)
  $listing = @{}
  if ($Folder -and (Test-Path -LiteralPath $Folder -PathType Container)) {
    foreach ($f in @(Get-ChildItem -LiteralPath $Folder -File -Filter '*.log' -ErrorAction SilentlyContinue)) {
      $listing[$f.FullName] = '{0}|{1}' -f $f.Length, $f.LastWriteTimeUtc.Ticks
    }
  }
  return $listing
}

# The SHA-256 of a bundle's module binary, or $null.
function Get-BundleModuleHash {
  param([string]$Bundle)
  if (-not $Bundle) { return $null }
  $module = Join-Path $Bundle ('Contents\x86_64-win\' + (Split-Path -Leaf $Bundle))
  if (-not (Test-Path -LiteralPath $module -PathType Leaf)) { return $null }
  try { return (Get-FileHash -LiteralPath $module -Algorithm SHA256).Hash } catch { return $null }
}

# ------------------------------------------------------------------------------------------------
# The set

# A field of a log_playout or slowed_original check in expect.json: it must be there and be a number.
function Assert-CheckNumber {
  param($Check, [Parameter(Mandatory = $true)][string]$Name, [switch]$Positive, [switch]$NotNegative)
  $what = "Check '$($Check.id)' ($($Check.kind))"
  $value = Get-JsonValue $Check $Name
  if ($null -eq $value) { Stop-SpoolUsage "$what needs $Name in expect.json: a number." }
  # Get-JsonValue's return unrolls a list of one, which would pass as its number: the property itself is read.
  if ($Check.PSObject.Properties[$Name].Value -is [array]) { Stop-SpoolUsage "${what}: $Name must be a number, not a list." }
  $isNumber = $false
  foreach ($type in @([int], [long], [double], [decimal], [single])) { if ($value -is $type) { $isNumber = $true } }
  if (-not $isNumber) { Stop-SpoolUsage "${what}: $Name must be a number, not '$value'." }
  if ($Positive -and [double]$value -le 0) { Stop-SpoolUsage "${what}: $Name must be above 0, not $(Format-Number $value 'R')." }
  if ($NotNegative -and [double]$value -lt 0) { Stop-SpoolUsage "${what}: $Name must not be negative ($(Format-Number $value 'R'))." }
}

# What expect.json must give a log_playout or slowed_original check.
function Assert-CheckFields {
  param($Check, [hashtable]$ProjectsByName)
  $what = "Check '$($Check.id)' ($($Check.kind))"
  switch ($Check.kind) {
    'log_playout' {
      if (-not (Get-JsonValue $Check 'project')) { Stop-SpoolUsage "$what needs a project in expect.json: the EFFECT-role project whose log it reads." }
      Assert-CheckNumber $Check 'expect_playout_seconds' -Positive
      Assert-CheckNumber $Check 'playout_tolerance_seconds' -NotNegative
      Assert-CheckNumber $Check 'max_stop_difference_seconds' -NotNegative
    }
    'slowed_original' {
      $test = Get-JsonValue $Check 'test'
      $reference = Get-JsonValue $Check 'reference'
      if (-not $test) { Stop-SpoolUsage "$what needs a test in expect.json: the EFFECT-role project." }
      if (-not $reference) { Stop-SpoolUsage "$what needs a reference in expect.json: the same project with the Deck in THRU." }
      if ($test -eq $reference) { Stop-SpoolUsage "${what}: its test and its reference are the same project, $test." }
      Assert-CheckNumber $Check 'min_extra_seconds' -NotNegative
      Assert-CheckNumber $Check 'lowpass_hz' -NotNegative
      Assert-CheckNumber $Check 'max_lag_frames' -Positive
      Assert-CheckNumber $Check 'max_rms_dbr'
      Assert-CheckNumber $Check 'max_peak_dbr'
      Assert-CheckNumber $Check 'latency_frames' -NotNegative
      Assert-CheckNumber $Check 'max_lag_error' -NotNegative
      Assert-CheckNumber $Check 'max_length_difference_seconds' -NotNegative
      # The reference is slowed at its project's speed, which must be the test's: one Deck setting, saved twice.
      $speeds = @{}
      foreach ($name in @($test, $reference)) {
        try { $speeds[$name] = (Get-SpeedArguments $ProjectsByName[$name]) -join ' ' } catch { Stop-SpoolUsage "${what}: $(Get-SpoolErrorClause $_)." }
      }
      if ($speeds[$test] -ne $speeds[$reference]) {
        Stop-SpoolUsage "${what}: $test and $reference give different speeds in expect.json ($($speeds[$test]); $($speeds[$reference])). The reference is slowed at the speed of the test's Deck."
      }
    }
  }
}

function Read-SpoolCheckSet {
  param([Parameter(Mandatory = $true)][string]$Path, [Parameter(Mandatory = $true)][string]$Name)
  if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { Stop-SpoolRefused "There is no thresholds file $Path." }
  try { $doc = Read-JsonFile $Path } catch { Stop-SpoolUsage "$Path is not valid JSON: $(Get-SpoolErrorClause $_)." }
  $sets = Get-JsonValue $doc 'sets'
  $def = Get-JsonValue $sets $Name
  if ($null -eq $def) {
    $names = @()
    if ($sets) { $names = @($sets.PSObject.Properties | ForEach-Object { $_.Name }) }
    Stop-SpoolUsage "There is no set '$Name' in $Path (it has: $($names -join ', '))."
  }
  $projects = @(Get-JsonValue $def 'projects' @())
  $checks = @(Get-JsonValue $def 'checks' @())
  if ($projects.Count -eq 0 -or $checks.Count -eq 0) { Stop-SpoolUsage "Set '$Name' in $Path has no projects or no checks." }
  $byName = @{}
  foreach ($p in $projects) {
    $n = Get-JsonValue $p 'name'
    $f = Get-JsonValue $p 'file'
    if (-not $n -or -not $f) { Stop-SpoolUsage "Every project of set '$Name' needs a name and a file." }
    if ($byName.ContainsKey($n)) { Stop-SpoolUsage "Project '$n' is in set '$Name' twice." }
    if ([System.IO.Path]::GetFileNameWithoutExtension([string]$f) -ne $n) {
      Stop-SpoolUsage "Project '$n' of set '$Name': its file must be $n.flp (fl-render.ps1 names FL's WAV after the file), not $f."
    }
    $byName[$n] = $p
  }
  $ids = @{}
  foreach ($c in $checks) {
    $id = Get-JsonValue $c 'id'
    $kind = Get-JsonValue $c 'kind'
    if (-not $id -or -not $kind) { Stop-SpoolUsage "Every check of set '$Name' needs an id and a kind." }
    if ($ids.ContainsKey($id)) { Stop-SpoolUsage "Check '$id' is in set '$Name' twice." }
    $ids[$id] = $true
    if ($KnownKinds -notcontains $kind) { Stop-SpoolUsage "Check '$id' has the unknown kind '$kind' (known: $($KnownKinds -join ', '))." }
    foreach ($ref in @('project', 'test', 'reference')) {
      $target = Get-JsonValue $c $ref
      if ($target -and -not $byName.ContainsKey($target)) { Stop-SpoolUsage "Check '$id' names the project '$target', which set '$Name' does not have." }
    }
    Assert-CheckFields -Check $c -ProjectsByName $byName
  }
  return [pscustomobject]@{ Name = $Name; Path = $Path; Definition = $def; Projects = $projects; ProjectsByName = $byName; Checks = $checks }
}

# The speed of a project as spool_wavtool print arguments: a BPM pair (a typed RESULT) or cents.
function Get-SpeedArguments {
  param($Project)
  $speed = Get-JsonValue $Project 'speed'
  $from = Get-JsonValue $speed 'from_bpm'
  $to = Get-JsonValue $speed 'to_bpm'
  $cents = Get-JsonValue $speed 'cents'
  if ($null -ne $from -and $null -ne $to) { return @('--from-bpm', (Format-Number $from), '--to-bpm', (Format-Number $to)) }
  if ($null -ne $cents) { return @('--cents', (Format-Number $cents)) }
  throw "project '$($Project.name)' gives no speed (speed.from_bpm and speed.to_bpm, or speed.cents) in expect.json"
}

function Get-SpeedText {
  param($Project)
  $speed = Get-JsonValue $Project 'speed'
  $from = Get-JsonValue $speed 'from_bpm'
  $to = Get-JsonValue $speed 'to_bpm'
  if ($null -ne $from -and $null -ne $to) { return "$(Format-Number $from) -> $(Format-Number $to) BPM" }
  $cents = Get-JsonValue $speed 'cents'
  if ($null -ne $cents) { return "$(Format-Number $cents) c" }
  return '(no speed)'
}

# ------------------------------------------------------------------------------------------------
# Renders

function Invoke-ProjectRender {
  param($Project, $Context)
  $dir = Join-Path $Context.Out $Project.name
  $logDir = Join-Path $dir 'logs'
  New-Item -ItemType Directory -Path $logDir -Force | Out-Null
  $before = Get-PrintListing -Roots $Context.PrintRoots
  $logsBefore = Get-LogListing -Folder $Context.DefaultLogDir
  $started = [DateTime]::UtcNow

  # The development Deck in FL's process logs to SPOOL_LOG_DIR (plugins\common\Log.h): FL inherits it from the
  # renderer, which inherits it from here.
  $previousLog = $env:SPOOL_LOG_DIR
  $env:SPOOL_LOG_DIR = $logDir
  try {
    $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Context.Renderer, '-Project', $Project.path, '-Out', $dir)
    if ($Context.SampleRate -gt 0) { $arguments += @('-SampleRate', [string]$Context.SampleRate) }
    Write-Host "Render       $($Project.name): $($Project.path)"
    $r = Invoke-NativeTool -Exe $Context.PowerShell -Arguments $arguments
  } finally {
    if ($null -eq $previousLog) { Remove-Item -Path Env:SPOOL_LOG_DIR -ErrorAction SilentlyContinue } else { $env:SPOOL_LOG_DIR = $previousLog }
  }
  $ended = [DateTime]::UtcNow
  Write-TextFile -Path (Join-Path $dir 'render.txt') -Text ($r.Text + "`r`n(exit $($r.Code))`r`n")
  foreach ($line in ($r.Text -split "`r?`n")) { if ($line) { Write-Host "             $line" } }

  $after = Get-PrintListing -Roots $Context.PrintRoots
  $new = Compare-PrintListing -Before $before -After $after
  $wav = Join-Path $dir ($Project.name + '.wav')
  $logs = @(Get-ChildItem -LiteralPath $logDir -File -Filter '*.log' -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { $_.FullName })
  $logsAfter = Get-LogListing -Folder $Context.DefaultLogDir
  $defaultLogs = @($logsAfter.Keys | Where-Object { -not $logsBefore.ContainsKey($_) -or $logsBefore[$_] -ne $logsAfter[$_] } | Sort-Object)
  $record = [pscustomobject]@{
    project     = $Project.name
    flp         = $Project.path
    renderer    = $Context.Renderer
    sample_rate = $Context.SampleRate
    started     = $started.ToString('o')
    ended       = $ended.ToString('o')
    exit_code   = $r.Code
    fl_wav      = $(if (Test-Path -LiteralPath $wav -PathType Leaf) { $wav } else { $null })
    print_roots = @($Context.PrintRoots)
    prints      = @($new.Prints)
    partials    = @($new.Partials)
    logs        = $logs
    default_logs = $defaultLogs
  }
  Write-TextFile -Path (Join-Path $dir 'render.json') -Text ($record | ConvertTo-Json -Depth 6)
  $printText = if ($record.prints.Count -eq 0) { 'no new print' } else { "$($record.prints.Count) new print(s): $((@($record.prints) | ForEach-Object { $_.path }) -join '; ')" }
  Write-Host "             exit $($r.Code); FL's file $(if ($record.fl_wav) { $record.fl_wav } else { 'MISSING' }); $printText; $($logs.Count) Deck log(s)"
  return $record
}

function Read-ProjectRender {
  param($Project, [Parameter(Mandatory = $true)][string]$RunDir)
  $path = Join-Path (Join-Path $RunDir $Project.name) 'render.json'
  if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $null }
  return (Read-JsonFile $path)
}

# ------------------------------------------------------------------------------------------------
# Checks

function New-CheckResult {
  param($Check, [Parameter(Mandatory = $true)][string]$Verdict, [Parameter(Mandatory = $true)][string]$Summary,
        [System.Collections.IDictionary]$Measured = @{}, [string[]]$Notes = @())
  $required = Get-JsonValue $Check 'required' $true
  return [pscustomobject]@{
    id       = $Check.id
    row      = Get-JsonValue $Check 'row' ''
    kind     = $Check.kind
    required = [bool]$required
    verdict  = $Verdict
    summary  = $Summary
    measured = $Measured
    notes    = @($Notes | Where-Object { $_ })
  }
}

# FL's file of a project, or why there is none.
function Get-FlWav {
  param($Context, [Parameter(Mandatory = $true)][string]$Name)
  $render = $Context.Renders[$Name]
  if ($null -eq $render) { return [pscustomobject]@{ Path = $null; Problem = "$Name was not rendered" } }
  if ($render.exit_code -ne 0) { return [pscustomobject]@{ Path = $null; Problem = "the render of $Name failed (exit $($render.exit_code); $Name\render.txt)" } }
  if (-not $render.fl_wav -or -not (Test-Path -LiteralPath $render.fl_wav -PathType Leaf)) { return [pscustomobject]@{ Path = $null; Problem = "FL wrote no WAV for $Name" } }
  return [pscustomobject]@{ Path = [string]$render.fl_wav; Problem = $null }
}

# The development Deck's logs of a render: those in its own folder (SPOOL_LOG_DIR), else the ones that appeared or
# grew in the default log folder during it, with a note.
function Get-RenderLogs {
  param($Render, [Parameter(Mandatory = $true)][string]$Name)
  $notes = New-Object System.Collections.Generic.List[string]
  $logs = @(@($Render.logs) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) })
  if ($logs.Count -eq 0) {
    $logs = @(@(Get-JsonValue $Render 'default_logs' @()) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) })
    if ($logs.Count -gt 0) { $notes.Add("the Deck's log was not in $Name\logs but in the default folder ($($logs -join '; ')): SPOOL_LOG_DIR did not reach FL's process") }
  }
  return [pscustomobject]@{ Logs = [string[]]$logs; Notes = $notes.ToArray() }
}

function Get-NoDeckLogText {
  param([Parameter(Mandatory = $true)][string]$Name)
  return "no log from the development Deck in $Name\logs or the default log folder: the project must hold Spool Deck (dev), which logs to SPOOL_LOG_DIR (the release Deck writes no log file)"
}

# A pattern of expect.json's log section, or its default.
function Get-LogPattern {
  param($Context, [Parameter(Mandatory = $true)][string]$Name, [Parameter(Mandatory = $true)][string]$Default)
  return [string](Get-JsonValue (Get-JsonValue $Context.Set.Definition 'log') $Name $Default)
}

# The Deck's "state restored" lines (Processor::setStateInformation, 11.2), in order: the mode it was saved in,
# whether it waits for its resume button, and its speed.
function Get-DeckReopenState {
  param($Context, [string[]]$Logs)
  $pattern = Get-LogPattern $Context 'restored_pattern' $DefaultRestoredPattern
  $states = New-Object System.Collections.Generic.List[object]
  foreach ($log in $Logs) {
    foreach ($line in [System.IO.File]::ReadAllLines($log)) {
      $m = [regex]::Match($line, $pattern)
      if ($m.Success) {
        $states.Add([pscustomobject]@{ mode = $m.Groups['mode'].Value; resume = [bool]$m.Groups['resume'].Success; speed = $m.Groups['speed'].Value; line = $line.Trim() })
      }
    }
  }
  return $states.ToArray()
}

# Why a Deck reopened in this state can neither print nor play TAPE in a command-line render (11.2), or $null.
function Get-ReopenProblem {
  param($State)
  if ($State.mode -ne 'TAPE') {
    return "the Deck was saved in $($State.mode), so it reopened with its print arming off (11.2): a command-line render prints nothing and plays no TAPE. Save the project with TAPE engaged and restoreTape on"
  }
  if ($State.resume) {
    return "the Deck was saved in TAPE without restoreTape, so it reopened in THRU waiting for its resume button (11.2): its print arming is suspended until the button is pressed, which a command-line render cannot do, so it prints nothing and plays no TAPE. Save the project with restoreTape on"
  }
  return $null
}

# Why the Deck of a render could not print, as its log's last "state restored" line says, or $null.
function Get-RenderReopenProblem {
  param($Context, $Render, [Parameter(Mandatory = $true)][string]$Name)
  $found = Get-RenderLogs -Render $Render -Name $Name
  if ($found.Logs.Count -eq 0) { return $null }
  $states = @(Get-DeckReopenState -Context $Context -Logs $found.Logs)
  if ($states.Count -eq 0) { return $null }
  $last = $states[$states.Count - 1]
  $problem = Get-ReopenProblem $last
  if ($problem) { return "$problem (the Deck's log: `"$($last.line)`")" }
  return $null
}

# The sidecar of a render: the one complete print that appeared during it (see the help).
function Get-Sidecar {
  param($Context, [Parameter(Mandatory = $true)][string]$Name)
  $render = $Context.Renders[$Name]
  $project = $Context.Set.ProjectsByName[$Name]
  $notes = New-Object System.Collections.Generic.List[string]
  if ($null -eq $render) { return [pscustomobject]@{ Path = $null; Problem = "$Name was not rendered"; Notes = @() } }
  $prints = @($render.prints | Where-Object { $_ })
  $partials = @($render.partials | Where-Object { $_ })
  foreach ($p in $partials) { $notes.Add("a .partial.wav appeared during the render (PRINT INCOMPLETE?): $($p.path)") }
  if ($prints.Count -eq 0) {
    if ($partials.Count -gt 0) {
      $why = "no complete print appeared during the render of $Name, only $($partials.Count) .partial.wav (PRINT INCOMPLETE)"
    } else {
      $why = "no print appeared under the print roots during the render of $Name ($((@($render.print_roots)) -join '; '))"
      $reopen = Get-RenderReopenProblem -Context $Context -Render $render -Name $Name
      if ($reopen) { $why += ": $reopen" } else { $why += ': is the Deck armed, in MASTER role, saved in TAPE with restoreTape on, and its print folder one of the roots?' }
    }
    return [pscustomobject]@{ Path = $null; Problem = $why; Notes = $notes.ToArray() }
  }
  $chosen = $null
  if ($prints.Count -eq 1) {
    $chosen = $prints[0]
  } else {
    $folder = Get-JsonValue $project 'print_project'
    $inFolder = @()
    if ($folder) { $inFolder = @($prints | Where-Object { (Split-Path -Leaf (Split-Path -Parent $_.path)) -eq $folder }) }
    if ($inFolder.Count -eq 1) {
      $chosen = $inFolder[0]
      $notes.Add("$($prints.Count) prints appeared during the render; the one in the '$folder' folder is taken: $((@($prints) | ForEach-Object { $_.path }) -join '; ')")
    } else {
      return [pscustomobject]@{ Path = $null; Problem = "$($prints.Count) prints appeared during the render of $Name and the rule cannot choose: $((@($prints) | ForEach-Object { $_.path }) -join '; ')"; Notes = $notes.ToArray() }
    }
  }
  $expectedFolder = Get-JsonValue $project 'print_project'
  $actualFolder = Split-Path -Leaf (Split-Path -Parent $chosen.path)
  if ($expectedFolder -and $actualFolder -ne $expectedFolder) {
    $notes.Add("the print is in the '$actualFolder' folder, not '$expectedFolder': the project's Deck has another project name (a command-line render reads none from FL's title, M28)")
  }
  return [pscustomobject]@{ Path = [string]$chosen.path; Problem = $null; Notes = $notes.ToArray() }
}

# The trim a print's name states, "[24b -2.3dB]", in tenths of a dB (0 without one).
function Get-NameTrimTenths {
  param([Parameter(Mandatory = $true)][string]$Path)
  $m = [regex]::Match((Split-Path -Leaf $Path), '\[24b -(\d+)\.(\d)dB\]')
  if (-not $m.Success) { return 0 }
  return ([int]$m.Groups[1].Value) * 10 + [int]$m.Groups[2].Value
}

# FL's file of a project resampled at its speed by spool_wavtool print (the Deck's own print code), once per trim.
function Get-Resample {
  param($Context, [Parameter(Mandatory = $true)][string]$Name, [int]$TrimTenths = 0)
  $key = "$Name|$TrimTenths"
  if ($Context.Resamples.ContainsKey($key)) { return $Context.Resamples[$key] }
  $fl = Get-FlWav -Context $Context -Name $Name
  if (-not $fl.Path) { throw $fl.Problem }
  $file = if ($TrimTenths -gt 0) { "$Name.resample-trim$TrimTenths.wav" } else { "$Name.resample.wav" }
  $path = Join-Path $Context.ChecksDir $file
  $json = "$path.json"
  $arguments = @('print', '--in', $fl.Path, '--out', $path) + (Get-SpeedArguments $Context.Set.ProjectsByName[$Name])
  if ($TrimTenths -gt 0) { $arguments += @('--trim-db', ('{0}.{1}' -f [int][Math]::Floor($TrimTenths / 10), ($TrimTenths % 10))) }
  $arguments += @('--json', $json)
  $r = Invoke-NativeTool -Exe $Context.WavTool -Arguments $arguments -LogFile $Context.ToolLog
  if ($r.Code -ne 0) { throw "spool_wavtool print of $Name failed (exit $($r.Code)): $($r.Text)" }
  $report = Read-JsonFile $json
  $result = [pscustomobject]@{ Path = $path; Report = $report; CentsText = [string]$report.speed.cents_text; Ratio = [double]$report.speed.ratio; Rate = [double]$report.input.sample_rate }
  $Context.Resamples[$key] = $result
  return $result
}

function Invoke-Compare {
  param($Context, [Parameter(Mandatory = $true)][string]$Reference, [Parameter(Mandatory = $true)][string]$Test,
        [Parameter(Mandatory = $true)][string]$Json, [string[]]$Options = @())
  $arguments = @('compare', '--ref', $Reference, '--test', $Test) + $Options + @('--json', $Json)
  $r = Invoke-NativeTool -Exe $Context.WavTool -Arguments $arguments -LogFile $Context.ToolLog
  if ($r.Code -ne 0 -and $r.Code -ne 1) { throw "spool_wavtool compare failed (exit $($r.Code)): $($r.Text)" }
  return (Read-JsonFile $Json)
}

function Invoke-Diff {
  param($Context, [Parameter(Mandatory = $true)][string]$A, [Parameter(Mandatory = $true)][string]$B,
        [Parameter(Mandatory = $true)][string]$Json, [string[]]$Options = @())
  $arguments = @('diff', '--a', $A, '--b', $B) + $Options + @('--json', $Json)
  $r = Invoke-NativeTool -Exe $Context.WavTool -Arguments $arguments -LogFile $Context.ToolLog
  if ($r.Code -ne 0 -and $r.Code -ne 1) { throw "spool_wavtool diff failed (exit $($r.Code)): $($r.Text)" }
  return (Read-JsonFile $Json)
}

# The residual and head criteria of a sidecar comparison. Returns the failures (none: it passed).
function Test-SidecarComparison {
  param($Check, $Report, [string]$What)
  $failures = New-Object System.Collections.Generic.List[string]
  $maxRms = [double](Get-JsonValue $Check 'max_rms_dbr' -100)
  $maxPeak = [double](Get-JsonValue $Check 'max_peak_dbr' -90)
  $maxLag = [double](Get-JsonValue $Check 'max_abs_lag' 0.05)
  $searchLag = [double](Get-JsonValue $Check 'max_lag_frames' 4800)
  $exact = [bool]$Report.residual.exact
  $rms = $Report.residual.rms_dbr
  $peak = $Report.residual.peak_dbr
  $lag = [double]$Report.alignment.lag
  if (-not $exact) {
    if ($null -eq $rms -or [double]$rms -gt $maxRms) { $failures.Add("${What}: rms residual $(Format-Db $rms) dBr is above $(Format-Db $maxRms) dBr") }
    if ($null -eq $peak -or [double]$peak -gt $maxPeak) { $failures.Add("${What}: peak residual $(Format-Db $peak) dBr is above $(Format-Db $maxPeak) dBr") }
  }
  if ([Math]::Abs($lag) -gt $maxLag) {
    $edge = if ([Math]::Abs([Math]::Abs($lag) - $searchLag) -lt 1) { " (the edge of the search: the head is off by more than $searchLag frames)" } else { '' }
    $direction = if ($lag -lt 0) { 'early' } else { 'late' }
    $failures.Add("${What}: the head is not aligned: the sidecar is $(Format-Number ([Math]::Abs($lag)) '0.######') print frames $direction$edge, more than $(Format-Number $maxLag '0.######') (a whole source frame of head trim is about 1 / r)")
  }
  return $failures.ToArray()
}

function Get-CompareMeasured {
  param($Report)
  return [ordered]@{
    exact          = [bool]$Report.residual.exact
    rms_dbr        = $Report.residual.rms_dbr
    peak_dbr       = $Report.residual.peak_dbr
    lag            = $Report.alignment.lag
    compared_from  = $Report.compared.begin
    compared_to    = $Report.compared.end
  }
}

function Invoke-CheckIdentical {
  param($Check, $Context)
  $test = Get-FlWav -Context $Context -Name $Check.test
  $ref = Get-FlWav -Context $Context -Name $Check.reference
  if (-not $test.Path -or -not $ref.Path) { return New-CheckResult $Check 'NOT RUN' ((@($test.Problem, $ref.Problem) | Where-Object { $_ }) -join '; ') }
  $d = Invoke-Diff -Context $Context -A $ref.Path -B $test.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).diff.json")
  $extra = [int64]$d.length_difference
  $expectedExtra = Get-JsonValue $Check 'expect_extra_frames'
  $measured = [ordered]@{ identical = [bool]$d.identical; compared_frames = $d.compared.frames; length_difference = $extra; expected_length_difference = $expectedExtra }
  $notes = New-Object System.Collections.Generic.List[string]
  $failures = New-Object System.Collections.Generic.List[string]
  if (-not [bool]$d.identical) {
    $first = [int64]$d.first_differing_frame
    $rate = [double]$d.a.sample_rate
    $failures.Add("FL's file of $($Check.test) differs from $($Check.reference)'s in $($d.differing_frames) of $($d.compared.frames) frames, from frame $first ($(Format-Number ($first / $rate) '0.000') s) to $($d.last_differing_frame); the largest difference is $(Format-Db $d.max_abs_difference_dbfs) dBFS")
    $c = Invoke-Compare -Context $Context -Reference $ref.Path -Test $test.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).shift.json") -Options @('--align', 'integer', '--max-lag', '4800')
    $shift = [int64]$c.alignment.integer_lag
    $measured['best_whole_shift'] = $shift
    $hint = if ($shift -eq 66) { ': the Deck''s latency, so "Trim PDC silence" is probably off in FL''s export settings' } elseif ($shift -ne 0) { '' } else { ': not a shift, so FL''s file holds something else (the held speed? a Master setting?)' }
    $notes.Add("the best whole-sample shift between the two is $shift frames$hint")
  }
  if ($null -ne $expectedExtra -and $extra -ne [int64]$expectedExtra) {
    $text = "FL's file of $($Check.test) is $extra frames longer than $($Check.reference)'s; expected $expectedExtra"
    if ([bool](Get-JsonValue $Check 'extra_frames_required' $false)) { $failures.Add($text) } else { $notes.Add("$text (information: not measured before; correct expect_extra_frames)") }
  }
  if ($failures.Count -gt 0) { return New-CheckResult $Check 'FAIL' ($failures -join '; ') $measured $notes.ToArray() }
  return New-CheckResult $Check 'PASS' "identical over the $($d.compared.frames) frames both have; $($Check.test) is $extra frames longer" $measured $notes.ToArray()
}

function Invoke-CheckSidecar {
  param($Check, $Context, [switch]$Fade)
  $name = $Check.project
  $fl = Get-FlWav -Context $Context -Name $name
  if (-not $fl.Path) { return New-CheckResult $Check 'NOT RUN' $fl.Problem }
  $sidecar = Get-Sidecar -Context $Context -Name $name
  if (-not $sidecar.Path) { return New-CheckResult $Check 'FAIL' $sidecar.Problem @{} $sidecar.Notes }
  $notes = New-Object System.Collections.Generic.List[string]
  foreach ($n in $sidecar.Notes) { $notes.Add($n) }
  $trim = Get-NameTrimTenths -Path $sidecar.Path
  if ($trim -gt 0) { $notes.Add("the sidecar's name states a 24-bit trim of $([Math]::Floor($trim / 10)).$($trim % 10) dB: the resample is trimmed the same") }
  $resample = Get-Resample -Context $Context -Name $name -TrimTenths $trim
  $lowpass = [string](Get-JsonValue $Check 'lowpass_hz' 18000)
  $searchLag = [string][int](Get-JsonValue $Check 'max_lag_frames' 4800)
  $options = @('--lowpass', $lowpass, '--align', 'subsample', '--max-lag', $searchLag)
  $failures = New-Object System.Collections.Generic.List[string]
  $measured = [ordered]@{ sidecar = $sidecar.Path; resample = $resample.Path; speed_cents = $resample.CentsText; ratio = $resample.Ratio }

  $info = Invoke-Compare -Context $Context -Reference $resample.Path -Test $sidecar.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).whole.json") -Options @('--align', 'none')
  $sidecarFrames = [int64]$info.test.frames
  $resampleFrames = [int64]$info.reference.frames
  $rate = [double]$info.sample_rate
  $measured['sidecar_frames'] = $sidecarFrames
  $measured['resample_frames'] = $resampleFrames
  $measured['sidecar_format'] = $info.test.format
  if (-not [bool]$info.test.header_complete) { $failures.Add("the sidecar's header is incomplete (PRINT INCOMPLETE): $($info.test.header_problem)") }
  $maxLength = [double](Get-JsonValue $Check 'max_length_difference_seconds' 0.5)
  $lengthDifference = ($sidecarFrames - $resampleFrames) / $rate
  $measured['length_difference_seconds'] = $lengthDifference
  if ([Math]::Abs($lengthDifference) -gt $maxLength) {
    $failures.Add("the sidecar is $sidecarFrames frames long and the resample of FL's file ${resampleFrames}: $(Format-Number $lengthDifference '0.000') s apart, more than $maxLength s")
  }

  if (-not $Fade) {
    # The capture may hold up to L more input frames than FL's file (FL renders L more than it keeps, M5). Only the
    # resample's last kernel reach differs there, and compare leaves that out already (the low-pass half-length and
    # the shift reach at each edge).
    $c = Invoke-Compare -Context $Context -Reference $resample.Path -Test $sidecar.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).compare.json") -Options $options
    $measured['compare'] = Get-CompareMeasured $c
    foreach ($f in @(Test-SidecarComparison -Check $Check -Report $c -What 'the whole print')) { $failures.Add($f) }
    $summary = "residual $(if ($c.residual.exact) { 'exact (every sample equal)' } else { "rms $(Format-Db $c.residual.rms_dbr) dBr, peak $(Format-Db $c.residual.peak_dbr) dBr" }), head lag $(Format-Number $c.alignment.lag '0.######') frames, $sidecarFrames frames"
  } else {
    $project = $Context.Set.ProjectsByName[$name]
    $fadeStart = Get-JsonValue $project 'fade_start_seconds'
    if ($null -eq $fadeStart) { return New-CheckResult $Check 'NOT RUN' "expect.json gives no fade_start_seconds for $name" $measured $notes.ToArray() }
    $margin = [double](Get-JsonValue $Check 'fade_margin_seconds' 0.05)
    $ratio = $resample.Ratio
    $beforeEnd = [int64][Math]::Floor(([double]$fadeStart - $margin) * $rate / $ratio)
    $fadeBegin = [int64][Math]::Ceiling(([double]$fadeStart + $margin) * $rate / $ratio)
    $shorter = [Math]::Min($sidecarFrames, $resampleFrames)
    $skipEnd = [Math]::Max([int64]0, $shorter - $beforeEnd)
    $before = Invoke-Compare -Context $Context -Reference $resample.Path -Test $sidecar.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).before.json") -Options ($options + @('--skip-end', [string]$skipEnd))
    $measured['before_fade'] = Get-CompareMeasured $before
    foreach ($f in @(Test-SidecarComparison -Check $Check -Report $before -What 'before the fade')) { $failures.Add($f) }
    $in = Invoke-Compare -Context $Context -Reference $resample.Path -Test $sidecar.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).fade.json") -Options @('--lowpass', $lowpass, '--align', 'none', '--skip-start', [string]$fadeBegin)
    $measured['in_fade'] = Get-CompareMeasured $in
    $minFade = [double](Get-JsonValue $Check 'min_fade_rms_dbr' -20)
    $fadeRms = $in.residual.rms_dbr
    $differs = (-not [bool]$in.residual.exact) -and (($null -eq $fadeRms) -or ([double]$fadeRms -ge $minFade))
    if (-not $differs) {
      $failures.Add("in the fade (from $(Format-Number ([double]$fadeStart + $margin) '0.000') s of FL's file) the sidecar does not differ from the resample: rms residual $(Format-Db $fadeRms) dBr, below $(Format-Db $minFade) dBr. The print should be taken before the Master fader (6.8.3 step 4)")
    }
    $summary = "before the fade: residual $(if ($before.residual.exact) { 'exact' } else { "rms $(Format-Db $before.residual.rms_dbr) dBr, peak $(Format-Db $before.residual.peak_dbr) dBr" }), head lag $(Format-Number $before.alignment.lag '0.######'); in the fade: rms residual $(Format-Db $fadeRms) dBr (it differs, as it should)"
    $notes.Add('the Print panel''s pre-fader line is checked in the Deck''s window at the FL session, not here')
  }
  if ($failures.Count -gt 0) { return New-CheckResult $Check 'FAIL' ($failures -join '; ') $measured $notes.ToArray() }
  return New-CheckResult $Check 'PASS' $summary $measured $notes.ToArray()
}

function Invoke-CheckFilePrint {
  param($Check, $Context)
  $name = $Check.project
  $fl = Get-FlWav -Context $Context -Name $name
  if (-not $fl.Path) { return New-CheckResult $Check 'NOT RUN' $fl.Problem }
  if (-not $Context.DeckPrint) { return New-CheckResult $Check 'NOT RUN' "spool_deckprint.exe is not built in $($Context.BuildDir) (cmd /c tools\build.cmd dev spool_deckprint)" }
  if (-not $Context.DeckBundle) { return New-CheckResult $Check 'NOT RUN' "no Deck to run the file print: $($Context.DeckBundleProblem)" }
  $resample = Get-Resample -Context $Context -Name $name -TrimTenths 0
  $folder = Join-Path $Context.ChecksDir "$($Check.id).fileprint"
  $result = Join-Path $Context.ChecksDir "$($Check.id).fileprint-result.txt"
  $arguments = @('--bundle', $Context.DeckBundle, '--source', $fl.Path, '--folder', $folder, '--project', $name, '--speeds', $resample.CentsText,
                 '--format', 'float32', '--result', $result, '--log-dir', (Join-Path $Context.ChecksDir "$($Check.id).fileprint-logs"))
  $r = Invoke-NativeTool -Exe $Context.DeckPrint -Arguments $arguments -LogFile $Context.ToolLog
  $measured = [ordered]@{ deck = $Context.DeckBundle; speed_cents = $resample.CentsText }
  if ($r.Code -ne 0) { return New-CheckResult $Check 'FAIL' "the Deck's file print of FL's file did not complete (spool_deckprint exit $($r.Code)): $(($r.Text -split "`r?`n" | Select-Object -Last 3) -join ' ')" $measured }
  $job = @([System.IO.File]::ReadAllLines($result, [System.Text.Encoding]::UTF8) | Where-Object { $_ -like "job`t*" })[0]
  $m = [regex]::Match($job, "`tfile=([^`t]*)")
  $print = $m.Groups[1].Value
  $measured['deck_print'] = $print
  $d = Invoke-Diff -Context $Context -A $resample.Path -B $print -Json (Join-Path $Context.ChecksDir "$($Check.id).diff.json")
  $measured['identical'] = [bool]$d.identical
  if (-not [bool]$d.identical -or [int64]$d.length_difference -ne 0) {
    return New-CheckResult $Check 'FAIL' "the Deck's file print of FL's file differs from the resample: $($d.differing_frames) frames differ, lengths $($d.a.frames) and $($d.b.frames)" $measured
  }
  return New-CheckResult $Check 'PASS' "the Deck's file print of FL's file equals the resample, every sample ($($d.compared.frames) frames)" $measured
}

function Invoke-CheckLogReopened {
  param($Check, $Context)
  $name = $Check.project
  $render = $Context.Renders[$name]
  if ($null -eq $render) { return New-CheckResult $Check 'NOT RUN' "$name was not rendered" }
  $found = Get-RenderLogs -Render $render -Name $name
  if ($found.Logs.Count -eq 0) { return New-CheckResult $Check 'FAIL' (Get-NoDeckLogText $name) }
  $states = @(Get-DeckReopenState -Context $Context -Logs $found.Logs)
  $measured = [ordered]@{ logs = $found.Logs; restored = @($states | ForEach-Object { $_.line }) }
  if ($states.Count -eq 0) {
    return New-CheckResult $Check 'FAIL' "the Deck's log has no `"state restored`" line: no saved Deck was reopened, so the project does not hold Spool Deck (dev) saved with its settings" $measured $found.Notes
  }
  $last = $states[$states.Count - 1]
  $measured['mode'] = $last.mode
  $measured['waits_for_resume'] = $last.resume
  $measured['speed_cents'] = $last.speed
  $problem = Get-ReopenProblem $last
  if ($problem) { return New-CheckResult $Check 'FAIL' "$problem (the log: `"$($last.line)`")" $measured $found.Notes }
  return New-CheckResult $Check 'PASS' "the Deck reopened in TAPE at $($last.speed) c (restoreTape on): its mode and print arming are as saved" $measured $found.Notes
}

function Invoke-CheckLogDetector {
  param($Check, $Context)
  $name = $Check.project
  $render = $Context.Renders[$name]
  if ($null -eq $render) { return New-CheckResult $Check 'NOT RUN' "$name was not rendered" }
  $logInfo = Get-RenderLogs -Render $render -Name $name
  $logs = $logInfo.Logs
  $allowed = @(Get-JsonValue $Check 'detectors' @())
  $pattern = Get-LogPattern $Context 'detected_pattern' $DefaultDetectedPattern
  $notes = New-Object System.Collections.Generic.List[string]
  foreach ($n in $logInfo.Notes) { $notes.Add($n) }
  if ($logs.Count -eq 0) { return New-CheckResult $Check 'FAIL' (Get-NoDeckLogText $name) }
  $found = New-Object System.Collections.Generic.List[object]
  foreach ($log in $logs) {
    foreach ($line in [System.IO.File]::ReadAllLines($log)) {
      $m = [regex]::Match($line, $pattern)
      if ($m.Success) { $found.Add([pscustomobject]@{ detector = $m.Groups['detector'].Value; line = $line.Trim() }) }
    }
  }
  $measured = [ordered]@{ logs = $logs; detections = @($found | ForEach-Object { $_.line }) }
  if ($found.Count -eq 0) { return New-CheckResult $Check 'FAIL' "the Deck's log names no render detector: it did not see a render (expected: $($allowed -join ' or '))" $measured $notes.ToArray() }
  $wrong = @($found | Where-Object { $allowed -notcontains $_.detector })
  if ($wrong.Count -gt 0) {
    return New-CheckResult $Check 'FAIL' "the Deck's log names $(@($wrong | ForEach-Object { '"' + $_.detector + '"' }) -join ', '); expected $(@($allowed | ForEach-Object { '"' + $_ + '"' }) -join ' or ')" $measured $notes.ToArray()
  }
  return New-CheckResult $Check 'PASS' "the log names the detector: $(@($found | ForEach-Object { '"' + $_.detector + '"' } | Select-Object -Unique) -join ', ')" $measured $notes.ToArray()
}

function Invoke-CheckHeadThenIdentical {
  param($Check, $Context)
  $test = Get-FlWav -Context $Context -Name $Check.test
  $ref = Get-FlWav -Context $Context -Name $Check.reference
  if (-not $test.Path -or -not $ref.Path) { return New-CheckResult $Check 'NOT RUN' ((@($test.Problem, $ref.Problem) | Where-Object { $_ }) -join '; ') }
  $whole = Invoke-Diff -Context $Context -A $ref.Path -B $test.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).whole.json")
  $rate = [double]$whole.a.sample_rate
  $maxHead = [double](Get-JsonValue $Check 'max_head_seconds' 2.5)
  $skip = [int64][Math]::Ceiling($maxHead * $rate)
  $measured = [ordered]@{ identical_from_start = [bool]$whole.identical; max_head_seconds = $maxHead }
  if ([bool]$whole.identical) {
    return New-CheckResult $Check 'PASS' "FL's file of $($Check.test) equals $($Check.reference)'s from the first frame (no TAPE output at the head)" $measured
  }
  $headEnd = [int64]$whole.last_differing_frame
  $measured['head_differs_from'] = [int64]$whole.first_differing_frame
  $measured['head_differs_to'] = $headEnd
  $measured['head_seconds'] = ($headEnd + 1) / $rate
  if ($skip -ge [int64]$whole.compared.end) {
    return New-CheckResult $Check 'FAIL' "the files are no longer than max_head_seconds ($maxHead s): nothing is left to compare after the head" $measured
  }
  $after = Invoke-Diff -Context $Context -A $ref.Path -B $test.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).after.json") -Options @('--skip-start', [string]$skip)
  $measured['identical_after_head'] = [bool]$after.identical
  $headText = "the head differs from frame $($whole.first_differing_frame) to $headEnd ($(Format-Number (($headEnd + 1) / $rate) '0.000') s)"
  if (-not [bool]$after.identical) {
    return New-CheckResult $Check 'FAIL' "FL's file of $($Check.test) differs from $($Check.reference)'s after the first $maxHead s too ($($after.differing_frames) frames from frame $($after.first_differing_frame)); $headText. 6.8.4 allows only the late detector's head" $measured
  }
  return New-CheckResult $Check 'PASS' "FL's file of $($Check.test) equals $($Check.reference)'s after the head; $headText, within $maxHead s" $measured
}

function Invoke-CheckSidecarInfo {
  param($Check, $Context)
  $sidecar = Get-Sidecar -Context $Context -Name $Check.project
  if (-not $sidecar.Path) { return New-CheckResult $Check 'INFO' "no sidecar: $($sidecar.Problem)" @{} $sidecar.Notes }
  $json = Join-Path $Context.ChecksDir "$($Check.id).info.json"
  $r = Invoke-NativeTool -Exe $Context.WavTool -Arguments @('info', $sidecar.Path, '--json', $json) -LogFile $Context.ToolLog
  if ($r.Code -ne 0) { return New-CheckResult $Check 'INFO' "a sidecar appeared but cannot be read: $($sidecar.Path) ($($r.Text))" ([ordered]@{ sidecar = $sidecar.Path }) $sidecar.Notes }
  $f = (Read-JsonFile $json).file
  $text = "$($f.format), $($f.sample_rate) Hz, $($f.channels) ch, $($f.frames) frames ($(Format-Number $f.seconds '0.000') s)$(if (-not $f.header_complete) { ', its header INCOMPLETE' })"
  return New-CheckResult $Check 'INFO' "a sidecar appeared: $(Split-Path -Leaf $sidecar.Path), $text" ([ordered]@{ sidecar = $sidecar.Path; frames = $f.frames; format = $f.format }) $sidecar.Notes
}

# The sample rate of a render: the set's, which render.json records, else that of FL's file.
function Get-RenderSampleRate {
  param($Context, $Render, [Parameter(Mandatory = $true)][string]$Name, [Parameter(Mandatory = $true)][string]$CheckId)
  $rate = [double](Get-JsonValue $Render 'sample_rate' 0)
  if ($rate -gt 0) { return $rate }
  $fl = Get-FlWav -Context $Context -Name $Name
  if (-not $fl.Path) { throw "the sample rate of the render of $Name is not known: the set gives no render_sample_rate, and $($fl.Problem)" }
  $json = Join-Path $Context.ChecksDir "$CheckId.info.json"
  $r = Invoke-NativeTool -Exe $Context.WavTool -Arguments @('info', $fl.Path, '--json', $json) -LogFile $Context.ToolLog
  if ($r.Code -ne 0) { throw "spool_wavtool info of FL's file of $Name failed (exit $($r.Code)): $($r.Text)" }
  return [double](Read-JsonFile $json).file.sample_rate
}

# An EFFECT-role render's stop (6.6.5): the Deck's log says the stop began a play-out of N s, and that the Deck then
# reached STOPPED, N s later, before the render ended.
function Invoke-CheckLogPlayout {
  param($Check, $Context)
  $name = $Check.project
  $render = $Context.Renders[$name]
  if ($null -eq $render) { return New-CheckResult $Check 'NOT RUN' "$name was not rendered" }
  $found = Get-RenderLogs -Render $render -Name $name
  if ($found.Logs.Count -eq 0) { return New-CheckResult $Check 'FAIL' (Get-NoDeckLogText $name) }
  $playoutPattern = Get-LogPattern $Context 'playout_pattern' $DefaultPlayoutPattern
  $stoppedPattern = Get-LogPattern $Context 'stopped_pattern' $DefaultStoppedPattern
  $endedPattern = Get-LogPattern $Context 'ended_pattern' $DefaultEndedPattern
  $detectedPattern = Get-LogPattern $Context 'detected_pattern' $DefaultDetectedPattern

  # The play-out lines, in order. Each takes the first STOPPED line after it, unless the render's end or another
  # play-out comes first: the Deck is STOPPED before a render too (w=0, FL loading the project) and again after
  # it, and neither is a play-out's end. For a log without a play-out: the STOPPED lines inside a render.
  $playouts = New-Object System.Collections.Generic.List[object]
  $stopsInRender = New-Object System.Collections.Generic.List[string]
  foreach ($log in $found.Logs) {
    $open = $null        # the play-out still waiting for its STOPPED line
    $last = $null        # this log's last play-out, for the render's end after it
    $inRender = $false
    foreach ($line in [System.IO.File]::ReadAllLines($log)) {
      $m = [regex]::Match($line, $playoutPattern)
      if ($m.Success) {
        $open = [pscustomobject]@{
          w = [int64]$m.Groups['w'].Value; seconds = [double]::Parse($m.Groups['seconds'].Value, $Invariant); line = $line.Trim()
          stopped = $null; stoppedLine = $null; ended = $null; endedLine = $null
        }
        $last = $open
        $playouts.Add($open)
        continue
      }
      $m = [regex]::Match($line, $endedPattern)
      if ($m.Success) {
        if ($null -ne $last -and $null -eq $last.ended) { $last.ended = [int64]$m.Groups['w'].Value; $last.endedLine = $line.Trim() }
        $open = $null
        $inRender = $false
        continue
      }
      $m = [regex]::Match($line, $stoppedPattern)
      if ($m.Success) {
        if ($null -ne $open) {
          $open.stopped = [int64]$m.Groups['w'].Value
          $open.stoppedLine = $line.Trim()
          $open = $null
        } elseif ($inRender) {
          $stopsInRender.Add($line.Trim())
        }
        continue
      }
      if ([regex]::IsMatch($line, $detectedPattern)) { $inRender = $true }
    }
  }

  $expected = [double]$Check.expect_playout_seconds
  $tolerance = [double]$Check.playout_tolerance_seconds
  $maxDifference = [double]$Check.max_stop_difference_seconds
  $measured = [ordered]@{ logs = $found.Logs; playout_lines = @($playouts | ForEach-Object { $_.line }); expected_playout_seconds = $expected }
  $notes = New-Object System.Collections.Generic.List[string]
  foreach ($n in $found.Notes) { $notes.Add($n) }
  if ($playouts.Count -eq 0) {
    $why = "no play-out line in the Deck's log: the Deck did not play the slowed backlog out when the transport stopped in the render (6.6.5)"
    if ($stopsInRender.Count -gt 0) {
      $measured['stopped_in_render'] = $stopsInRender.ToArray()
      $why += ". It stopped with the transport: `"$($stopsInRender[$stopsInRender.Count - 1])`""
    }
    return New-CheckResult $Check 'FAIL' $why $measured $notes.ToArray()
  }
  $p = $playouts[$playouts.Count - 1]
  if ($playouts.Count -gt 1) { $notes.Add("the log has $($playouts.Count) play-out lines; the last, at w=$($p.w), is the one checked") }
  $rate = Get-RenderSampleRate -Context $Context -Render $render -Name $name -CheckId $Check.id
  $said = Format-Number $p.seconds '0.00'
  $measured['playout_line'] = $p.line
  $measured['stop_w'] = $p.w
  $measured['playout_seconds'] = $p.seconds
  $measured['sample_rate'] = $rate
  if ($null -ne $p.ended) { $measured['render_ended_w'] = $p.ended }
  if ($null -eq $p.stopped) {
    if ($null -eq $p.ended) {
      return New-CheckResult $Check 'FAIL' "no STOPPED line after the play-out line (w=$($p.w), $said s to play), and no `"render ended`" line either: the log stops during the play-out" $measured $notes.ToArray()
    }
    $ran = $p.ended - $p.w
    return New-CheckResult $Check 'FAIL' "no STOPPED line before the render's end: the host ended the render during the play-out. The Deck began to play out $said s at w=$($p.w), and the render ended at w=$($p.ended), $ran samples ($(Format-Number ($ran / $rate) '0.000') s) later. FL judges `"Leave remainder`" after the Master fader: is the fader at its default, and the export on `"Leave remainder`"?" $measured $notes.ToArray()
  }
  $stoppedAfter = ($p.stopped - $p.w) / $rate
  $measured['stopped_line'] = $p.stoppedLine
  $measured['stopped_w'] = $p.stopped
  $measured['stopped_after_seconds'] = $stoppedAfter
  $failures = New-Object System.Collections.Generic.List[string]
  if ([Math]::Abs($p.seconds - $expected) -gt $tolerance) {
    $failures.Add("the log says TAPE plays out $said s: expected $(Format-Number $expected '0.00') s, within $(Format-Number $tolerance '0.###') s")
  }
  if ($p.stopped -le $p.w) {
    $failures.Add("the STOPPED line (w=$($p.stopped)) does not come after the stop (w=$($p.w))")
  } elseif ([Math]::Abs($stoppedAfter - $p.seconds) -gt $maxDifference) {
    $failures.Add("the Deck reached STOPPED $(Format-Number $stoppedAfter '0.000') s after the stop (w=$($p.w) to w=$($p.stopped) at $(Format-Number $rate '0') Hz), not the $said s its play-out line says: more than $(Format-Number $maxDifference '0.###') s apart")
  }
  if ($failures.Count -gt 0) { return New-CheckResult $Check 'FAIL' ($failures -join '; ') $measured $notes.ToArray() }
  $end = if ($null -ne $p.ended) { ", before the render's end at w=$($p.ended)" } else { '' }
  if ($null -eq $p.ended) { $notes.Add('the log has no "render ended" line after the STOPPED line') }
  return New-CheckResult $Check 'PASS' "the transport stopped at w=$($p.w), TAPE played out $said s (expected $(Format-Number $expected '0.00') +/- $(Format-Number $tolerance '0.###')), STOPPED at w=$($p.stopped), $(Format-Number $stoppedAfter '0.000') s later$end" $measured $notes.ToArray()
}

# FL's file of an EFFECT-role render (6.8.4): what TAPE plays, so the reference project's file (the same project with
# the Deck in THRU: the original) slowed at the project's speed, late by the Deck's latency slowed, and running on
# past the reference's end while the backlog plays out (6.6.5).
function Invoke-CheckSlowedOriginal {
  param($Check, $Context)
  $testName = $Check.test
  $refName = $Check.reference
  $test = Get-FlWav -Context $Context -Name $testName
  $ref = Get-FlWav -Context $Context -Name $refName
  if (-not $test.Path -or -not $ref.Path) { return New-CheckResult $Check 'NOT RUN' ((@($test.Problem, $ref.Problem) | Where-Object { $_ }) -join '; ') }
  $measured = [ordered]@{}
  $notes = New-Object System.Collections.Generic.List[string]

  # The reference must be the original. Its Deck reopened in THRU is the 66-sample delay FL trims from the head; in
  # TAPE the reference would be slowed itself, and every figure below would mislead. So the log's last "state
  # restored" line must say THRU, and nothing is compared without it.
  $refLogs = Get-RenderLogs -Render $Context.Renders[$refName] -Name $refName
  foreach ($n in $refLogs.Notes) { $notes.Add($n) }
  $unproven = $null
  if ($refLogs.Logs.Count -eq 0) {
    $unproven = "the reference $refName cannot be shown to be a THRU render: $(Get-NoDeckLogText $refName)"
  } else {
    $states = @(Get-DeckReopenState -Context $Context -Logs $refLogs.Logs)
    if ($states.Count -eq 0) {
      $unproven = "the reference $refName cannot be shown to be a THRU render: its Deck's log has no `"state restored`" line"
    } else {
      $lastState = $states[$states.Count - 1]
      $measured['reference_restored'] = $lastState.line
      if ($lastState.mode -ne 'THRU') {
        $unproven = "the reference $refName was not a THRU render: its Deck was saved in $($lastState.mode) (the log: `"$($lastState.line)`"), so FL's file of it is not the original. Save $refName with the Deck in THRU"
      }
    }
  }
  if ($unproven) { return New-CheckResult $Check 'FAIL' "$unproven. Nothing was compared" $measured $notes.ToArray() }

  $resample = Get-Resample -Context $Context -Name $refName -TrimTenths 0
  $ratio = $resample.Ratio
  $rate = $resample.Rate
  $refFrames = [int64]$resample.Report.input.frames
  $slowedFrames = [int64]$resample.Report.output.frames
  $searchLag = [int]$Check.max_lag_frames
  $options = @('--lowpass', [string]$Check.lowpass_hz, '--align', 'subsample', '--max-lag', [string]$searchLag)
  $c = Invoke-Compare -Context $Context -Reference $resample.Path -Test $test.Path -Json (Join-Path $Context.ChecksDir "$($Check.id).compare.json") -Options $options
  $flFrames = [int64]$c.test.frames
  $extra = ($flFrames - $refFrames) / $rate
  $lengthDifference = ($flFrames - $slowedFrames) / $rate
  $minExtra = [double]$Check.min_extra_seconds
  $latency = [double]$Check.latency_frames
  $expectedLag = $latency * (1.0 / $ratio - 1.0)
  $lag = [double]$c.alignment.lag
  $measured['fl_file'] = $test.Path
  $measured['reference'] = $ref.Path
  $measured['slowed_reference'] = $resample.Path
  $measured['speed_cents'] = $resample.CentsText
  $measured['ratio'] = $ratio
  $measured['fl_frames'] = $flFrames
  $measured['reference_frames'] = $refFrames
  $measured['slowed_frames'] = $slowedFrames
  $measured['extra_seconds'] = $extra
  $measured['length_difference_seconds'] = $lengthDifference
  $measured['expected_lag'] = $expectedLag
  $measured['compare'] = Get-CompareMeasured $c

  $failures = New-Object System.Collections.Generic.List[string]
  # First, what this check is for: the slowed backlog is in FL's file, so the file runs on past the reference's end.
  $cut = $extra -lt $minExtra
  if ($cut) {
    $where = if ($extra -ge 0) { "$(Format-Number $extra '0.000') s after" } else { "$(Format-Number (-$extra) '0.000') s before" }
    $text = "the slowed backlog was cut: FL's file ends $where the reference's end, not the $(Format-Number $minExtra '0.###') s or more that the play-out takes (FL's file of $testName is $flFrames frames, $refName's $refFrames; slowed, the reference is $slowedFrames)"
    $reopen = Get-RenderReopenProblem -Context $Context -Render $Context.Renders[$testName] -Name $testName
    if ($reopen) { $text += ": $reopen" }
    $failures.Add($text)
  }
  if (-not [bool]$c.residual.exact) {
    $maxRms = [double]$Check.max_rms_dbr
    $maxPeak = [double]$Check.max_peak_dbr
    $rms = $c.residual.rms_dbr
    $peak = $c.residual.peak_dbr
    if ($null -eq $rms -or [double]$rms -gt $maxRms) { $failures.Add("against the slowed reference the rms residual $(Format-Db $rms) dBr is above $(Format-Db $maxRms) dBr") }
    if ($null -eq $peak -or [double]$peak -gt $maxPeak) {
      $peakFrame = [int64]$c.residual.peak_frame
      $failures.Add("the peak residual $(Format-Db $peak) dBr is above $(Format-Db $maxPeak) dBr (largest at frame $peakFrame, $(Format-Number ($peakFrame / $rate) '0.000') s)")
    }
  }
  $maxLagError = [double]$Check.max_lag_error
  if ([Math]::Abs($lag - $expectedLag) -gt $maxLagError) {
    $edge = if ([Math]::Abs([Math]::Abs($lag) - $searchLag) -lt 1) { " (the edge of the search: FL's file is off by more than $searchLag frames, or is not the reference slowed)" } else { '' }
    $failures.Add("the lag is $(Format-Number $lag '0.######') frames$edge, expected $(Format-Number $expectedLag '0.######') (the Deck's $(Format-Number $latency '0.###') frames of latency slowed, x (1 / r - 1)): more than $(Format-Number $maxLagError '0.######') apart")
  }
  # The length says the same as the cut where the backlog was cut, so it is reported only where it was not.
  $maxLength = [double]$Check.max_length_difference_seconds
  if (-not $cut -and [Math]::Abs($lengthDifference) -gt $maxLength) {
    $failures.Add("FL's file is $flFrames frames long and the slowed reference ${slowedFrames}: $(Format-Number $lengthDifference '0.000') s apart, more than $(Format-Number $maxLength '0.###') s")
  }
  if ($failures.Count -gt 0) { return New-CheckResult $Check 'FAIL' ($failures -join '; ') $measured $notes.ToArray() }
  $residual = if ($c.residual.exact) { 'exact (every sample equal)' } else { "rms $(Format-Db $c.residual.rms_dbr) dBr, peak $(Format-Db $c.residual.peak_dbr) dBr" }
  $summary = "FL's file runs $(Format-Number $extra '0.000') s past the reference's end (at least $(Format-Number $minExtra '0.###')); residual $residual below $($Check.lowpass_hz) Hz; lag $(Format-Number $lag '0.######') frames (expected $(Format-Number $expectedLag '0.######'), $(Format-Number $latency '0.###') frames of latency slowed); $flFrames frames, $(Format-Number $lengthDifference '0.000') s from the slowed reference"
  return New-CheckResult $Check 'PASS' $summary $measured $notes.ToArray()
}

function Invoke-SpoolCheck {
  param($Check, $Context)
  try {
    switch ($Check.kind) {
      'log_reopened' { return Invoke-CheckLogReopened -Check $Check -Context $Context }
      'identical' { return Invoke-CheckIdentical -Check $Check -Context $Context }
      'sidecar' { return Invoke-CheckSidecar -Check $Check -Context $Context }
      'sidecar_fade' { return Invoke-CheckSidecar -Check $Check -Context $Context -Fade }
      'file_print' { return Invoke-CheckFilePrint -Check $Check -Context $Context }
      'log_detector' { return Invoke-CheckLogDetector -Check $Check -Context $Context }
      'head_then_identical' { return Invoke-CheckHeadThenIdentical -Check $Check -Context $Context }
      'sidecar_info' { return Invoke-CheckSidecarInfo -Check $Check -Context $Context }
      'log_playout' { return Invoke-CheckLogPlayout -Check $Check -Context $Context }
      'slowed_original' { return Invoke-CheckSlowedOriginal -Check $Check -Context $Context }
    }
  } catch {
    return New-CheckResult $Check 'ERROR' (Get-SpoolErrorText $_)
  }
}

# What a check compares, for the dry run and the report.
function Get-CheckPlan {
  param($Check)
  switch ($Check.kind) {
    'log_reopened' { return "the Deck's log in the render of $($Check.project) says it reopened in TAPE (saved in TAPE with restoreTape on, 11.2)" }
    'identical' { return "FL's file of $($Check.test) against $($Check.reference)'s: every sample equal; $($Check.test) $(Get-JsonValue $Check 'expect_extra_frames' '?') frames longer" }
    'sidecar' { return "the sidecar of $($Check.project) against FL's file resampled at its speed: rms <= $(Get-JsonValue $Check 'max_rms_dbr' -100) dBr, peak <= $(Get-JsonValue $Check 'max_peak_dbr' -90) dBr below $(Get-JsonValue $Check 'lowpass_hz' 18000) Hz, |lag| <= $(Get-JsonValue $Check 'max_abs_lag' 0.05) frame" }
    'sidecar_fade' { return "the sidecar of $($Check.project) against the resample: matching before the fade as 'sidecar' does, differing in it (rms >= $(Get-JsonValue $Check 'min_fade_rms_dbr' -20) dBr)" }
    'file_print' { return "the Deck's own file print of FL's file of $($Check.project) (spool_deckprint) against the resample: identical" }
    'log_detector' { return "the Deck's log in the render of $($Check.project) names $(@(Get-JsonValue $Check 'detectors' @()) -join ' or ')" }
    'head_then_identical' { return "FL's file of $($Check.test) against $($Check.reference)'s: equal after the first $(Get-JsonValue $Check 'max_head_seconds' 2.5) s" }
    'sidecar_info' { return "whether $($Check.project) printed a sidecar (information)" }
    'log_playout' { return "the Deck's log in the render of $($Check.project): the stop begins a play-out of $($Check.expect_playout_seconds) s (within $($Check.playout_tolerance_seconds) s), and the Deck reaches STOPPED that long after it (within $($Check.max_stop_difference_seconds) s), before the render's end" }
    'slowed_original' { return "FL's file of $($Check.test) against $($Check.reference)'s slowed at the project's speed ($($Check.reference) a THRU render by its log): at least $($Check.min_extra_seconds) s longer than the reference's; rms <= $($Check.max_rms_dbr) dBr, peak <= $($Check.max_peak_dbr) dBr below $($Check.lowpass_hz) Hz; the lag that of $($Check.latency_frames) frames of latency slowed, within $($Check.max_lag_error) frame; the length within $($Check.max_length_difference_seconds) s of the slowed reference's" }
  }
  return $Check.kind
}

# ------------------------------------------------------------------------------------------------
# The report

function Write-SpoolCheckReport {
  param($Context, $Results)
  $passed = @($Results | Where-Object { $_.required -and $_.verdict -eq 'PASS' }).Count
  $required = @($Results | Where-Object { $_.required }).Count
  $overall = if ($passed -eq $required) { 'PASS' } else { 'FAIL' }
  $md = New-Object System.Text.StringBuilder
  [void]$md.AppendLine("# FL render checks: set $($Context.Set.Name), $((Get-Date).ToString('yyyy-MM-dd HH:mm'))")
  [void]$md.AppendLine('')
  [void]$md.AppendLine("Result: **$overall** ($passed of $required required checks passed). Thresholds: ``$($Context.Set.Path)``. Run folder: ``$($Context.Out)``.")
  [void]$md.AppendLine('')
  [void]$md.AppendLine('## Renders')
  [void]$md.AppendLine('')
  [void]$md.AppendLine("The Deck for the file print: ``$($Context.DeckBundle)``. The installed development Deck: $($Context.InstalledDeck).")
  [void]$md.AppendLine('')
  [void]$md.AppendLine('| Project | Renderer exit | FL''s file | New prints | Deck logs |')
  [void]$md.AppendLine('|---|---|---|---|---|')
  foreach ($p in $Context.Set.Projects) {
    $r = $Context.Renders[$p.name]
    if ($null -eq $r) { [void]$md.AppendLine("| $($p.name) | not rendered | | | |"); continue }
    $prints = @($r.prints | Where-Object { $_ } | ForEach-Object { Split-Path -Leaf $_.path })
    $partials = @($r.partials | Where-Object { $_ } | ForEach-Object { Split-Path -Leaf $_.path })
    $printText = (@($prints) + @($partials | ForEach-Object { "$_ (partial)" })) -join '; '
    [void]$md.AppendLine("| $($p.name) | $($r.exit_code) | $(if ($r.fl_wav) { Split-Path -Leaf $r.fl_wav } else { 'missing' }) | $(if ($printText) { $printText } else { 'none' }) | $(@($r.logs).Count) |")
  }
  [void]$md.AppendLine('')
  [void]$md.AppendLine('## Checks')
  [void]$md.AppendLine('')
  [void]$md.AppendLine('| Check | 13.5 row | Verdict | Result |')
  [void]$md.AppendLine('|---|---|---|---|')
  foreach ($r in $Results) {
    $verdict = if ($r.required -or $r.verdict -eq 'INFO') { $r.verdict } else { "$($r.verdict) (information)" }
    [void]$md.AppendLine("| $($r.id) | $($r.row) | $verdict | $($r.summary -replace '\|', '/') |")
  }
  foreach ($r in $Results) {
    if ($r.notes.Count -eq 0) { continue }
    [void]$md.AppendLine('')
    [void]$md.AppendLine("Notes on $($r.id):")
    foreach ($n in $r.notes) { [void]$md.AppendLine("- $n") }
  }
  $not = @(Get-JsonValue $Context.Set.Definition 'not_checked_here' @())
  if ($not.Count -gt 0) {
    [void]$md.AppendLine('')
    [void]$md.AppendLine('## Not checked here (the FL session)')
    [void]$md.AppendLine('')
    foreach ($n in $not) { [void]$md.AppendLine("- $n") }
  }
  [void]$md.AppendLine('')
  [void]$md.AppendLine("Every command run is in ``$(Split-Path -Leaf $Context.ToolLog)``; each comparison's JSON report is beside this file.")
  Write-TextFile -Path (Join-Path $Context.ChecksDir 'report.md') -Text $md.ToString()
  $json = [pscustomobject]@{
    set = $Context.Set.Name
    expect = $Context.Set.Path
    out = $Context.Out
    result = $overall
    passed = $passed
    required = $required
    renders = @($Context.Set.Projects | ForEach-Object { $Context.Renders[$_.name] })
    checks = @($Results)
  }
  Write-TextFile -Path (Join-Path $Context.ChecksDir 'report.json') -Text ($json | ConvertTo-Json -Depth 8)
  return [pscustomobject]@{ Overall = $overall; Passed = $passed; Required = $required }
}

# ------------------------------------------------------------------------------------------------
# Main

$code = Invoke-SpoolMain {
  # 1. The set, its projects, the tools and FL.
  $expectPath = if ($Expect) { ConvertTo-SpoolFullPath $Expect } else { Join-Path $SpoolRepoRoot 'tests\fl\expect.json' }
  $checkSet = Read-SpoolCheckSet -Path $expectPath -Name $Set
  $projectRoot = if ($ProjectDir) { ConvertTo-SpoolFullPath $ProjectDir } else { Expand-SpoolPathTokens ([string](Get-JsonValue $checkSet.Definition 'project_dir' 'tests\fl')) }
  foreach ($p in $checkSet.Projects) { $p | Add-Member -NotePropertyName path -NotePropertyValue (Join-Path $projectRoot $p.file) -Force }

  if (-not $Recheck) {
    $missing = @($checkSet.Projects | Where-Object { -not (Test-Path -LiteralPath $_.path -PathType Leaf) })
    if ($missing.Count -gt 0) {
      $list = ($missing | ForEach-Object { $_.path }) -join "`n    "
      Stop-SpoolRefused "The test projects of set '$Set' do not exist yet:`n    $list`nThey are built from scratch with desktop control at the FL session (PLAN T3.09 step 1), never from the user's own projects or template; $expectPath says what each holds. Nothing was rendered."
    }
  }

  $buildDir = if ($BuildDir) { ConvertTo-SpoolFullPath $BuildDir } else { Get-SpoolPresetBuildDir -Preset $Preset }
  $wavTool = Join-Path $buildDir 'tools\spool_wavtool.exe'
  if (-not (Test-Path -LiteralPath $wavTool -PathType Leaf)) {
    Stop-SpoolRefused "There is no ${wavTool}: build it first (cmd /c tools\build.cmd $Preset spool_wavtool spool_deckprint SpoolDeck_VST3)."
  }
  $deckPrint = Join-Path $buildDir 'tools\spool_deckprint.exe'
  if (-not (Test-Path -LiteralPath $deckPrint -PathType Leaf)) { $deckPrint = $null }
  $deckBundlePath = $null
  $deckBundleProblem = $null
  if ($DeckBundle) {
    $deckBundlePath = ConvertTo-SpoolFullPath $DeckBundle
    if (-not (Test-Path -LiteralPath $deckBundlePath)) { $deckBundleProblem = "$deckBundlePath does not exist"; $deckBundlePath = $null }
  } else {
    try { $deckBundlePath = (Get-SpoolBundle -BuildDir $buildDir -Plugin Deck).Path } catch { $deckBundleProblem = Get-SpoolErrorClause $_ }
  }

  $realRenderer = -not $RenderScript
  if ($realRenderer -and -not $Recheck) {
    $running = @(Get-Process -Name $FlProcessName -ErrorAction SilentlyContinue)
    if ($running.Count -gt 0) {
      Stop-SpoolRefused "FL Studio is running ($FlProcessName.exe, process $(($running | ForEach-Object { $_.Id }) -join ', ')). Ask the user to save and close FL first: a command-line render with FL open forwards the project to the running FL. This script never closes FL."
    }
  }
  $renderer = if ($RenderScript) { ConvertTo-SpoolFullPath $RenderScript } else { Join-Path $SpoolToolsDir 'fl-render.ps1' }
  if (-not $Recheck -and -not (Test-Path -LiteralPath $renderer -PathType Leaf)) { Stop-SpoolUsage "There is no renderer $renderer." }

  $roots = if ($PrintRoot) { @($PrintRoot | ForEach-Object { ConvertTo-SpoolFullPath $_ }) } else { @(@(Get-JsonValue $checkSet.Definition 'print_roots' @('{deck_default}')) | ForEach-Object { Expand-SpoolPathTokens ([string]$_) }) }
  $roots = @($roots | Select-Object -Unique)
  $sampleRate = [int](Get-JsonValue $checkSet.Definition 'render_sample_rate' 0)
  $stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
  $outDir = if ($Recheck) { ConvertTo-SpoolFullPath $Recheck } elseif ($Out) { ConvertTo-SpoolFullPath $Out } else { Join-Path $SpoolRepoRoot "build\fl-checks\$Set-$stamp" }
  $psExe = (Get-Process -Id $PID).Path
  $defaultLogs = if ($DefaultLogDir) { ConvertTo-SpoolFullPath $DefaultLogDir } else { Join-Path $env:LOCALAPPDATA 'Spool\logs' }
  $installedDeck = 'C:\VST\VST3\Spool Dev\Spool Deck (dev).vst3'
  $installedHash = Get-BundleModuleHash $installedDeck
  $deckHash = Get-BundleModuleHash $deckBundlePath
  $installedText = if (-not $installedHash) { "not installed ($installedDeck)" } elseif ($installedHash -eq $deckHash) { 'the same module as the Deck above' } else { 'a different module from the Deck above: FL renders with the installed one (install this build first: tools\install.ps1 -Identity dev)' }

  "Set          $Set ($expectPath): $($checkSet.Projects.Count) projects, $($checkSet.Checks.Count) checks"
  "Projects     $projectRoot"
  "Tools        $wavTool$(if ($deckPrint) { "; $deckPrint" } else { '; spool_deckprint.exe not built (the file-print check will not run)' })"
  "Deck         $(if ($deckBundlePath) { $deckBundlePath } else { "none: $deckBundleProblem" }) (for the file-print check)"
  "Installed    development Deck: $installedText"
  "Print roots  $($roots -join '; ')"
  "Deck logs    <out>\<project>\logs (SPOOL_LOG_DIR for FL's process), else new ones in $defaultLogs"
  "Renderer     $renderer$(if (-not $realRenderer) { ' (a stand-in for fl-render.ps1: FL is not used)' })$(if ($sampleRate -gt 0) { ", -SampleRate $sampleRate" })"
  "Out          $outDir"

  if ($DryRun) {
    if ($Recheck) { "Would check  the renders recorded in $outDir again, into a new checks-<time> folder there" }
    foreach ($p in $checkSet.Projects) {
      if (-not $Recheck) {
        "Would render $($p.name): $($p.path) -> $(Join-Path (Join-Path $outDir $p.name) ($p.name + '.wav')), the Deck's log in $(Join-Path (Join-Path $outDir $p.name) 'logs')"
        $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $renderer, '-Project', $p.path, '-Out', (Join-Path $outDir $p.name), '-DryRun')
        if ($sampleRate -gt 0) { $arguments += @('-SampleRate', [string]$sampleRate) }
        $r = Invoke-NativeTool -Exe $psExe -Arguments $arguments
        foreach ($line in ($r.Text -split "`r?`n")) { if ($line) { "             $line" } }
        if ($r.Code -eq 3) { Stop-SpoolRefused "the renderer refused the dry run of $($p.name) (see above)." }
        if ($r.Code -ne 0) { throw "the renderer's dry run for $($p.name) exited $($r.Code)" }
      }
    }
    foreach ($c in $checkSet.Checks) { "Would check  $($c.id): $(Get-CheckPlan $c)" }
    'Dry run: nothing rendered, compared or written.'
    return
  }

  # 2. The renders (or an earlier run's).
  $renders = @{}
  if ($Recheck) {
    if (-not (Test-Path -LiteralPath $outDir -PathType Container)) { Stop-SpoolUsage "-Recheck: there is no run folder $outDir." }
    foreach ($p in $checkSet.Projects) {
      $r = Read-ProjectRender -Project $p -RunDir $outDir
      if ($null -eq $r) { "Recheck      $($p.name): no render.json in $outDir" } else { $renders[$p.name] = $r }
    }
    $checksDir = Join-Path $outDir "checks-$stamp"
  } else {
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    $context = [pscustomobject]@{ Out = $outDir; PrintRoots = $roots; Renderer = $renderer; SampleRate = $sampleRate; PowerShell = $psExe; DefaultLogDir = $defaultLogs }
    foreach ($p in $checkSet.Projects) {
      $renders[$p.name] = Invoke-ProjectRender -Project $p -Context $context
      if ($renders[$p.name].exit_code -eq 3) {
        "Stopped      the renderer refused $($p.name) (FL opened meanwhile?): the other projects are not rendered"
        break
      }
    }
    $checksDir = Join-Path $outDir 'checks'
  }
  New-Item -ItemType Directory -Path $checksDir -Force | Out-Null

  # 3. The checks and the report.
  $context = [pscustomobject]@{
    Set = $checkSet; Out = $outDir; ChecksDir = $checksDir; Renders = $renders; Resamples = @{}
    WavTool = $wavTool; DeckPrint = $deckPrint; DeckBundle = $deckBundlePath; DeckBundleProblem = $deckBundleProblem
    BuildDir = $buildDir; ToolLog = (Join-Path $checksDir 'commands.txt'); InstalledDeck = $installedText
  }
  $results = New-Object System.Collections.Generic.List[object]
  foreach ($c in $checkSet.Checks) {
    $result = Invoke-SpoolCheck -Check $c -Context $context
    $results.Add($result)
    $tag = if ($result.required) { $result.verdict } else { "$($result.verdict) (info)" }
    '{0,-22} {1,-14} {2}' -f $result.id, $tag, $result.summary
    foreach ($n in $result.notes) { "                                      note: $n" }
  }
  $summary = Write-SpoolCheckReport -Context $context -Results $results.ToArray()
  "Report       $(Join-Path $checksDir 'report.md')"
  "RESULT       $($summary.Overall): $($summary.Passed) of $($summary.Required) required checks passed"
  if ($summary.Overall -ne 'PASS') { $script:ChecksFailed = $true }
}
if ($code -eq 0 -and $script:ChecksFailed) { $code = 1 }
exit $code
