<#
.SYNOPSIS
  Installs Spool's VST3 bundles into the VST3 folder safely (DESIGN 12.4, rev-host H10; PLAN T1.11).

.DESCRIPTION
  Run it from the repository with the 64-bit Windows PowerShell or with pwsh. On this PC Windows
  PowerShell's execution policy is the default Restricted, so give it -ExecutionPolicy Bypass for
  this one run (nothing is changed): powershell -NoProfile -ExecutionPolicy Bypass -File ...

  ... -File tools\install.ps1 -Identity dev [-Preset dev] [-Plugin Deck,Probe] [-DryRun]
      Installs the development bundles of build\<preset> into C:\VST\VST3\Spool Dev.
  ... -File tools\install.ps1 -Identity release [-Preset release] -Version 0.1.0 [-DryRun]
      Archives the release bundles to releases\0.1.0, then installs that archive into
      C:\VST\VST3\Spool. -Version must be the version the build has (project(Spool VERSION ...)).
  ... -File tools\install.ps1 -Identity release -Rollback [-Version 0.1.0] [-DryRun]
      Reinstalls the previous archived release: the newest one older than the installed version,
      or the one -Version names.
  ... -File tools\install.ps1 -Identity dev -Remove -Plugin Probe [-DryRun]
      Removes installed bundles, with the same checks (the probe after a measurement session).

  -Preset   the build tree build\<preset>; defaults to the identity's name (dev, release).
  -Plugin   Deck, Host, ProbeInstrument, ProbeEffect, Probe (both), TestSynth, SlowLoadSynth,
            CrashSynth, LoopSampler, Fixtures (all four); comma-separated. Default: the main plugins
            the source tree declares (plugins\deck, plugins\host). The probe and the fixtures exist
            only for the dev identity.
  -DryRun   makes every check and lists every action without doing any.

  For tests, never needed for a real install:
  -BuildDir     a build tree other than build\<preset>, such as a lane's tree
  -Destination  a folder other than C:\VST\VST3\Spool Dev (dev) or C:\VST\VST3\Spool (release)
  -ReleasesDir  an archive folder other than releases\

  What it guarantees:
  - It refuses, changing nothing, while any process has an installed module that it would replace
    or remove loaded: FL Studio, Live or anything else. It reads every process's module list
    (Get-Process and its modules, junctions resolved), and each installed module must also open for
    writing, which fails while any process maps it, even one whose modules cannot be read.
  - A scanner never meets a half-copied bundle. Each bundle is copied beside its place as
    <name>.vst3.tmp-<id> (its module as <name>.vst3.part until every file is verified) and then
    renamed into place. An installed bundle is first moved aside as <name>.vst3.old-<id>, and
    deleted once every bundle is in. If a rename fails, the bundles already swapped are put back.
  - PDBs, .ilk, .exp and .lib files never go into the VST3 folder; they stay beside the build. A
    release archive keeps the PDBs in releases\<version>\symbols for crash dumps of that release.
  - A release archive is never overwritten: installing a version again needs the same bytes.
  - One run at a time works in a folder (a named mutex per destination and archive folder), and an
    installed bundle that is a junction or link is refused, never replaced or followed.

  Exit codes: 0 done (or a dry run that would go ahead), 1 PowerShell rejected the arguments,
  2 usage error, 3 refused (nothing was changed), 4 failed.
