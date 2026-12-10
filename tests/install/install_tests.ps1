<#
  tests\install\install_tests.ps1 - tests of tools\install.ps1 (PLAN T1.11; DESIGN 12.4), run by
  ctest with the label "install" (tests\install\CMakeLists.txt). By hand, start it the way ctest
  does: powershell -NoProfile -ExecutionPolicy Bypass -File tests\install\install_tests.ps1 ...
  (Windows PowerShell's execution policy on this PC is the default Restricted).

  powershell -NoProfile -ExecutionPolicy Bypass -File install_tests.ps1 -WorkDir <folder>
      The self-test. Builds small synthetic build trees in <folder> (each with its own
      CMakeCache.txt, so a real install never finds their bundles; the modules are copies of a
      system DLL) and checks, through install.ps1's command line: the usage errors, the dry run,
      dev installs and reinstalls, the probe, removal, leftovers of an interrupted run, the build
      tree refusals, release archives and installs, rollbacks, and the refusal while a dummy
      process holds a copy of the installed module loaded, directly and through a junction (the
      way FL loads through C:\Program Files\Common Files\VST3), or maps it where the module scan
      cannot see it (as an elevated FL would). No build-only file (PDB, .ilk, .exp, .lib) ever
      reaches an install or an archive's bundles, checked against this file's own list.

  powershell -NoProfile -ExecutionPolicy Bypass -File install_tests.ps1 -WorkDir <folder>
             -BuildDir <build tree> [-Identity <id>] [-Version <x.y.z>]
      Installs that build tree's own bundles into <folder> (a release tree is also archived
      there), checks every byte, that each bundle has the PDB of its module beside it and that the
      PDB stayed there (a release archive keeps a copy in symbols\), reinstalls over it, and
      refuses while a dummy process holds the installed module (mapped without running any of its
      code).

  Every install.ps1 call here has -Destination inside <folder>, and -ReleasesDir inside it whenever
  the release identity is named; the script stops before running a call that does not. <folder> is
  deleted at the start (only if an earlier run of this script made it) and after a run in which
  every case passed. -Only <regex> runs only the cases whose names match.
  Exit code: 0 every case passed, 1 a case failed.
#>
param(
  [Parameter(Mandatory = $true)][string]$WorkDir,
  [string]$BuildDir,
  [string]$Identity,
  [string]$Version,
  [string]$Only
)
$ErrorActionPreference = 'Stop'

# Only the 64-bit PowerShell can read the modules of 64-bit processes and load a 64-bit module, and
# install.ps1 refuses to run in the 32-bit one. A 32-bit program such as Build Tools' ctest starts
# the 32-bit PowerShell, so start again in the 64-bit one (reached as Sysnative from 32 bits).
if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
  $native = Join-Path $env:SystemRoot 'Sysnative\WindowsPowerShell\v1.0\powershell.exe'
  $again = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath)
  foreach ($k in @($PSBoundParameters.Keys)) { $again += @("-$k", [string]$PSBoundParameters[$k]) }
  Write-Host "this is the 32-bit PowerShell; running again in $native"
  & $native @again
  exit $LASTEXITCODE
}

$script:Repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
. (Join-Path $script:Repo 'tools\common.ps1')

$script:InstallScript = Join-Path $script:Repo 'tools\install.ps1'
$script:HoldScript = Join-Path $PSScriptRoot 'hold_module.ps1'
$script:PowerShellExe = (Get-Process -Id $PID).Path
$script:Work = ConvertTo-SpoolFullPath $WorkDir
$script:Marker = '.spool-install-tests'
$script:SystemDll = Join-Path ([Environment]::SystemDirectory) 'version.dll'
$script:Passed = 0
$script:Failed = New-Object System.Collections.Generic.List[string]
$script:Holders = New-Object System.Collections.Generic.List[psobject]
$script:Links = New-Object System.Collections.Generic.List[string]

# The files that stay beside the build and must never reach the VST3 folder or an archive's bundles
# (DESIGN 12.3, H10), spelt out here rather than taken from tools\common.ps1's
# $SpoolBuildOnlyExtensions: dropping one there makes these tests fail.
$script:BuildOnlyExtensions = @('.pdb', '.ilk', '.exp', '.lib')

# ------------------------------------------------------------------------------------------------
# Running cases

function Invoke-Case {
  param([string]$CaseName, [scriptblock]$CaseBody)
  if ($Only -and $CaseName -notmatch $Only) { return }
  $caseClock = [Diagnostics.Stopwatch]::StartNew()
  try {
    & $CaseBody
    $script:Passed++
    Write-Host ('PASS {0} ({1:N1} s)' -f $CaseName, $caseClock.Elapsed.TotalSeconds)
  } catch {
    $script:Failed.Add($CaseName)
    Write-Host ('FAIL {0}: {1}' -f $CaseName, (Get-SpoolErrorText $_))
    if ($_.InvocationInfo) { Write-Host "  at line $($_.InvocationInfo.ScriptLineNumber): $($_.InvocationInfo.Line.Trim())" }
  } finally {
    Stop-Holders
  }
}

function Assert-That {
  param([bool]$Condition, [string]$Message)
  if (-not $Condition) { throw $Message }
}

function Assert-Exit {
  param($Result, [int]$Code, [string]$What)
  if ($Result.Code -ne $Code) { throw "${What}: exit code $($Result.Code), expected $Code. Output:`n$($Result.Text)" }
}

function Assert-Output {
  param($Result, [string]$Pattern)
  if ($Result.Text -notmatch $Pattern) { throw "the output does not match '$Pattern'. Output:`n$($Result.Text)" }
}

# Runs tools\install.ps1 in a new PowerShell with these arguments; returns its exit code and output.
# Refuses to run a call that could reach a real folder: -Destination must be given and lie inside
# the work folder, and so must -ReleasesDir whenever the release identity is named.
function Invoke-Installer {
  param([string[]]$Arguments)
  $at = [Array]::IndexOf($Arguments, '-Destination')
  if ($at -lt 0 -or $at + 1 -ge $Arguments.Count) { throw 'test bug: every install.ps1 call in these tests needs -Destination' }
  if (-not (Test-SpoolPathInside -Path $Arguments[$at + 1] -Root $script:Work)) { throw "test bug: -Destination $($Arguments[$at + 1]) is outside $($script:Work)" }
  $rel = [Array]::IndexOf($Arguments, '-ReleasesDir')
  if ($rel -ge 0) {
    if ($rel + 1 -ge $Arguments.Count -or -not (Test-SpoolPathInside -Path $Arguments[$rel + 1] -Root $script:Work)) { throw 'test bug: -ReleasesDir is outside the work folder' }
  } elseif (@($Arguments | Where-Object { $_ -eq 'release' }).Count -gt 0) {
    throw 'test bug: a release call in these tests needs -ReleasesDir'
  }
  $ErrorActionPreference = 'Continue'
  $out = & $script:PowerShellExe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $script:InstallScript @Arguments 2>&1
  $code = $LASTEXITCODE
  return [pscustomobject]@{ Code = $code; Text = ((@($out) | ForEach-Object { "$_" }) -join "`n") }
}

# ------------------------------------------------------------------------------------------------
# Dummy processes holding a module

# Starts a dummy that holds $Module (hold_module.ps1) and waits until it does. -ImageResource maps
# the module where no module list shows it; otherwise the dummy must list it exactly once.
function Start-Holder {
  param([Parameter(Mandatory = $true)][string]$Module, [switch]$NoCode, [switch]$ImageResource)
  $n = $script:Holders.Count
  $ready = Join-Path $script:Work "holder-$n.ready"
  $release = Join-Path $script:Work "holder-$n.release"
  $arguments = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', "`"$($script:HoldScript)`"",
                 '-Path', "`"$Module`"", '-Ready', "`"$ready`"", '-Release', "`"$release`"", '-Seconds', '300')
  if ($NoCode) { $arguments += '-NoCode' }
  if ($ImageResource) { $arguments += '-ImageResource' }
  $process = Start-Process -FilePath $script:PowerShellExe -ArgumentList $arguments -WindowStyle Hidden -PassThru
  $holder = [pscustomobject]@{ Process = $process; Ready = $ready; Release = $release; Module = $Module }
  $script:Holders.Add($holder)
  $clock = [Diagnostics.Stopwatch]::StartNew()
  while (-not (Test-Path -LiteralPath $ready)) {
    if ($process.HasExited) { throw "the dummy process exited (code $($process.ExitCode)) before it loaded $Module" }
    if ($clock.Elapsed.TotalSeconds -gt 60) { throw "the dummy process did not load $Module within 60 s" }
    Start-Sleep -Milliseconds 100
  }
  $state = [System.IO.File]::ReadAllText($ready)
  if ($state -notmatch '^loaded (\d+)$') { throw "the dummy process could not load ${Module}: $state" }
  $listed = @($process.get_Modules() | Where-Object { [string]::Equals($_.FileName, $Module, [System.StringComparison]::OrdinalIgnoreCase) })
  if ($ImageResource) {
    Assert-That ($listed.Count -eq 0) "the dummy process lists $Module among its modules, though it mapped it as an image resource"
  } else {
    Assert-That ($listed.Count -eq 1) "the dummy process does not list $Module among its modules"
  }
  return $holder
}

