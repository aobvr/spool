<#
.SYNOPSIS
  Renders an FL Studio test project to a WAV with FL's command line (DESIGN 13.5; PLAN T1.13, M21).

.DESCRIPTION
  Run it from the repository with the 64-bit Windows PowerShell or with pwsh, while FL Studio is
  closed. On this PC Windows PowerShell's execution policy is the default Restricted, so give it
  -ExecutionPolicy Bypass for this one run (nothing is changed):

    powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-render.ps1 -Project tests\fl\probe_master.flp
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\fl-render.ps1 -Project tests\fl\probe_gen.flp -Out build\fl-renders\probe_gen

  -Project     the .flp to render. Use test projects only, never the user's own projects or default
               template (it holds the OTT VST2, which hangs a headless render)
  -Out         the folder for the WAV; default build\fl-renders\<project name>. The WAV is named
               after the project, <name>.wav, and replaces one of that name
  -SampleRate  the rate to render at. A command-line render renders at the rate stored in
               HKCU\Software\Image-Line\FL Studio 26\Devices\Audio output, "Sample rate" (96000
               on this PC on 2026-12-11, while the GUI ran at 48000), not the rate the audio
               device last ran at; whether it opens the device at all is not known (M21). With this
               parameter the value is set for the render and put back afterwards; without it, the
               stored rate is used and reported
  -FlExe       FL64.exe; default C:\Program Files\Image-Line\FL Studio 2026\FL64.exe
  -TimeoutSec  how long to wait for FL to finish; default 600. FL is never killed: after the time-out
               the script says so and leaves FL running
  -DryRun      makes every check and prints what it would do

  What it does, in order (DESIGN 13.5):
    1. refuses while FL64.exe runs (FL's launcher would forward the file to the running FL, which
       once replaced the user's open project), and never kills FL;
    2. copies the project alone into a new temporary folder, because FL renders every .flp in the
       folder it is given;
    3. snapshots HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm (also as a .reg file
       in the temporary folder) and sets the values measured in M21 (2026-12-11):
         WFBox     = 2   32-bit float (1 = 24-bit int PCM, 0 = 16-bit)
         DitherBox = 0   no dither
         LMBox     = 1   "Leave remainder" (0 = "Cut remainder")
       and, with -SampleRate, the stored sample rate;
    4. runs FL64.exe /R /Ewav /F<temporary folder> and waits for it to exit (M21: FL exits by itself
       with code 0, in about 3.5 s for a 4-bar project, its windows showing briefly);
    5. puts every snapshot value back, whatever happened, and checks it;
    6. copies <name>.wav to -Out and prints its format.

  Exit codes: 0 rendered, 1 PowerShell rejected the arguments, 2 usage error, 3 refused (FL is
  running, no such project), 4 failed (FL's exit code was not 0, no WAV, the time-out, or the
  settings could not be put back).
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$Project,
  [string]$Out,
  [ValidateRange(0, 384000)][int]$SampleRate = 0,
  [string]$FlExe = 'C:\Program Files\Image-Line\FL Studio 2026\FL64.exe',
  [ValidateRange(10, 7200)][int]$TimeoutSec = 600,
  [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

$RenderFormKey = 'HKCU:\Software\Image-Line\FL Studio 26\General\WAVRenderForm'
$RenderFormKeyReg = 'HKCU\Software\Image-Line\FL Studio 26\General\WAVRenderForm'
$AudioOutKey = 'HKCU:\Software\Image-Line\FL Studio 26\Devices\Audio output'
# The WAVRenderForm values for 32-bit float, no dither and "Leave remainder" (measurement M21).
$RenderValues = [ordered]@{ WFBox = '2'; DitherBox = '0'; LMBox = '1' }

function Get-RegistrySnapshot {
  param([string]$Key)
  $snap = [ordered]@{}
  $item = Get-Item -Path $Key
  foreach ($name in $item.GetValueNames()) {
    $snap[$name] = @{ Value = $item.GetValue($name, $null, 'DoNotExpandEnvironmentNames'); Kind = $item.GetValueKind($name) }
  }
  return $snap
}

function Restore-RegistrySnapshot {
  param([string]$Key, $Snapshot)
  $item = Get-Item -Path $Key
  foreach ($name in $item.GetValueNames()) {
    if (-not $Snapshot.Contains($name)) { Remove-ItemProperty -Path $Key -Name $name }
  }
  foreach ($name in $Snapshot.Keys) {
    New-ItemProperty -Path $Key -Name $name -Value $Snapshot[$name].Value -PropertyType $Snapshot[$name].Kind -Force | Out-Null
  }
}

function Test-RegistrySnapshot {
  param([string]$Key, $Snapshot)
  $now = Get-RegistrySnapshot -Key $Key
  if ($now.Count -ne $Snapshot.Count) { return $false }
  foreach ($name in $Snapshot.Keys) {
    if (-not $now.Contains($name)) { return $false }
    if ([string]$now[$name].Value -ne [string]$Snapshot[$name].Value) { return $false }
  }
  return $true
}

function Get-WavFormat {
  param([string]$Path)
  $b = [System.IO.File]::ReadAllBytes($Path)
  $i = 12
  $fmt = $null
  $frames = $null
  while ($i + 8 -le $b.Length) {
    $id = [System.Text.Encoding]::ASCII.GetString($b, $i, 4)
    $size = [System.BitConverter]::ToUInt32($b, $i + 4)
    if ($id -eq 'fmt ') {
      $fmt = @{
        Tag = [System.BitConverter]::ToUInt16($b, $i + 8)
        Channels = [System.BitConverter]::ToUInt16($b, $i + 10)
        Rate = [System.BitConverter]::ToUInt32($b, $i + 12)
        Align = [System.BitConverter]::ToUInt16($b, $i + 20)
        Bits = [System.BitConverter]::ToUInt16($b, $i + 22)
      }
    } elseif ($id -eq 'data' -and $null -ne $fmt -and $fmt.Align -gt 0) {
      $frames = [long]($size / $fmt.Align)
    }
    $i += 8 + $size + ($size -band 1)
  }
  if ($null -eq $fmt) { return 'not a WAV file this script can read' }
  $kind = switch ($fmt.Tag) { 1 { 'int PCM' } 3 { 'float' } 65534 { 'extensible' } default { "format tag $($fmt.Tag)" } }
  $seconds = if ($null -ne $frames -and $fmt.Rate -gt 0) { '{0:0.000} s' -f ($frames / $fmt.Rate) } else { '? s' }
  return "$($fmt.Rate) Hz, $($fmt.Channels) channels, $($fmt.Bits)-bit $kind, $frames frames ($seconds)"
}

$code = Invoke-SpoolMain {
  # 1. Checks.
  $projectPath = ConvertTo-SpoolFullPath $Project
  if (-not (Test-Path -LiteralPath $projectPath -PathType Leaf)) { Stop-SpoolRefused "There is no project $projectPath." }
  if ([System.IO.Path]::GetExtension($projectPath) -ne '.flp') { Stop-SpoolUsage "-Project must be an .flp file, not $projectPath." }
  if (-not (Test-Path -LiteralPath $FlExe -PathType Leaf)) { Stop-SpoolRefused "There is no FL Studio at $FlExe (give -FlExe)." }
  $running = @(Get-Process -Name FL64 -ErrorAction SilentlyContinue)
  if ($running.Count -gt 0) {
    Stop-SpoolRefused "FL Studio is running (FL64.exe, process $(($running | ForEach-Object { $_.Id }) -join ', ')). Save your work and close FL first: with FL open, its launcher forwards the project to the running FL instead of rendering it. This script never closes FL."
  }
  if (-not (Test-Path -Path $RenderFormKey)) { Stop-SpoolRefused "FL's export settings ($RenderFormKeyReg) are not in the registry: open FL and export once first." }
  $name = [System.IO.Path]::GetFileNameWithoutExtension($projectPath)
  $outDir = if ($Out) { ConvertTo-SpoolFullPath $Out } else { Join-Path $SpoolRepoRoot "build\fl-renders\$name" }
  $storedRate = (Get-ItemProperty -Path $AudioOutKey -Name 'Sample rate' -ErrorAction SilentlyContinue).'Sample rate'

  "Project      $projectPath"
  "Output       $(Join-Path $outDir "$name.wav")"
  "FL           $FlExe"
  "Settings     WFBox=2 (32-bit float), DitherBox=0 (no dither), LMBox=1 (Leave remainder), restored afterwards"
  if ($SampleRate -gt 0) { "Sample rate  $SampleRate for the render (stored: $storedRate), restored afterwards" }
  else { "Sample rate  $storedRate (the stored rate; a command-line render uses it, not the GUI's device rate)" }
  if ($DryRun) { 'Dry run: nothing copied, set or started.'; return }

  # 2. The project alone in a new temporary folder.
  $work = Join-Path ([System.IO.Path]::GetTempPath()) ("spool-fl-render-" + [guid]::NewGuid().ToString('N').Substring(0, 12))
  New-Item -ItemType Directory -Path $work | Out-Null
  Copy-Item -LiteralPath $projectPath -Destination (Join-Path $work "$name.flp")
  "Work folder  $work"

  # 3. Snapshot and set.
  $snapRender = Get-RegistrySnapshot -Key $RenderFormKey
  $backup = Join-Path $work 'WAVRenderForm-before.reg'
  & reg.exe export $RenderFormKeyReg $backup /y | Out-Null
  $snapRate = $null
  if ($SampleRate -gt 0) { $snapRate = Get-RegistrySnapshot -Key $AudioOutKey }
  $restoreOk = $false
  $exited = $false
  try {
    foreach ($k in $RenderValues.Keys) {
      $kind = if ($snapRender.Contains($k)) { $snapRender[$k].Kind } else { 'String' }
      New-ItemProperty -Path $RenderFormKey -Name $k -Value $RenderValues[$k] -PropertyType $kind -Force | Out-Null
    }
    if ($SampleRate -gt 0) {
      $kind = if ($snapRate.Contains('Sample rate')) { $snapRate['Sample rate'].Kind } else { 'String' }
      New-ItemProperty -Path $AudioOutKey -Name 'Sample rate' -Value ([string]$SampleRate) -PropertyType $kind -Force | Out-Null
    }

    # 4. Render.
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    "Render       $((Get-Date).ToString('HH:mm:ss')) FL64.exe /R /Ewav /F$work (FL's windows show while it renders; leave them)"
    $p = Start-Process -FilePath $FlExe -ArgumentList '/R', '/Ewav', "/F$work" -PassThru
    $exited = $p.WaitForExit($TimeoutSec * 1000)
    if ($exited) {
      "FL exited    after $('{0:0.0}' -f $clock.Elapsed.TotalSeconds) s, exit code $($p.ExitCode)"
    } else {
      "FL is still running after $TimeoutSec s (process $($p.Id)). It is left running; nothing is killed."
    }
  } finally {
    # 5. Put the settings back, whatever happened.
    Restore-RegistrySnapshot -Key $RenderFormKey -Snapshot $snapRender
    if ($null -ne $snapRate) { Restore-RegistrySnapshot -Key $AudioOutKey -Snapshot $snapRate }
    $restoreOk = (Test-RegistrySnapshot -Key $RenderFormKey -Snapshot $snapRender) -and (($null -eq $snapRate) -or (Test-RegistrySnapshot -Key $AudioOutKey -Snapshot $snapRate))
    if ($restoreOk) { "Restored     FL's export settings$(if ($null -ne $snapRate) { ' and sample rate' }) match the snapshot again" }
    else { "NOT RESTORED FL's export settings differ from the snapshot; import $backup with FL closed" }
  }
  if (-not $restoreOk) { throw "FL's settings could not be put back; the snapshot is $backup." }
  if (-not $exited) { throw "FL did not finish within $TimeoutSec s. When it exits it may write its own export settings over the restored ones; the snapshot is $backup." }
  if ($p.ExitCode -ne 0) { throw "FL exited with code $($p.ExitCode)." }

  # 6. The result.
  $wav = Join-Path $work "$name.wav"
  if (-not (Test-Path -LiteralPath $wav -PathType Leaf)) { throw "FL wrote no $name.wav in $work." }
  New-Item -ItemType Directory -Path $outDir -Force | Out-Null
  $dest = Join-Path $outDir "$name.wav"
  Copy-Item -LiteralPath $wav -Destination $dest -Force
  "WAV          $dest"
  "Format       $(Get-WavFormat $dest)"
  Remove-Item -LiteralPath $work -Recurse -Force
}
exit $code