#>
[CmdletBinding()]
param(
  [string]$Identity,
  [string]$Preset,
  [string]$BuildDir,
  [string[]]$Plugin,
  [string]$Version,
  [switch]$Rollback,
  [switch]$Remove,
  [switch]$DryRun,
  [string]$Destination,
  [string]$ReleasesDir
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

$script:IsDryRun = [bool]$DryRun
$script:Cautions = 0
# One id for every temporary name of this run: <name>.vst3.tmp-<id>, <name>.vst3.old-<id>.
$script:RunId = [guid]::NewGuid().ToString('N').Substring(0, 12)
# The folders this run holds (Enter-InstallLock), released when it ends.
$script:Locks = New-Object System.Collections.Generic.List[System.Threading.Mutex]

# ------------------------------------------------------------------------------------------------
# Output

function Write-Info {
  param([string]$Label, [string]$Text)
  Write-Host ('  {0,-12} {1}' -f $Label, $Text)
}

# An action, printed before it is done; in a dry run, printed only.
function Write-Act {
  param([string]$Verb, [string]$Text)
  if ($script:IsDryRun) { Write-Host ('  would {0} {1}' -f $Verb, $Text) }
  else { Write-Host ('  {0,-12} {1}' -f $Verb, $Text) }
}

function Write-Caution {
  param([string]$Text)
  $script:Cautions++
  Write-Host "  WARNING: $Text"
}

# ------------------------------------------------------------------------------------------------
# Arguments

function Get-InstallIdentity {
  if (-not [Environment]::Is64BitProcess) {
    Stop-SpoolUsage 'this is 32-bit PowerShell, which cannot read the modules of 64-bit hosts; run the 64-bit powershell.exe'
  }
  if (-not $Identity) { Stop-SpoolUsage '-Identity dev or -Identity release is required' }
  $id = $Identity.ToLowerInvariant()
  if (-not (Test-SpoolIdentity $id)) { Stop-SpoolUsage "-Identity must be dev or release, not '$Identity'" }
  if ($Rollback -and $Remove) { Stop-SpoolUsage '-Rollback and -Remove cannot be used together' }
  if ($Preset -and $BuildDir) { Stop-SpoolUsage 'give -Preset or -BuildDir, not both' }
  if ($Version -and $Version -notmatch '^\d+\.\d+\.\d+$') { Stop-SpoolUsage "-Version must look like 0.1.0, not '$Version'" }
  if ($id -eq 'dev') {
    if ($Rollback) { Stop-SpoolUsage 'dev installs are not archived, so there is nothing to roll back to; -Rollback is for -Identity release' }
    if ($Version) { Stop-SpoolUsage '-Version is for -Identity release; a dev install takes the version the build has' }
    if ($ReleasesDir) { Stop-SpoolUsage '-ReleasesDir is for -Identity release' }
  }
  if ($Remove) {
    if (-not $Plugin) { Stop-SpoolUsage '-Remove needs -Plugin to say what to remove, for example -Plugin Probe' }
    if ($Version) { Stop-SpoolUsage '-Version does not apply to -Remove' }
    if ($Preset -or $BuildDir) { Stop-SpoolUsage '-Remove works on the installed bundles only; leave out -Preset and -BuildDir' }
    if ($ReleasesDir) { Stop-SpoolUsage '-ReleasesDir does not apply to -Remove' }
  } elseif ($Rollback) {
    if ($Preset -or $BuildDir) { Stop-SpoolUsage '-Rollback reinstalls an archived release and uses no build tree; leave out -Preset and -BuildDir' }
  } elseif ($id -eq 'release' -and -not $Version) {
    Stop-SpoolUsage '-Identity release needs -Version x.y.z, the version being released (it must be the version the build has)'
  }
  return $id
}

function Resolve-InstallDestination {
  param([string]$Id)
  if ($Destination) {
    $dest = ConvertTo-SpoolFullPath $Destination
  } else {
    $dest = $SpoolDefaultDestination[$Id]
    if (-not (Test-Path -LiteralPath $SpoolVst3Root -PathType Container)) {
      Stop-SpoolRefused "the VST3 folder $SpoolVst3Root does not exist on this PC, so there is nowhere to install"
    }
  }
  if ($Destination) {
    # An override must not be the other identity's folder, under either of its names.
    $other = if ($Id -eq 'dev') { 'release' } else { 'dev' }
    foreach ($otherDest in @($SpoolDefaultDestination[$other], (Join-Path $SpoolVst3SystemFolder (Split-Path -Leaf $SpoolDefaultDestination[$other])))) {
      if ((Test-SpoolSamePath -A $dest -B $otherDest) -eq $true) {
        Stop-SpoolRefused "$dest is the folder of the $other identity; the $Id identity lives in $($SpoolDefaultDestination[$Id])"
      }
    }
  }
  if (Test-Path -LiteralPath $dest -PathType Leaf) { Stop-SpoolRefused "the destination $dest is a file" }
  return $dest
}

# The archive folder: releases\ in the repository, outside every VST3 folder, so hosts never see
# two copies of a release (DESIGN 12.4).
function Resolve-ReleasesRoot {
  param([string]$Dest)
  $root = if ($ReleasesDir) { ConvertTo-SpoolFullPath $ReleasesDir } else { Join-Path $SpoolRepoRoot 'releases' }
  foreach ($folder in @($SpoolVst3Root, $SpoolVst3SystemFolder, $Dest)) {
    if ((Test-SpoolPathInside -Path $root -Root $folder) -or (Test-SpoolPathInside -Path $folder -Root $root)) {
      Stop-SpoolRefused "the archive folder $root overlaps $folder, where hosts would see a second copy of a release"
    }
  }
  return $root
}

# ------------------------------------------------------------------------------------------------
# What is at the destination

# Folders an earlier, interrupted run left beside this identity's bundles: <name>.vst3.tmp-<id> and
# <name>.vst3.old-<id>. Only names this script makes are matched.
function Get-Leftovers {
  param([string]$Dest, [string]$Id)
  if (-not (Test-Path -LiteralPath $Dest -PathType Container)) { return }
  $names = @($SpoolKinds | Where-Object { Test-SpoolKindHasIdentity -Kind $_ -Identity $Id } | ForEach-Object { Get-SpoolPluginName -Kind $_ -Identity $Id })
  foreach ($d in @(Get-ChildItem -LiteralPath $Dest -Directory -Force)) {
    foreach ($n in $names) {
      $prefix = "$n.vst3."
      if ($d.Name.Length -gt $prefix.Length -and $d.Name.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase) -and
          $d.Name.Substring($prefix.Length) -match '^(tmp|old)-[0-9a-f]+$') {
        $d.FullName
        break
      }
    }
  }
}

# Deletes a bundle folder that is no longer installed (an .old- or .tmp- folder). Its module is
# renamed first, so that if something still holds a file and the folder cannot go, no scanner finds
# a module under a *.vst3 name in it. A link is only unlinked: nothing behind it is touched.
# Returns whether the folder is gone.
function Remove-RetiredBundle {
  param([string]$Path)
  $contents = Join-Path $Path 'Contents'
  $binDir = Join-Path $contents 'x86_64-win'
  if (-not (Test-SpoolLink -Path $Path) -and -not (Test-SpoolLink -Path $contents) -and
      -not (Test-SpoolLink -Path $binDir) -and (Test-Path -LiteralPath $binDir -PathType Container)) {
    foreach ($f in @(Get-ChildItem -LiteralPath $binDir -File -Force | Where-Object { $_.Name -like '*.vst3' })) {
      $from = $f.FullName
      try { Invoke-SpoolRetry -Attempts 3 { [System.IO.File]::Move($from, "$from.old") } | Out-Null } catch { }
    }
  }
  return (Remove-SpoolDirectory -Path $Path)
}