# Tells a dummy to let go and waits for it to exit. Only ever stops a process these tests started.
function Stop-Holder {
  param($Holder)
  if (-not (Test-Path -LiteralPath $Holder.Release)) { [System.IO.File]::WriteAllText($Holder.Release, 'go') }
  if (-not $Holder.Process.WaitForExit(15000)) {
    Stop-Process -Id $Holder.Process.Id -Force -ErrorAction SilentlyContinue
    [void]$Holder.Process.WaitForExit(5000)
  }
}

function Stop-Holders {
  foreach ($h in @($script:Holders)) { if (-not $h.Process.HasExited) { Stop-Holder -Holder $h } }
}

# ------------------------------------------------------------------------------------------------
# The work folder and synthetic build trees

function New-Link {
  param([string]$Path, [string]$Target)
  New-Item -ItemType Junction -Path $Path -Target $Target | Out-Null
  $script:Links.Add($Path)
}

# Junctions go first, on their own, so that no recursive delete ever walks through one. A path that
# is no longer a link (a test may have unlinked it and installed a real bundle there) is left alone.
function Remove-Links {
  foreach ($l in @($script:Links)) { if (Test-SpoolLink -Path $l) { [System.IO.Directory]::Delete($l) } }
  $script:Links.Clear()
  if (Test-Path -LiteralPath $script:Work) {
    foreach ($d in @(Get-ChildItem -LiteralPath $script:Work -Directory -Force | Where-Object { ($_.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0 })) {
      [System.IO.Directory]::Delete($d.FullName)
    }
  }
}

function Initialize-WorkDir {
  if (Test-Path -LiteralPath $script:Work) {
    if (-not (Test-Path -LiteralPath (Join-Path $script:Work $script:Marker))) {
      throw "$($script:Work) exists and was not made by these tests (it has no $($script:Marker)); choose another -WorkDir"
    }
    Remove-Links
    if (-not (Remove-SpoolDirectory -Path $script:Work)) { throw "cannot delete the old $($script:Work)" }
  }
  [void][System.IO.Directory]::CreateDirectory($script:Work)
  [System.IO.File]::WriteAllText((Join-Path $script:Work $script:Marker), 'made by tests\install\install_tests.ps1')
}

# Lists every folder and file (with size and SHA-256) under $Path, to show that nothing changed.
function Get-Snapshot {
  param([string]$Path)
  if (-not (Test-Path -LiteralPath $Path)) { return '<absent>' }
  $root = (Get-Item -LiteralPath $Path -Force).FullName
  $dirs = @(Get-ChildItem -LiteralPath $root -Recurse -Directory -Force | ForEach-Object { 'dir ' + $_.FullName.Substring($root.Length) } | Sort-Object)
  $files = @(Get-SpoolTreeManifest -Path $root | ForEach-Object { "file $($_.Path) $($_.Size) $($_.Sha256)" })
  return ((@($dirs) + @($files)) -join "`n")
}

function Add-Overlay {
  param([string]$Path, [string]$Text)
  $bytes = [System.Text.Encoding]::ASCII.GetBytes($Text)
  $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Append, [System.IO.FileAccess]::Write)
  try { $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Dispose() }
}

function Write-TextFile {
  param([string]$Path, [string]$Text)
  [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $Path))
  [System.IO.File]::WriteAllText($Path, $Text)
}

# moduleinfo.json as JUCE 9.0.7 writes it, with a comma after every last member.
$script:ModuleInfoTemplate = @'
{
  "Name": "@NAME@",
  "Version": "@VERSION@",
  "Factory Info": {
    "Vendor": "Spool",
    "URL": "",
    "E-Mail": "",
    "Flags": {
      "Unicode": true,
      "Classes Discardable": false,
      "Component Non Discardable": false,
    },
  },
  "Classes": [
    {
      "CID": "ABCDEF019182FAEB@HEX@",
      "Category": "Audio Module Class",
      "Name": "@NAME@",
      "Vendor": "Spool",
      "Version": "@VERSION@",
      "SDKVersion": "VST 3.8.0",
      "Sub Categories": [
        "Fx",
      ],
      "Class Flags": 0,
      "Cardinality": 2147483647,
      "Snapshots": [
      ],
    },
    {
      "CID": "ABCDEF011234ABCD@HEX@",
      "Category": "Component Controller Class",
      "Name": "@NAME@",
      "Vendor": "Spool",
      "Version": "@VERSION@",
      "SDKVersion": "VST 3.8.0",
      "Sub Categories": [
        "Fx",
      ],
      "Class Flags": 0,
      "Cardinality": 2147483647,
      "Snapshots": [
      ],
    },
  ],
}
'@

# A bundle shaped like JUCE's: the module (a copy of a system DLL with a tag appended, so variants
# differ) and moduleinfo.json, with the PDB, .exp and .lib beside it as the build leaves them. Inside
# it, beside the module, is one stray file of each build-only kind (an .ilk as an incremental link
# leaves it, and a PDB, .exp and .lib, two with capitals), none of which may ever travel. Returns the
# bundle folder.
function New-FakeBundle {
  param([string]$VstDir, [string]$KindName, [string]$Identity, [string]$Version, [string]$Variant = 'a', [string]$Code)
  $kind = Get-SpoolKind -Name $KindName
  $name = Get-SpoolPluginName -Kind $kind -Identity $Identity
  if (-not $Code) { $Code = Get-SpoolPluginCode -Kind $kind -Identity $Identity }
  $bundle = Join-Path $VstDir "$name.vst3"
  $module = Join-Path $bundle (Get-SpoolBinaryRelPath -Name $name)
  [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $module))
  [System.IO.File]::Copy($script:SystemDll, $module, $true)
  Add-Overlay -Path $module -Text "spool-test $name $Version $Variant"
  $hex = (ConvertTo-SpoolCodeHex $SpoolManufacturerCode) + (ConvertTo-SpoolCodeHex $Code)
  Write-TextFile -Path (Join-Path $bundle 'Contents\Resources\moduleinfo.json') `
                 -Text $script:ModuleInfoTemplate.Replace('@NAME@', $name).Replace('@VERSION@', $Version).Replace('@HEX@', $hex)
  Write-TextFile -Path (Join-Path $VstDir "$name.pdb") -Text "fake pdb of $name $Version $Variant"
  Write-TextFile -Path (Join-Path $VstDir "$name.exp") -Text 'fake exp'
  Write-TextFile -Path (Join-Path $VstDir "$name.lib") -Text 'fake lib'
  $binDir = Split-Path -Parent $module
  Write-TextFile -Path (Join-Path $binDir "$name.ilk") -Text 'fake ilk inside the bundle; never installed'
  Write-TextFile -Path (Join-Path $binDir "$name.pdb") -Text 'fake pdb inside the bundle; never installed'
  Write-TextFile -Path (Join-Path $binDir "$name.EXP") -Text 'fake exp inside the bundle; never installed'
  Write-TextFile -Path (Join-Path $binDir "$name.Lib") -Text 'fake lib inside the bundle; never installed'
  return $bundle
}

# A synthetic build tree: CMakeCache.txt with the values install.ps1 reads, and a bundle per kind in
# a VST3 folder of its own, <tree>\p\<kind>\VST3\<name>.vst3. (JUCE's real layout is longer,
# plugins\<kind>\<Target>_artefacts\<config>\VST3; the build-tree check covers it. The short one
# keeps these paths well under MAX_PATH in any build folder.)
function New-FakeBuildTree {
  param([string]$Name, [string]$Identity, [string]$Version, [string]$BuildType, [string[]]$Kinds = @(),
        [string]$Variant = 'a', [string]$BundleVersion, [string]$Under)
  $parent = if ($Under) { $Under } else { $script:Work }
  $dir = Join-Path $parent $Name
  if (-not $BundleVersion) { $BundleVersion = $Version }
  [void][System.IO.Directory]::CreateDirectory($dir)
  [System.IO.File]::WriteAllLines((Join-Path $dir 'CMakeCache.txt'), [string[]]@(
    '# Synthetic CMakeCache.txt written by tests\install\install_tests.ps1'
    "CMAKE_BUILD_TYPE:STRING=$BuildType"
    "CMAKE_HOME_DIRECTORY:INTERNAL=$($script:Source.Replace('\', '/'))"
    "CMAKE_PROJECT_VERSION:STATIC=$Version"
    "SPOOL_IDENTITY:STRING=$Identity"))
  foreach ($k in $Kinds) {
    $vst = Join-Path $dir "p\$($k.ToLowerInvariant())\VST3"
    [void](New-FakeBundle -VstDir $vst -KindName $k -Identity $Identity -Version $BundleVersion -Variant $Variant)
  }
  return $dir
}

function Get-TreeBundle {
  param([string]$Tree, [string]$Name)
  $found = @(Find-SpoolBundleDirs -Root $Tree | Where-Object { (Split-Path -Leaf $_) -eq "$Name.vst3" })
  Assert-That ($found.Count -eq 1) "the tree $Tree has $($found.Count) bundles named $Name.vst3"
  return $found[0]
}

function Get-ModulePath {
  param([string]$Bundle)
  $leaf = Split-Path -Leaf $Bundle
  return (Join-Path $Bundle (Get-SpoolBinaryRelPath -Name $leaf.Substring(0, $leaf.Length - 5)))
}

# The installed bundle holds exactly the source bundle's files, byte for byte, less the build-only
# ones (this file's own list).
function Assert-SameBundle {
  param([string]$Installed, [string]$Source)
  Assert-That (Test-Path -LiteralPath $Installed -PathType Container) "$Installed is not there"
  $diff = @(Compare-SpoolManifest -Expected @(Get-SpoolTreeManifest -Path $Source -ExcludeExtensions $script:BuildOnlyExtensions) `
                                  -Actual @(Get-SpoolTreeManifest -Path $Installed))
  Assert-That ($diff.Count -eq 0) ("$Installed differs from ${Source}: " + ($diff -join '; '))
}

