<#
  tests\validation\validation_selftest.ps1 - tests of tools\validator.ps1, tools\pluginval.ps1 and
  tools\validation-common.ps1 (PLAN T1.12), run by ctest as validation.selftest
  (tests\validation\CMakeLists.txt). A validation script that says PASSED when its tool failed is
  the worst way it can break, so the verdicts are tested on reports of failed runs, and both scripts
  are run end to end on a module that is not a VST3 at all.

  By hand, start it the way ctest does (Windows PowerShell's execution policy on this PC is the
  default Restricted):
    powershell -NoProfile -ExecutionPolicy Bypass -File tests\validation\validation_selftest.ps1
               -WorkDir <folder> [-Validator <build>\bin\validator.exe]
               [-FakePluginval <build>\tests\validation\spool_fake_pluginval.exe] [-Only <regex>]

  -WorkDir        a folder for the synthetic build trees and files. It is deleted at the start (only
                  if an earlier run of this script made it) and after a run in which every case passed
  -Validator      Steinberg's validator.exe; without it the validator end-to-end case is skipped
  -FakePluginval  the stand-in for pluginval.exe (the target spool_fake_pluginval, fake_pluginval.cpp);
                  without it the cases that run tools\pluginval.ps1 end to end on it are skipped
  -Only           runs only the cases whose names match

  The pluginval end-to-end case runs the pinned pluginval in .tools\pluginval; it is skipped if
  that has not been fetched. The stand-in runs inside a copy of the scripts whose tools.lock pins
  it, never in place of the real pluginval. Nothing here writes outside -WorkDir, and nothing loads
  a real plugin.
  Exit code: 0 every case passed (skipped cases are listed), 1 a case failed.
#>
param(
  [Parameter(Mandatory = $true)][string]$WorkDir,
  [string]$Validator,
  [string]$FakePluginval,
  [string]$Only
)
$ErrorActionPreference = 'Stop'

# The fake modules are copies of the 64-bit version.dll; a 32-bit PowerShell (as Build Tools'
# 32-bit ctest starts) would see the 32-bit one in System32. Start again in the 64-bit PowerShell.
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
. (Join-Path $script:Repo 'tools\validation-common.ps1')

$script:PowerShellExe = (Get-Process -Id $PID).Path
$script:Work = ConvertTo-SpoolFullPath $WorkDir
$script:Marker = '.spool-validation-selftest'
$script:SystemDll = Join-Path ([Environment]::SystemDirectory) 'version.dll'
$script:Cmd = Join-Path ([Environment]::SystemDirectory) 'cmd.exe'
# A stand-in validator for the argument cases: where.exe exits at once whatever it is given, so a
# refusal that failed to happen could never leave a program waiting for input.
$script:StandIn = Join-Path ([Environment]::SystemDirectory) 'where.exe'
$script:Passed = 0
$script:Failed = New-Object System.Collections.Generic.List[string]
$script:Skipped = New-Object System.Collections.Generic.List[string]

# ------------------------------------------------------------------------------------------------
# Running cases

function Invoke-Case {
  param([string]$CaseName, [scriptblock]$CaseBody)
  if ($Only -and $CaseName -notmatch $Only) { return }
  $caseClock = [Diagnostics.Stopwatch]::StartNew()
  try {
    $skip = & $CaseBody
    if ($skip -is [string] -and $skip.StartsWith('SKIP:')) {
      $script:Skipped.Add("$CaseName ($($skip.Substring(5).Trim()))")
      Write-Host "SKIP $CaseName ($($skip.Substring(5).Trim()))"
      return
    }
    $script:Passed++
    Write-Host ('PASS {0} ({1:N1} s)' -f $CaseName, $caseClock.Elapsed.TotalSeconds)
  } catch {
    $script:Failed.Add($CaseName)
    Write-Host ('FAIL {0}: {1}' -f $CaseName, (Get-SpoolErrorText $_))
    if ($_.InvocationInfo) { Write-Host "  at line $($_.InvocationInfo.ScriptLineNumber): $($_.InvocationInfo.Line.Trim())" }
  }
}

function Assert-That {
  param([bool]$Condition, [string]$Message)
  if (-not $Condition) { throw $Message }
}

function Assert-Match {
  param([string[]]$Lines, [string]$Pattern, [string]$What = 'the output')
  $text = ($Lines -join "`n")
  if ($text -notmatch $Pattern) { throw "$What does not match '$Pattern':`n$text" }
}

function Assert-Refused {
  param([scriptblock]$Body, [string]$Pattern)
  $threw = $null
  try { & $Body } catch { $threw = $_ }
  Assert-That ($null -ne $threw) "it was not refused (expected '$Pattern')"
  $kind = $null
  for ($x = $threw.Exception; $null -ne $x; $x = $x.InnerException) { if ($x.Data.Contains('SpoolKind')) { $kind = $x.Data['SpoolKind']; break } }
  Assert-That ($kind -eq 'refused') "it failed, but not as a refusal: $(Get-SpoolErrorText $threw)"
  Assert-That ((Get-SpoolErrorText $threw) -match $Pattern) "the refusal '$(Get-SpoolErrorText $threw)' does not match '$Pattern'"
}

# Runs a tools\*.ps1 script (or a copy) in a new PowerShell; returns its exit code and output lines.
function Invoke-Script {
  param([string]$Script, [string[]]$Arguments = @())
  $ErrorActionPreference = 'Continue'
  $out = & $script:PowerShellExe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $Script @Arguments 2>&1
  $code = $LASTEXITCODE
  return [pscustomobject]@{ Code = $code; Lines = @(@($out) | ForEach-Object { "$_" }) }
}

