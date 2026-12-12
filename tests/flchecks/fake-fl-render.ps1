<#
  fake-fl-render.ps1: a stand-in for tools\fl-render.ps1 in flchecks_selftest.ps1 (PLAN T3.09). It takes the same
  parameters and plays the part of one command-line render from fixtures the self-test made. It starts no FL and
  reads or writes nothing of FL's.

  For the project <name> (the base name of -Project) it reads %SPOOL_FLCHECKS_FIXTURES%\<name>\:
    exit.txt        the exit code to return (0 if absent). Other than 0: nothing else is done, as when FL fails
    fl.wav          copied to <Out>\<name>.wav, as fl-render.ps1 copies FL's WAV
    prints.txt      one line per print the "Deck" writes during the render: <fixture file>|<path under the print
                    root>. Each is written as <path without .wav>.partial.wav first and then renamed, as
                    print::PrintFile does; a target ending in .partial.wav is left as it is (a print that never
                    finished). The print root is %SPOOL_FLCHECKS_PRINTS%
    deck.log        copied to %SPOOL_LOG_DIR%\spool-deck-dev-<yyyymmdd-hhmmss>-p<pid>.log, as the development Deck
                    logs in FL's process; nothing when SPOOL_LOG_DIR is not set
    deck-default.log  copied the same way into %SPOOL_FLCHECKS_DEFAULT_LOGS% instead: a Deck whose process did
                    not get SPOOL_LOG_DIR logs to its default folder, %LOCALAPPDATA%\Spool\logs
  It also writes <Out>\fake-render-args.txt (its parameters and SPOOL_LOG_DIR) for the self-test to check.
  -DryRun says what it would do and writes nothing.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$Project,
  [string]$Out,
  [int]$SampleRate = 0,
  [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$name = [System.IO.Path]::GetFileNameWithoutExtension($Project)
$fixtures = $env:SPOOL_FLCHECKS_FIXTURES
$prints = $env:SPOOL_FLCHECKS_PRINTS
if (-not $fixtures -or -not $prints) { 'USAGE ERROR: SPOOL_FLCHECKS_FIXTURES and SPOOL_FLCHECKS_PRINTS must be set.'; exit 2 }
if (-not (Test-Path -LiteralPath $Project -PathType Leaf)) { "REFUSED: There is no project $Project."; exit 3 }
$dir = Join-Path $fixtures $name

if ($DryRun) {
  "Fake render  $name from $dir (dry run: nothing written)"
  exit 0
}

$exitFile = Join-Path $dir 'exit.txt'
if (Test-Path -LiteralPath $exitFile) {
  $code = [int]([System.IO.File]::ReadAllText($exitFile).Trim())
  if ($code -ne 0) { "FAILED: the fake FL exited with code $code."; exit $code }
}

New-Item -ItemType Directory -Path $Out -Force | Out-Null
$given = "Project=$Project`r`nOut=$Out`r`nSampleRate=$SampleRate`r`nSPOOL_LOG_DIR=$env:SPOOL_LOG_DIR`r`n"
[System.IO.File]::WriteAllText((Join-Path $Out 'fake-render-args.txt'), $given)

$log = Join-Path $dir 'deck.log'
if ((Test-Path -LiteralPath $log) -and $env:SPOOL_LOG_DIR) {
  New-Item -ItemType Directory -Path $env:SPOOL_LOG_DIR -Force | Out-Null
  $logName = 'spool-deck-dev-' + (Get-Date).ToString('yyyyMMdd-HHmmss') + "-p$PID.log"
  Copy-Item -LiteralPath $log -Destination (Join-Path $env:SPOOL_LOG_DIR $logName)
}

$defaultLog = Join-Path $dir 'deck-default.log'
if ((Test-Path -LiteralPath $defaultLog) -and $env:SPOOL_FLCHECKS_DEFAULT_LOGS) {
  New-Item -ItemType Directory -Path $env:SPOOL_FLCHECKS_DEFAULT_LOGS -Force | Out-Null
  $logName = 'spool-deck-dev-' + (Get-Date).ToString('yyyyMMdd-HHmmss') + "-p$PID.log"
  Copy-Item -LiteralPath $defaultLog -Destination (Join-Path $env:SPOOL_FLCHECKS_DEFAULT_LOGS $logName)
}

$list = Join-Path $dir 'prints.txt'
if (Test-Path -LiteralPath $list) {
  foreach ($line in [System.IO.File]::ReadAllLines($list)) {
    if (-not $line.Trim()) { continue }
    $parts = $line.Split('|')
    $source = Join-Path $dir $parts[0]
    $target = Join-Path $prints $parts[1]
    New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
    if ($target -like '*.partial.wav') {
      Copy-Item -LiteralPath $source -Destination $target
    } else {
      $partial = $target.Substring(0, $target.Length - 4) + '.partial.wav'
      Copy-Item -LiteralPath $source -Destination $partial
      Move-Item -LiteralPath $partial -Destination $target
    }
  }
}

$wav = Join-Path $Out "$name.wav"
Copy-Item -LiteralPath (Join-Path $dir 'fl.wav') -Destination $wav -Force
"WAV          $wav (a fixture: no FL ran)"
exit 0
