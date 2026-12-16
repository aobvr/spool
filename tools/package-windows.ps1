<#
.SYNOPSIS
  Makes the Windows download of a release (docs/design/installer.md).

.DESCRIPTION
  ... -File tools\package-windows.ps1 [-BuildDir build\release]

  Copies the release installer, build\release\installer\SpoolInstaller_artefacts\Release\Spool Setup.exe (tools\build.cmd
  release first; it carries the Deck bundle of the same build), to dist\Spool-<version>-Windows-Setup.exe, runs it
  with --help to see that it starts, and prints its SHA-256. Nothing is signed, so SmartScreen asks the user once
  ("Windows protected your PC": More info, then Run anyway).

  Exit codes: 0 done, 3 refused (no installer, or a version that is not x.y.z), 4 failed.
#>
[CmdletBinding()]
param([string]$BuildDir)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build\release' }
$setup = Join-Path $BuildDir 'installer\SpoolInstaller_artefacts\Release\Spool Setup.exe'
if (-not (Test-Path -LiteralPath $setup -PathType Leaf)) {
  Write-Host "refused: no installer at $setup (build the release first: tools\build.cmd release)"
  exit 3
}
$version = (Get-Item -LiteralPath $setup).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$') {
  Write-Host "refused: the installer's version '$version' is not x.y.z"
  exit 3
}

$dist = Join-Path $repo 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$out = Join-Path $dist "Spool-$version-Windows-Setup.exe"
Copy-Item -LiteralPath $setup -Destination $out -Force

$run = Start-Process -FilePath $out -ArgumentList '--help' -Wait -PassThru -WindowStyle Hidden
if ($run.ExitCode -ne 0) {
  Write-Host "failed: $out --help exited with $($run.ExitCode)"
  exit 4
}
Write-Host $out
Write-Host ('sha256 ' + (Get-FileHash -LiteralPath $out -Algorithm SHA256).Hash.ToLowerInvariant())