function Assert-Exit {
  param($Result, [int]$Code, [string]$What)
  if ($Result.Code -ne $Code) { throw "${What}: exit code $($Result.Code), expected $Code. Output:`n$($Result.Lines -join "`n")" }
}

function Write-TextFile {
  param([string]$Path, [string]$Text)
  [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $Path))
  [System.IO.File]::WriteAllText($Path, $Text)
}

# A run object as Invoke-SpoolTool returns it.
function New-Run {
  param([string[]]$Lines = @(), $ExitCode = 0, [switch]$TimedOut)
  if ($TimedOut) { $ExitCode = $null }
  return [pscustomobject]@{ ExitCode = $ExitCode; TimedOut = [bool]$TimedOut; Seconds = 1.0; Lines = $Lines }
}

# ------------------------------------------------------------------------------------------------
# Synthetic build trees

# moduleinfo.json as JUCE 9.0.7 writes it (a comma after every last member), for one plugin.
function Get-ModuleInfoText {
  param([string]$Name, [string]$Hex)
  return @"
{
  "Name": "$Name",
  "Version": "0.1.0",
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
      "CID": "ABCDEF019182FAEB$Hex",
      "Category": "Audio Module Class",
      "Name": "$Name",
      "Vendor": "Spool",
      "Version": "0.1.0",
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
"@
}

# A build tree whose Deck (dev) bundle passes every check of tools\common.ps1 but whose module is a
# copy of the 64-bit version.dll: a DLL that loads and has no VST3 factory, so both validators
# must fail on it. Returns the tree's folder.
function New-NotAPluginTree {
  param([string]$Name)
  $dir = Join-Path $script:Work $Name
  [void][System.IO.Directory]::CreateDirectory($dir)
  [System.IO.File]::WriteAllLines((Join-Path $dir 'CMakeCache.txt'), [string[]]@(
    '# Synthetic CMakeCache.txt written by tests\validation\validation_selftest.ps1'
    'CMAKE_BUILD_TYPE:STRING=RelWithDebInfo'
    "CMAKE_HOME_DIRECTORY:INTERNAL=$($script:Repo.Replace('\', '/'))"
    'CMAKE_PROJECT_VERSION:STATIC=0.1.0'
    'SPOOL_IDENTITY:STRING=dev'))
  $kind = Get-SpoolKind -Name 'Deck'
  $pluginName = Get-SpoolPluginName -Kind $kind -Identity 'dev'
  $bundle = Join-Path $dir "p\deck\VST3\$pluginName.vst3"
  $module = Join-Path $bundle (Get-SpoolBinaryRelPath -Name $pluginName)
  [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $module))
  [System.IO.File]::Copy($script:SystemDll, $module, $true)
  $hex = (ConvertTo-SpoolCodeHex $SpoolManufacturerCode) + (ConvertTo-SpoolCodeHex (Get-SpoolPluginCode -Kind $kind -Identity 'dev'))
  Write-TextFile -Path (Join-Path $bundle 'Contents\Resources\moduleinfo.json') -Text (Get-ModuleInfoText -Name $pluginName -Hex $hex)
  return $dir
}

# A copy of tools\pluginval.ps1 and the files it uses, beside a .tools\pluginval of its own that
# holds $Exe as pluginval.exe, with the copied tools.lock pinning that file's SHA-256. The scripts
# are copied byte for byte when the case runs, so the copy is the script under test, and the real
# .tools\pluginval is never touched. Returns the copied pluginval.ps1.
function New-PluginvalKit {
  param([string]$Name, [string]$Exe)
  $kit = Join-Path $script:Work $Name
  foreach ($f in @('common.ps1', 'validation-common.ps1', 'pluginval.ps1', 'tools.lock')) {
    [void][System.IO.Directory]::CreateDirectory((Join-Path $kit 'tools'))
    [System.IO.File]::Copy((Join-Path $script:Repo "tools\$f"), (Join-Path $kit "tools\$f"), $true)
  }
  $pinned = Join-Path $kit '.tools\pluginval\pluginval.exe'
  [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $pinned))
  [System.IO.File]::Copy($Exe, $pinned, $true)
  $sha = (Get-FileHash -LiteralPath $pinned -Algorithm SHA256).Hash.ToLowerInvariant()
  $lockPath = Join-Path $kit 'tools\tools.lock'
  $text = [System.IO.File]::ReadAllText($lockPath)
  $pinnedText = [regex]::Replace($text, '(?m)^exe_sha256 *=[^\r\n]*', "exe_sha256 = $sha")
  Assert-That ($pinnedText -ne $text) "the copied tools.lock has no exe_sha256 line to pin $Exe with"
  [System.IO.File]::WriteAllText($lockPath, $pinnedText)
  return (Join-Path $kit 'tools\pluginval.ps1')
}

# The option variables pluginval 2.0 would read that the cases below set in this process, with the
# values the T1.12 review used: each would change what a run tests if it reached pluginval.
$script:PluginvalStrayVariables = [ordered]@{ SKIP_GUI_TESTS = '1'; DISABLED_TESTS = 'Fuzz parameters'; STRICTNESS_LEVEL = '3' }

# Sets the stray option variables in this process (children inherit them), runs $Body, and puts
# back whatever the variables were before, even if $Body throws.
function Invoke-WithStrayPluginvalVariables {
  param([scriptblock]$Body)
  $saved = @{}
  foreach ($name in @($script:PluginvalStrayVariables.Keys)) {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
  }
  try {
    foreach ($name in @($script:PluginvalStrayVariables.Keys)) {
      [Environment]::SetEnvironmentVariable($name, $script:PluginvalStrayVariables[$name], 'Process')
    }
    & $Body
  } finally {
    foreach ($name in @($saved.Keys)) { [Environment]::SetEnvironmentVariable($name, $saved[$name], 'Process') }
  }
}

# A pluginval JSON report at strictness 10 whose tests all passed, except those named in $Failed.
function New-PluginvalReport {
  param([string[]]$Tests, [string[]]$Failed = @())
  $entries = foreach ($t in $Tests) {
    [pscustomobject]@{ name = $t; status = $(if ($Failed -contains $t) { 'failed' } else { 'passed' }); messages = @() }
  }
  $failedCount = @($Tests | Where-Object { $Failed -contains $_ }).Count
  return [pscustomobject]@{
    properties = [pscustomobject]@{ strictness_level = '10' }
    summary    = [pscustomobject]@{ tests = $Tests.Count; passed = $Tests.Count - $failedCount; failed = $failedCount; errors = 0 }
    tests      = @($entries)
  }
}

# ------------------------------------------------------------------------------------------------
# Command lines: CommandLineToArgvW, to read a command line back as Windows programs do

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace SpoolSelftest {
  public static class Argv {
    [DllImport("shell32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr CommandLineToArgvW(string commandLine, out int count);
    [DllImport("kernel32.dll")]
    static extern IntPtr LocalFree(IntPtr memory);
    public static string[] Split(string commandLine) {
      int count;
      IntPtr argv = CommandLineToArgvW(commandLine, out count);
      if (argv == IntPtr.Zero) throw new System.ComponentModel.Win32Exception();
      try {
        string[] result = new string[count];
        for (int i = 0; i < count; i++) result[i] = Marshal.PtrToStringUni(Marshal.ReadIntPtr(argv, i * IntPtr.Size));
        return result;
      } finally { LocalFree(argv); }
    }
  }
}
'@

# ------------------------------------------------------------------------------------------------
# The work folder

if (Test-Path -LiteralPath $script:Work) {
  if (-not (Test-Path -LiteralPath (Join-Path $script:Work $script:Marker))) {
    Write-Host "FAIL: $($script:Work) exists and was not made by this script; give another -WorkDir"
    exit 1
  }
  if (-not (Remove-SpoolDirectory -Path $script:Work)) { Write-Host "FAIL: cannot delete the old work folder $($script:Work)"; exit 1 }
}
[void][System.IO.Directory]::CreateDirectory($script:Work)
[System.IO.File]::WriteAllText((Join-Path $script:Work $script:Marker), "made by tests\validation\validation_selftest.ps1`r`n")
Write-Host "validation self-test in $($script:Work)"

# ------------------------------------------------------------------------------------------------
# tools\tools.lock

Invoke-Case 'lock: the real tools.lock pins pluginval completely' {
  $lock = Read-SpoolToolsLock -Path (Join-Path $script:Repo 'tools\tools.lock')
  Assert-That $lock.ContainsKey('pluginval') 'no [pluginval] section'
  Assert-That $lock.ContainsKey('validator') 'no [validator] section'
  $v = $lock['pluginval'].Values
  foreach ($key in @('version', 'tag', 'commit', 'url', 'size', 'sha256', 'exe', 'exe_sha256')) {
    Assert-That ([bool]$v[$key]) "[pluginval] has no $key"
  }
  Assert-That ($v['sha256'] -match '^[0-9a-f]{64}$') "[pluginval] sha256 is not a lower-case SHA-256: $($v['sha256'])"
  Assert-That ($v['exe_sha256'] -match '^[0-9a-f]{64}$') "[pluginval] exe_sha256 is not a lower-case SHA-256: $($v['exe_sha256'])"
  Assert-That ($v['commit'] -match '^[0-9a-f]{40}$') "[pluginval] commit is not a git commit: $($v['commit'])"
  Assert-That ($v['url'] -like "https://*/$($v['tag'])/*") "[pluginval] url $($v['url']) is not the release asset of $($v['tag'])"
  foreach ($d in $lock['pluginval'].Disabled) { Assert-That ([bool]$d.Reason) "the disabled test $($d.Test) has no reason" }
}

Invoke-Case 'lock: format errors are refused, disabled tests are read' {
  $good = Join-Path $script:Work 'lock-good.txt'
  Write-TextFile -Path $good -Text "# comment`r`n[tool]`r`nkey = a value = with equals`r`ndisabled = Fuzz parameters | it is a false alarm`r`ndisabled = Plugin state | another reason`r`n`r`n[other]`r`nkey = b`r`n"
  $lock = Read-SpoolToolsLock -Path $good
  Assert-That ($lock['tool'].Values['key'] -eq 'a value = with equals') "a value with '=' was read as '$($lock['tool'].Values['key'])'"
  Assert-That ($lock['tool'].Disabled.Count -eq 2) "$($lock['tool'].Disabled.Count) disabled tests read, not 2"
  Assert-That ($lock['tool'].Disabled[0].Test -eq 'Fuzz parameters' -and $lock['tool'].Disabled[0].Reason -eq 'it is a false alarm') 'the first disabled test was misread'
  Assert-That ($lock['other'].Values['key'] -eq 'b') 'the second section was misread'
  $cases = @(
    @{ Text = "[t]`r`nkey = 1`r`nkey = 2`r`n"; Pattern = 'twice' }
    @{ Text = "[t]`r`ndisabled = Fuzz parameters`r`n"; Pattern = 'needs a name and a reason' }
    @{ Text = "[t]`r`ndisabled = Fuzz parameters |  `r`n"; Pattern = 'needs a name and a reason' }
    @{ Text = "key = 1`r`n"; Pattern = 'before any \[section\]' }
    @{ Text = "[t]`r`nthis is not a setting`r`n"; Pattern = 'is not' }
    @{ Text = "[t]`r`n[t]`r`n"; Pattern = 'appears twice' }
  )
  $n = 0
  foreach ($c in $cases) {
    $n++
    $path = Join-Path $script:Work "lock-bad-$n.txt"
    Write-TextFile -Path $path -Text $c.Text
    Assert-Refused { Read-SpoolToolsLock -Path $path } $c.Pattern
  }
  Assert-Refused { Read-SpoolToolsLock -Path (Join-Path $script:Work 'no-such.lock') } 'does not exist'
}

# ------------------------------------------------------------------------------------------------
# Command lines and the runner

Invoke-Case 'arguments: quoted arguments read back unchanged' {
  $values = @('plain', 'two words', 'C:\path with space\Spool Deck (dev).vst3', 'ends\', 'ends with space\ ',
              'say "hi"', 'back\"quote', 'trail\\', '', 'tab	inside', 'C:\a\b')
  $line = Format-SpoolCommandLine -FilePath 'C:\x\prog.exe' -Arguments $values
  $back = [SpoolSelftest.Argv]::Split($line)
  Assert-That ($back.Count -eq $values.Count + 1) "$($back.Count) arguments read back from $line, not $($values.Count + 1)"
  for ($i = 0; $i -lt $values.Count; $i++) {
    Assert-That ([string]::Equals($back[$i + 1], $values[$i], [StringComparison]::Ordinal)) "argument $i '$($values[$i])' read back as '$($back[$i + 1])' from $line"
  }
  Assert-That ((ConvertTo-SpoolArgument 'plain') -eq 'plain') 'a plain argument was quoted'
}

Invoke-Case 'runner: exit code, output, standard error and environment' {
  $child = Join-Path $script:Work 'child.cmd'
  Write-TextFile -Path $child -Text ("@echo off`r`necho line one`r`necho line two`r`necho to stderr 1>&2`r`n" +
    "echo SET=%SPOOL_SELFTEST_SET%`r`nif defined SPOOL_SELFTEST_REMOVED (echo REMOVED IS SET) else (echo REMOVED IS NOT SET)`r`nexit /b 7`r`n")
  [Environment]::SetEnvironmentVariable('SPOOL_SELFTEST_REMOVED', 'present', 'Process')
  [Environment]::SetEnvironmentVariable('SPOOL_SELFTEST_SET', $null, 'Process')
  try {
    $log = Join-Path $script:Work 'child.log'
    $run = Invoke-SpoolTool -FilePath $script:Cmd -Arguments @('/d', '/c', $child) -LogPath $log -WorkingDirectory $script:Work `
                            -TimeoutSeconds 60 -Environment @{ SPOOL_SELFTEST_SET = 'yes please'; SPOOL_SELFTEST_REMOVED = $null } -Quiet
    Assert-That ($run.ExitCode -eq 7) "exit code $($run.ExitCode), not 7"
    Assert-That (-not $run.TimedOut) 'it says the run timed out'
    Assert-Match $run.Lines '(?m)^line one\r?$'
    Assert-Match $run.Lines '(?m)^line two\r?$'
    Assert-Match $run.Lines '(?m)^SET=yes please\r?$' 'the environment given to the program'
    Assert-Match $run.Lines '(?m)^REMOVED IS NOT SET\r?$' 'the removed variable'
    Assert-Match $run.Lines '(?ms)---- standard error ----.*to stderr' 'standard error, after the output'
    Assert-Match ([System.IO.File]::ReadAllLines($log)) '(?ms)line one.*---- standard error ----.*to stderr' 'the log file'
    Assert-That (-not (Test-Path -LiteralPath "$log.stderr.txt")) 'the separate standard error file was left behind'
    Assert-That ([Environment]::GetEnvironmentVariable('SPOOL_SELFTEST_REMOVED', 'Process') -eq 'present') 'the removed variable was not restored for the script'
    Assert-That ($null -eq [Environment]::GetEnvironmentVariable('SPOOL_SELFTEST_SET', 'Process')) 'the set variable stayed set for the script'
  } finally {
    [Environment]::SetEnvironmentVariable('SPOOL_SELFTEST_REMOVED', $null, 'Process')
  }
}