function Assert-NoBuildOnlyFiles {
  param([string]$Path)
  $bad = @(Get-ChildItem -LiteralPath $Path -Recurse -File -Force | Where-Object { $script:BuildOnlyExtensions -contains $_.Extension.ToLowerInvariant() })
  Assert-That ($bad.Count -eq 0) ('build-only files were copied: ' + (@($bad | ForEach-Object { $_.FullName }) -join '; '))
}

# What a module's CodeView debug record (RSDS) says of its PDB: the PDB's GUID as 32 hex digits, its
# age and the path the linker wrote, or $null when the module was linked without /DEBUG.
function Get-ModulePdbRecord {
  param([string]$Path)
  $bytes = [System.IO.File]::ReadAllBytes($Path)
  $pe = [BitConverter]::ToInt32($bytes, 0x3C)
  if ([BitConverter]::ToUInt32($bytes, $pe) -ne 0x00004550) { throw "$Path is not a PE image" }
  $sectionCount = [BitConverter]::ToUInt16($bytes, $pe + 6)
  $optionalSize = [BitConverter]::ToUInt16($bytes, $pe + 20)
  $optional = $pe + 24
  $directories = if ([BitConverter]::ToUInt16($bytes, $optional) -eq 0x20B) { $optional + 112 } else { $optional + 96 }
  $debugRva = [int64][BitConverter]::ToUInt32($bytes, $directories + 6 * 8)     # IMAGE_DIRECTORY_ENTRY_DEBUG
  $debugSize = [int64][BitConverter]::ToUInt32($bytes, $directories + 6 * 8 + 4)
  if ($debugRva -eq 0) { return $null }
  $debugAt = -1
  for ($i = 0; $i -lt $sectionCount; $i++) {
    $s = $optional + $optionalSize + 40 * $i
    $va = [int64][BitConverter]::ToUInt32($bytes, $s + 12)
    $span = [Math]::Max([int64][BitConverter]::ToUInt32($bytes, $s + 8), [int64][BitConverter]::ToUInt32($bytes, $s + 16))
    if ($debugRva -ge $va -and $debugRva -lt $va + $span) { $debugAt = [int64][BitConverter]::ToUInt32($bytes, $s + 20) + ($debugRva - $va) }
  }
  if ($debugAt -lt 0) { return $null }
  for ($d = $debugAt; $d -lt $debugAt + $debugSize; $d += 28) {
    if ([BitConverter]::ToUInt32($bytes, [int]($d + 12)) -ne 2) { continue }      # IMAGE_DEBUG_TYPE_CODEVIEW
    $at = [int][BitConverter]::ToUInt32($bytes, [int]($d + 24))
    if ([BitConverter]::ToUInt32($bytes, $at) -ne 0x53445352) { continue }        # 'RSDS'
    $end = [Array]::IndexOf($bytes, [byte]0, $at + 24)
    return [pscustomobject]@{
      Guid = (-join ($bytes[($at + 4)..($at + 19)] | ForEach-Object { '{0:x2}' -f $_ }))
      Age  = [BitConverter]::ToUInt32($bytes, $at + 20)
      Path = [System.Text.Encoding]::UTF8.GetString($bytes, $at + 24, $end - $at - 24)
    }
  }
  return $null
}

# The GUID of a PDB as 32 hex digits (in the byte order of Get-ModulePdbRecord), read from its
# information stream (stream 1 of the MSF 7.0 container), or $null if it is not such a file. A
# debugger takes a PDB for a module only if the two GUIDs agree.
function Get-PdbGuid {
  param([string]$Path)
  $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]'ReadWrite, Delete')
  try {
    $br = New-Object System.IO.BinaryReader $fs
    if ([System.Text.Encoding]::ASCII.GetString($br.ReadBytes(32)) -notlike 'Microsoft C/C++ MSF 7.00*') { return $null }
    $blockSize = [int64]$br.ReadUInt32()
    [void]$br.ReadUInt32(); [void]$br.ReadUInt32()                               # free block map, block count
    $directoryBytes = [int64]$br.ReadUInt32()
    [void]$br.ReadUInt32()
    $blockMap = [int64]$br.ReadUInt32()
    $fs.Position = $blockMap * $blockSize
    $directoryBlocks = @(for ($i = 0; $i -lt [Math]::Ceiling($directoryBytes / $blockSize); $i++) { [int64]$br.ReadUInt32() })
    $directory = New-Object System.IO.MemoryStream
    foreach ($b in $directoryBlocks) {
      $fs.Position = $b * $blockSize
      $chunk = $br.ReadBytes([int]$blockSize)
      $directory.Write($chunk, 0, $chunk.Length)
    }
    $dir = $directory.ToArray()
    $streamCount = [BitConverter]::ToUInt32($dir, 0)
    if ($streamCount -lt 2) { return $null }
    $size0 = [int64][BitConverter]::ToUInt32($dir, 4)
    if ($size0 -eq 0xFFFFFFFFL) { $size0 = 0 }
    # The block lists follow the sizes, stream by stream: stream 1's comes after stream 0's.
    $stream1 = [int64][BitConverter]::ToUInt32($dir, [int](4 + 4 * $streamCount + 4 * [Math]::Ceiling($size0 / $blockSize)))
    $fs.Position = $stream1 * $blockSize + 12                                     # version, signature, age
    return (-join ($br.ReadBytes(16) | ForEach-Object { '{0:x2}' -f $_ }))
  } finally { $fs.Dispose() }
}

function Assert-NoLeftovers {
  param([string]$Dest)
  if (-not (Test-Path -LiteralPath $Dest)) { return }
  $left = @(Get-ChildItem -LiteralPath $Dest -Directory -Force | Where-Object { $_.Name -match '\.(tmp|old)-' })
  Assert-That ($left.Count -eq 0) ("temporary folders were left in ${Dest}: " + (@($left | ForEach-Object { $_.Name }) -join ', '))
}

# ------------------------------------------------------------------------------------------------
# The self-test on synthetic build trees