# Refuses to touch an installed bundle that is a junction or link: replacing or removing it is the
# job of whoever made the link.
function Assert-NotLinked {
  param([string]$Path)
  if (Test-SpoolLink -Path $Path) {
    Stop-SpoolRefused "$Path is a junction or link, not a bundle this script installed; remove the link by hand first"
  }
}

# One run at a time per folder (Get-SpoolInstallLockName). Refuses if another run holds $Path.
function Enter-InstallLock {
  param([string]$Path)
  $mutex = New-Object System.Threading.Mutex($false, (Get-SpoolInstallLockName -Path $Path))
  $owned = $false
  try {
    $owned = $mutex.WaitOne(0)
  } catch {
    $x = $_.Exception
    while ($x -is [System.Management.Automation.MethodInvocationException] -and $null -ne $x.InnerException) { $x = $x.InnerException }
    if ($x -is [System.Threading.AbandonedMutexException]) { $owned = $true }   # its last holder died
    else { $mutex.Dispose(); throw }
  }
  if (-not $owned) {
    $mutex.Dispose()
    Stop-SpoolRefused "another install.ps1 run is working in $Path; wait for it to finish, then run this again"
  }
  $script:Locks.Add($mutex)
}

function Exit-InstallLocks {
  foreach ($m in $script:Locks) {
    try { $m.ReleaseMutex() } catch { }
    $m.Dispose()
  }
  $script:Locks.Clear()
}

function Remove-Leftovers {
  param([string[]]$Leftovers)
  foreach ($l in $Leftovers) {
    Write-Act 'delete' "$l (left by an interrupted run)"
    if ($script:IsDryRun) { continue }
    if (-not (Remove-RetiredBundle -Path $l)) {
      Write-Caution "could not delete $l; something still holds a file in it. Delete it once nothing uses it."
    }
  }
}

# Refuses unless no process holds any of $Binaries (installed modules about to be replaced or
# removed): no process's module list names one, and each opens for writing.
function Assert-NotInUse {
  param([string[]]$Binaries, [string]$What)
  $existing = @($Binaries | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) })
  if ($existing.Count -eq 0) {
    Write-Info 'in use' 'no installed copy to replace, so nothing can be holding one'
    return
  }
  $holders = @(Find-SpoolModuleHolders -Paths $existing)
  foreach ($h in @($holders | Where-Object { -not $_.Blocks })) {
    $where = if ($h.Module) { ": $($h.Module)" } else { '' }
    Write-Info 'note' "$($h.Process) (pid $($h.Id)) $($h.Reason)$where"
  }
  $lines = New-Object System.Collections.Generic.List[string]
  $blocking = @($holders | Where-Object { $_.Blocks })
  foreach ($h in $blocking) { $lines.Add("$($h.Process) (pid $($h.Id)) has $($h.Module) loaded") }
  foreach ($b in $existing) {
    # A file nobody was seen holding gets a few tries a quarter second apart, so a virus scan that
    # has it open for a moment is not taken for a host. A loaded module stays locked throughout.
    $tries = if (@($blocking | Where-Object { $_.Target -eq $b }).Count -gt 0) { 1 } else { 4 }
    $why = $null
    for ($t = 1; $t -le $tries; $t++) {
      $why = Get-SpoolFileLockReason -Path $b
      if (-not $why) { break }
      if ($t -lt $tries) { Start-Sleep -Milliseconds 250 }
    }
    if ($why) { $lines.Add("$b cannot be opened for writing: $why") }
  }
  if ($lines.Count -gt 0) {
    Stop-SpoolRefused ("cannot $What while an installed module is in use:`n    " + ($lines -join "`n    ") +
                       "`n  Close FL Studio and Ableton Live (or whatever holds it), then run this again. Nothing was changed.")
  }
  $s = if ($existing.Count -eq 1) { '' } else { 's' }
  Write-Info 'in use' "no: no process has the installed module$s loaded ($($existing.Count) checked)"
}

# ------------------------------------------------------------------------------------------------
# Installing

# One entry per bundle to install: its name, the folder to copy, where it goes, and its temporary
# names. Refuses if the place is taken by a file.
function New-InstallWork {
  param([object[]]$Bundles, [string]$Dest, [hashtable]$SourceOf)
  foreach ($b in $Bundles) {
    $final = Join-Path $Dest "$($b.Name).vst3"
    if (Test-Path -LiteralPath $final -PathType Leaf) { Stop-SpoolRefused "$final is a file, not a bundle folder; move it away by hand" }
    Assert-NotLinked -Path $final
    $files = @(Get-ChildItem -LiteralPath $b.Path -Recurse -File -Force | Where-Object { $SpoolBuildOnlyExtensions -notcontains $_.Extension.ToLowerInvariant() })
    $bytes = [int64]0
    foreach ($f in $files) { $bytes += $f.Length }
    [pscustomobject]@{
      Name     = $b.Name
      Version  = $b.Version
      Source   = $(if ($SourceOf -and $SourceOf.ContainsKey($b.Name)) { $SourceOf[$b.Name] } else { $b.Path })
      Final    = $final
      Binary   = Join-Path $final (Get-SpoolBinaryRelPath -Name $b.Name)
      Stage    = "$final.tmp-$($script:RunId)"
      Old      = $null
      Replaces = (Test-Path -LiteralPath $final -PathType Container)
      Summary  = "$($files.Count) files, $(Format-SpoolSize $bytes)"
      Manifest = $null
    }
  }
}