Invoke-Case 'runner: a time-out ends the program and what it started' {
  # cmd starts ping, which would run for a minute. Both are found again by what is unique to this
  # run: the marker in cmd's command line, and the loopback address ping is given (any 127.x.y.z
  # answers). Another run of this self-test at the same moment (another build tree)
  # pings another address, so its ping is never taken for one this run left behind.
  $tag = 'spool-selftest-' + [guid]::NewGuid().ToString('N').Substring(0, 12)
  $address = '127.{0}.{1}.{2}' -f (Get-Random -Minimum 1 -Maximum 255), (Get-Random -Minimum 0 -Maximum 256), (Get-Random -Minimum 1 -Maximum 255)
  $ours = '(^|[\s"])' + [regex]::Escape($address) + '($|[\s"&])'
  $log = Join-Path $script:Work 'timeout.log'
  $clock = [Diagnostics.Stopwatch]::StartNew()
  $run = Invoke-SpoolTool -FilePath $script:Cmd -Arguments @('/d', '/c', "ping -n 61 $address & rem $tag") -LogPath $log `
                          -WorkingDirectory $script:Work -TimeoutSeconds 2 -Quiet
  Assert-That $run.TimedOut 'the run did not time out'
  Assert-That ($null -eq $run.ExitCode) "a timed-out run reports exit code $($run.ExitCode)"
  Assert-That ($clock.Elapsed.TotalSeconds -lt 30) "the time-out took $([int]$clock.Elapsed.TotalSeconds) s"
  Start-Sleep -Milliseconds 500
  $left = @(Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and ($_.CommandLine -like "*$tag*" -or $_.CommandLine -match $ours) })
  Assert-That ($left.Count -eq 0) ("still running after the time-out: " + (($left | ForEach-Object { "$($_.ProcessId) $($_.CommandLine)" }) -join '; '))
  $verdict = Get-SpoolValidatorVerdict -Run $run -TimeoutMinutes 1
  Assert-Match $verdict.Problems 'did not finish within 1 min' 'the verdict on a timed-out run'
}

# ------------------------------------------------------------------------------------------------
# Verdicts

Invoke-Case 'validator verdict: a clean report passes' {
  $lines = @('* Running tests...', '[Factory Info: test]', '[Succeeded]', '', '[Bus Info: test]', '[Succeeded]', '',
             '-------------------------------------------------------------', 'Result: 2 tests passed, 0 tests failed')
  $v = Get-SpoolValidatorVerdict -Run (New-Run -Lines $lines) -TimeoutMinutes 15
  Assert-That ($v.Problems.Count -eq 0) ("problems on a clean report: " + ($v.Problems -join '; '))
  Assert-That ($v.Counts -eq '2 tests passed, 0 failed') "counts '$($v.Counts)'"
}

Invoke-Case 'validator verdict: failures, uncounted failures and missing results fail' {
  $failed = @('[Factory Info: test]', '[Succeeded]', '[Bus Info: checks the buses]', 'ERROR: bad bus', '[XXXXXXX Failed]',
              'Result: 1 tests passed, 1 tests failed')
  $v = Get-SpoolValidatorVerdict -Run (New-Run -Lines $failed -ExitCode -1) -TimeoutMinutes 15
  Assert-Match $v.Problems '1 tests failed: Bus Info' 'a failed test'
  Assert-Match $v.Problems 'exited with code -1' 'a failing exit code'

  $setup = @('[Silence Processing: test]', 'Failed to setup test!', '[Bus Info: test]', '[Succeeded]', 'Result: 1 tests passed, 0 tests failed')
  $v = Get-SpoolValidatorVerdict -Run (New-Run -Lines $setup) -TimeoutMinutes 15
  Assert-Match $v.Problems 'did not count as failed: Silence Processing \(setup failed\)' 'a setup failure it does not count'

  $teardown = @('[Bus Info: test]', '[Succeeded]', 'Failed to teardown test!', 'Result: 1 tests passed, 0 tests failed')
  $v = Get-SpoolValidatorVerdict -Run (New-Run -Lines $teardown) -TimeoutMinutes 15
  Assert-Match $v.Problems 'Bus Info \(teardown failed\)' 'a teardown failure it does not count'

  $v = Get-SpoolValidatorVerdict -Run (New-Run -Lines @('Invalid Module!')) -TimeoutMinutes 15
  Assert-Match $v.Problems 'no "Result:" line' 'a run without a result'

  $v = Get-SpoolValidatorVerdict -Run (New-Run -Lines @('Result: 0 tests passed, 0 tests failed')) -TimeoutMinutes 15
  Assert-Match $v.Problems 'no test passed' 'a run in which nothing passed'
}

Invoke-Case 'pluginval verdict: a clean report passes' {
  $json = ConvertFrom-Json '{"properties":{"strictness_level":"10"},"summary":{"tests":2,"passed":2,"failed":0,"errors":0},"tests":[{"name":"Plugin info","status":"passed","messages":[]},{"name":"Process called with a larger than prepared block size","status":"passed","messages":[]}]}'
  $lines = @('Random seed: 0xc378d', 'Starting tests in: pluginval / Plugin info...', 'Completed tests in pluginval / Plugin info',
             'Starting tests in: pluginval / Process called with a larger than prepared block size...', 'INFO: Skipping test for plugin format', 'SUCCESS')
  $v = Get-SpoolPluginvalVerdict -Run (New-Run -Lines $lines) -Json $json -Strictness 10 -TimeoutMinutes 30
  Assert-That ($v.Problems.Count -eq 0) ("problems on a clean report: " + ($v.Problems -join '; '))
  Assert-That ($v.Seed -eq '0xc378d') "seed '$($v.Seed)'"
  Assert-That ($v.Skips.Count -eq 1 -and $v.Skips[0] -eq 'Process called with a larger than prepared block size (Skipping test for plugin format)') ("skips: " + ($v.Skips -join '; '))
  Assert-That ($v.Counts -eq '2 of 2 tests passed, 0 failed, 0 errors') "counts '$($v.Counts)'"
}

Invoke-Case 'pluginval verdict: failures in the report or the exit code fail' {
  $failed = ConvertFrom-Json '{"properties":{"strictness_level":"10"},"summary":{"tests":2,"passed":1,"failed":1,"errors":0},"tests":[{"name":"Plugin info","status":"passed","messages":[]},{"name":"Plugin state restoration","status":"failed","messages":["!!! Test 1 failed: Parameter not restored on state change: 0.2 vs 0.7"]}]}'
  $v = Get-SpoolPluginvalVerdict -Run (New-Run -ExitCode 1) -Json $failed -Strictness 10 -TimeoutMinutes 30
  Assert-Match $v.Problems 'failed: Plugin state restoration: !!! Test 1 failed: Parameter not restored' 'a failed test with its message'
  Assert-Match $v.Problems 'exited with code 1' 'the exit code'
  Assert-Match $v.Problems 'its report says 1 of 2 tests passed, 1 failed' 'the summary'

  # The exit code alone, and the report alone, each fail the run.
  $clean = ConvertFrom-Json '{"properties":{"strictness_level":"10"},"summary":{"tests":1,"passed":1,"failed":0,"errors":0},"tests":[{"name":"Plugin info","status":"passed","messages":[]}]}'
  $v = Get-SpoolPluginvalVerdict -Run (New-Run -ExitCode 1) -Json $clean -Strictness 10 -TimeoutMinutes 30
  Assert-That ($v.Problems.Count -eq 1) ("an exit code of 1 with a clean report gives: " + ($v.Problems -join '; '))
  $errored = ConvertFrom-Json '{"properties":{"strictness_level":"10"},"summary":{"tests":1,"passed":0,"failed":0,"errors":1},"tests":[{"name":"Plugin info","status":"error","messages":[]}]}'
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $errored -Strictness 10 -TimeoutMinutes 30
  Assert-Match $v.Problems 'error: Plugin info' 'a test in error with exit code 0'

  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $null -Strictness 10 -TimeoutMinutes 30
  Assert-Match $v.Problems 'no readable JSON report' 'a missing report'
  $level5 = ConvertFrom-Json '{"properties":{"strictness_level":"5"},"summary":{"tests":1,"passed":1,"failed":0,"errors":0},"tests":[{"name":"Plugin info","status":"passed","messages":[]}]}'
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $level5 -Strictness 10 -TimeoutMinutes 30
  Assert-Match $v.Problems "strictness level '5', not 10" 'a run at another strictness'
  $empty = ConvertFrom-Json '{"properties":{"strictness_level":"10"},"summary":{"tests":0,"passed":0,"failed":0,"errors":0},"tests":[]}'
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $empty -Strictness 10 -TimeoutMinutes 30
  Assert-Match $v.Problems 'lists no test' 'a report without tests'
  $v = Get-SpoolPluginvalVerdict -Run (New-Run -TimedOut) -Json $clean -Strictness 10 -TimeoutMinutes 30
  Assert-Match $v.Problems 'did not finish within 30 min' 'a timed-out run'
}

Invoke-Case 'pluginval verdict: a GUI run must list the editor tests, each passed' {
  # The names are spelt out here, as pluginval 2.0.0-beta3's JSON report gives them, rather than
  # taken from tools\validation-common.ps1, so dropping one there fails this case.
  $editorTests = @('Editor', 'Open editor whilst processing', 'Background thread state')
  $headlessTests = @('Plugin info', 'Plugin state', 'Fuzz parameters')
  $headless = New-PluginvalReport -Tests $headlessTests
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $headless -Strictness 10 -TimeoutMinutes 30
  Assert-That ($v.Problems.Count -eq 0) ("a headless run asks for the editor tests: " + ($v.Problems -join '; '))

  # A run with -WithGui whose report has only the headless tests: the GUI tests did not run.
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $headless -Strictness 10 -TimeoutMinutes 30 -WithGui
  foreach ($t in $editorTests) { Assert-Match $v.Problems ("does not list the GUI test '" + [regex]::Escape($t) + "'") "the GUI verdict on a report without $t" }

  $gui = New-PluginvalReport -Tests ($headlessTests + $editorTests)
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $gui -Strictness 10 -TimeoutMinutes 30 -WithGui
  Assert-That ($v.Problems.Count -eq 0) ("problems on a clean GUI report: " + ($v.Problems -join '; '))

  # Each one is needed: a report that lacks only one of them fails, naming that one.
  foreach ($missing in $editorTests) {
    $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json (New-PluginvalReport -Tests ($headlessTests + @($editorTests | Where-Object { $_ -ne $missing }))) `
                                   -Strictness 10 -TimeoutMinutes 30 -WithGui
    Assert-That ($v.Problems.Count -eq 1) ("a GUI report without '$missing' gives: " + ($v.Problems -join '; '))
    Assert-Match $v.Problems ("does not list the GUI test '" + [regex]::Escape($missing) + "'") "the GUI verdict on a report without $missing"
  }

  # Listed is not enough: one that failed fails the run, and so does one that skipped itself.
  $failed = New-PluginvalReport -Tests ($headlessTests + $editorTests) -Failed @('Background thread state')
  $v = Get-SpoolPluginvalVerdict -Run (New-Run) -Json $failed -Strictness 10 -TimeoutMinutes 30 -WithGui
  Assert-Match $v.Problems 'failed: Background thread state' 'a GUI report whose background-thread test failed'
  $lines = @('Random seed: 0x1', 'Starting tests in: pluginval / Editor...', 'INFO: Skipping editor test.', 'Completed tests in pluginval / Editor',
             'Starting tests in: pluginval / Open editor whilst processing...', 'Completed tests in pluginval / Open editor whilst processing')
  $v = Get-SpoolPluginvalVerdict -Run (New-Run -Lines $lines) -Json $gui -Strictness 10 -TimeoutMinutes 30 -WithGui
  Assert-That ($v.Problems.Count -eq 1) ("a GUI run whose Editor test skipped itself gives: " + ($v.Problems -join '; '))
  Assert-Match $v.Problems "the GUI test 'Editor' skipped itself" 'a GUI run whose Editor test skipped itself'
}

