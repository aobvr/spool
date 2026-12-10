<#
.SYNOPSIS
  Runs Steinberg's VST3 validator with -e on one of Spool's built plugins (DESIGN 13.7; PLAN T1.12).

.DESCRIPTION
  Run it from the repository with the 64-bit Windows PowerShell or with pwsh. On this PC Windows
  PowerShell's execution policy is the default Restricted, so give it -ExecutionPolicy Bypass for
  this one run (nothing is changed):

    powershell -NoProfile -ExecutionPolicy Bypass -File tools\validator.ps1 -Preset dev -Plugin Deck
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\validator.ps1 -BuildDir build\lane-T1.12

  -Preset     the build tree build\<preset>; default dev
  -BuildDir   another build tree instead, such as a lane's (build\lane-T1.12); not with -Preset
  -Plugin     Deck (default), or another plugin the build tree holds: Host, ProbeInstrument, ...
  -Validator  the validator program; default <build tree>\bin\validator.exe, which building the
              target "validator" (or any fake-host target) makes from the pinned VST3 SDK 3.8.1
  -OutDir     the folder for this run's files; default <build tree>\validation\validator-<plugin>.
              It is emptied at the start of each run, but only if an earlier run made it
  -TimeoutMinutes  ends the validator (and anything it started) after this long; default 15
  -Quiet      prints only the summary, not the validator's output as it comes (the log has it all)
  -DryRun     makes every check and prints the command without running it

  The plugin's own log goes to <OutDir>\logs: SPOOL_LOG_DIR (and SPOOL_PROBE_DIR, for the probe) is
  set there for the validator unless the caller has set it, so a development build run this way
  never writes to %LOCALAPPDATA%\Spool.

  It passes when the validator exits with 0, prints "Result: N tests passed, 0 tests failed" with N
  above 0, and prints no "Failed to setup test!" or "Failed to teardown test!" (which the validator
  itself does not count as failures).

  Files in the output folder: validator.log (everything the validator wrote), command.txt (the
  command and environment), summary.txt (the verdict), logs\ (the plugin's own log).

  Exit codes: 0 passed (or a dry run that would run), 1 PowerShell rejected the arguments,
  2 usage error, 3 refused (no build tree, bundle or validator), 4 failed.
#>
[CmdletBinding()]
param(
  [string]$Preset,
  [string]$BuildDir,
  [string]$Plugin = 'Deck',
  [string]$Validator,
  [string]$OutDir,
  [ValidateRange(1, 600)][int]$TimeoutMinutes = 15,
  [switch]$Quiet,
  [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')
. (Join-Path $PSScriptRoot 'validation-common.ps1')

$script:Verdict = 0

$code = Invoke-SpoolMain {
  $target = Get-SpoolValidationTarget -Preset $Preset -BuildDir $BuildDir -Plugin $Plugin
  $build = $target.Build
  $bundle = $target.Bundle

  if ($Validator) { $exe = ConvertTo-SpoolFullPath $Validator }
  else { $exe = Join-Path $build.BuildDir 'bin\validator.exe' }
  if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
    Stop-SpoolRefused "the validator $exe does not exist: build the target validator in that tree first (for build\dev: cmd /c tools\build.cmd dev validator)"
  }
  if ($OutDir) { $out = ConvertTo-SpoolFullPath $OutDir }
  else { $out = Join-Path $build.BuildDir "validation\validator-$($bundle.Kind)" }
  $logDir = Join-Path $out 'logs'
  $logPath = Join-Path $out 'validator.log'
  $arguments = @('-e', $bundle.Path)

  $environment = @{}
  foreach ($name in @('SPOOL_LOG_DIR', 'SPOOL_PROBE_DIR')) {
    if (-not [Environment]::GetEnvironmentVariable($name, 'Process')) { $environment[$name] = $logDir }
  }

  Write-Host "Steinberg's VST3 validator -e on $($bundle.Name) $($bundle.Version) ($($build.Identity) identity, $($build.BuildType))"
  Write-Host "  bundle     $($bundle.Path)"
  Write-Host "  built      $($bundle.Built.ToString('yyyy-MM-dd HH:mm:ss'))"
  Write-Host "  validator  $exe"
  Write-Host "  output     $out"
  foreach ($name in @('SPOOL_LOG_DIR', 'SPOOL_PROBE_DIR')) {
    $value = if ($environment.ContainsKey($name)) { $environment[$name] } else { "$([Environment]::GetEnvironmentVariable($name, 'Process')) (set by the caller)" }
    Write-Host "  env        $name=$value"
  }
  $commandLine = Format-SpoolCommandLine -FilePath $exe -Arguments $arguments
  if ($DryRun) {
    Write-Host "  would run  $commandLine"
    return
  }

  $out = Initialize-SpoolOutDir -Path $out
  [void][System.IO.Directory]::CreateDirectory($logDir)
  $commandInfo = @("command: $commandLine", "working folder: $out", "started: $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss'))")
  foreach ($name in @($environment.Keys | Sort-Object)) { $commandInfo += "environment: $name=$($environment[$name])" }
  [System.IO.File]::WriteAllLines((Join-Path $out 'command.txt'), [string[]]$commandInfo)

  Write-Host ''
  $run = Invoke-SpoolTool -FilePath $exe -Arguments $arguments -LogPath $logPath -WorkingDirectory $out `
                          -TimeoutSeconds ($TimeoutMinutes * 60) -Environment $environment -Quiet:$Quiet
  $verdict = Get-SpoolValidatorVerdict -Run $run -TimeoutMinutes $TimeoutMinutes

  $about = "validator -e on $($bundle.Name): $($verdict.Counts) ($($run.Seconds) s)"
  $summary = New-Object System.Collections.Generic.List[string]
  if ($verdict.Problems.Count -eq 0) {
    $summary.Add("PASSED: $about")
  } else {
    $script:Verdict = 4
    $summary.Add("FAILED: $about")
    foreach ($p in $verdict.Problems) { $summary.Add("  $p") }
  }
  $summary.Add("  log: $logPath")
  [System.IO.File]::WriteAllLines((Join-Path $out 'summary.txt'), [string[]]$summary)
  Write-Host ''
  if ($verdict.Problems.Count -gt 0 -and $Quiet) { Write-SpoolTail -Lines $run.Lines }
  foreach ($line in $summary) { Write-Host $line }
}
if ($code -eq 0) { $code = $script:Verdict }
exit $code