# Puts back one swapped bundle: the new copy goes back to its temporary name and is deleted, and the
# copy that was installed before returns to its place.
function Undo-Swap {
  param($Work)
  try {
    Move-SpoolDirectory -From $Work.Final -To $Work.Stage
    if ($Work.Old) { Move-SpoolDirectory -From $Work.Old -To $Work.Final }
    [void](Remove-SpoolDirectory -Path $Work.Stage)
    Write-Host "  put back     $($Work.Final)"
  } catch {
    $where = if ($Work.Old -and (Test-Path -LiteralPath $Work.Old)) { " The copy installed before is in $($Work.Old); rename it to $(Split-Path -Leaf $Work.Final) by hand." } else { '' }
    Write-Caution "could not put back $($Work.Final): $(Get-SpoolErrorClause $_).$where"
  }
}

# Installs every bundle of $Work into $Dest: each is copied beside its place and verified, then the
# installed copy (if any) is moved aside and the new one renamed into place; when all are in, the
# old copies are deleted and the installed bundles checked against their sources once more. If a
# rename fails, the bundles already swapped are put back and the copies deleted.
function Install-BundleSet {
  param([object[]]$Work, [string]$Dest)
  if (-not (Test-Path -LiteralPath $Dest -PathType Container)) {
    Write-Act 'create' $Dest
    if (-not $script:IsDryRun) { [void][System.IO.Directory]::CreateDirectory($Dest) }
  }

  # 1. Copy each bundle beside its place, the module under a .part name until every file is verified.
  $staged = New-Object System.Collections.Generic.List[psobject]
  try {
    foreach ($w in $Work) {
      Write-Act 'copy' "$($w.Source) -> $($w.Stage) ($($w.Summary)), then verify every file"
      if ($script:IsDryRun) { continue }
      $staged.Add($w)
      $w.Manifest = @(Copy-SpoolTree -From $w.Source -To $w.Stage -ExcludeExtensions $SpoolBuildOnlyExtensions `
                                     -PartialFile (Get-SpoolBinaryRelPath -Name $w.Name))
    }
  } catch {
    $failure = Get-SpoolErrorClause $_
    foreach ($w in $staged) { [void](Remove-SpoolDirectory -Path $w.Stage) }
    throw "copying into $Dest failed: $failure. Nothing was installed and the copies were deleted."
  }

  # 2. Swap each into place.
  $swapped = New-Object System.Collections.Generic.List[psobject]
  try {
    foreach ($w in $Work) {
      if ($w.Replaces) {
        $w.Old = "$($w.Final).old-$($script:RunId)"
        Write-Act 'move aside' "$($w.Final) -> $(Split-Path -Leaf $w.Old)"
        if (-not $script:IsDryRun) { Move-SpoolDirectory -From $w.Final -To $w.Old }
      }
      Write-Act 'rename' "$(Split-Path -Leaf $w.Stage) -> $(Split-Path -Leaf $w.Final)"
      if ($script:IsDryRun) { continue }
      try {
        Move-SpoolDirectory -From $w.Stage -To $w.Final
      } catch {
        $renameError = $_
        if ($w.Old) {
          try { Move-SpoolDirectory -From $w.Old -To $w.Final; $w.Old = $null }
          catch { Write-Caution "could not put back $($w.Final): $(Get-SpoolErrorClause $_). The copy installed before is in $($w.Old); rename it to $(Split-Path -Leaf $w.Final) by hand." }
        }
        throw $renameError
      }
      $swapped.Add($w)
    }
  } catch {
    $failure = Get-SpoolErrorClause $_
    $cautionsBefore = $script:Cautions
    for ($i = $swapped.Count - 1; $i -ge 0; $i--) { Undo-Swap -Work $swapped[$i] }
    foreach ($w in $Work) { if (Test-Path -LiteralPath $w.Stage) { [void](Remove-SpoolDirectory -Path $w.Stage) } }
    $state = if ($script:Cautions -gt $cautionsBefore) { 'Not everything could be put back: see the WARNING lines above.' }
             else { 'Every bundle is as it was before this run.' }
    throw "a rename in $Dest failed: $failure (a window or a program may have a file in that folder open). $state"
  }

  # 3. Delete the copies that were installed before.
  foreach ($w in @($Work | Where-Object { $_.Old })) {
    Write-Act 'delete' "$(Split-Path -Leaf $w.Old) (the copy installed before)"
    if ($script:IsDryRun) { continue }
    if (-not (Remove-RetiredBundle -Path $w.Old)) {
      Write-Caution "could not delete $($w.Old); something holds a file in it. Its module was renamed, so no scanner registers it; delete the folder once nothing uses it."
    }
  }

  # 4. Check the installed bundles against what was copied.
  if ($script:IsDryRun) { return }
  foreach ($w in $Work) {
    $diff = @(Compare-SpoolManifest -Expected $w.Manifest -Actual @(Get-SpoolTreeManifest -Path $w.Final))
    if ($diff.Count -gt 0) { throw "the installed $($w.Final) differs from $($w.Source): $($diff -join '; ')" }
  }
  Write-Info 'verified' "the installed bundle$(if (@($Work).Count -gt 1) { 's match' } else { ' matches' }) the source byte for byte"
}

function Write-Installed {
  param([object[]]$Work, [string]$Dest, [string]$Id, [string[]]$SymbolsNote)
  if ($script:IsDryRun) {
    Write-Host "DRY RUN: every check passed and the actions above would be done; nothing was changed."
    return
  }
  Write-Host "Installed into ${Dest}:"
  foreach ($w in $Work) {
    $hash = (Get-FileHash -LiteralPath $w.Binary -Algorithm SHA256).Hash
    Write-Host "  $($w.Name) $($w.Version)   module SHA-256 $hash"
  }
  foreach ($line in $SymbolsNote) { Write-Host $line }
  if (-not $Destination) {
    $names = (@($Work | ForEach-Object { '"' + $_.Name + '"' }) -join ' and ')
    Write-Host "Next, in FL Studio: Options > Manage plugins > Find installed plugins (Verify plugins ticked), then star $names (PLAN 2.4)."
  }
  if ($script:Cautions -gt 0) { Write-Host "Done, with $($script:Cautions) warning(s) above." }
}

# ------------------------------------------------------------------------------------------------
# Release archives: releases\<version>\ holds the bundles as installed, symbols\ with their PDBs,
# and release.json with the source commit and the size and SHA-256 of every file.

function Get-ArchiveVersions {
  param([string]$Root)
  if (-not (Test-Path -LiteralPath $Root -PathType Container)) { return }
  Get-ChildItem -LiteralPath $Root -Directory -Force |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'release.json') -PathType Leaf) } |
    ForEach-Object { [version]$_.Name } | Sort-Object
}

# Reads releases\<version> and checks that every file is as release.json recorded it. Refuses if the
# archive was changed or is not one this script wrote.
function Get-Archive {
  param([string]$Root, [string]$Version)
  $dir = Join-Path $Root $Version
  $recordPath = Join-Path $dir 'release.json'
  if (-not (Test-Path -LiteralPath $recordPath -PathType Leaf)) {
    Stop-SpoolRefused "$dir has no release.json, so it is not an archive this script wrote"
  }
  try { $record = [System.IO.File]::ReadAllText($recordPath) | ConvertFrom-Json }
  catch { Stop-SpoolRefused "cannot read ${recordPath}: $(Get-SpoolErrorText $_)" }
  if ($record.version -ne $Version -or $record.identity -ne 'release') {
    Stop-SpoolRefused "$recordPath describes '$($record.identity)' version '$($record.version)', not release $Version"
  }
  $expected = @($record.files | ForEach-Object { [pscustomobject]@{ Path = [string]$_.path; Size = [int64]$_.size; Sha256 = [string]$_.sha256 } })
  $actual = @(Get-SpoolTreeManifest -Path $dir | Where-Object { $_.Path -ne 'release.json' })
  $diff = @(Compare-SpoolManifest -Expected $expected -Actual $actual)
  if ($diff.Count -gt 0) {
    Stop-SpoolRefused ("the archive $dir is not as it was written (" + ($diff -join '; ') + "); it cannot be trusted for an install")
  }
  return [pscustomobject]@{ Dir = $dir; Version = $Version; Record = $record; Names = @($record.bundles | ForEach-Object { [string]$_.name }) }
}

function Get-GitState {
  param([string]$SourceDir)
  $state = [pscustomobject]@{ Commit = $null; UncommittedChanges = $null }
  if (-not $SourceDir -or -not (Test-Path -LiteralPath (Join-Path $SourceDir '.git'))) { return $state }
  if (-not (Get-Command git -ErrorAction SilentlyContinue)) { return $state }
  $ErrorActionPreference = 'Continue'
  try {
    $commit = @(& git -C $SourceDir rev-parse HEAD 2>$null)
    if ($LASTEXITCODE -eq 0 -and $commit.Count -gt 0) { $state.Commit = ([string]$commit[0]).Trim() }
    $changes = @(& git -C $SourceDir status --porcelain --untracked-files=no 2>$null)
    if ($LASTEXITCODE -eq 0) { $state.UncommittedChanges = $changes.Count }
  } catch { }
  return $state
}

# Writes releases\<version> from the build's bundles: copied to <version>.tmp-<id>, recorded,
# checked, then renamed, so the archive folder never holds a partial archive.
function New-Archive {
  param([string]$Root, [string]$Version, [object[]]$Bundles, $Info)
  $dir = Join-Path $Root $Version
  $tmp = Join-Path $Root "$Version.tmp-$($script:RunId)"
  [void][System.IO.Directory]::CreateDirectory($Root)
  try {
    [void][System.IO.Directory]::CreateDirectory($tmp)
    foreach ($b in $Bundles) {
      [void](Copy-SpoolTree -From $b.Path -To (Join-Path $tmp "$($b.Name).vst3") -ExcludeExtensions $SpoolBuildOnlyExtensions)
      foreach ($s in $b.Symbols) {
        [void][System.IO.Directory]::CreateDirectory((Join-Path $tmp 'symbols'))
        [System.IO.File]::Copy($s, (Join-Path $tmp ('symbols\' + (Split-Path -Leaf $s))), $false)
      }
    }
    $git = Get-GitState -SourceDir $Info.SourceDir
    $files = @(Get-SpoolTreeManifest -Path $tmp)
    $record = [ordered]@{
      version  = $Version
      identity = 'release'
      archived = (Get-Date).ToString('yyyy-MM-ddTHH:mm:sszzz')
      build    = [ordered]@{ dir = $Info.BuildDir; type = $Info.BuildType }
      source   = [ordered]@{ dir = $Info.SourceDir; commit = $git.Commit; uncommittedChanges = $git.UncommittedChanges }
      bundles  = @($Bundles | ForEach-Object { [ordered]@{ kind = $_.Kind; name = $_.Name; version = $_.Version; cid = $_.Cid } })
      files    = @($files | ForEach-Object { [ordered]@{ path = $_.Path; size = $_.Size; sha256 = $_.Sha256 } })
    }
    [System.IO.File]::WriteAllText((Join-Path $tmp 'release.json'), ($record | ConvertTo-Json -Depth 6), (New-Object System.Text.UTF8Encoding $false))
    Move-SpoolDirectory -From $tmp -To $dir
  } catch {
    $failure = Get-SpoolErrorClause $_
    [void](Remove-SpoolDirectory -Path $tmp)
    throw "writing the archive $dir failed: $failure. Nothing was installed."
  }
  return (Get-Archive -Root $Root -Version $Version)
}

# Archive leftovers of an interrupted run: releases\<version>.tmp-<id>.
function Get-ArchiveLeftovers {
  param([string]$Root)
  if (-not (Test-Path -LiteralPath $Root -PathType Container)) { return }
  Get-ChildItem -LiteralPath $Root -Directory -Force | Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.tmp-[0-9a-f]+$' } | ForEach-Object { $_.FullName }
}

# ------------------------------------------------------------------------------------------------
# The three operations

function Invoke-InstallFromBuild {
  param([string]$Id, [string]$Dest)
  $tree = if ($BuildDir) { ConvertTo-SpoolFullPath $BuildDir } else { Get-SpoolPresetBuildDir -Preset $(if ($Preset) { $Preset } else { $Id }) }
  $info = Get-SpoolBuildInfo -BuildDir $tree
  if ($info.Identity -ne $Id) {
    Stop-SpoolRefused "$($info.BuildDir) builds the $($info.Identity) identity, not $Id; use -Identity $($info.Identity), or the $Id preset's tree"
  }
  if ($Id -eq 'release') {
    if ($info.BuildType -ne 'Release') {
      Stop-SpoolRefused "$($info.BuildDir) is a $($info.BuildType) build; a release is installed only from a Release build (the release preset)"
    }
    if ($info.Version -ne $Version) {
      Stop-SpoolRefused "$($info.BuildDir) builds version $($info.Version), not $Version; set project(Spool VERSION $Version) in CMakeLists.txt and rebuild, or install -Version $($info.Version)"
    }
  }
  $kinds = @(Resolve-SpoolPluginSelection -Plugin $Plugin -Identity $Id -SourceDir $info.SourceDir)
  $bundles = @(Find-SpoolBundles -BuildDir $info.BuildDir -Identity $Id -Kinds $kinds)
  if ($Id -eq 'release') {
    foreach ($b in $bundles) {
      if ($b.Version -ne $Version) { Stop-SpoolRefused "$($b.Path) says version $($b.Version), not $Version; rebuild it" }
    }
  }

  $mode = if ($script:IsDryRun) { 'DRY RUN of a' } else { 'Spool' }
  Write-Host "$mode $Id install from $($info.BuildDir) ($($info.BuildType), version $($info.Version))"
  Write-Info 'destination' $Dest
  foreach ($b in $bundles) {
    Write-Info 'bundle' ("{0} {1}, built {2:yyyy-MM-dd HH:mm}, class ID {3}, module {4}" -f $b.Name, $b.Version, $b.Built, $b.Cid, (Format-SpoolSize $b.Size))
  }

  $sourceOf = @{}
  $archive = $null
  $archiveNew = $false
  $releasesRoot = $null
  if ($Id -eq 'release') {
    $releasesRoot = Resolve-ReleasesRoot -Dest $Dest
    Enter-InstallLock -Path $releasesRoot
    $archiveDir = Join-Path $releasesRoot $Version
    if (Test-Path -LiteralPath $archiveDir) {
      $archive = Get-Archive -Root $releasesRoot -Version $Version
      $diff = New-Object System.Collections.Generic.List[string]
      $wanted = @($bundles | ForEach-Object { $_.Name })
      foreach ($n in $archive.Names) { if ($wanted -notcontains $n) { $diff.Add("the archive also holds $n") } }
      foreach ($b in $bundles) {
        $inArchive = Join-Path $archiveDir "$($b.Name).vst3"
        if ($archive.Names -notcontains $b.Name -or -not (Test-Path -LiteralPath $inArchive -PathType Container)) { $diff.Add("the archive has no $($b.Name)"); continue }
        foreach ($d in @(Compare-SpoolManifest -Expected @(Get-SpoolTreeManifest -Path $b.Path -ExcludeExtensions $SpoolBuildOnlyExtensions) -Actual @(Get-SpoolTreeManifest -Path $inArchive))) {
          $diff.Add("$($b.Name).vst3: $d")
        }
      }
      if ($diff.Count -gt 0) {
        Stop-SpoolRefused ("$archiveDir already holds a different build of $Version (" + ($diff -join '; ') + "). A released version is never overwritten: " +
                           "raise project(Spool VERSION ...) in CMakeLists.txt and rebuild. If $Version was never installed and should be replaced, delete $archiveDir by hand first.")
      }
      Write-Info 'archive' "$archiveDir already holds this build (every file verified); it is used as it is"
    } else {
      $archiveNew = $true
    }
    foreach ($b in $bundles) { $sourceOf[$b.Name] = Join-Path $archiveDir "$($b.Name).vst3" }
  } else {
    foreach ($b in $bundles) { Write-Info 'symbols' "$(if ($b.Symbols) { $b.Symbols[0] } else { 'no PDB beside the bundle' }) (stays beside the build)" }
  }

  $work = @(New-InstallWork -Bundles $bundles -Dest $Dest -SourceOf $sourceOf)
  $leftovers = @(Get-Leftovers -Dest $Dest -Id $Id)
  $archiveLeftovers = @(if ($releasesRoot) { Get-ArchiveLeftovers -Root $releasesRoot })
  Assert-NotInUse -Binaries @($work | Where-Object { $_.Replaces } | ForEach-Object { $_.Binary }) -What 'install'

  # Every check has passed; from here on things change (or, in a dry run, are listed).
  Remove-Leftovers -Leftovers (@($leftovers) + @($archiveLeftovers))
  $symbolsNote = @()
  if ($Id -eq 'release') {
    $pdbs = @($bundles | ForEach-Object { $_.Symbols } | Where-Object { $_ })
    if ($archiveNew) {
      $what = (@($bundles | ForEach-Object { "$($_.Name).vst3" }) -join ', ')
      $symbolsText = if ($pdbs.Count -gt 0) { ", symbols\ with $($pdbs.Count) PDB$(if ($pdbs.Count -gt 1) { 's' })" } else { '' }
      Write-Act 'archive' "$what$symbolsText and release.json -> $archiveDir, then verify every file"
      if (-not $script:IsDryRun) { $archive = New-Archive -Root $releasesRoot -Version $Version -Bundles $bundles -Info $info }
    }
    $symbolsText = if (Test-Path -LiteralPath (Join-Path $archiveDir 'symbols')) { ', symbols\ with the PDBs for crash dumps' } else { ' (the build made no PDB to keep)' }
    $symbolsNote = @("Archived in ${archiveDir}: the bundles as installed and release.json$symbolsText.",
                     "To go back to the release before it: install.ps1 -Identity release -Rollback")
  } else {
    $pdbs = @($bundles | ForEach-Object { $_.Symbols } | Where-Object { $_ })
    $symbolsNote = @(if ($pdbs.Count -gt 0) { "Symbols stay beside the build: " + ($pdbs -join '; ') } else { 'The build made no PDB beside the bundles.' })
  }
  Install-BundleSet -Work $work -Dest $Dest
  Write-Installed -Work $work -Dest $Dest -Id $Id -SymbolsNote $symbolsNote
}

function Invoke-Rollback {
  param([string]$Dest)
  $root = Resolve-ReleasesRoot -Dest $Dest
  Enter-InstallLock -Path $root
  $selected = if ($Plugin) { @(Resolve-SpoolPluginSelection -Plugin $Plugin -Identity 'release') } else { $null }
  $releaseKinds = @($SpoolKinds | Where-Object { Test-SpoolKindHasIdentity -Kind $_ -Identity 'release' })

  $installed = @(foreach ($k in $releaseKinds) {
    $p = Join-Path $Dest "$(Get-SpoolPluginName -Kind $k -Identity 'release').vst3"
    if (-not (Test-Path -LiteralPath $p -PathType Container)) { continue }
    try {
      $b = Read-SpoolBundle -Path $p -Kind $k -Identity 'release'
      [pscustomobject]@{ Kind = $k.Kind; Name = $b.Name; Version = $b.Version; Problem = $null }
    } catch {
      [pscustomobject]@{ Kind = $k.Kind; Name = (Get-SpoolPluginName -Kind $k -Identity 'release'); Version = $null; Problem = (Get-SpoolErrorClause $_) }
    }
  })
  $versions = @(Get-ArchiveVersions -Root $root)
  $archivedText = if ($versions.Count -gt 0) { ($versions | ForEach-Object { $_.ToString() }) -join ', ' } else { 'none' }
  if ($versions.Count -eq 0) { Stop-SpoolRefused "there is no archived release in $root to roll back to" }

  if ($Version) {
    if (@($versions | Where-Object { $_.ToString() -eq $Version }).Count -eq 0) {
      Stop-SpoolRefused "$Version is not an archived release in $root (archived: $archivedText)"
    }
    $target = $Version
  } else {
    if ($installed.Count -eq 0) {
      Stop-SpoolRefused "no release is installed in $Dest, so there is nothing to roll back from; name an archived release with -Version (archived: $archivedText)"
    }
    $bad = @($installed | Where-Object { $_.Problem })
    if ($bad.Count -gt 0) {
      Stop-SpoolRefused ("cannot tell which release is installed (" + (@($bad | ForEach-Object { $_.Problem }) -join '; ') + "); name the release to reinstall with -Version")
    }
    $current = @($installed | ForEach-Object { $_.Version } | Sort-Object -Unique)
    if ($current.Count -gt 1) {
      Stop-SpoolRefused ("the installed bundles have different versions (" + (@($installed | ForEach-Object { "$($_.Name) $($_.Version)" }) -join ', ') + "); name the release to reinstall with -Version")
    }
    $older = @($versions | Where-Object { $_ -lt [version]$current[0] })
    if ($older.Count -eq 0) { Stop-SpoolRefused "no archived release is older than the installed $($current[0]) (archived: $archivedText)" }
    $target = $older[$older.Count - 1].ToString()
  }

  $archive = Get-Archive -Root $root -Version $target
  $kinds = @($releaseKinds | Where-Object { $archive.Names -contains (Get-SpoolPluginName -Kind $_ -Identity 'release') })
  if ($selected) {
    foreach ($k in $selected) {
      if (@($kinds | Where-Object { $_.Kind -eq $k.Kind }).Count -eq 0) { Stop-SpoolRefused "the $target archive has no $($k.Kind)" }
    }
    $kinds = @($kinds | Where-Object { $selected.Kind -contains $_.Kind })
  }
  $bundles = @(foreach ($k in $kinds) {
    $b = Read-SpoolBundle -Path (Join-Path $archive.Dir "$(Get-SpoolPluginName -Kind $k -Identity 'release').vst3") -Kind $k -Identity 'release'
    if ($b.Version -ne $target) { Stop-SpoolRefused "$($b.Path) says version $($b.Version), not $target" }
    $b
  })

  $mode = if ($script:IsDryRun) { 'DRY RUN of a' } else { 'Spool' }
  Write-Host "$mode rollback of the release install to $target from $($archive.Dir)"
  Write-Info 'destination' $Dest
  $now = if ($installed.Count -gt 0) { (@($installed | ForEach-Object { "$($_.Name) $(if ($_.Version) { $_.Version } else { '(unreadable)' })" }) -join ', ') } else { 'nothing' }
  Write-Info 'installed' $now
  foreach ($b in $bundles) { Write-Info 'bundle' "$($b.Name) $($b.Version), class ID $($b.Cid)" }

  $work = @(New-InstallWork -Bundles $bundles -Dest $Dest -SourceOf @{})
  $leftovers = @(Get-Leftovers -Dest $Dest -Id 'release')
  Assert-NotInUse -Binaries @($work | Where-Object { $_.Replaces } | ForEach-Object { $_.Binary }) -What 'roll back'

  Remove-Leftovers -Leftovers $leftovers
  Install-BundleSet -Work $work -Dest $Dest
  $notes = @($installed | Where-Object { @($bundles | ForEach-Object { $_.Name }) -notcontains $_.Name } |
             ForEach-Object { "  note: $($_.Name) $($_.Version) stays installed; the $target archive has no $($_.Kind)" })
  Write-Installed -Work $work -Dest $Dest -Id 'release' -SymbolsNote $notes
}

function Invoke-Remove {
  param([string]$Id, [string]$Dest)
  $kinds = @(Resolve-SpoolPluginSelection -Plugin $Plugin -Identity $Id)
  $mode = if ($script:IsDryRun) { 'DRY RUN of a' } else { 'Spool' }
  Write-Host "$mode $Id removal from $Dest"
  $targets = @(foreach ($k in $kinds) {
    $name = Get-SpoolPluginName -Kind $k -Identity $Id
    $final = Join-Path $Dest "$name.vst3"
    if (Test-Path -LiteralPath $final -PathType Leaf) { Stop-SpoolRefused "$final is a file, not a bundle folder; move it away by hand" }
    Assert-NotLinked -Path $final
    if (Test-Path -LiteralPath $final -PathType Container) {
      [pscustomobject]@{ Name = $name; Final = $final; Binary = Join-Path $final (Get-SpoolBinaryRelPath -Name $name); Old = "$final.old-$($script:RunId)" }
    } else {
      Write-Info 'not there' "$name.vst3"
    }
  })
  $leftovers = @(Get-Leftovers -Dest $Dest -Id $Id)
  if ($targets.Count -eq 0 -and $leftovers.Count -eq 0) {
    Write-Host "Nothing to remove: none of the chosen bundles is installed in $Dest."
    return
  }
  Assert-NotInUse -Binaries @($targets | ForEach-Object { $_.Binary }) -What 'remove'

  Remove-Leftovers -Leftovers $leftovers
  foreach ($t in $targets) {
    Write-Act 'move aside' "$($t.Final) -> $(Split-Path -Leaf $t.Old)"
    if (-not $script:IsDryRun) { Move-SpoolDirectory -From $t.Final -To $t.Old }
    Write-Act 'delete' (Split-Path -Leaf $t.Old)
    if (-not $script:IsDryRun -and -not (Remove-RetiredBundle -Path $t.Old)) {
      Write-Caution "could not delete $($t.Old); something holds a file in it. Its module was renamed, so no scanner registers it; delete the folder once nothing uses it."
    }
  }
  if ($script:IsDryRun) {
    Write-Host "DRY RUN: every check passed and the actions above would be done; nothing was changed."
    return
  }
  Write-Host ("Removed from ${Dest}: " + (@($targets | ForEach-Object { $_.Name }) -join ', '))
  if (-not $Destination -and $targets.Count -gt 0) {
    Write-Host "Next, in FL Studio: Options > Manage plugins > Find installed plugins, so FL forgets them."
  }
}

function Invoke-Main {
  $id = Get-InstallIdentity
  $dest = Resolve-InstallDestination -Id $id
  try {
    Enter-InstallLock -Path $dest
    if ($Remove) { Invoke-Remove -Id $id -Dest $dest }
    elseif ($Rollback) { Invoke-Rollback -Dest $dest }
    else { Invoke-InstallFromBuild -Id $id -Dest $dest }
  } finally {
    Exit-InstallLocks
  }
}

exit (Invoke-SpoolMain { Invoke-Main })