# ------------------------------------------------------------------------------------------------
# Output folders

Invoke-Case 'output folder: only folders these scripts made are emptied' {
  $fresh = Join-Path $script:Work 'out-fresh'
  $made = Initialize-SpoolOutDir -Path $fresh
  Assert-That ($made -eq $fresh) "it returned $made"
  Assert-That (Test-Path -LiteralPath (Join-Path $fresh $SpoolOutDirMarker)) 'no marker in a new folder'
  Write-TextFile -Path (Join-Path $fresh 'old\run.log') -Text 'an earlier run'
  [void](Initialize-SpoolOutDir -Path $fresh)
  Assert-That (-not (Test-Path -LiteralPath (Join-Path $fresh 'old'))) 'an earlier run of the scripts was not cleared'
  $foreign = Join-Path $script:Work 'out-foreign'
  Write-TextFile -Path (Join-Path $foreign 'precious.txt') -Text 'not ours'
  Assert-Refused { Initialize-SpoolOutDir -Path $foreign } 'not empty and was not made by these scripts'
  Assert-That (Test-Path -LiteralPath (Join-Path $foreign 'precious.txt')) 'a folder it refused lost a file'
  $empty = Join-Path $script:Work 'out-empty'
  [void][System.IO.Directory]::CreateDirectory($empty)
  [void](Initialize-SpoolOutDir -Path $empty)
  Assert-Refused { Initialize-SpoolOutDir -Path (Join-Path $foreign 'precious.txt') } 'is a file'
}

