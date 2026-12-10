<#
.SYNOPSIS
  Runs pluginval on one of Spool's built plugins (DESIGN 13.7; PLAN T1.12).

.DESCRIPTION
  Run it from the repository with the 64-bit Windows PowerShell or with pwsh. On this PC Windows
  PowerShell's execution policy is the default Restricted, so give it -ExecutionPolicy Bypass for
  this one run (nothing is changed):

    powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -BuildDir build\lane-T1.12
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Preset dev -Plugin Deck -WithGui
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Fetch

  -Preset      the build tree build\<preset>; default dev
  -BuildDir    another build tree instead, such as a lane's (build\lane-T1.12); not with -Preset
  -Plugin      Deck (default), or another plugin the build tree holds: Host, ProbeInstrument, ...
  -Strictness  pluginval's strictness level, 1 to 10; default 10 (DESIGN 13.7)
  -WithGui     also runs pluginval's editor tests, which open the plugin's window on the desktop.
               Without it pluginval runs headless (--skip-gui-tests). DESIGN 13.7: once per
               milestone, on the desktop; it is the only way pluginval's background-thread state
               test runs
  -OutDir      the folder for this run's files; default <build tree>\validation\pluginval-<plugin>
               (-gui added with -WithGui). It is emptied at the start of each run, but only if an
               earlier run made it
  -TimeoutMinutes  ends pluginval (and the processes it started) after this long; default 30
  -Quiet       prints only the summary, not pluginval's output as it comes (the log has it all)
  -DryRun      makes every check and prints the command without running it
  -Fetch       only downloads the pinned pluginval (tools\tools.lock) into .tools\pluginval, unless
               it is already there. The archive is kept only if its size and SHA-256 match the
               lock, and pluginval.exe only if its SHA-256 does. Takes no other parameter

  pluginval is the copy in .tools\pluginval that tools\tools.lock pins: every run checks its SHA-256
  first and refuses any other copy. Tests tools.lock lists as known false alarms are passed to
  pluginval as disabled tests, and printed with their reasons.

  The plugin's own log goes to <OutDir>\logs: SPOOL_LOG_DIR (and SPOOL_PROBE_DIR, for the probe) is
  set there for pluginval unless the caller has set it, so a development build run this way never
  writes to %LOCALAPPDATA%\Spool. pluginval 2.0 also reads every one of its options from an
  environment variable; those are cleared for the run, so only this command line decides.

  It passes when pluginval exits with 0 and its own report says so. With -WithGui the report must
  also list pluginval's editor tests Editor, Open editor whilst processing and Background thread
  state, each passed and none skipped by itself; otherwise the GUI tests did not run and the run
  fails.

  Files in the output folder: pluginval.log (everything pluginval wrote), results.json and
  results.xml (pluginval's reports), command.txt (the command and environment), summary.txt (the
  verdict), logs\ (the plugin's own log) and whatever pluginval writes into its --output-dir.

  Exit codes: 0 passed (or a dry run that would run, or a fetch that found or fetched the pinned
  copy), 1 PowerShell rejected the arguments, 2 usage error, 3 refused (no build tree, bundle or
  pinned pluginval), 4 failed.
#>
[CmdletBinding()]
param(
  [string]$Preset,
  [string]$BuildDir,
  [string]$Plugin = 'Deck',
  [ValidateRange(1, 10)][int]$Strictness = 10,
  [switch]$WithGui,
  [string]$OutDir,
  [ValidateRange(1, 600)][int]$TimeoutMinutes = 30,
  [switch]$Quiet,
  [switch]$DryRun,
  [switch]$Fetch
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')
. (Join-Path $PSScriptRoot 'validation-common.ps1')

$script:Verdict = 0
$script:BoundNames = @($PSBoundParameters.Keys)   # the script's own; a script block sees its own
$PluginvalDir = Join-Path $SpoolRepoRoot '.tools\pluginval'

function Get-SpoolSha256 {
  param([Parameter(Mandatory = $true)][string]$Path)
  return (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant()
}

# The [pluginval] section of tools\tools.lock, checked.
function Get-PluginvalPin {
  $lock = Read-SpoolToolsLock
  if (-not $lock.ContainsKey('pluginval')) { Stop-SpoolRefused 'tools\tools.lock has no [pluginval] section' }
  $section = $lock['pluginval']
  $v = $section.Values
  $missing = @(@('version', 'url', 'size', 'sha256', 'exe', 'exe_sha256') | Where-Object { -not $v[$_] })
  if ($missing.Count -gt 0) { Stop-SpoolRefused ("tools\tools.lock's [pluginval] section has no " + ($missing -join ', ')) }
  if ($v['sha256'] -notmatch '^[0-9A-Fa-f]{64}$') { Stop-SpoolRefused "tools\tools.lock: [pluginval] sha256 is not a SHA-256: $($v['sha256'])" }
  if ($v['exe_sha256'] -ne 'PENDING' -and $v['exe_sha256'] -notmatch '^[0-9A-Fa-f]{64}$') {
    Stop-SpoolRefused "tools\tools.lock: [pluginval] exe_sha256 is not a SHA-256 (or PENDING): $($v['exe_sha256'])"
  }
  if ($v['size'] -notmatch '^\d+$') { Stop-SpoolRefused "tools\tools.lock: [pluginval] size is not a number of bytes: $($v['size'])" }
  if ($v['exe'] -notmatch '^[A-Za-z0-9_.-]+\.exe$') { Stop-SpoolRefused "tools\tools.lock: [pluginval] exe must be a plain file name: $($v['exe'])" }
  $uri = $null
  if (-not [Uri]::TryCreate($v['url'], [UriKind]::Absolute, [ref]$uri) -or $uri.Scheme -ne 'https') {
    Stop-SpoolRefused "tools\tools.lock: [pluginval] url must be an https address: $($v['url'])"
  }
  return [pscustomobject]@{
    Version   = $v['version']
    Url       = $v['url']
    Size      = [int64]$v['size']
    Sha256    = $v['sha256'].ToLowerInvariant()
    Exe       = $v['exe']
    ExeSha256 = $v['exe_sha256'].ToLowerInvariant()
    ExePath   = Join-Path $PluginvalDir $v['exe']
    Disabled  = @($section.Disabled)
  }
}

# Writes $Entry of an open zip archive to $Target, through "$Target.part" so a half-written file
# never has the real name. Returns the SHA-256 of what was written.
function Expand-PluginvalEntry {
  param([Parameter(Mandatory = $true)]$Entry, [Parameter(Mandatory = $true)][string]$Target, [string]$ExpectSha256)
  $part = "$Target.part"
  if (Test-Path -LiteralPath $part) { [System.IO.File]::Delete($part) }
  [System.IO.Compression.ZipFileExtensions]::ExtractToFile($Entry, $part, $true)
  $sha = Get-SpoolSha256 $part
  if ($ExpectSha256 -and $sha -ne $ExpectSha256) {
    [System.IO.File]::Delete($part)
    Stop-SpoolRefused "$($Entry.FullName) in the archive has SHA-256 $sha, but tools\tools.lock pins $ExpectSha256; nothing was kept"
  }
  if (Test-Path -LiteralPath $Target) { [System.IO.File]::Delete($Target) }
  [System.IO.File]::Move($part, $Target)
  return $sha
}

# -Fetch: the pinned archive into .tools\pluginval (downloaded unless a matching copy is there), and
# its files beside it.
function Invoke-PluginvalFetch {
  param([Parameter(Mandatory = $true)]$Pin)
  Write-Host "pluginval $($Pin.Version), pinned in tools\tools.lock"
  if ((Test-Path -LiteralPath $Pin.ExePath -PathType Leaf) -and $Pin.ExeSha256 -ne 'pending' -and (Get-SpoolSha256 $Pin.ExePath) -eq $Pin.ExeSha256) {
    Write-Host "  in place   $($Pin.ExePath) (SHA-256 matches); nothing to do"
    return
  }
  [void][System.IO.Directory]::CreateDirectory($PluginvalDir)
  $zipName = [System.IO.Path]::GetFileName(([Uri]$Pin.Url).AbsolutePath)
  if ($zipName -notmatch '^[A-Za-z0-9_.-]+\.zip$') { Stop-SpoolRefused "the pinned url does not name a .zip file: $($Pin.Url)" }
  $zip = Join-Path $PluginvalDir $zipName

  $have = (Test-Path -LiteralPath $zip -PathType Leaf) -and (Get-Item -LiteralPath $zip).Length -eq $Pin.Size -and (Get-SpoolSha256 $zip) -eq $Pin.Sha256
  if ($have) {
    Write-Host "  archive    $zip (already here; size and SHA-256 match)"
  } else {
    $part = "$zip.part"
    if (Test-Path -LiteralPath $part) { [System.IO.File]::Delete($part) }
    Write-Host "  download   $($Pin.Url)"
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $progress = $ProgressPreference
    $ProgressPreference = 'SilentlyContinue'
    try { Invoke-WebRequest -Uri $Pin.Url -OutFile $part -UseBasicParsing -UserAgent 'spool-tools' -TimeoutSec 600 }
    finally { $ProgressPreference = $progress }
    $size = (Get-Item -LiteralPath $part).Length
    $sha = Get-SpoolSha256 $part
    if ($size -ne $Pin.Size -or $sha -ne $Pin.Sha256) {
      [System.IO.File]::Delete($part)
      Stop-SpoolRefused "the download is $size bytes with SHA-256 $sha, but tools\tools.lock pins $($Pin.Size) bytes with SHA-256 $($Pin.Sha256); it was deleted"
    }
    if (Test-Path -LiteralPath $zip) { [System.IO.File]::Delete($zip) }
    [System.IO.File]::Move($part, $zip)
    Write-Host "  archive    $zip ($size bytes; SHA-256 $sha matches tools\tools.lock)"
  }

  Add-Type -AssemblyName System.IO.Compression.FileSystem
  $archive = [System.IO.Compression.ZipFile]::OpenRead($zip)
  try {
    $files = @($archive.Entries | Where-Object { $_.Name })
    $exeEntries = @($files | Where-Object { $_.Name -ieq $Pin.Exe })
    if ($exeEntries.Count -ne 1) { Stop-SpoolRefused "the archive holds $($exeEntries.Count) files named $($Pin.Exe), not 1" }
    # The files in pluginval.exe's folder of the archive and below it, laid out from that folder.
    $prefix = $exeEntries[0].FullName.Substring(0, $exeEntries[0].FullName.Length - $exeEntries[0].Name.Length)
    $plan = foreach ($entry in $files) {
      if (-not $entry.FullName.StartsWith($prefix, [StringComparison]::Ordinal)) { continue }
      $rel = $entry.FullName.Substring($prefix.Length).Replace('/', '\')
      if ([System.IO.Path]::IsPathRooted($rel) -or $rel -match '(^|\\)\.\.?(\\|$)' -or $rel -match '[:*?"<>|]') {
        Stop-SpoolRefused "the archive holds an entry with an unsafe path: $($entry.FullName)"
      }
      if ($rel -ieq $zipName -or $rel -like '*.part') { Stop-SpoolRefused "the archive holds an entry that would replace the archive or a partial file: $($entry.FullName)" }
      [pscustomobject]@{ Entry = $entry; Rel = $rel }
    }
    $expect = if ($Pin.ExeSha256 -ne 'pending') { $Pin.ExeSha256 } else { $null }
    # pluginval.exe first: if it is not the pinned one, nothing else is written.
    $exeSha = Expand-PluginvalEntry -Entry $exeEntries[0] -Target $Pin.ExePath -ExpectSha256 $expect
    $machine = Get-SpoolPeMachine -Path $Pin.ExePath
    if ($machine -ne 0x8664) {
      [System.IO.File]::Delete($Pin.ExePath)
      Stop-SpoolRefused ("{0} is not an x64 program (machine {1}); it was deleted" -f $Pin.Exe, $(if ($null -eq $machine) { 'none' } else { '0x{0:X4}' -f $machine }))
    }
    foreach ($item in $plan) {
      if ($item.Entry -eq $exeEntries[0]) { continue }
      $target = Join-Path $PluginvalDir $item.Rel
      [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $target))
      [void](Expand-PluginvalEntry -Entry $item.Entry -Target $target)
    }
    Write-Host ("  extracted  {0} file(s) into {1}" -f @($plan).Count, $PluginvalDir)
  } finally { $archive.Dispose() }

  if ($Pin.ExeSha256 -eq 'pending') {
    Write-Host "  $($Pin.Exe) has SHA-256 $exeSha. Record it as exe_sha256 in tools\tools.lock; runs refuse until then."
  } else {
    Write-Host "  in place   $($Pin.ExePath) (SHA-256 matches tools\tools.lock)"
  }
}

# pluginval 2.0 reads each of its options from an environment variable too (--skip-gui-tests from
# SKIP_GUI_TESTS, and so on: the option's name without the dashes, capitals, '-' as '_'). These are
# the variables of every option of 2.0.0-beta3's "pluginval --help", plus PLUGIN for the positional
# argument and RECORD_MISSING of its test command. They are removed for the run.
$PluginvalOptionVariables = @(
  'CONFIG', 'VALIDATE', 'STRICTNESS_LEVEL', 'TIMEOUT_MS', 'REPEAT', 'RANDOMISE', 'VERBOSE',
  'SKIP_GUI_TESTS', 'SAMPLE_RATES', 'BLOCK_SIZES', 'DATA_FILE', 'OUTPUT_DIR', 'OUTPUT_FILENAME',
  'JUNIT_XML', 'JSON_RESULTS', 'DISABLED_TESTS', 'RANDOM_SEED', 'RTCHECK', 'PLUGIN', 'RECORD_MISSING')

# pluginval.exe, checked against tools\tools.lock.
function Get-PluginvalExe {
  param([Parameter(Mandatory = $true)]$Pin)
  if (-not (Test-Path -LiteralPath $Pin.ExePath -PathType Leaf)) {
    Stop-SpoolRefused "pluginval is not in $PluginvalDir; fetch the pinned copy first: powershell -NoProfile -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Fetch"
  }
  if ($Pin.ExeSha256 -eq 'pending') { Stop-SpoolRefused "tools\tools.lock has no exe_sha256 for pluginval yet; run tools\pluginval.ps1 -Fetch and record the SHA-256 it prints" }
  $sha = Get-SpoolSha256 $Pin.ExePath
  if ($sha -ne $Pin.ExeSha256) {
    Stop-SpoolRefused "$($Pin.ExePath) has SHA-256 $sha, not the $($Pin.ExeSha256) that tools\tools.lock pins for pluginval $($Pin.Version); delete it and run tools\pluginval.ps1 -Fetch"
  }
  return $Pin.ExePath
}

$code = Invoke-SpoolMain {
  $pin = Get-PluginvalPin
  if ($Fetch) {
    $others = @($script:BoundNames | Where-Object { $_ -ne 'Fetch' -and $_ -ne 'Verbose' -and $_ -ne 'Debug' })
    if ($others.Count -gt 0) { Stop-SpoolUsage ("-Fetch only downloads pluginval; leave out -" + ($others -join ', -')) }
    Invoke-PluginvalFetch -Pin $pin
    return
  }

  $target = Get-SpoolValidationTarget -Preset $Preset -BuildDir $BuildDir -Plugin $Plugin
  $build = $target.Build
  $bundle = $target.Bundle
  $exe = Get-PluginvalExe -Pin $pin

  if ($OutDir) { $out = ConvertTo-SpoolFullPath $OutDir }
  else {
    $leaf = "pluginval-$($bundle.Kind)"
    if ($WithGui) { $leaf += '-gui' }
    $out = Join-Path $build.BuildDir "validation\$leaf"
  }
  $logDir = Join-Path $out 'logs'
  $logPath = Join-Path $out 'pluginval.log'
  $jsonPath = Join-Path $out 'results.json'
  $xmlPath = Join-Path $out 'results.xml'
  $disabledPath = Join-Path $out 'disabled-tests.txt'

  $arguments = New-Object System.Collections.Generic.List[string]
  $arguments.AddRange([string[]]@('validate', '--strictness-level', [string]$Strictness))
  if (-not $WithGui) { $arguments.Add('--skip-gui-tests') }
  $arguments.AddRange([string[]]@('--output-dir', $out, '--json-results', $jsonPath, '--junit-xml', $xmlPath))
  if ($pin.Disabled.Count -gt 0) { $arguments.AddRange([string[]]@('--disabled-tests', $disabledPath)) }
  $arguments.Add($bundle.Path)

  $environment = @{}
  foreach ($name in $PluginvalOptionVariables) {
    if ($null -ne [Environment]::GetEnvironmentVariable($name, 'Process')) { $environment[$name] = $null }
  }
  foreach ($name in @('SPOOL_LOG_DIR', 'SPOOL_PROBE_DIR')) {
    if (-not [Environment]::GetEnvironmentVariable($name, 'Process')) { $environment[$name] = $logDir }
  }

  $mode = if ($WithGui) { 'with its editor tests (windows open on the desktop)' } else { 'headless (--skip-gui-tests)' }
  $modeShort = if ($WithGui) { 'with GUI tests' } else { 'headless' }
  Write-Host "pluginval $($pin.Version) at strictness $Strictness, $mode, on $($bundle.Name) $($bundle.Version) ($($build.Identity) identity, $($build.BuildType))"
  Write-Host "  bundle     $($bundle.Path)"
  Write-Host "  built      $($bundle.Built.ToString('yyyy-MM-dd HH:mm:ss'))"
  Write-Host "  pluginval  $exe (SHA-256 matches tools\tools.lock)"
  Write-Host "  output     $out"
  foreach ($name in @('SPOOL_LOG_DIR', 'SPOOL_PROBE_DIR')) {
    $value = if ($environment.ContainsKey($name)) { $environment[$name] } else { "$([Environment]::GetEnvironmentVariable($name, 'Process')) (set by the caller)" }
    Write-Host "  env        $name=$value"
  }
  $cleared = @($environment.Keys | Where-Object { $null -eq $environment[$_] } | Sort-Object)
  if ($cleared.Count -gt 0) { Write-Host ("  env        cleared for the run: " + ($cleared -join ', ')) }
  if ($pin.Disabled.Count -eq 0) { Write-Host '  disabled   none (tools\tools.lock lists no known false alarm)' }
  foreach ($d in $pin.Disabled) { Write-Host "  disabled   $($d.Test): $($d.Reason)" }
  $commandLine = Format-SpoolCommandLine -FilePath $exe -Arguments $arguments.ToArray()
  if ($DryRun) {
    Write-Host "  would run  $commandLine"
    return
  }

  $out = Initialize-SpoolOutDir -Path $out
  [void][System.IO.Directory]::CreateDirectory($logDir)
  if ($pin.Disabled.Count -gt 0) {
    [System.IO.File]::WriteAllLines($disabledPath, [string[]]@($pin.Disabled | ForEach-Object { $_.Test }))
  }
  $commandInfo = @("command: $commandLine", "working folder: $out", "started: $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))")
  foreach ($name in @($environment.Keys | Sort-Object)) {
    if ($null -eq $environment[$name]) { $commandInfo += "environment: $name cleared" } else { $commandInfo += "environment: $name=$($environment[$name])" }
  }
  [System.IO.File]::WriteAllLines((Join-Path $out 'command.txt'), [string[]]$commandInfo)

  Write-Host ''
  $run = Invoke-SpoolTool -FilePath $exe -Arguments $arguments.ToArray() -LogPath $logPath -WorkingDirectory $out `
                          -TimeoutSeconds ($TimeoutMinutes * 60) -Environment $environment -Quiet:$Quiet
  $json = Read-SpoolPluginvalJson -Path $jsonPath
  $verdict = Get-SpoolPluginvalVerdict -Run $run -Json $json -Strictness $Strictness -TimeoutMinutes $TimeoutMinutes -WithGui:$WithGui

  $about = "pluginval $($pin.Version) at strictness $Strictness, $modeShort, on $($bundle.Name): $($verdict.Counts) ($($run.Seconds) s"
  if ($verdict.Seed) { $about += ", random seed $($verdict.Seed)" }
  $about += ')'
  $summary = New-Object System.Collections.Generic.List[string]
  if ($verdict.Problems.Count -eq 0) {
    $summary.Add("PASSED: $about")
  } else {
    $script:Verdict = 4
    $summary.Add("FAILED: $about")
    foreach ($p in $verdict.Problems) { $summary.Add("  $p") }
  }
  foreach ($skip in $verdict.Skips) { $summary.Add("  skipped by pluginval itself: $skip") }
  foreach ($d in $pin.Disabled) { $summary.Add("  disabled (tools\tools.lock): $($d.Test): $($d.Reason)") }
  $summary.Add("  log: $logPath")
  [System.IO.File]::WriteAllLines((Join-Path $out 'summary.txt'), [string[]]$summary)
  Write-Host ''
  if ($verdict.Problems.Count -gt 0 -and $Quiet) { Write-SpoolTail -Lines $run.Lines }
  foreach ($line in $summary) { Write-Host $line }
}
if ($code -eq 0) { $code = $script:Verdict }
exit $code