function Invoke-SyntheticSuite {
  $script:Source = Join-Path $script:Work 'src'
  Write-TextFile -Path (Join-Path $script:Source 'plugins\deck\CMakeLists.txt') -Text '# synthetic source tree: declares the Deck'
  Write-TextFile -Path (Join-Path $script:Source 'plugins\probe\CMakeLists.txt') -Text '# synthetic source tree: declares the probe'
  $script:Vst = Join-Path $script:Work 'vst'                # stands in for C:\VST\VST3
  $script:DestDev = Join-Path $script:Vst 'Spool Dev'
  $script:DestRel = Join-Path $script:Vst 'Spool'
  $script:Releases = Join-Path $script:Work 'releases'
  $script:Refused = Join-Path $script:Work 'vst-refused'    # destinations that must stay absent
  $script:BDev = New-FakeBuildTree -Name 'b-dev' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck', 'ProbeInstrument', 'ProbeEffect')
  $script:BRel1 = New-FakeBuildTree -Name 'b-rel1' -Identity release -Version '0.1.0' -BuildType Release -Kinds @('Deck') -Variant 'r1'
  $script:BRel2 = New-FakeBuildTree -Name 'b-rel2' -Identity release -Version '0.2.0' -BuildType Release -Kinds @('Deck') -Variant 'r2'
  $script:DevArgs = @('-Identity', 'dev', '-BuildDir', $script:BDev, '-Destination', $script:DestDev)

  Invoke-Case 'kinds_match_cmake' {
    $text = [System.IO.File]::ReadAllText((Join-Path $script:Repo 'cmake\SpoolPlugin.cmake'))
    $declared = @{}
    foreach ($m in [regex]::Matches($text, '(?m)^set\(_SPOOL_KIND_(\w+)\s+"([^"]*)"\)')) { $declared[$m.Groups[1].Value] = @($m.Groups[2].Value -split ';') }
    Assert-That ($declared.Count -eq $SpoolKinds.Count) "cmake\SpoolPlugin.cmake declares $($declared.Count) kinds, tools\common.ps1 knows $($SpoolKinds.Count)"
    foreach ($k in $SpoolKinds) {
      Assert-That $declared.ContainsKey($k.Kind) "cmake\SpoolPlugin.cmake has no kind $($k.Kind)"
      $p = $declared[$k.Kind]
      $releaseCode = if ($k.ReleaseCode) { $k.ReleaseCode } else { '-' }
      Assert-That ($p[0] -ceq $releaseCode) "$($k.Kind): release code '$($p[0])' in CMake, '$releaseCode' in common.ps1"
      Assert-That ($p[1] -ceq $k.DevCode) "$($k.Kind): dev code '$($p[1])' in CMake, '$($k.DevCode)' in common.ps1"
      Assert-That ($p[2] -ceq $k.Base) "$($k.Kind): name '$($p[2])' in CMake, '$($k.Base)' in common.ps1"
    }
    Assert-That ($text -match 'set\(SPOOL_MANUFACTURER_CODE "Spol"\)' -and $SpoolManufacturerCode -ceq 'Spol') 'the manufacturer code differs'
    Assert-That ($text -match 'set\(SPOOL_COMPANY_NAME "Spool"\)' -and $SpoolVendor -ceq 'Spool') 'the company name differs'
    Assert-That ($text -match 'set\(product "\$\{base_name\} \(dev\)"\)') 'cmake\SpoolPlugin.cmake no longer names dev products "<name> (dev)"'
  }

  Invoke-Case 'build_only_extensions_cover_the_known_list' {
    foreach ($e in $script:BuildOnlyExtensions) {
      Assert-That ($SpoolBuildOnlyExtensions -ccontains $e) "tools\common.ps1's `$SpoolBuildOnlyExtensions no longer lists $e, so install.ps1 would install such files"
    }
  }

  Invoke-Case 'usage_errors' {
    $d = $script:DestDev
    $r = $script:Releases
    $calls = @(
      @{ A = @('-Destination', $d); T = '-Identity dev or -Identity release is required' }
      @{ A = @('-Identity', 'beta', '-Destination', $d); T = 'must be dev or release' }
      @{ A = @('-Identity', 'dev', '-Version', '0.1.0', '-BuildDir', $script:BDev, '-Destination', $d); T = '-Version is for -Identity release' }
      @{ A = @('-Identity', 'dev', '-Rollback', '-Destination', $d); T = 'nothing to roll back to' }
      @{ A = @('-Identity', 'dev', '-Rollback', '-Remove', '-Plugin', 'Deck', '-Destination', $d); T = 'cannot be used together' }
      @{ A = @('-Identity', 'dev', '-Preset', 'dev', '-BuildDir', $script:BDev, '-Destination', $d); T = 'not both' }
      @{ A = @('-Identity', 'dev', '-Plugin', 'Deck,Nope', '-BuildDir', $script:BDev, '-Destination', $d); T = "unknown plugin 'Nope'" }
      @{ A = @('-Identity', 'dev', '-Remove', '-Destination', $d); T = '-Remove needs -Plugin' }
      @{ A = @('-Identity', 'release', '-BuildDir', $script:BRel1, '-Destination', $script:DestRel, '-ReleasesDir', $r); T = 'needs -Version' }
      @{ A = @('-Identity', 'release', '-Version', '1.0', '-BuildDir', $script:BRel1, '-Destination', $script:DestRel, '-ReleasesDir', $r); T = 'must look like 0.1.0' }
      @{ A = @('-Identity', 'release', '-Version', '0.1.0', '-Plugin', 'Probe', '-BuildDir', $script:BRel1, '-Destination', $script:DestRel, '-ReleasesDir', $r); T = 'exists only for the dev identity' }
      @{ A = @('-Identity', 'release', '-Rollback', '-BuildDir', $script:BRel1, '-Destination', $script:DestRel, '-ReleasesDir', $r); T = 'uses no build tree' }
    )
    foreach ($c in $calls) {
      $res = Invoke-Installer -Arguments $c.A
      Assert-Exit $res 2 ('install.ps1 ' + ($c.A -join ' '))
      Assert-Output $res ([regex]::Escape($c.T))
    }
    # A misspelt parameter is rejected by PowerShell itself, so it can never fall through to the real folder.
    $res = Invoke-Installer -Arguments ($script:DevArgs + @('-Destinaton', $d))
    Assert-Exit $res 1 'a misspelt parameter'
    Assert-That (-not (Test-Path -LiteralPath $script:Vst)) 'a call with bad arguments changed something'
  }

  Invoke-Case 'dev_dry_run_lists_actions_and_changes_nothing' {
    $res = Invoke-Installer -Arguments ($script:DevArgs + @('-DryRun'))
    Assert-Exit $res 0 'the dry run'
    foreach ($p in @('would create', 'would copy .*Spool Deck \(dev\)\.vst3\.tmp-', 'would rename .*-> Spool Deck \(dev\)\.vst3', 'DRY RUN: every check passed')) { Assert-Output $res $p }
    Assert-That ($res.Text -notmatch 'Probe') 'the dry run planned more than the main plugins'
    Assert-That (-not (Test-Path -LiteralPath $script:Vst)) 'the dry run created the destination'
  }

  Invoke-Case 'dev_install_copies_the_bundle_and_no_symbols' {
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 0 'the dev install'
    Assert-Output $res 'Installed into'
    Assert-Output $res 'Symbols stay beside the build'
    $source = Get-TreeBundle -Tree $script:BDev -Name 'Spool Deck (dev)'
    Assert-SameBundle -Installed (Join-Path $script:DestDev 'Spool Deck (dev).vst3') -Source $source
    Assert-NoBuildOnlyFiles -Path $script:Vst
    Assert-NoLeftovers -Dest $script:DestDev
    Assert-That (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $source) 'Spool Deck (dev).pdb')) 'the PDB is no longer beside the build'
    $installed = @(Get-ChildItem -LiteralPath $script:DestDev -Force | ForEach-Object { $_.Name })
    Assert-That ($installed.Count -eq 1) ('the destination holds more than the Deck: ' + ($installed -join ', '))
  }

  Invoke-Case 'dev_dry_run_over_an_install_changes_nothing' {
    $before = Get-Snapshot -Path $script:Vst
    $res = Invoke-Installer -Arguments ($script:DevArgs + @('-DryRun'))
    Assert-Exit $res 0 'the dry run'
    Assert-Output $res 'would move aside'
    Assert-Output $res 'would delete .*the copy installed before'
    Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'the dry run changed the destination'
  }

  Invoke-Case 'dev_reinstall_replaces_the_bundle' {
    $source = Get-TreeBundle -Tree $script:BDev -Name 'Spool Deck (dev)'
    Add-Overlay -Path (Get-ModulePath -Bundle $source) -Text ' rebuilt'
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 0 'the reinstall'
    Assert-Output $res 'move aside'
    Assert-SameBundle -Installed (Join-Path $script:DestDev 'Spool Deck (dev).vst3') -Source $source
    Assert-NoLeftovers -Dest $script:DestDev
  }

  Invoke-Case 'leftovers_of_an_interrupted_run_are_deleted' {
    $tmp = Join-Path $script:DestDev 'Spool Deck (dev).vst3.tmp-0123456789ab'
    $old = Join-Path $script:DestDev 'Spool Probe Effect (dev).vst3.old-abcdef012345'
    $keep = @((Join-Path $script:DestDev 'Spool Deck (dev).vst3.backup'), (Join-Path $script:DestDev 'Other.vst3'))
    foreach ($d in @($tmp, $old) + $keep) { Write-TextFile -Path (Join-Path $d 'Contents\x86_64-win\x.vst3') -Text 'x' }
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 0 'the install with leftovers present'
    Assert-Output $res 'left by an interrupted run'
    Assert-That (-not (Test-Path -LiteralPath $tmp)) "$tmp is still there"
    Assert-That (-not (Test-Path -LiteralPath $old)) "$old is still there"
    foreach ($k in $keep) {
      Assert-That (Test-Path -LiteralPath (Join-Path $k 'Contents\x86_64-win\x.vst3')) "$k, which is not the script's, was touched"
      [void](Remove-SpoolDirectory -Path $k)
    }
  }

  Invoke-Case 'refuses_while_a_dummy_process_holds_the_module' {
    $module = Get-ModulePath -Bundle (Join-Path $script:DestDev 'Spool Deck (dev).vst3')
    $before = Get-Snapshot -Path $script:Vst
    $holder = Start-Holder -Module $module
    $holderId = $holder.Process.Id
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 3 'the install while the module is held'
    Assert-Output $res "\(pid $holderId\) has .*Spool Deck \(dev\)\.vst3 loaded"
    Assert-Output $res 'cannot be opened for writing'
    Assert-Output $res 'Nothing was changed'
    $res = Invoke-Installer -Arguments ($script:DevArgs + @('-DryRun'))
    Assert-Exit $res 3 'the dry run while the module is held'
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-Remove', '-Plugin', 'Deck', '-Destination', $script:DestDev)
    Assert-Exit $res 3 'the removal while the module is held'
    Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'a refused run changed the destination'
    Stop-Holder -Holder $holder
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 0 'the install once the dummy let go'
  }

  Invoke-Case 'refuses_while_held_through_a_junction' {
    # FL loads plugins through C:\Program Files\Common Files\VST3, a junction to C:\VST\VST3.
    $link = Join-Path $script:Work 'vst-link'
    New-Link -Path $link -Target $script:Vst
    try {
      $viaLink = Get-ModulePath -Bundle (Join-Path $link 'Spool Dev\Spool Deck (dev).vst3')
      $before = Get-Snapshot -Path $script:Vst
      $holder = Start-Holder -Module $viaLink
      $res = Invoke-Installer -Arguments $script:DevArgs
      Assert-Exit $res 3 'the install while the module is held through a junction'
      Assert-Output $res ("\(pid $($holder.Process.Id)\) has " + [regex]::Escape($viaLink) + ' loaded')
      Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'a refused run changed the destination'
    } finally {
      Stop-Holders
      Remove-Links
    }
  }

  Invoke-Case 'refuses_while_held_unseen_by_the_module_scan' {
    # FL Studio run elevated: install.ps1 cannot read its module list, so only the write probe finds
    # the module it holds. The dummy maps the installed module as an image resource, which locks the
    # file as a load does but leaves it out of the dummy's module list.
    $module = Get-ModulePath -Bundle (Join-Path $script:DestDev 'Spool Deck (dev).vst3')
    $before = Get-Snapshot -Path $script:Vst
    $holder = Start-Holder -Module $module -ImageResource
    $holderId = $holder.Process.Id
    $seen = @(Find-SpoolModuleHolders -Paths @($module) | Where-Object { $_.Id -eq $holderId })
    Assert-That ($seen.Count -eq 0) "the module scan sees the dummy (pid $holderId), so this case does not test the write probe"
    $calls = @(
      @{ A = $script:DevArgs; What = 'the install' }
      @{ A = ($script:DevArgs + @('-DryRun')); What = 'the dry run' }
      @{ A = @('-Identity', 'dev', '-Remove', '-Plugin', 'Deck', '-Destination', $script:DestDev); What = 'the removal' }
    )
    foreach ($c in $calls) {
      $res = Invoke-Installer -Arguments $c.A
      Assert-Exit $res 3 "$($c.What) while a holder the module scan cannot see maps the module"
      Assert-Output $res ([regex]::Escape($module) + ' cannot be opened for writing: \S')
      Assert-Output $res 'Nothing was changed'
      Assert-That ($res.Text -notmatch "\(pid $holderId\)") "$($c.What) names the dummy (pid $holderId), which the module scan cannot see. Output:`n$($res.Text)"
    }
    Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'a refused run changed the destination'
    Stop-Holder -Holder $holder
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 0 'the install once the dummy let go'
  }

  Invoke-Case 'a_second_run_in_the_same_folder_refuses' {
    $mutex = New-Object System.Threading.Mutex($false, (Get-SpoolInstallLockName -Path $script:DestDev))
    Assert-That ($mutex.WaitOne(0)) 'the test could not take the install lock of the destination'
    try {
      $before = Get-Snapshot -Path $script:Vst
      $res = Invoke-Installer -Arguments $script:DevArgs
      Assert-Exit $res 3 'an install while another run works in the destination'
      Assert-Output $res 'another install\.ps1 run is working in'
      Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'the refused run changed the destination'
    } finally {
      $mutex.ReleaseMutex()
      $mutex.Dispose()
    }
    $res = Invoke-Installer -Arguments $script:DevArgs
    Assert-Exit $res 0 'the install once the destination is free'
  }

  Invoke-Case 'a_linked_bundle_is_refused_and_a_linked_leftover_only_unlinked' {
    $dest = Join-Path $script:Work 'vst-linked\Spool Dev'
    $elsewhere = Join-Path $script:Work 'elsewhere'
    $target = New-FakeBundle -VstDir (Join-Path $elsewhere 'VST3x') -KindName 'Deck' -Identity dev -Version '0.1.0' -Variant 'elsewhere'
    [void][System.IO.Directory]::CreateDirectory($dest)
    $link = Join-Path $dest 'Spool Deck (dev).vst3'
    New-Link -Path $link -Target $target
    $before = Get-Snapshot -Path $elsewhere
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-BuildDir', $script:BDev, '-Destination', $dest)
    Assert-Exit $res 3 'an install over a linked bundle'
    Assert-Output $res 'is a junction or link'
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-Remove', '-Plugin', 'Deck', '-Destination', $dest)
    Assert-Exit $res 3 'removing a linked bundle'
    Assert-That (Test-SpoolLink -Path $link) 'the link is gone'
    [System.IO.Directory]::Delete($link)
    # A link with a leftover's name: unlinked, and nothing behind it touched.
    $leftover = Join-Path $dest 'Spool Deck (dev).vst3.old-0123456789ab'
    New-Link -Path $leftover -Target $target
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-BuildDir', $script:BDev, '-Destination', $dest)
    Assert-Exit $res 0 'an install with a linked leftover present'
    Assert-That (-not (Test-Path -LiteralPath $leftover)) 'the linked leftover is still there'
    Assert-That ((Get-Snapshot -Path $elsewhere) -eq $before) 'something behind a link was changed'
  }

  Invoke-Case 'probe_installs_on_request_and_is_removed' {
    $res = Invoke-Installer -Arguments ($script:DevArgs + @('-Plugin', 'Probe'))
    Assert-Exit $res 0 'the probe install'
    foreach ($n in @('Spool Probe Instrument (dev)', 'Spool Probe Effect (dev)')) {
      Assert-SameBundle -Installed (Join-Path $script:DestDev "$n.vst3") -Source (Get-TreeBundle -Tree $script:BDev -Name $n)
    }
    $deck = Get-Snapshot -Path (Join-Path $script:DestDev 'Spool Deck (dev).vst3')
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-Remove', '-Plugin', 'Probe', '-Destination', $script:DestDev, '-DryRun')
    Assert-Exit $res 0 'the removal dry run'
    Assert-That (Test-Path -LiteralPath (Join-Path $script:DestDev 'Spool Probe Effect (dev).vst3')) 'the removal dry run removed something'
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-Remove', '-Plugin', 'Probe', '-Destination', $script:DestDev)
    Assert-Exit $res 0 'the probe removal'
    Assert-Output $res 'Removed from'
    foreach ($n in @('Spool Probe Instrument (dev)', 'Spool Probe Effect (dev)')) {
      Assert-That (-not (Test-Path -LiteralPath (Join-Path $script:DestDev "$n.vst3"))) "$n is still installed"
    }
    Assert-That ((Get-Snapshot -Path (Join-Path $script:DestDev 'Spool Deck (dev).vst3')) -eq $deck) 'removing the probe touched the Deck'
    Assert-NoLeftovers -Dest $script:DestDev
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-Remove', '-Plugin', 'Probe', '-Destination', $script:DestDev)
    Assert-Exit $res 0 'removing what is not installed'
    Assert-Output $res 'Nothing to remove'
  }

  Invoke-Case 'a_failed_copy_changes_nothing' {
    $extra = Join-Path (Get-TreeBundle -Tree $script:BDev -Name 'Spool Deck (dev)') 'Contents\Resources\extra.txt'
    Write-TextFile -Path $extra -Text 'a file the copy cannot read'
    $before = Get-Snapshot -Path $script:Vst
    $lock = [System.IO.File]::Open($extra, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::None)
    try {
      $res = Invoke-Installer -Arguments $script:DevArgs
      Assert-Exit $res 4 'an install whose copy fails'
      Assert-Output $res 'FAILED: copying into .* failed: .*Nothing was installed and the copies were deleted'
    } finally {
      $lock.Dispose()
    }
    Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'the failed install changed the destination'
    [System.IO.File]::Delete($extra)
    # Now with two bundles: the first is copied in full before the second fails, and its copy must go.
    $extra = Join-Path (Get-TreeBundle -Tree $script:BDev -Name 'Spool Probe Effect (dev)') 'Contents\Resources\extra.txt'
    Write-TextFile -Path $extra -Text 'a file the copy cannot read'
    $lock = [System.IO.File]::Open($extra, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::None)
    try {
      $res = Invoke-Installer -Arguments ($script:DevArgs + @('-Plugin', 'Probe'))
      Assert-Exit $res 4 'an install whose second copy fails'
      Assert-Output $res 'copy +.*Spool Probe Instrument \(dev\)\.vst3\.tmp-'
      Assert-Output $res 'Nothing was installed and the copies were deleted'
    } finally {
      $lock.Dispose()
    }
    Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'the failed install left something in the destination'
    [System.IO.File]::Delete($extra)
  }

  Invoke-Case 'a_failed_swap_puts_every_bundle_back' {
    $res = Invoke-Installer -Arguments ($script:DevArgs + @('-Plugin', 'Probe'))
    Assert-Exit $res 0 'the probe install'
    foreach ($n in @('Spool Probe Instrument (dev)', 'Spool Probe Effect (dev)')) {
      Add-Overlay -Path (Get-ModulePath -Bundle (Get-TreeBundle -Tree $script:BDev -Name $n)) -Text ' rebuilt'
    }
    $before = Get-Snapshot -Path $script:Vst
    # A file held open in the second bundle keeps it from being moved aside, after the first bundle
    # has been swapped; the first must then be put back.
    $held = Join-Path $script:DestDev 'Spool Probe Effect (dev).vst3\Contents\Resources\moduleinfo.json'
    $lock = [System.IO.File]::Open($held, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::Read)
    try {
      $res = Invoke-Installer -Arguments ($script:DevArgs + @('-Plugin', 'Probe'))
      Assert-Exit $res 4 'an install whose second swap fails'
      Assert-Output $res 'put back +.*Spool Probe Instrument \(dev\)\.vst3'
      Assert-Output $res 'FAILED: a rename in .* failed: .*Every bundle is as it was before this run\.'
    } finally {
      $lock.Dispose()
    }
    Assert-That ((Get-Snapshot -Path $script:Vst) -eq $before) 'the failed install did not leave every bundle as it was'
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-Remove', '-Plugin', 'Probe', '-Destination', $script:DestDev)
    Assert-Exit $res 0 'removing the probe again'
  }

  Invoke-Case 'build_tree_refusals' {
    $refused = Join-Path $script:Refused 'Spool Dev'
    $refusedRel = Join-Path $script:Refused 'Spool'
    $none = New-FakeBuildTree -Name 'b-none' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo
    $dup = New-FakeBuildTree -Name 'b-dup' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck')
    [void](New-FakeBundle -VstDir (Join-Path $dup 'other\VST3') -KindName 'Deck' -Identity dev -Version '0.1.0')
    $mixed = New-FakeBuildTree -Name 'b-mixed' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck')
    [void](New-FakeBundle -VstDir (Join-Path $mixed 'stale\VST3') -KindName 'Deck' -Identity release -Version '0.1.0')
    $unknown = New-FakeBuildTree -Name 'b-unknown' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck')
    Write-TextFile -Path (Join-Path $unknown 'x\VST3\Mystery.vst3\Contents\Resources\moduleinfo.json') -Text '{}'
    $badCid = New-FakeBuildTree -Name 'b-badcid' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo
    [void](New-FakeBundle -VstDir (Join-Path $badCid 'plugins\deck\VST3') -KindName 'Deck' -Identity dev -Version '0.1.0' -Code 'Sdck')
    $notPe = New-FakeBuildTree -Name 'b-notpe' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck')
    [System.IO.File]::WriteAllText((Get-ModulePath -Bundle (Get-TreeBundle -Tree $notPe -Name 'Spool Deck (dev)')), 'not a module')
    $rwdi = New-FakeBuildTree -Name 'b-relrwdi' -Identity release -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck')
    $badVer = New-FakeBuildTree -Name 'b-badver' -Identity release -Version '0.1.0' -BuildType Release -Kinds @('Deck') -BundleVersion '0.0.9'
    $empty = Join-Path $script:Work 'b-empty'
    [void][System.IO.Directory]::CreateDirectory($empty)
    $calls = @(
      @{ A = @('-Identity', 'dev', '-BuildDir', $empty, '-Destination', $refused); T = 'is not a configured build tree' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $script:BRel1, '-Destination', $refused); T = 'builds the release identity, not dev' }
      @{ A = @('-Identity', 'release', '-Version', '0.1.0', '-BuildDir', $script:BDev, '-Destination', $refusedRel, '-ReleasesDir', (Join-Path $script:Refused 'releases')); T = 'builds the dev identity, not release' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $none, '-Destination', $refused); T = 'Spool Deck (dev).vst3 is not in the build' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $dup, '-Destination', $refused); T = 'Spool Deck (dev).vst3 is there 2 times' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $mixed, '-Destination', $refused); T = 'is a release bundle in a dev build tree' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $unknown, '-Destination', $refused); T = 'Mystery.vst3 is not a Spool bundle' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $badCid, '-Destination', $refused); T = 'does not end in 53706F6C53646476' }
      @{ A = @('-Identity', 'dev', '-BuildDir', $notPe, '-Destination', $refused); T = 'is not a PE image, not an x64 module' }
      @{ A = @('-Identity', 'release', '-Version', '0.1.0', '-BuildDir', $rwdi, '-Destination', $refusedRel, '-ReleasesDir', (Join-Path $script:Refused 'releases')); T = 'is a RelWithDebInfo build' }
      @{ A = @('-Identity', 'release', '-Version', '0.3.0', '-BuildDir', $script:BRel2, '-Destination', $refusedRel, '-ReleasesDir', (Join-Path $script:Refused 'releases')); T = 'builds version 0.2.0, not 0.3.0' }
      @{ A = @('-Identity', 'release', '-Version', '0.1.0', '-BuildDir', $badVer, '-Destination', $refusedRel, '-ReleasesDir', (Join-Path $script:Refused 'releases')); T = 'says version 0.0.9, not 0.1.0' }
    )
    foreach ($c in $calls) {
      $res = Invoke-Installer -Arguments $c.A
      Assert-Exit $res 3 ('install.ps1 ' + ($c.A -join ' '))
      Assert-Output $res ([regex]::Escape($c.T))
    }
    Assert-That (-not (Test-Path -LiteralPath $script:Refused)) 'a refused install created something'
  }

  Invoke-Case 'a_nested_build_tree_is_not_searched' {
    $outer = New-FakeBuildTree -Name 'b-nest' -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck') -Variant 'outer'
    [void](New-FakeBuildTree -Name 'inner' -Under $outer -Identity dev -Version '0.1.0' -BuildType RelWithDebInfo -Kinds @('Deck') -Variant 'inner')
    $dest = Join-Path $script:Work 'vst-nested\Spool Dev'
    $res = Invoke-Installer -Arguments @('-Identity', 'dev', '-BuildDir', $outer, '-Destination', $dest)
    Assert-Exit $res 0 'the install from a tree holding a nested build tree'
    $outerBundle = @(Find-SpoolBundleDirs -Root $outer)
    Assert-That ($outerBundle.Count -eq 1) "the outer tree should show 1 bundle, not $($outerBundle.Count)"
    Assert-SameBundle -Installed (Join-Path $dest 'Spool Deck (dev).vst3') -Source $outerBundle[0]
  }

  $relArgs1 = @('-Identity', 'release', '-Version', '0.1.0', '-BuildDir', $script:BRel1, '-Destination', $script:DestRel, '-ReleasesDir', $script:Releases)
  $relArgs2 = @('-Identity', 'release', '-Version', '0.2.0', '-BuildDir', $script:BRel2, '-Destination', $script:DestRel, '-ReleasesDir', $script:Releases)
  $rollbackArgs = @('-Identity', 'release', '-Rollback', '-Destination', $script:DestRel, '-ReleasesDir', $script:Releases)

  Invoke-Case 'release_dry_run_changes_nothing' {
    $res = Invoke-Installer -Arguments ($relArgs1 + @('-DryRun'))
    Assert-Exit $res 0 'the release dry run'
    Assert-Output $res 'would archive Spool Deck\.vst3, symbols\\ with 1 PDB and release\.json -> .*releases\\0\.1\.0, then verify'
    Assert-Output $res 'would copy .*releases\\0\.1\.0\\Spool Deck\.vst3 -> '
    Assert-That (-not (Test-Path -LiteralPath $script:Releases)) 'the dry run created the archive'
    Assert-That (-not (Test-Path -LiteralPath $script:DestRel)) 'the dry run created the destination'
  }

  Invoke-Case 'release_install_archives_then_installs' {
    $devBefore = Get-Snapshot -Path $script:DestDev
    $res = Invoke-Installer -Arguments $relArgs1
    Assert-Exit $res 0 'the release install'
    Assert-Output $res 'Archived in .*releases\\0\.1\.0: the bundles as installed and release\.json, symbols\\ with the PDBs'
    $archive = Join-Path $script:Releases '0.1.0'
    $source = Get-TreeBundle -Tree $script:BRel1 -Name 'Spool Deck'
    Assert-SameBundle -Installed (Join-Path $archive 'Spool Deck.vst3') -Source $source
    Assert-SameBundle -Installed (Join-Path $script:DestRel 'Spool Deck.vst3') -Source $source
    Assert-That (Test-Path -LiteralPath (Join-Path $archive 'symbols\Spool Deck.pdb')) 'the archive has no symbols\Spool Deck.pdb'
    Assert-NoBuildOnlyFiles -Path (Join-Path $archive 'Spool Deck.vst3')
    Assert-NoBuildOnlyFiles -Path $script:DestRel
    Assert-NoLeftovers -Dest $script:DestRel
    $record = [System.IO.File]::ReadAllText((Join-Path $archive 'release.json')) | ConvertFrom-Json
    Assert-That ($record.version -eq '0.1.0' -and $record.identity -eq 'release') 'release.json does not describe release 0.1.0'
    Assert-That (@($record.bundles).Count -eq 1 -and @($record.bundles)[0].name -eq 'Spool Deck') 'release.json does not list the Deck'
    $files = @(Get-SpoolTreeManifest -Path $archive | Where-Object { $_.Path -ne 'release.json' })
    Assert-That (@($record.files).Count -eq $files.Count) 'release.json does not list every file of the archive'
    Assert-That (@(Get-ChildItem -LiteralPath $script:Releases -Force).Count -eq 1) 'the archive folder holds more than releases\0.1.0'
    Assert-That ((Get-Snapshot -Path $script:DestDev) -eq $devBefore) 'the release install touched the dev folder'
  }

  Invoke-Case 'release_same_version_again_reuses_the_archive' {
    $res = Invoke-Installer -Arguments $relArgs1
    Assert-Exit $res 0 'installing 0.1.0 again'
    Assert-Output $res 'already holds this build'
    Assert-SameBundle -Installed (Join-Path $script:DestRel 'Spool Deck.vst3') -Source (Get-TreeBundle -Tree $script:BRel1 -Name 'Spool Deck')
  }

  Invoke-Case 'release_archive_is_never_overwritten' {
    $before = (Get-Snapshot -Path $script:Releases) + (Get-Snapshot -Path $script:DestRel)
    Add-Overlay -Path (Get-ModulePath -Bundle (Get-TreeBundle -Tree $script:BRel1 -Name 'Spool Deck')) -Text ' rebuilt'
    try {
      $res = Invoke-Installer -Arguments $relArgs1
      Assert-Exit $res 3 'installing a different build as 0.1.0'
      Assert-Output $res 'already holds a different build of 0\.1\.0'
      Assert-That (((Get-Snapshot -Path $script:Releases) + (Get-Snapshot -Path $script:DestRel)) -eq $before) 'the refused install changed the archive or the destination'
    } finally {
      [void](Remove-SpoolDirectory -Path $script:BRel1)
      $script:BRel1 = New-FakeBuildTree -Name 'b-rel1' -Identity release -Version '0.1.0' -BuildType Release -Kinds @('Deck') -Variant 'r1'
    }
  }

  Invoke-Case 'release_upgrade_installs_the_new_version' {
    $res = Invoke-Installer -Arguments $relArgs2
    Assert-Exit $res 0 'installing 0.2.0'
    Assert-SameBundle -Installed (Join-Path $script:DestRel 'Spool Deck.vst3') -Source (Get-TreeBundle -Tree $script:BRel2 -Name 'Spool Deck')
    Assert-SameBundle -Installed (Join-Path $script:Releases '0.2.0\Spool Deck.vst3') -Source (Get-TreeBundle -Tree $script:BRel2 -Name 'Spool Deck')
    Assert-NoLeftovers -Dest $script:DestRel
  }

  Invoke-Case 'rollback_dry_run_changes_nothing' {
    $before = (Get-Snapshot -Path $script:Releases) + (Get-Snapshot -Path $script:DestRel)
    $res = Invoke-Installer -Arguments ($rollbackArgs + @('-DryRun'))
    Assert-Exit $res 0 'the rollback dry run'
    Assert-Output $res 'rollback of the release install to 0\.1\.0'
    Assert-That (((Get-Snapshot -Path $script:Releases) + (Get-Snapshot -Path $script:DestRel)) -eq $before) 'the rollback dry run changed something'
  }

  Invoke-Case 'rollback_refuses_a_changed_archive' {
    $info = Join-Path $script:Releases '0.1.0\Spool Deck.vst3\Contents\Resources\moduleinfo.json'
    $original = [System.IO.File]::ReadAllText($info)
    $before = Get-Snapshot -Path $script:DestRel
    [System.IO.File]::WriteAllText($info, $original + ' ')
    try {
      $res = Invoke-Installer -Arguments $rollbackArgs
      Assert-Exit $res 3 'the rollback to a changed archive'
      Assert-Output $res 'is not as it was written'
      Assert-That ((Get-Snapshot -Path $script:DestRel) -eq $before) 'the refused rollback changed the destination'
    } finally {
      [System.IO.File]::WriteAllText($info, $original)
    }
  }

  Invoke-Case 'rollback_refuses_while_the_module_is_held' {
    $before = Get-Snapshot -Path $script:DestRel
    $holder = Start-Holder -Module (Get-ModulePath -Bundle (Join-Path $script:DestRel 'Spool Deck.vst3'))
    $res = Invoke-Installer -Arguments $rollbackArgs
    Assert-Exit $res 3 'the rollback while the module is held'
    Assert-Output $res "\(pid $($holder.Process.Id)\) has .*Spool Deck\.vst3 loaded"
    Assert-That ((Get-Snapshot -Path $script:DestRel) -eq $before) 'the refused rollback changed the destination'
  }

  Invoke-Case 'rollback_reinstalls_the_previous_release' {
    $res = Invoke-Installer -Arguments $rollbackArgs
    Assert-Exit $res 0 'the rollback'
    Assert-Output $res 'rollback of the release install to 0\.1\.0'
    Assert-SameBundle -Installed (Join-Path $script:DestRel 'Spool Deck.vst3') -Source (Join-Path $script:Releases '0.1.0\Spool Deck.vst3')
    Assert-SameBundle -Installed (Join-Path $script:DestRel 'Spool Deck.vst3') -Source (Get-TreeBundle -Tree $script:BRel1 -Name 'Spool Deck')
    Assert-NoLeftovers -Dest $script:DestRel
  }

  Invoke-Case 'rollback_with_nothing_older_refuses' {
    $res = Invoke-Installer -Arguments $rollbackArgs
    Assert-Exit $res 3 'a second rollback'
    Assert-Output $res 'no archived release is older than the installed 0\.1\.0'
  }

  Invoke-Case 'rollback_to_a_named_release' {
    $res = Invoke-Installer -Arguments ($rollbackArgs + @('-Version', '0.2.0'))
    Assert-Exit $res 0 'the rollback to 0.2.0'
    Assert-SameBundle -Installed (Join-Path $script:DestRel 'Spool Deck.vst3') -Source (Get-TreeBundle -Tree $script:BRel2 -Name 'Spool Deck')
    $res = Invoke-Installer -Arguments ($rollbackArgs + @('-Version', '0.9.0'))
    Assert-Exit $res 3 'a rollback to a version never archived'
    Assert-Output $res '0\.9\.0 is not an archived release'
  }

  Invoke-Case 'the_dev_and_release_folders_stay_apart' {
    $dev = @(Get-ChildItem -LiteralPath $script:DestDev -Force | ForEach-Object { $_.Name })
    $rel = @(Get-ChildItem -LiteralPath $script:DestRel -Force | ForEach-Object { $_.Name })
    Assert-That (($dev -join '|') -eq 'Spool Deck (dev).vst3') ('the dev folder holds: ' + ($dev -join ', '))
    Assert-That (($rel -join '|') -eq 'Spool Deck.vst3') ('the release folder holds: ' + ($rel -join ', '))
    $vst = @(Get-ChildItem -LiteralPath $script:Vst -Force | ForEach-Object { $_.Name } | Sort-Object)
    Assert-That (($vst -join '|') -eq 'Spool|Spool Dev') ('the VST3 stand-in holds: ' + ($vst -join ', '))
  }
}