# ------------------------------------------------------------------------------------------------
# The scripts, end to end

$script:ValidatorScript = Join-Path $script:Repo 'tools\validator.ps1'
$script:PluginvalScript = Join-Path $script:Repo 'tools\pluginval.ps1'

Invoke-Case 'scripts: arguments, dry runs and refusals' {
  $tree = New-NotAPluginTree -Name 'tree-args'
  $r = Invoke-Script $script:ValidatorScript @('-BuildDir', $tree, '-Validator', $script:StandIn, '-DryRun')
  Assert-Exit $r 0 'a validator dry run'
  Assert-Match $r.Lines 'would run .*where\.exe -e ".*Spool Deck \(dev\)\.vst3"' 'the validator dry run'
  Assert-That (-not (Test-Path -LiteralPath (Join-Path $tree 'validation'))) 'a dry run made the output folder'
  $r = Invoke-Script $script:ValidatorScript @('-Preset', 'dev', '-BuildDir', $tree, '-DryRun')
  Assert-Exit $r 2 '-Preset with -BuildDir'
  $r = Invoke-Script $script:ValidatorScript @('-BuildDir', $tree, '-Plugin', 'Host', '-Validator', $script:StandIn, '-DryRun')
  Assert-Exit $r 3 'a plugin the tree does not hold'
  $r = Invoke-Script $script:ValidatorScript @('-BuildDir', $tree, '-Validator', (Join-Path $script:Work 'no-validator.exe'), '-DryRun')
  Assert-Exit $r 3 'a validator that does not exist'
  $r = Invoke-Script $script:ValidatorScript @('-BuildDir', (Join-Path $script:Work 'no-tree'), '-DryRun')
  Assert-Exit $r 3 'a build tree that does not exist'
  $foreign = Join-Path $script:Work 'foreign-out'
  Write-TextFile -Path (Join-Path $foreign 'keep.txt') -Text 'not ours'
  $r = Invoke-Script $script:ValidatorScript @('-BuildDir', $tree, '-Validator', $script:StandIn, '-OutDir', $foreign)
  Assert-Exit $r 3 'an output folder these scripts did not make'
  Assert-That (Test-Path -LiteralPath (Join-Path $foreign 'keep.txt')) 'the refused output folder lost a file'

  $r = Invoke-Script $script:PluginvalScript @('-Fetch', '-Strictness', '5')
  Assert-Exit $r 2 '-Fetch with another parameter'
  $exe = Join-Path $script:Repo '.tools\pluginval\pluginval.exe'
  if (Test-Path -LiteralPath $exe) {
    $r = Invoke-Script $script:PluginvalScript @('-BuildDir', $tree, '-DryRun')
    Assert-Exit $r 0 'a pluginval dry run'
    Assert-Match $r.Lines 'would run .*pluginval\.exe validate --strictness-level 10 --skip-gui-tests --output-dir .* --json-results .* --junit-xml .*"[^"]*Spool Deck \(dev\)\.vst3"' 'the headless dry run'
    $r = Invoke-Script $script:PluginvalScript @('-BuildDir', $tree, '-WithGui', '-Strictness', '7', '-DryRun')
    Assert-Exit $r 0 'a pluginval dry run with the GUI'
    Assert-Match $r.Lines 'would run .*pluginval\.exe validate --strictness-level 7 --output-dir .*pluginval-Deck-gui' 'the GUI dry run'
    Assert-That (-not (($r.Lines -join "`n") -match '--skip-gui-tests')) 'the GUI dry run skips the GUI tests'
  }
}

