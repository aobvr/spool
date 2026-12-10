<#
  tools\common.ps1 - helpers shared by the tools\*.ps1 scripts (DESIGN 12.3, 12.4; PLAN 2.3, T1.11).

  Dot-source it from a script:     . (Join-Path $PSScriptRoot 'common.ps1')

  Written for Windows PowerShell 5.1 (powershell.exe), 64-bit; it also runs in PowerShell 7. Keep it
  ASCII: Windows PowerShell reads a file without a byte order mark in the ANSI code page. Nothing
  here needs elevation, and nothing here changes anything unless its name says so (Copy, Move,
  Remove).

  Errors and exit codes
    Stop-SpoolRefused              throws a refusal: a safety check said no
    Stop-SpoolUsage                throws a usage error: bad or conflicting arguments
    Invoke-SpoolMain               runs a script body; returns 0 done, 2 usage, 3 refused, 4 failed
    Get-SpoolErrorText             the innermost message of an error record or exception
    Get-SpoolErrorClause           the same without its final full stop, for mid-sentence use

  Paths
    ConvertTo-SpoolFullPath        a full path, relative paths taken from PowerShell's location
    Get-SpoolFinalPath             the path with junctions and links resolved (or $null)
    Test-SpoolSamePath             whether two paths name the same file or folder
    Test-SpoolPathInside           whether a path is a folder or inside it (by name)

  Plugins, identities and bundles
    $SpoolKinds                    the plugin kinds of cmake\SpoolPlugin.cmake, names and codes
    Get-SpoolKind                  one kind by name, or all of them
    Get-SpoolPluginName            the product (= bundle) name: "Spool Deck (dev)", "Spool Deck"
    Get-SpoolPluginCode            the four-letter plugin code of a kind and identity
    Get-SpoolBinaryRelPath         Contents\x86_64-win\<name>.vst3, the module inside a bundle
    Resolve-SpoolPluginSelection   -Plugin values (kind names, Probe, Fixtures) to kinds
    Get-SpoolBuildInfo             identity, source tree, build type and version of a build tree
    Find-SpoolBundleDirs           every <build>\**\VST3\*.vst3 folder of one build tree
    Find-SpoolBundles              a tree's bundles for the chosen kinds; refuses if it finds more
                                   or fewer than expected (PLAN 2.3) and checks each one
    Get-SpoolBundle                one checked bundle for -Preset and -Plugin (pluginval.ps1 etc.)
    Read-SpoolBundle               checks one bundle against its kind and identity
    Get-SpoolPeMachine             the machine field of a PE image (0x8664 for x64)

  Processes and locks
    Find-SpoolModuleHolders        which processes have given module files loaded (Get-Process and
                                   each process's modules, junctions resolved)
    Get-SpoolFileLockReason        why a file cannot be opened for writing, or $null if it can
    Get-SpoolInstallLockName       the mutex that keeps two install.ps1 runs out of one folder

  Files
    Invoke-SpoolRetry              runs an action again while it fails with a sharing violation
    Get-SpoolTreeManifest          relative path, size and SHA-256 of every file under a folder
    Compare-SpoolManifest          the differences between two manifests
    Copy-SpoolTree                 copies a folder to a new folder and verifies every byte
    Move-SpoolDirectory            renames a folder (same volume, so atomic), retrying briefly
    Test-SpoolLink                 whether a path is a junction or link
    Get-SpoolFilesNoLinks          every file under a folder, links not followed
    Remove-SpoolDirectory          deletes a folder, links not followed; returns whether it is gone
    Format-SpoolSize               "14.5 MB"
#>

$SpoolToolsDir = $PSScriptRoot
$SpoolRepoRoot = Split-Path -Parent $PSScriptRoot

# ------------------------------------------------------------------------------------------------
# Errors

function Stop-SpoolRefused {
  param([Parameter(Mandatory = $true)][string]$Message)
  $e = New-Object System.InvalidOperationException $Message
  $e.Data['SpoolKind'] = 'refused'
  throw $e
}

function Stop-SpoolUsage {
  param([Parameter(Mandatory = $true)][string]$Message)
  $e = New-Object System.ArgumentException $Message
  $e.Data['SpoolKind'] = 'usage'
  throw $e
}

# The innermost message of an error record or exception: PowerShell wraps .NET errors in
# MethodInvocationException, whose own message repeats the call.
function Get-SpoolErrorText {
  param($ErrorObject)
  $x = $ErrorObject
  if ($x -is [System.Management.Automation.ErrorRecord]) { $x = $x.Exception }
  while ($x -is [System.Management.Automation.MethodInvocationException] -and $null -ne $x.InnerException) { $x = $x.InnerException }
  return ([string]$x.Message).TrimEnd()
}

# The same, without a final full stop, to go in the middle of a sentence.
function Get-SpoolErrorClause {
  param($ErrorObject)
  return (Get-SpoolErrorText $ErrorObject).TrimEnd('.')
}

# Runs $Body and turns what it throws into an exit code: 0 done, 2 usage error, 3 refused, 4 failed.
# Anything the body writes to the output stream goes to the console, never into the exit code.
function Invoke-SpoolMain {
  param([Parameter(Mandatory = $true)][scriptblock]$Body)
  try {
    & $Body | Out-Host
    return 0
  } catch {
    $record = $_   # inside the switch below, $_ is the switch value
    $e = $record.Exception
    $kind = $null
    for ($x = $e; $null -ne $x; $x = $x.InnerException) {
      if ($x.Data.Contains('SpoolKind')) { $kind = $x.Data['SpoolKind']; $e = $x; break }
    }
    if ($kind -eq 'usage') { Write-Host "USAGE ERROR: $($e.Message)"; return 2 }
    if ($kind -eq 'refused') { Write-Host "REFUSED: $($e.Message)"; return 3 }
    Write-Host "FAILED: $(Get-SpoolErrorText $record)"
    if ($record.InvocationInfo) { Write-Host "  $($record.InvocationInfo.PositionMessage -replace "`r?`n", "`n  ")" }
    return 4
  }
}

# ------------------------------------------------------------------------------------------------
# Paths

# A full path, relative paths taken from PowerShell's current location (not the process's).
function ConvertTo-SpoolFullPath {
  param([Parameter(Mandatory = $true)][string]$Path)
  $p = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
  $p = [System.IO.Path]::GetFullPath($p)
  if ($p.Length -gt 3) { $p = $p.TrimEnd('\') }
  return $p
}

# The path with every junction, symbolic link and mount point resolved, or $null if it cannot be
# opened. A module loaded through C:\Program Files\Common Files\VST3 (a junction to C:\VST\VST3 on
# this PC) reports the junction path, so paths are compared after this.
function Get-SpoolFinalPath {
  param([Parameter(Mandatory = $true)][string]$Path)
  if (-not ('SpoolTools.NativePath' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;
namespace SpoolTools {
  public static class NativePath {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr security,
                                             uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern uint GetFinalPathNameByHandleW(SafeFileHandle handle, StringBuilder path, uint size, uint flags);

    public static string Final(string path) {
      // No access rights, share read + write + delete, open existing, backup semantics (folders too).
      using (SafeFileHandle h = CreateFileW(path, 0, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero)) {
        if (h.IsInvalid) return null;
        StringBuilder sb = new StringBuilder(520);
        uint n = GetFinalPathNameByHandleW(h, sb, (uint)sb.Capacity, 0);
        if (n >= sb.Capacity) { sb = new StringBuilder((int)n + 1); n = GetFinalPathNameByHandleW(h, sb, (uint)sb.Capacity, 0); }
        if (n == 0 || n >= sb.Capacity) return null;
        string s = sb.ToString();
        if (s.StartsWith(@"\\?\UNC\")) return @"\\" + s.Substring(8);
        if (s.StartsWith(@"\\?\")) return s.Substring(4);
        return s;
      }
    }
  }
}
'@
  }
  return [SpoolTools.NativePath]::Final($Path)
}

# $true if A and B name the same file or folder, $false if not, $null if it cannot be told (one of
# them cannot be opened). Equal strings are the same without opening anything. $Cache maps paths to
# their final paths between calls.
function Test-SpoolSamePath {
  param([Parameter(Mandatory = $true)][string]$A, [Parameter(Mandatory = $true)][string]$B, [hashtable]$Cache = @{})
  if ([string]::Equals($A, $B, [System.StringComparison]::OrdinalIgnoreCase)) { return $true }
  foreach ($p in @($A, $B)) {
    if (-not $Cache.ContainsKey($p)) { $Cache[$p] = Get-SpoolFinalPath -Path $p }
  }
  $fa = $Cache[$A]; $fb = $Cache[$B]
  if ($null -eq $fa -or $null -eq $fb) { return $null }
  return [string]::Equals($fa, $fb, [System.StringComparison]::OrdinalIgnoreCase)
}

# Whether $Path is $Root or lies inside it, compared by name (full paths, case ignored).
function Test-SpoolPathInside {
  param([Parameter(Mandatory = $true)][string]$Path, [Parameter(Mandatory = $true)][string]$Root)
  $p = (ConvertTo-SpoolFullPath $Path).TrimEnd('\') + '\'
  $r = (ConvertTo-SpoolFullPath $Root).TrimEnd('\') + '\'
  return $p.StartsWith($r, [System.StringComparison]::OrdinalIgnoreCase)
}

# ------------------------------------------------------------------------------------------------
# Plugin kinds and identities. This table mirrors cmake\SpoolPlugin.cmake (DESIGN 12.3); the install
# tests (tests\install) check that the two agree. Group "main" plugins are installed by default; the
# probe and the fixtures only when asked for, for a session (DESIGN 12.4). Source is the folder
# whose CMakeLists.txt makes a source tree declare the plugin.

$SpoolKinds = @(
  [pscustomobject]@{ Kind = 'Host';            Group = 'main';    Source = 'plugins\host';   Base = 'Spool Host';             ReleaseCode = 'Shst'; DevCode = 'Shdv' }
  [pscustomobject]@{ Kind = 'Deck';            Group = 'main';    Source = 'plugins\deck';   Base = 'Spool Deck';             ReleaseCode = 'Sdck'; DevCode = 'Sddv' }
  [pscustomobject]@{ Kind = 'ProbeInstrument'; Group = 'probe';   Source = 'plugins\probe';  Base = 'Spool Probe Instrument'; ReleaseCode = $null;  DevCode = 'Sprb' }
  [pscustomobject]@{ Kind = 'ProbeEffect';     Group = 'probe';   Source = 'plugins\probe';  Base = 'Spool Probe Effect';     ReleaseCode = $null;  DevCode = 'Sprf' }
  [pscustomobject]@{ Kind = 'TestSynth';       Group = 'fixture'; Source = 'tests\fixtures'; Base = 'Spool TestSynth';        ReleaseCode = $null;  DevCode = 'Stsy' }
  [pscustomobject]@{ Kind = 'SlowLoadSynth';   Group = 'fixture'; Source = 'tests\fixtures'; Base = 'Spool SlowLoadSynth';    ReleaseCode = $null;  DevCode = 'Ssls' }
  [pscustomobject]@{ Kind = 'CrashSynth';      Group = 'fixture'; Source = 'tests\fixtures'; Base = 'Spool CrashSynth';       ReleaseCode = $null;  DevCode = 'Scrs' }
  [pscustomobject]@{ Kind = 'LoopSampler';     Group = 'fixture'; Source = 'tests\fixtures'; Base = 'Spool LoopSampler';      ReleaseCode = $null;  DevCode = 'Slps' }
)
$SpoolManufacturerCode = 'Spol'
$SpoolVendor = 'Spool'

# The VST3 folders (PLAN 0; DESIGN 12.4). C:\Program Files\Common Files\VST3 is a junction to
# C:\VST\VST3 on this PC, which is writable without elevation.
$SpoolVst3Root = 'C:\VST\VST3'
$SpoolVst3SystemFolder = 'C:\Program Files\Common Files\VST3'
$SpoolDefaultDestination = @{ dev = 'C:\VST\VST3\Spool Dev'; release = 'C:\VST\VST3\Spool' }

# Files that stay beside the build and never go into the VST3 folder (DESIGN 12.3, H10).
$SpoolBuildOnlyExtensions = @('.pdb', '.ilk', '.exp', '.lib')

function Test-SpoolIdentity {
  param([string]$Identity)
  return ($Identity -ceq 'dev' -or $Identity -ceq 'release')
}

function Get-SpoolKind {
  param([string]$Name)
  if (-not $Name) { return $SpoolKinds }
  foreach ($k in $SpoolKinds) { if ($k.Kind -eq $Name) { return $k } }
  return $null
}

function Test-SpoolKindHasIdentity {
  param([Parameter(Mandatory = $true)]$Kind, [Parameter(Mandatory = $true)][string]$Identity)
  if ($Identity -eq 'release') { return [bool]$Kind.ReleaseCode }
  return $true
}

function Get-SpoolPluginName {
  param([Parameter(Mandatory = $true)]$Kind, [Parameter(Mandatory = $true)][string]$Identity)
  if ($Identity -eq 'release') {
    if (-not $Kind.ReleaseCode) { Stop-SpoolUsage "$($Kind.Kind) exists only for the dev identity" }
    return $Kind.Base
  }
  return "$($Kind.Base) (dev)"
}

function Get-SpoolPluginCode {
  param([Parameter(Mandatory = $true)]$Kind, [Parameter(Mandatory = $true)][string]$Identity)
  if ($Identity -eq 'release') { return $Kind.ReleaseCode }
  return $Kind.DevCode
}

# The module inside a bundle, relative to the bundle folder.
function Get-SpoolBinaryRelPath {
  param([Parameter(Mandatory = $true)][string]$Name)
  return "Contents\x86_64-win\$Name.vst3"
}

# "Sddv" -> "53646476": the last eight hex digits of JUCE's class IDs (with
# JUCE_VST3_CAN_REPLACE_VST2=0 a class ID ends in the manufacturer code and the plugin code).
function ConvertTo-SpoolCodeHex {
  param([Parameter(Mandatory = $true)][string]$Code)
  return (($Code.ToCharArray() | ForEach-Object { '{0:X2}' -f [int]$_ }) -join '')
}

# The kind and identity a bundle name belongs to, or $null.
function Find-SpoolKindByPluginName {
  param([Parameter(Mandatory = $true)][string]$Name)
  foreach ($k in $SpoolKinds) {
    foreach ($id in @('dev', 'release')) {
      if (-not (Test-SpoolKindHasIdentity -Kind $k -Identity $id)) { continue }
      if ($Name -eq (Get-SpoolPluginName -Kind $k -Identity $id)) {
        return [pscustomobject]@{ Kind = $k; Identity = $id }
      }
    }
  }
  return $null
}

# -Plugin values to kinds. Values may be comma-separated ("Deck,Host"), because powershell -File
# passes "-Plugin Deck,Host" as one string. Aliases: Probe (both probe kinds), Fixtures (all four).
# Without values: the main kinds whose source folder exists in $SourceDir (pass $null to get every
# main kind). Returns kinds in table order.
function Resolve-SpoolPluginSelection {
  param([string[]]$Plugin, [Parameter(Mandatory = $true)][string]$Identity, [string]$SourceDir)
  $names = @($Plugin | Where-Object { $_ } | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
  $picked = New-Object System.Collections.Generic.List[string]
  if ($names.Count -eq 0) {
    foreach ($k in $SpoolKinds) {
      if ($k.Group -ne 'main') { continue }
      if ($SourceDir -and -not (Test-Path -LiteralPath (Join-Path $SourceDir (Join-Path $k.Source 'CMakeLists.txt')))) { continue }
      $picked.Add($k.Kind)
    }
    if ($picked.Count -eq 0) { Stop-SpoolRefused "the source tree $SourceDir declares no plugin (no plugins\deck or plugins\host)" }
  } else {
    foreach ($n in $names) {
      $expanded = switch -Regex ($n) {
        '^probe$'    { @('ProbeInstrument', 'ProbeEffect') }
        '^fixtures$' { @('TestSynth', 'SlowLoadSynth', 'CrashSynth', 'LoopSampler') }
        default      { @($n) }
      }
      foreach ($e in $expanded) {
        $k = Get-SpoolKind -Name $e
        if (-not $k) {
          Stop-SpoolUsage ("unknown plugin '$e'; use " + ((@($SpoolKinds | ForEach-Object { $_.Kind }) + @('Probe', 'Fixtures')) -join ', '))
        }
        if (-not (Test-SpoolKindHasIdentity -Kind $k -Identity $Identity)) {
          Stop-SpoolUsage "$($k.Kind) exists only for the dev identity (DESIGN 12.4: the probe and the fixtures are never released)"
        }
        if (-not $picked.Contains($k.Kind)) { $picked.Add($k.Kind) }
      }
    }
  }
  return @($SpoolKinds | Where-Object { $picked.Contains($_.Kind) })
}

# ------------------------------------------------------------------------------------------------
# Build trees

function Read-SpoolCMakeCache {
  param([Parameter(Mandatory = $true)][string]$Path)
  $values = @{}
  foreach ($line in [System.IO.File]::ReadAllLines($Path)) {
    if ($line -match '^([A-Za-z_][A-Za-z0-9_.+-]*):([A-Z]+)=(.*)$') { $values[$Matches[1]] = $Matches[3] }
  }
  return $values
}

# Identity, source tree, build type and version of a configured build tree.
function Get-SpoolBuildInfo {
  param([Parameter(Mandatory = $true)][string]$BuildDir)
  $dir = ConvertTo-SpoolFullPath $BuildDir
  $cachePath = Join-Path $dir 'CMakeCache.txt'
  if (-not (Test-Path -LiteralPath $cachePath -PathType Leaf)) {
    Stop-SpoolRefused "$dir is not a configured build tree (no CMakeCache.txt); configure and build it first, e.g. cmd /c tools\build.cmd dev"
  }
  $cache = Read-SpoolCMakeCache -Path $cachePath
  $identity = $cache['SPOOL_IDENTITY']
  if (-not (Test-SpoolIdentity $identity)) { Stop-SpoolRefused "$dir is not a Spool build tree (SPOOL_IDENTITY is '$identity')" }
  $source = $cache['CMAKE_HOME_DIRECTORY']
  if ($source) { $source = $source.Replace('/', '\') }
  return [pscustomobject]@{
    BuildDir  = $dir
    Identity  = $identity
    SourceDir = $source
    BuildType = $cache['CMAKE_BUILD_TYPE']
    Version   = $cache['CMAKE_PROJECT_VERSION']
  }
}

function Get-SpoolPresetBuildDir {
  param([Parameter(Mandatory = $true)][string]$Preset)
  if ($Preset -notmatch '^[A-Za-z0-9._-]+$') { Stop-SpoolUsage "bad preset name '$Preset'" }
  return Join-Path $SpoolRepoRoot "build\$Preset"
}

# ------------------------------------------------------------------------------------------------
# Bundles

function Get-SpoolProperty {
  param($Object, [Parameter(Mandatory = $true)][string]$Name)
  if ($null -eq $Object) { return $null }
  $p = $Object.PSObject.Properties[$Name]
  if ($p) { return $p.Value }
  return $null
}

# JUCE writes moduleinfo.json the way Steinberg's moduleinfo parser reads it, with a comma after the
# last member of every object and array; Windows PowerShell's ConvertFrom-Json rejects those. This
# drops each comma that only whitespace separates from a closing } or ], outside strings, then parses.
function ConvertFrom-SpoolModuleInfoText {
  param([Parameter(Mandatory = $true)][AllowEmptyString()][string]$Text)
  $sb = New-Object System.Text.StringBuilder $Text.Length
  $inString = $false
  $escaped = $false
  for ($i = 0; $i -lt $Text.Length; $i++) {
    $c = $Text[$i]
    if ($inString) {
      [void]$sb.Append($c)
      if ($escaped) { $escaped = $false }
      elseif ($c -eq [char]92) { $escaped = $true }   # backslash
      elseif ($c -eq [char]34) { $inString = $false } # double quote
      continue
    }
    if ($c -eq [char]34) { $inString = $true; [void]$sb.Append($c); continue }
    if ($c -eq [char]44) {                             # comma
      $j = $i + 1
      while ($j -lt $Text.Length -and [char]::IsWhiteSpace($Text[$j])) { $j++ }
      if ($j -lt $Text.Length -and ($Text[$j] -eq [char]125 -or $Text[$j] -eq [char]93)) { continue }   # } or ]
    }
    [void]$sb.Append($c)
  }
  return ($sb.ToString() | ConvertFrom-Json)
}

# The machine field of a PE image (0x8664 for x64), or $null if the file is not a PE image.
function Get-SpoolPeMachine {
  param([Parameter(Mandatory = $true)][string]$Path)
  $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]'ReadWrite, Delete')
  try {
    if ($fs.Length -lt 64) { return $null }
    $br = New-Object System.IO.BinaryReader $fs
    if ($br.ReadUInt16() -ne 0x5A4D) { return $null }                 # MZ
    $fs.Position = 0x3C
    $offset = $br.ReadInt32()
    if ($offset -lt 64 -or $offset + 6 -gt $fs.Length) { return $null }
    $fs.Position = $offset
    if ($br.ReadUInt32() -ne 0x00004550) { return $null }             # PE\0\0
    return [int]$br.ReadUInt16()
  } finally { $fs.Dispose() }
}

# Checks a bundle against the kind and identity it should have, and describes it:
#   the folder is <name>.vst3; Contents\x86_64-win\<name>.vst3 is an x64 PE image;
#   Contents\Resources\moduleinfo.json names the plugin and the vendor Spool, lists one audio
#   processor class whose ID ends in Spol + the identity's plugin code, and a version x.y.z.
function Read-SpoolBundle {
  param([Parameter(Mandatory = $true)][string]$Path, [Parameter(Mandatory = $true)]$Kind, [Parameter(Mandatory = $true)][string]$Identity)
  $name = Get-SpoolPluginName -Kind $Kind -Identity $Identity
  $code = Get-SpoolPluginCode -Kind $Kind -Identity $Identity
  if ((Split-Path -Leaf $Path) -ne "$name.vst3") { Stop-SpoolRefused "$Path is not named $name.vst3" }
  $binary = Join-Path $Path (Get-SpoolBinaryRelPath -Name $name)
  if (-not (Test-Path -LiteralPath $binary -PathType Leaf)) {
    Stop-SpoolRefused "$Path has no $(Get-SpoolBinaryRelPath -Name $name), so it is not a complete 64-bit VST3 bundle"
  }
  $machine = Get-SpoolPeMachine -Path $binary
  if ($machine -ne 0x8664) {
    $what = if ($null -eq $machine) { 'not a PE image' } else { 'a PE image for machine 0x{0:X4}' -f $machine }
    Stop-SpoolRefused "$binary is $what, not an x64 module"
  }
  $infoPath = Join-Path $Path 'Contents\Resources\moduleinfo.json'
  if (-not (Test-Path -LiteralPath $infoPath -PathType Leaf)) {
    Stop-SpoolRefused "$Path has no Contents\Resources\moduleinfo.json (JUCE writes it after linking); rebuild the plugin"
  }
  try { $info = ConvertFrom-SpoolModuleInfoText -Text ([System.IO.File]::ReadAllText($infoPath)) }
  catch { Stop-SpoolRefused "cannot read ${infoPath}: $(Get-SpoolErrorText $_)" }

  $problems = New-Object System.Collections.Generic.List[string]
  $infoName = Get-SpoolProperty $info 'Name'
  if ($infoName -cne $name) { $problems.Add("its moduleinfo.json names '$infoName', not '$name'") }
  $vendor = Get-SpoolProperty (Get-SpoolProperty $info 'Factory Info') 'Vendor'
  if ($vendor -cne $SpoolVendor) { $problems.Add("its vendor is '$vendor', not '$SpoolVendor'") }
  $processors = @(@(Get-SpoolProperty $info 'Classes') | Where-Object { (Get-SpoolProperty $_ 'Category') -eq 'Audio Module Class' })
  $suffix = (ConvertTo-SpoolCodeHex $SpoolManufacturerCode) + (ConvertTo-SpoolCodeHex $code)
  $cid = $null
  if ($processors.Count -ne 1) {
    $problems.Add("its moduleinfo.json lists $($processors.Count) audio processor classes, not 1")
  } else {
    $cid = [string](Get-SpoolProperty $processors[0] 'CID')
    if (-not $cid.ToUpperInvariant().EndsWith($suffix)) {
      $problems.Add("its class ID $cid does not end in $suffix ($SpoolManufacturerCode + $code, the $Identity code of $($Kind.Kind))")
    }
  }
  $version = [string](Get-SpoolProperty $info 'Version')
  if ($version -notmatch '^\d+\.\d+\.\d+$') { $problems.Add("its version '$version' is not x.y.z") }
  if ($problems.Count -gt 0) {
    Stop-SpoolRefused ("$Path is not the $Identity $($Kind.Kind):`n    " + ($problems -join "`n    "))
  }
  $pdb = Join-Path (Split-Path -Parent $Path) "$name.pdb"
  $binaryItem = Get-Item -LiteralPath $binary -Force
  return [pscustomobject]@{
    Kind     = $Kind.Kind
    Name     = $name
    Identity = $Identity
    Path     = $Path
    Binary   = $binary
    Built    = $binaryItem.LastWriteTime
    Size     = $binaryItem.Length
    Version  = $version
    Cid      = $cid
    Symbols  = @(if (Test-Path -LiteralPath $pdb -PathType Leaf) { $pdb })
  }
}

# Every bundle folder <Root>\**\VST3\*.vst3 of one build tree (PLAN 2.3), sorted. A bundle is not
# searched inside, links and junctions are not followed, and a folder that holds its own
# CMakeCache.txt is another build tree (the install tests' synthetic trees, JUCE's helper builds)
# and is left out with everything in it.
function Find-SpoolBundleDirs {
  param([Parameter(Mandatory = $true)][string]$Root)
  $found = New-Object System.Collections.Generic.List[string]
  $stack = New-Object System.Collections.Generic.Stack[string]
  $stack.Push((ConvertTo-SpoolFullPath $Root))
  while ($stack.Count -gt 0) {
    $dir = $stack.Pop()
    foreach ($sub in [System.IO.Directory]::GetDirectories($dir)) {
      $info = New-Object System.IO.DirectoryInfo $sub
      if (($info.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) { continue }
      if ($info.Name -like '*.vst3') {
        if ($info.Parent.Name -eq 'VST3') { $found.Add($info.FullName) }
        continue
      }
      if ([System.IO.File]::Exists((Join-Path $sub 'CMakeCache.txt'))) { continue }
      $stack.Push($sub)
    }
  }
  return @($found | Sort-Object)
}

# The bundles of a build tree: every <BuildDir>\**\VST3\*.vst3 folder (PLAN 2.3). Refuses when the
# tree holds more or fewer than expected: a selected kind missing, any bundle there twice, a bundle
# of the other identity, or one no kind knows. Returns the checked bundles of $Kinds, in order.
function Find-SpoolBundles {
  param([Parameter(Mandatory = $true)][string]$BuildDir, [Parameter(Mandatory = $true)][string]$Identity, [Parameter(Mandatory = $true)][object[]]$Kinds)
  $dir = ConvertTo-SpoolFullPath $BuildDir
  $byName = @{}
  $problems = New-Object System.Collections.Generic.List[string]
  foreach ($path in @(Find-SpoolBundleDirs -Root $dir)) {
    $leaf = Split-Path -Leaf $path
    $bundleName = $leaf.Substring(0, $leaf.Length - 5)
    $match = Find-SpoolKindByPluginName -Name $bundleName
    if (-not $match) { $problems.Add("$path is not a Spool bundle this script knows (cmake\SpoolPlugin.cmake and tools\common.ps1 list the kinds)"); continue }
    if ($match.Identity -ne $Identity) { $problems.Add("$path is a $($match.Identity) bundle in a $Identity build tree (left from an earlier configure? delete it or use a fresh tree)"); continue }
    if (-not $byName.ContainsKey($bundleName)) { $byName[$bundleName] = New-Object System.Collections.Generic.List[string] }
    $byName[$bundleName].Add($path)
  }
  foreach ($k in $Kinds) {
    $n = Get-SpoolPluginName -Kind $k -Identity $Identity
    if (-not $byName.ContainsKey($n)) { $problems.Add("$n.vst3 is not in the build: build it first (it should be under $dir\**\VST3\)") }
  }
  foreach ($n in @($byName.Keys | Sort-Object)) {
    if ($byName[$n].Count -gt 1) { $problems.Add("$n.vst3 is there $($byName[$n].Count) times: " + ($byName[$n] -join '; ')) }
  }
  if ($problems.Count -gt 0) {
    Stop-SpoolRefused ("the build tree $dir does not hold exactly the expected bundles:`n    " + ($problems -join "`n    "))
  }
  $bundles = foreach ($k in $Kinds) {
    $n = Get-SpoolPluginName -Kind $k -Identity $Identity
    Read-SpoolBundle -Path $byName[$n][0] -Kind $k -Identity $Identity
  }
  return @($bundles)
}

# One checked bundle of build\<Preset> (or -BuildDir), for scripts such as pluginval.ps1:
#   $b = Get-SpoolBundle -Preset dev -Plugin Deck;  $b.Path, $b.Binary, $b.Name, $b.Version
function Get-SpoolBundle {
  param([string]$Preset = 'dev', [Parameter(Mandatory = $true)][string]$Plugin, [string]$BuildDir)
  if (-not $BuildDir) { $BuildDir = Get-SpoolPresetBuildDir -Preset $Preset }
  $info = Get-SpoolBuildInfo -BuildDir $BuildDir
  $kinds = @(Resolve-SpoolPluginSelection -Plugin @($Plugin) -Identity $info.Identity -SourceDir $info.SourceDir)
  if ($kinds.Count -ne 1) { Stop-SpoolUsage "-Plugin must name one plugin, not '$Plugin'" }
  return (Find-SpoolBundles -BuildDir $info.BuildDir -Identity $info.Identity -Kinds $kinds)[0]
}

# ------------------------------------------------------------------------------------------------
# Processes holding a module

# FL Studio (FL64, "FL64 (scaled)", the 32-bit FL launcher), Image-Line's helper processes (plugin
# scanner and bridges), and Ableton Live with its own helpers.
$SpoolHostProcessPatterns = @(
  '^FL(64)?( \(scaled\))?$'
  '^IL'
  '^Ableton'
)

function Test-SpoolHostProcessName {
  param([Parameter(Mandatory = $true)][AllowEmptyString()][string]$Name)
  foreach ($p in $SpoolHostProcessPatterns) { if ($Name -match $p) { return $true } }
  return $false
}

# Which processes have one of $Paths (installed module files about to be replaced or removed)
# loaded. Every process's module list is read with get_Modules(): the .Modules property returns
# $null instead of failing when a process cannot be read, which would look like "not loaded".
#   - A module whose path names one of $Paths (compared after resolving junctions) is held: Blocks.
#   - FL Studio and Live processes are also reported when they have a module of the same file name
#     loaded from elsewhere (that copy is not touched), or when their modules cannot be read (they
#     run elevated): not Blocks. Get-SpoolFileLockReason still catches a module mapped by a process
#     this cannot read.
# A module list holds the path a module was loaded from, even if it was renamed since.
# Returns objects: Id, Process, Module (path or $null), Target (the entry of $Paths it holds, or
# $null), Blocks ($true/$false), Reason.
function Find-SpoolModuleHolders {
  param([string[]]$Paths = @())
  $leafNames = @{}
  foreach ($p in $Paths) { $leafNames[(Split-Path -Leaf $p).ToLowerInvariant()] = $true }
  $result = New-Object System.Collections.Generic.List[psobject]
  if ($leafNames.Count -eq 0) { return @() }
  $cache = @{}
  foreach ($proc in @(Get-Process)) {
    $isHost = Test-SpoolHostProcessName -Name $proc.ProcessName
    $modules = $null
    try { $modules = $proc.get_Modules() }
    catch {
      if (-not $isHost) { continue }
      $gone = $false
      try { $proc.Refresh(); $gone = $proc.HasExited } catch { $gone = $false }
      if ($gone) { continue }
      $result.Add([pscustomobject]@{ Id = $proc.Id; Process = $proc.ProcessName; Module = $null; Target = $null; Blocks = $false
                                     Reason = "its modules cannot be read ($(Get-SpoolErrorClause $_)); it may run elevated" })
      continue
    }
    foreach ($m in $modules) {
      $leaf = $m.ModuleName
      if (-not $leaf -or -not $leafNames.ContainsKey($leaf.ToLowerInvariant())) { continue }
      $file = $m.FileName
      $target = $null
      foreach ($p in $Paths) {
        if ((Split-Path -Leaf $p) -ne $leaf) { continue }
        if ((Test-SpoolSamePath -A $file -B $p -Cache $cache) -eq $true) { $target = $p; break }
      }
      if ($target) {
        $result.Add([pscustomobject]@{ Id = $proc.Id; Process = $proc.ProcessName; Module = $file; Target = $target; Blocks = $true; Reason = 'has the installed copy loaded' })
      } elseif ($isHost) {
        $result.Add([pscustomobject]@{ Id = $proc.Id; Process = $proc.ProcessName; Module = $file; Target = $null; Blocks = $false; Reason = 'has a copy from another folder loaded, which this run does not touch' })
      }
    }
  }
  return $result.ToArray()
}

# Why $Path cannot be opened for writing, or $null if it can. Opened for writing and closed at once,
# nothing written. Any process that has the file loaded as a module makes this fail with a sharing
# violation, even an elevated process whose modules cannot be read, and so does one reading it
# without sharing it for writing (a scanner).
function Get-SpoolFileLockReason {
  param([Parameter(Mandatory = $true)][string]$Path)
  try {
    $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Write, [System.IO.FileShare]'ReadWrite, Delete')
    $fs.Dispose()
    return $null
  } catch {
    return (Get-SpoolErrorText $_)
  }
}

# ------------------------------------------------------------------------------------------------
# Files

# Runs $Action; while it fails with a sharing violation, a lock violation or "access denied" (a
# virus scan or an indexer holding a file for a moment), waits and runs it again: 100 ms, doubling,
# at most 2 s apart, $Attempts runs in all (8: about 7 s). Other errors are thrown at once.
# $Action sees the caller's variables (PowerShell resolves them when it runs), so the locals here
# have names no caller uses.
function Invoke-SpoolRetry {
  param([Parameter(Mandatory = $true)][scriptblock]$Action, [int]$Attempts = 8)
  $spoolRetryDelay = 100
  for ($spoolRetryRun = 1; ; $spoolRetryRun++) {
    try { return (& $Action) }
    catch {
      $spoolRetryError = $_.Exception
      while ($spoolRetryError -is [System.Management.Automation.MethodInvocationException] -and $null -ne $spoolRetryError.InnerException) {
        $spoolRetryError = $spoolRetryError.InnerException
      }
      # The low 16 bits of the HRESULT are the Win32 error: 5 access denied, 32 sharing violation,
      # 33 lock violation.
      $spoolRetryCode = $spoolRetryError.HResult -band 0xFFFF
      $spoolRetryTransient = ($spoolRetryError -is [System.UnauthorizedAccessException]) -or
                             ($spoolRetryError -is [System.IO.IOException] -and @(5, 32, 33) -contains $spoolRetryCode)
      if (-not $spoolRetryTransient -or $spoolRetryRun -ge $Attempts) { throw }
      Start-Sleep -Milliseconds $spoolRetryDelay
      $spoolRetryDelay = [Math]::Min($spoolRetryDelay * 2, 2000)
    }
  }
}

# Every file under $Path: relative path, size and SHA-256, sorted by path. A file that cannot be
# read stops it (whatever the caller's error preference), so a manifest never leaves a file out.
function Get-SpoolTreeManifest {
  param([Parameter(Mandatory = $true)][string]$Path, [string[]]$ExcludeExtensions = @())
  $root = (Get-Item -LiteralPath $Path -Force -ErrorAction Stop).FullName.TrimEnd('\')
  $entries = foreach ($f in @(Get-ChildItem -LiteralPath $root -Recurse -File -Force -ErrorAction Stop)) {
    if ($ExcludeExtensions -contains $f.Extension.ToLowerInvariant()) { continue }
    [pscustomobject]@{
      Path   = $f.FullName.Substring($root.Length + 1)
      Size   = $f.Length
      Sha256 = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256 -ErrorAction Stop).Hash
    }
  }
  return @($entries | Sort-Object -Property Path)
}

# The differences between two manifests (paths compared without case), as text lines; none if equal.
function Compare-SpoolManifest {
  param([object[]]$Expected = @(), [object[]]$Actual = @())
  $a = @{}
  foreach ($e in $Actual) { $a[$e.Path.ToLowerInvariant()] = $e }
  $lines = New-Object System.Collections.Generic.List[string]
  $seen = @{}
  foreach ($e in $Expected) {
    $key = $e.Path.ToLowerInvariant()
    $seen[$key] = $true
    if (-not $a.ContainsKey($key)) { $lines.Add("missing $($e.Path)"); continue }
    $x = $a[$key]
    if ([int64]$x.Size -ne [int64]$e.Size -or $x.Sha256 -ne $e.Sha256) { $lines.Add("changed $($e.Path)") }
  }
  foreach ($e in $Actual) { if (-not $seen.ContainsKey($e.Path.ToLowerInvariant())) { $lines.Add("extra $($e.Path)") } }
  return @($lines)
}

# Copies the folder $From to the new folder $To, leaving out $ExcludeExtensions, then checks that
# the copy holds exactly the same bytes, and returns the manifest. $PartialFile (a path relative to
# the folder) is written as "<file>.part" and renamed only once every file is verified, so a
# scanner searching the folder never meets a partly written module under its real name. Copies are
# never read-only. Throws if $To exists or the copy differs; the caller deletes a failed $To.
function Copy-SpoolTree {
  param([Parameter(Mandatory = $true)][string]$From, [Parameter(Mandatory = $true)][string]$To,
        [string[]]$ExcludeExtensions = @(), [string]$PartialFile)
  if (Test-Path -LiteralPath $To) { throw "will not copy into $To, which already exists" }
  $src = (Get-Item -LiteralPath $From -Force -ErrorAction Stop).FullName.TrimEnd('\')
  $expected = @(Get-SpoolTreeManifest -Path $src -ExcludeExtensions $ExcludeExtensions)
  [void][System.IO.Directory]::CreateDirectory($To)
  foreach ($d in @(Get-ChildItem -LiteralPath $src -Recurse -Directory -Force -ErrorAction Stop)) {
    [void][System.IO.Directory]::CreateDirectory((Join-Path $To $d.FullName.Substring($src.Length + 1)))
  }
  foreach ($e in $expected) {
    $rel = $e.Path
    if ($PartialFile -and $rel -eq $PartialFile) { $rel = "$rel.part" }
    $target = Join-Path $To $rel
    [System.IO.File]::Copy((Join-Path $src $e.Path), $target, $false)
    $attributes = [System.IO.File]::GetAttributes($target)
    if (($attributes -band [System.IO.FileAttributes]::ReadOnly) -ne 0) {
      [System.IO.File]::SetAttributes($target, $attributes -band (-bnot [System.IO.FileAttributes]::ReadOnly))
    }
  }
  $actual = @(Get-SpoolTreeManifest -Path $To | ForEach-Object {
    if ($PartialFile -and $_.Path -eq "$PartialFile.part") { $_.Path = $PartialFile }
    $_
  })
  $diff = @(Compare-SpoolManifest -Expected $expected -Actual $actual)
  if ($diff.Count -gt 0) { throw ("the copy in $To differs from $From`: " + ($diff -join '; ')) }
  if ($PartialFile) {
    $part = Join-Path $To "$PartialFile.part"
    if (Test-Path -LiteralPath $part) {
      $final = Join-Path $To $PartialFile
      Invoke-SpoolRetry { [System.IO.File]::Move($part, $final) } | Out-Null
    }
  }
  return $expected
}

# Renames the folder $From to $To. On one volume this is a single rename, so whoever looks at $To
# sees nothing or the whole folder. Retries while a file inside is held open for a moment (a folder
# whose files are open cannot be renamed).
function Move-SpoolDirectory {
  param([Parameter(Mandatory = $true)][string]$From, [Parameter(Mandatory = $true)][string]$To)
  Invoke-SpoolRetry { [System.IO.Directory]::Move($From, $To) } | Out-Null
}

# Whether $Path is a junction, a symbolic link or another reparse point.
function Test-SpoolLink {
  param([Parameter(Mandatory = $true)][string]$Path)
  $item = Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
  return ($null -ne $item -and ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0)
}

# Every file under $Path, without going through a junction or link.
function Get-SpoolFilesNoLinks {
  param([Parameter(Mandatory = $true)][string]$Path)
  $stack = New-Object System.Collections.Generic.Stack[string]
  $stack.Push($Path)
  while ($stack.Count -gt 0) {
    $dir = New-Object System.IO.DirectoryInfo $stack.Pop()
    foreach ($f in $dir.GetFiles()) { $f }
    foreach ($d in $dir.GetDirectories()) {
      if (($d.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -eq 0) { $stack.Push($d.FullName) }
    }
  }
}

# Deletes the folder $Path and everything in it; returns $true when it is gone. A link is deleted,
# never followed: if $Path is one, only the link goes (.NET's recursive delete removes a junction
# inside the tree, then reports "access denied" once, which the retry passes). Read-only files are
# made writable if the delete fails. A file held by another process (a module still loaded) keeps
# the folder: $false.
function Remove-SpoolDirectory {
  param([Parameter(Mandatory = $true)][string]$Path, [int]$Attempts = 4)
  if (-not [System.IO.Directory]::Exists($Path)) { return $true }
  if (Test-SpoolLink -Path $Path) {
    try { [System.IO.Directory]::Delete($Path, $false) } catch { return $false }
    return (-not [System.IO.Directory]::Exists($Path))
  }
  try {
    Invoke-SpoolRetry -Attempts $Attempts { [System.IO.Directory]::Delete($Path, $true) } | Out-Null
  } catch {
    try {
      foreach ($f in @(Get-SpoolFilesNoLinks -Path $Path)) {
        if (($f.Attributes -band [System.IO.FileAttributes]::ReadOnly) -ne 0) {
          $f.Attributes = $f.Attributes -band (-bnot [System.IO.FileAttributes]::ReadOnly)
        }
      }
      Invoke-SpoolRetry -Attempts 2 { [System.IO.Directory]::Delete($Path, $true) } | Out-Null
    } catch {
      return $false
    }
  }
  return (-not [System.IO.Directory]::Exists($Path))
}

# The name of the mutex that lets one tools\install.ps1 run at a time work in a folder: a second
# run would take the first one's temporary folders for leftovers of an interrupted run.
function Get-SpoolInstallLockName {
  param([Parameter(Mandatory = $true)][string]$Path)
  $key = (ConvertTo-SpoolFullPath $Path).ToLowerInvariant()
  $sha = [System.Security.Cryptography.SHA256]::Create()
  try { $hash = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($key)) } finally { $sha.Dispose() }
  return 'Local\SpoolInstall-' + (-join ($hash[0..7] | ForEach-Object { '{0:x2}' -f $_ }))
}

function Format-SpoolSize {
  param([int64]$Bytes)
  if ($Bytes -ge 1MB) { return ('{0:N1} MB' -f ($Bytes / 1MB)) }
  if ($Bytes -ge 1KB) { return ('{0:N1} KB' -f ($Bytes / 1KB)) }
  return "$Bytes bytes"
}