# ------------------------------------------------------------------------------------------------
# A real build tree's own bundles

function Invoke-BuildTreeSuite {
  $tree = ConvertTo-SpoolFullPath $BuildDir
  $treeInfo = Get-SpoolBuildInfo -BuildDir $tree
  $treeId = if ($Identity) { $Identity } else { $treeInfo.Identity }
  $treeVersion = if ($Version) { $Version } else { $treeInfo.Version }
  $treeKinds = @(Resolve-SpoolPluginSelection -Identity $treeId -SourceDir $treeInfo.SourceDir)
  $treeBundles = @(Find-SpoolBundles -BuildDir $tree -Identity $treeId -Kinds $treeKinds)
  $treeVst = Join-Path $script:Work 'vst'
  $treeDest = Join-Path $treeVst $(if ($treeId -eq 'dev') { 'Spool Dev' } else { 'Spool' })
  $treeArgs = @('-Identity', $treeId, '-BuildDir', $tree, '-Destination', $treeDest)
  if ($treeId -eq 'release') { $treeArgs += @('-Version', $treeVersion, '-ReleasesDir', (Join-Path $script:Work 'releases')) }
  $treeSymbols = @($treeBundles | ForEach-Object { $_.Symbols } | Where-Object { $_ })
  Write-Host ("build tree {0}: {1} identity, bundles {2}" -f $tree, $treeId, (@($treeBundles | ForEach-Object { $_.Name }) -join ', '))

  Invoke-Case 'build_tree_keeps_the_pdb_of_each_module_beside_it' {
    # Crash dumps of this build (WER LocalDumps are on for every program on this PC) can be
    # symbolised only with the PDB its module was linked with. Every build type keeps it beside the
    # bundle: RelWithDebInfo by CMake's default, Release through cmake\SpoolPlugin.cmake.
    foreach ($b in $treeBundles) {
      $pdb = Join-Path (Split-Path -Parent $b.Path) "$($b.Name).pdb"
      $record = Get-ModulePdbRecord -Path $b.Binary
      Assert-That ($null -ne $record) "$($b.Binary) has no CodeView record: this $($treeInfo.BuildType) build linked it without /DEBUG, so no PDB matches it"
      Assert-That ((Split-Path -Leaf $record.Path) -eq "$($b.Name).pdb") "$($b.Binary) names the PDB $($record.Path), not $($b.Name).pdb"
      if ($treeInfo.BuildType -eq 'Release') {
        # A release module records its PDB by file name alone (/PDBALTPATH:%_PDB%), so the build path and the
        # Windows user name in it do not travel with the module; a debugger finds the PDB through its symbol path.
        Assert-That ($record.Path -ceq "$($b.Name).pdb") "$($b.Binary) records its PDB as $($record.Path): a release module names it by its file name alone (/PDBALTPATH:%_PDB% in cmake\SpoolPlugin.cmake)"
      }
      Assert-That (Test-Path -LiteralPath $pdb -PathType Leaf) "there is no $pdb beside the bundle"
      $pdbGuid = Get-PdbGuid -Path $pdb
      Assert-That ($pdbGuid -eq $record.Guid) "$pdb has GUID $pdbGuid, but $($b.Binary) was linked with the PDB of GUID $($record.Guid); a debugger would not take it"
      Assert-That ($b.Symbols -contains $pdb) "tools\common.ps1 does not report $pdb as the symbols of $($b.Name)"
    }
  }

  Invoke-Case 'build_tree_dry_run' {
    $res = Invoke-Installer -Arguments ($treeArgs + @('-DryRun'))
    Assert-Exit $res 0 'the dry run'
    Assert-Output $res 'DRY RUN: every check passed'
    if ($treeId -eq 'release' -and $treeSymbols.Count -gt 0) {
      Assert-Output $res ('would archive .*symbols\\ with ' + $treeSymbols.Count + ' PDB')
    }
    Assert-That (-not (Test-Path -LiteralPath $treeVst)) 'the dry run created the destination'
  }

  Invoke-Case 'build_tree_install' {
    $res = Invoke-Installer -Arguments $treeArgs
    Assert-Exit $res 0 'the install'
    foreach ($b in $treeBundles) { Assert-SameBundle -Installed (Join-Path $treeDest "$($b.Name).vst3") -Source $b.Path }
    Assert-NoBuildOnlyFiles -Path $treeVst
    Assert-NoLeftovers -Dest $treeDest
    foreach ($s in $treeSymbols) { Assert-That (Test-Path -LiteralPath $s) "$s is no longer beside the build" }
    if ($treeId -eq 'release') {
      $archive = Join-Path $script:Work "releases\$treeVersion"
      foreach ($b in $treeBundles) {
        Assert-SameBundle -Installed (Join-Path $archive "$($b.Name).vst3") -Source $b.Path
        Assert-NoBuildOnlyFiles -Path (Join-Path $archive "$($b.Name).vst3")
      }
      # The archive keeps a byte-for-byte copy of each PDB in symbols\, for dumps of this release.
      foreach ($s in $treeSymbols) {
        $kept = Join-Path $archive ('symbols\' + (Split-Path -Leaf $s))
        Assert-That (Test-Path -LiteralPath $kept -PathType Leaf) "the archive has no $kept"
        Assert-That ((Get-FileHash -LiteralPath $kept -Algorithm SHA256).Hash -eq (Get-FileHash -LiteralPath $s -Algorithm SHA256).Hash) "$kept differs from $s"
      }
      if ($treeSymbols.Count -gt 0) { Assert-Output $res 'symbols\\ with the PDBs for crash dumps' }
    }
  }

  Invoke-Case 'build_tree_reinstall' {
    $res = Invoke-Installer -Arguments $treeArgs
    Assert-Exit $res 0 'the reinstall'
    Assert-Output $res 'move aside'
    foreach ($b in $treeBundles) { Assert-SameBundle -Installed (Join-Path $treeDest "$($b.Name).vst3") -Source $b.Path }
    Assert-NoLeftovers -Dest $treeDest
  }

  Invoke-Case 'build_tree_refuses_while_a_dummy_process_holds_the_module' {
    $before = Get-Snapshot -Path $treeVst
    $held = Get-ModulePath -Bundle (Join-Path $treeDest "$($treeBundles[0].Name).vst3")
    $holder = Start-Holder -Module $held -NoCode
    $res = Invoke-Installer -Arguments $treeArgs
    Assert-Exit $res 3 'the install while the module is held'
    Assert-Output $res ("\(pid $($holder.Process.Id)\) has " + [regex]::Escape($held) + ' loaded')
    Assert-That ((Get-Snapshot -Path $treeVst) -eq $before) 'the refused install changed the destination'
    Stop-Holder -Holder $holder
    $res = Invoke-Installer -Arguments $treeArgs
    Assert-Exit $res 0 'the install once the dummy let go'
  }
}

# ------------------------------------------------------------------------------------------------

$exitCode = 1
try {
  Initialize-WorkDir
  if ($BuildDir) { Invoke-BuildTreeSuite } else { Invoke-SyntheticSuite }
  Write-Host ("install tests: {0} passed, {1} failed{2}" -f $script:Passed, $script:Failed.Count,
              $(if ($script:Failed.Count -gt 0) { ' (' + ($script:Failed -join ', ') + ')' } else { '' }))
  if ($script:Failed.Count -eq 0 -and $script:Passed -gt 0) { $exitCode = 0 }
  elseif ($script:Passed -eq 0 -and $script:Failed.Count -eq 0) { Write-Host 'no case ran' }
} catch {
  Write-Host "install tests stopped: $(Get-SpoolErrorText $_)"
  if ($_.InvocationInfo) { Write-Host "  at line $($_.InvocationInfo.ScriptLineNumber): $($_.InvocationInfo.Line.Trim())" }
} finally {
  try { Stop-Holders; Remove-Links } catch { Write-Host "note: cleaning up: $(Get-SpoolErrorText $_)" }
  if ($exitCode -eq 0) {
    if (-not (Remove-SpoolDirectory -Path $script:Work)) { Write-Host "note: could not delete $($script:Work)" }
  } else {
    Write-Host "The work folder $($script:Work) is kept for a look; the next run deletes it."
  }
}
exit $exitCode