Invoke-Case 'scripts: pluginval.ps1 refuses a pluginval that is missing or not the pinned one' {
  # A copy of the scripts beside a .tools folder of its own, so the real pluginval is never touched.
  $copy = Join-Path $script:Work 'copy'
  foreach ($f in @('common.ps1', 'validation-common.ps1', 'pluginval.ps1', 'tools.lock')) {
    Write-TextFile -Path (Join-Path $copy "tools\$f") -Text ([System.IO.File]::ReadAllText((Join-Path $script:Repo "tools\$f")))
  }
  $tree = New-NotAPluginTree -Name 'tree-pin'
  $copyScript = Join-Path $copy 'tools\pluginval.ps1'
  $r = Invoke-Script $copyScript @('-BuildDir', $tree, '-DryRun')
  Assert-Exit $r 3 'no pluginval at all'
  Assert-Match $r.Lines 'pluginval is not in .*-Fetch' 'the refusal without pluginval'
  $fake = Join-Path $copy '.tools\pluginval\pluginval.exe'
  [void][System.IO.Directory]::CreateDirectory((Split-Path -Parent $fake))
  [System.IO.File]::Copy($script:SystemDll, $fake, $true)
  $r = Invoke-Script $copyScript @('-BuildDir', $tree, '-DryRun')
  Assert-Exit $r 3 'a pluginval.exe that is not the pinned one'
  Assert-Match $r.Lines 'has SHA-256 [0-9a-f]{64}, not the [0-9a-f]{64} that tools\\tools\.lock pins' 'the refusal of another copy'
  $lockPath = Join-Path $copy 'tools\tools.lock'
  $text = [System.IO.File]::ReadAllText($lockPath) -replace '(?m)^exe_sha256 *=.*$', 'exe_sha256 = PENDING'
  [System.IO.File]::WriteAllText($lockPath, $text)
  $r = Invoke-Script $copyScript @('-BuildDir', $tree, '-DryRun')
  Assert-Exit $r 3 'a lock without the exe hash'
  Assert-Match $r.Lines 'no exe_sha256' 'the refusal while the exe hash is pending'
}

Invoke-Case 'scripts: pluginval.ps1 clears the option variables pluginval would read' {
  # pluginval 2.0 reads each option from an environment variable too: a stray SKIP_GUI_TESTS would
  # make the desktop run headless, DISABLED_TESTS would drop tests. A dry run never starts
  # pluginval, so any file will do as the pinned one here.
  $kit = New-PluginvalKit -Name 'kit-env' -Exe $script:SystemDll
  $tree = New-NotAPluginTree -Name 'tree-env'
  $before = @{}
  foreach ($name in @($script:PluginvalStrayVariables.Keys)) { $before[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }
  Invoke-WithStrayPluginvalVariables {
    foreach ($gui in @($false, $true)) {
      $callArgs = @('-BuildDir', $tree, '-DryRun')
      if ($gui) { $callArgs += '-WithGui' }
      $what = 'a dry run' + $(if ($gui) { ' with -WithGui' } else { '' }) + ' with the stray variables set'
      $r = Invoke-Script $kit $callArgs
      Assert-Exit $r 0 $what
      $line = @($r.Lines | Where-Object { $_ -match '^\s*env\s+cleared for the run: ' })
      Assert-That ($line.Count -eq 1) "${what}: no 'env cleared for the run:' line. Output:`n$($r.Lines -join "`n")"
      $cleared = @(($line[0] -replace '^\s*env\s+cleared for the run: ', '').Split(',') | ForEach-Object { $_.Trim() })
      foreach ($name in @($script:PluginvalStrayVariables.Keys)) {
        Assert-That ($cleared -ccontains $name) "${what}: '$($line[0].Trim())' does not name $name"
      }
    }
  }
  foreach ($name in @($script:PluginvalStrayVariables.Keys)) {
    Assert-That ([Environment]::GetEnvironmentVariable($name, 'Process') -ceq $before[$name]) "$name was not put back after the case"
  }
}

Invoke-Case 'scripts: pluginval.ps1 end to end on a stand-in pluginval: its environment, and the GUI verdict' {
  if (-not $FakePluginval) { return 'SKIP: no -FakePluginval given' }
  if (-not (Test-Path -LiteralPath $FakePluginval -PathType Leaf)) { throw "the stand-in $FakePluginval does not exist" }
  $kit = New-PluginvalKit -Name 'kit-fake' -Exe $FakePluginval
  $tree = New-NotAPluginTree -Name 'tree-fake'
  $noGui = 'SPOOL_FAKE_PLUGINVAL_NO_GUI_TESTS'
  Invoke-WithStrayPluginvalVariables {
    try {
      # What the program pluginval.ps1 starts sees: none of the stray variables.
      foreach ($gui in @($false, $true)) {
        $callArgs = @('-BuildDir', $tree, '-Quiet')
        if ($gui) { $callArgs += '-WithGui' }
        $what = 'a run on the stand-in' + $(if ($gui) { ' with -WithGui' } else { ' (headless)' })
        $r = Invoke-Script $kit $callArgs
        Assert-Exit $r 0 $what
        $log = [System.IO.File]::ReadAllLines((Join-Path $tree ('validation\pluginval-Deck' + $(if ($gui) { '-gui' } else { '' }) + '\pluginval.log')))
        foreach ($name in @($script:PluginvalStrayVariables.Keys)) {
          Assert-Match $log ("(?m)^fake pluginval: env $name=<unset>\r?$") "what the stand-in saw of $name in $what"
        }
        Assert-Match $r.Lines ('(?m)^PASSED: pluginval .* ' + $(if ($gui) { 'with GUI tests' } else { 'headless' })) "the summary of $what"
      }
      # A -WithGui run whose report lacks the editor tests fails and says which; a headless run with
      # the same report passes.
      [Environment]::SetEnvironmentVariable($noGui, '1', 'Process')
      $r = Invoke-Script $kit @('-BuildDir', $tree, '-WithGui', '-Quiet')
      Assert-Exit $r 4 'a run with -WithGui whose report lacks the editor tests'
      Assert-Match $r.Lines '(?m)^FAILED: pluginval .* with GUI tests' 'the summary of a GUI run without the editor tests'
      foreach ($t in @('Editor', 'Open editor whilst processing', 'Background thread state')) {
        Assert-Match $r.Lines ("does not list the GUI test '" + [regex]::Escape($t) + "'") "the summary of a GUI run without $t"
      }
      $r = Invoke-Script $kit @('-BuildDir', $tree, '-Quiet')
      Assert-Exit $r 0 'a headless run whose report has no editor tests'
    } finally {
      [Environment]::SetEnvironmentVariable($noGui, $null, 'Process')
    }
  }
}

Invoke-Case 'scripts: validator.ps1 fails on a module that is not a VST3' {
  if (-not $Validator) { return 'SKIP: no -Validator given' }
  if (-not (Test-Path -LiteralPath $Validator -PathType Leaf)) { throw "the validator $Validator does not exist" }
  $tree = New-NotAPluginTree -Name 'tree-validator'
  $r = Invoke-Script $script:ValidatorScript @('-BuildDir', $tree, '-Validator', $Validator, '-Quiet')
  Assert-Exit $r 4 'the validator on a DLL with no VST3 factory'
  Assert-Match $r.Lines '(?m)^FAILED: validator -e on Spool Deck \(dev\): no result' 'the summary'
  Assert-Match $r.Lines 'it exited with code' 'the problems'
  $summary = Join-Path $tree 'validation\validator-Deck\summary.txt'
  Assert-Match ([System.IO.File]::ReadAllLines($summary)) '^FAILED' 'summary.txt'
  Assert-That (Test-Path -LiteralPath (Join-Path $tree 'validation\validator-Deck\validator.log')) 'no validator.log'
}

Invoke-Case 'scripts: pluginval.ps1 fails on a module that is not a VST3' {
  $exe = Join-Path $script:Repo '.tools\pluginval\pluginval.exe'
  if (-not (Test-Path -LiteralPath $exe)) { return 'SKIP: pluginval has not been fetched (tools\pluginval.ps1 -Fetch)' }
  $tree = New-NotAPluginTree -Name 'tree-pluginval'
  $r = Invoke-Script $script:PluginvalScript @('-BuildDir', $tree, '-Strictness', '5', '-Quiet', '-TimeoutMinutes', '5')
  Assert-Exit $r 4 'pluginval on a DLL with no VST3 factory'
  Assert-Match $r.Lines '(?m)^FAILED: pluginval .* at strictness 5' 'the summary'
  $summary = Join-Path $tree 'validation\pluginval-Deck\summary.txt'
  Assert-Match ([System.IO.File]::ReadAllLines($summary)) '^FAILED' 'summary.txt'
}

# ------------------------------------------------------------------------------------------------

Write-Host ''
foreach ($s in $script:Skipped) { Write-Host "skipped: $s" }
if ($script:Failed.Count -gt 0) {
  Write-Host "$($script:Passed) passed, $($script:Failed.Count) FAILED: $($script:Failed -join '; ')"
  Write-Host "The work folder is kept for a look: $($script:Work)"
  exit 1
}
Write-Host "all $($script:Passed) cases passed"
[void](Remove-SpoolDirectory -Path $script:Work)
exit 0
