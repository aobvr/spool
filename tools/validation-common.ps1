<#
  tools\validation-common.ps1 - helpers shared by tools\pluginval.ps1 and tools\validator.ps1
  (DESIGN 13.7; PLAN T1.12). Dot-source it after common.ps1:

    . (Join-Path $PSScriptRoot 'common.ps1')
    . (Join-Path $PSScriptRoot 'validation-common.ps1')

  Written for Windows PowerShell 5.1 (powershell.exe); it also runs in PowerShell 7. Keep it ASCII.

    Read-SpoolToolsLock          the sections of tools\tools.lock
    Get-SpoolValidationTarget    the build tree (-Preset or -BuildDir) and one checked bundle in it
    Initialize-SpoolOutDir       an empty output folder that only these scripts write
    ConvertTo-SpoolArgument      one command-line argument, quoted for CommandLineToArgvW
    Invoke-SpoolTool             runs a program with a time-out; its output goes to a log file and,
                                 unless -Quiet, to the console as it comes
    Get-SpoolChildProcesses      the processes a program started, so a time-out can wait for them
    Write-SpoolTail              the last lines of a run, for a failure report
    Get-SpoolValidatorVerdict    what Steinberg's validator's run says: counts and problems
    Get-SpoolPluginvalVerdict    what pluginval's run and its JSON report say: counts and problems

  A verdict has Problems (empty when the run passed), Counts (one line) and what else the run
  printed that a summary should repeat. tests\validation\validation_selftest.ps1 tests them.
#>

# ------------------------------------------------------------------------------------------------
# tools\tools.lock

# The sections of tools\tools.lock, by name. Each is an object with Name, Values (a hashtable of
# key = value) and Disabled (a list of objects with Test and Reason, from "disabled = test | reason"
# lines). Lines starting with # are comments; any other line that is not "[section]" or
# "key = value" stops the read, as does a key given twice (other than "disabled").
function Read-SpoolToolsLock {
  param([string]$Path = (Join-Path $SpoolToolsDir 'tools.lock'))
  if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { Stop-SpoolRefused "$Path does not exist" }
  $sections = @{}
  $current = $null
  $n = 0
  foreach ($raw in [System.IO.File]::ReadAllLines($Path)) {
    $n++
    $line = $raw.Trim()
    if ($line -eq '' -or $line.StartsWith('#')) { continue }
    if ($line -match '^\[([A-Za-z0-9_.-]+)\]$') {
      $name = $Matches[1]
      if ($sections.ContainsKey($name)) { Stop-SpoolRefused "${Path}: section [$name] appears twice (line $n)" }
      $current = [pscustomobject]@{ Name = $name; Values = @{}; Disabled = (New-Object System.Collections.Generic.List[psobject]) }
      $sections[$name] = $current
      continue
    }
    if ($line -notmatch '^([A-Za-z0-9_]+)\s*=\s*(.*)$') { Stop-SpoolRefused "${Path} line ${n} is not '[section]' or 'key = value': $raw" }
    $key = $Matches[1]
    $value = $Matches[2].Trim()
    if ($null -eq $current) { Stop-SpoolRefused "${Path} line ${n}: '$key' comes before any [section]" }
    if ($key -eq 'disabled') {
      $bar = $value.IndexOf('|')
      if ($bar -lt 1 -or $value.Substring($bar + 1).Trim() -eq '') {
        Stop-SpoolRefused "${Path} line ${n}: a disabled test needs a name and a reason, as 'disabled = <test> | <reason>'"
      }
      $current.Disabled.Add([pscustomobject]@{ Test = $value.Substring(0, $bar).Trim(); Reason = $value.Substring($bar + 1).Trim() })
      continue
    }
    if ($current.Values.ContainsKey($key)) { Stop-SpoolRefused "${Path} line ${n}: [$($current.Name)] gives '$key' twice" }
    $current.Values[$key] = $value
  }
  return $sections
}

# ------------------------------------------------------------------------------------------------
# The build tree and the bundle

# The build tree (build\<Preset>, or -BuildDir) and the checked bundle of one plugin in it.
# Returns an object with Build (Get-SpoolBuildInfo) and Bundle (Read-SpoolBundle).
function Get-SpoolValidationTarget {
  param([string]$Preset, [string]$BuildDir, [Parameter(Mandatory = $true)][string]$Plugin)
  if ($Preset -and $BuildDir) { Stop-SpoolUsage 'give -Preset or -BuildDir, not both' }
  if (-not $BuildDir) {
    if (-not $Preset) { $Preset = 'dev' }
    $BuildDir = Get-SpoolPresetBuildDir -Preset $Preset
  }
  $info = Get-SpoolBuildInfo -BuildDir $BuildDir
  $bundle = Get-SpoolBundle -Plugin $Plugin -BuildDir $info.BuildDir
  return [pscustomobject]@{ Build = $info; Bundle = $bundle }
}

# ------------------------------------------------------------------------------------------------
# Output folders

$SpoolOutDirMarker = '.spool-validation'

# Makes $Path an empty folder for one run. A folder that exists is emptied only if an earlier run of
# these scripts made it (it holds the marker file); any other folder that is not empty is refused,
# so a mistyped -OutDir never deletes anything else.
function Initialize-SpoolOutDir {
  param([Parameter(Mandatory = $true)][string]$Path)
  $dir = ConvertTo-SpoolFullPath $Path
  if (Test-Path -LiteralPath $dir -PathType Leaf) { Stop-SpoolRefused "the output folder $dir is a file" }
  if (Test-Path -LiteralPath $dir -PathType Container) {
    if (Test-SpoolLink -Path $dir) { Stop-SpoolRefused "the output folder $dir is a junction or link" }
    $marker = Join-Path $dir $SpoolOutDirMarker
    $entries = @(Get-ChildItem -LiteralPath $dir -Force)
    if ($entries.Count -gt 0) {
      if (-not (Test-Path -LiteralPath $marker -PathType Leaf)) {
        Stop-SpoolRefused "the output folder $dir is not empty and was not made by these scripts (no $SpoolOutDirMarker in it); give another -OutDir"
      }
      if (-not (Remove-SpoolDirectory -Path $dir)) {
        Stop-SpoolRefused "cannot empty the output folder $dir (a file in it is in use?)"
      }
    }
  }
  [void][System.IO.Directory]::CreateDirectory($dir)
  [System.IO.File]::WriteAllText((Join-Path $dir $SpoolOutDirMarker), "made by tools\validator.ps1 or tools\pluginval.ps1; emptied at the start of each run`r`n")
  return $dir
}

# ------------------------------------------------------------------------------------------------
# Running a program

# One argument for a Windows command line, quoted the way CommandLineToArgvW (and the C runtime)
# reads it back: unchanged unless it is empty or holds a space, a tab or a quote.
function ConvertTo-SpoolArgument {
  param([AllowEmptyString()][Parameter(Mandatory = $true)][string]$Value)
  if ($Value -ne '' -and $Value -notmatch '[\s"]') { return $Value }
  $backslash = [char]92
  $sb = New-Object System.Text.StringBuilder
  [void]$sb.Append('"')
  $pending = 0
  foreach ($c in $Value.ToCharArray()) {
    if ($c -eq $backslash) { $pending++; continue }
    if ($c -eq [char]34) {
      [void]$sb.Append($backslash, 2 * $pending + 1)
      [void]$sb.Append([char]34)
    } else {
      if ($pending -gt 0) { [void]$sb.Append($backslash, $pending) }
      [void]$sb.Append($c)
    }
    $pending = 0
  }
  if ($pending -gt 0) { [void]$sb.Append($backslash, 2 * $pending) }
  [void]$sb.Append('"')
  return $sb.ToString()
}

# The text of a command line, for the log and for -DryRun.
function Format-SpoolCommandLine {
  param([Parameter(Mandatory = $true)][string]$FilePath, [string[]]$Arguments = @())
  return ((@($FilePath) + @($Arguments)) | ForEach-Object { ConvertTo-SpoolArgument $_ }) -join ' '
}

# Runs $FilePath with $Arguments in $WorkingDirectory and waits for it, at most $TimeoutSeconds.
# Standard output and standard error go to $LogPath and $LogPath.stderr.txt (merged into $LogPath
# at the end), and unless -Quiet each line of standard output is echoed as it arrives. $Environment
# maps variable names to values for the program: a $null value removes the variable. The script's
# own environment is restored afterwards. On a time-out the program and every process it started
# are ended (taskkill /T on its process id; nothing else is touched), and each is waited for (up to
# 10 s in all) so that none still holds the log when it is read.
# Returns ExitCode ($null after a time-out), TimedOut, Seconds and Lines (the whole log).
function Invoke-SpoolTool {
  param(
    [Parameter(Mandatory = $true)][string]$FilePath,
    [string[]]$Arguments = @(),
    [Parameter(Mandatory = $true)][string]$LogPath,
    [Parameter(Mandatory = $true)][string]$WorkingDirectory,
    [int]$TimeoutSeconds = 1800,
    [hashtable]$Environment = @{},
    [switch]$Quiet
  )
  $errPath = "$LogPath.stderr.txt"
  $argLine = (@($Arguments) | ForEach-Object { ConvertTo-SpoolArgument $_ }) -join ' '
  $saved = @{}
  foreach ($name in $Environment.Keys) {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
    [Environment]::SetEnvironmentVariable($name, $Environment[$name], 'Process')
  }
  $timedOut = $false
  $watch = [System.Diagnostics.Stopwatch]::StartNew()
  try {
    $start = @{
      FilePath               = $FilePath
      WorkingDirectory       = $WorkingDirectory
      NoNewWindow            = $true
      PassThru               = $true
      RedirectStandardOutput = $LogPath
      RedirectStandardError  = $errPath
    }
    if ($argLine) { $start['ArgumentList'] = $argLine }
    $proc = Start-Process @start
    $null = $proc.Handle   # Windows PowerShell keeps the exit code only if the handle was taken
  } finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name], 'Process') }
  }

  $state = @{ Path = $LogPath; Reader = $null; Carry = ''; Quiet = [bool]$Quiet }
  try {
    while (-not $proc.WaitForExit(250)) {
      Write-SpoolNewOutput -State $state
      if ($watch.Elapsed.TotalSeconds -gt $TimeoutSeconds) {
        $timedOut = $true
        Write-Host "  TIME-OUT after $TimeoutSeconds s: ending $(Split-Path -Leaf $FilePath) (process $($proc.Id)) and the processes it started"
        # taskkill only starts ending each process, so the ones it is about to end are found first
        # and each is waited for: a killed child that has not finished exiting still holds the log,
        # and reading the log then fails with a sharing violation.
        $children = @(Get-SpoolChildProcesses -Root $proc)
        & "$env:SystemRoot\System32\taskkill.exe" /PID $proc.Id /T /F 2>&1 | ForEach-Object { Write-Host "  $_" }
        $wait = [System.Diagnostics.Stopwatch]::StartNew()
        [void]$proc.WaitForExit(10000)
        foreach ($child in $children) {
          $ms = [int][Math]::Max(0, 10000 - $wait.ElapsedMilliseconds)
          try { [void]$child.WaitForExit($ms) } catch { }
          $child.Dispose()
        }
        break
      }
    }
    if (-not $timedOut) { $proc.WaitForExit() }
    Write-SpoolNewOutput -State $state -Final
  } finally {
    if ($null -ne $state.Reader) { $state.Reader.Dispose() }
  }
  $watch.Stop()

  $exitCode = $null
  if (-not $timedOut) { $exitCode = $proc.ExitCode }
  $lines = @(if (Test-Path -LiteralPath $LogPath) { [System.IO.File]::ReadAllLines($LogPath) })
  if (Test-Path -LiteralPath $errPath) {
    $errLines = @([System.IO.File]::ReadAllLines($errPath))
    if ($errLines.Count -gt 0) {
      if (-not $Quiet) { foreach ($l in $errLines) { Write-Host $l } }
      [System.IO.File]::AppendAllLines($LogPath, [string[]](@('', '---- standard error ----') + $errLines))
      $lines = @($lines) + @('', '---- standard error ----') + $errLines
    }
    Remove-Item -LiteralPath $errPath -Force -ErrorAction SilentlyContinue
  }
  return [pscustomobject]@{ ExitCode = $exitCode; TimedOut = $timedOut; Seconds = [Math]::Round($watch.Elapsed.TotalSeconds, 1); Lines = $lines }
}

# The processes $Root started, and the ones those started, as Process objects whose handles are
# already open, so a process id that is reused later cannot be taken for one of them. A process
# counts as a child only if it was created after its parent, which leaves out a stale parent id left
# by an older process that has ended. A process that cannot be opened is left out, and if the list
# cannot be read at all, there is nothing to wait for. Call it as @(Get-SpoolChildProcesses ...).
function Get-SpoolChildProcesses {
  param([Parameter(Mandatory = $true)][System.Diagnostics.Process]$Root)
  $found = New-Object System.Collections.Generic.List[System.Diagnostics.Process]
  try {
    $rootCreated = $Root.StartTime
    $all = @(Get-CimInstance -ClassName Win32_Process -Property ProcessId, ParentProcessId, CreationDate -ErrorAction Stop)
  } catch { return }
  $queue = New-Object System.Collections.Generic.Queue[object]
  $queue.Enqueue([pscustomobject]@{ Id = $Root.Id; Created = $rootCreated })
  while ($queue.Count -gt 0) {
    $parent = $queue.Dequeue()
    foreach ($p in $all) {
      if ([int]$p.ParentProcessId -ne $parent.Id -or [int]$p.ProcessId -eq $parent.Id) { continue }
      if ($null -eq $p.CreationDate -or $p.CreationDate -lt $parent.Created) { continue }
      try {
        $process = [System.Diagnostics.Process]::GetProcessById([int]$p.ProcessId)
        $null = $process.Handle
      } catch { continue }
      $found.Add($process)
      $queue.Enqueue([pscustomobject]@{ Id = [int]$p.ProcessId; Created = $p.CreationDate })
    }
  }
  return $found.ToArray()
}

# Echoes what a running program has added to its log since the last call: whole lines only, unless
# -Final (then the rest too). $State holds Path, Reader, Carry (an incomplete last line) and Quiet.
# The log is opened for reading beside the program's own handle (Start-Process shares it for reading).
function Write-SpoolNewOutput {
  param([Parameter(Mandatory = $true)][hashtable]$State, [switch]$Final)
  if ($null -eq $State.Reader) {
    if (-not (Test-Path -LiteralPath $State.Path)) { return }
    $fs = [System.IO.File]::Open($State.Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]'ReadWrite, Delete')
    $State.Reader = New-Object System.IO.StreamReader($fs, [System.Text.Encoding]::UTF8)
  }
  $text = $State.Carry + $State.Reader.ReadToEnd()
  $end = $text.LastIndexOf("`n") + 1
  if ($Final) { $end = $text.Length }
  $State.Carry = $text.Substring($end)
  if ($State.Quiet -or $end -eq 0) { return }
  $chunk = $text.Substring(0, $end)
  if ($chunk.EndsWith("`n")) { $chunk = $chunk.Substring(0, $chunk.Length - 1) }
  foreach ($line in $chunk.Split("`n")) { Write-Host $line.TrimEnd("`r") }
}

# The last $Count lines of a run's log, indented, for a failure report.
function Write-SpoolTail {
  param([string[]]$Lines = @(), [int]$Count = 40)
  if ($Lines.Count -eq 0) { Write-Host '  (the program wrote nothing)'; return }
  $from = [Math]::Max(0, $Lines.Count - $Count)
  Write-Host "  The last $($Lines.Count - $from) lines it wrote:"
  for ($i = $from; $i -lt $Lines.Count; $i++) { Write-Host "    $($Lines[$i])" }
}

# The problems of a run that did not end normally, or an empty list.
function Get-SpoolRunProblems {
  param([Parameter(Mandatory = $true)]$Run, [int]$TimeoutMinutes)
  $problems = New-Object System.Collections.Generic.List[string]
  if ($Run.TimedOut) { $problems.Add("it did not finish within $TimeoutMinutes min and was ended") }
  elseif ($Run.ExitCode -ne 0) { $problems.Add("it exited with code $($Run.ExitCode)") }
  return ,$problems
}

# ------------------------------------------------------------------------------------------------
# Steinberg's validator (VST3 SDK 3.8.1, public.sdk/samples/vst-hosting/validator)

# The validator's console report: its "Result: N tests passed, M tests failed" line, the tests that
# failed (the "[name: description]" line before each "[XXXXXXX Failed]"), and the tests whose setup
# or teardown failed, which it prints but does not count.
function Read-SpoolValidatorReport {
  param([string[]]$Lines = @())
  $passed = $null; $failed = $null
  $failedTests = New-Object System.Collections.Generic.List[string]
  $uncounted = New-Object System.Collections.Generic.List[string]
  $current = $null
  foreach ($line in $Lines) {
    if ($line -match '^Result: (\d+) tests passed, (\d+) tests failed') { $passed = [int]$Matches[1]; $failed = [int]$Matches[2]; continue }
    if ($line -eq '[Succeeded]') { continue }
    if ($line -eq '[XXXXXXX Failed]') { $failedTests.Add([string]$current); continue }
    if ($line -match '^Failed to (setup|teardown) test!') { $uncounted.Add("$current ($($Matches[1]) failed)"); continue }
    if ($line -match '^\[([^\]:]+)(:.*)?\]$') { $current = $Matches[1].Trim() }
  }
  return [pscustomobject]@{ Passed = $passed; Failed = $failed; FailedTests = $failedTests.ToArray(); Uncounted = $uncounted.ToArray() }
}

# Passing: exit code 0, a Result line with no failure and at least one pass, and no setup or
# teardown failure.
function Get-SpoolValidatorVerdict {
  param([Parameter(Mandatory = $true)]$Run, [int]$TimeoutMinutes)
  $report = Read-SpoolValidatorReport -Lines $Run.Lines
  $problems = Get-SpoolRunProblems -Run $Run -TimeoutMinutes $TimeoutMinutes
  if ($null -eq $report.Passed) {
    $problems.Add('it printed no "Result:" line')
    $counts = 'no result'
  } else {
    $counts = "$($report.Passed) tests passed, $($report.Failed) failed"
    if ($report.Failed -gt 0) { $problems.Add("$($report.Failed) tests failed: " + ($report.FailedTests -join '; ')) }
    if ($report.Passed -lt 1) { $problems.Add('no test passed') }
  }
  if ($report.Uncounted.Count -gt 0) { $problems.Add('tests it did not count as failed: ' + ($report.Uncounted -join '; ')) }
  return [pscustomobject]@{ Problems = $problems.ToArray(); Counts = $counts; Report = $report }
}

# ------------------------------------------------------------------------------------------------
# pluginval (2.0)

# pluginval's JSON report (--json-results), or $null if it is missing or cannot be read.
function Read-SpoolPluginvalJson {
  param([Parameter(Mandatory = $true)][string]$Path)
  if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
  try { return ([System.IO.File]::ReadAllText($Path) | ConvertFrom-Json) } catch { return $null }
}

# What pluginval's console output says beyond the JSON report: the random seed of the run, and the
# tests that skipped themselves ("INFO: Skipping ..."), which the report counts as passed: Skips
# (each as "<test> (<message>)") and SkippedTests (the test names alone).
function Read-SpoolPluginvalLog {
  param([string[]]$Lines = @())
  $seed = $null
  $current = $null
  $skips = New-Object System.Collections.Generic.List[string]
  $skippedTests = New-Object System.Collections.Generic.List[string]
  foreach ($line in $Lines) {
    if ($line -match '^Random seed: (\S+)') { $seed = $Matches[1]; continue }
    if ($line -match '^Starting tests in: pluginval / (.+?)\.\.\.$') { $current = $Matches[1]; continue }
    if ($line -match '^INFO: (Skipping.*)$') {
      $skips.Add("$current ($($Matches[1].TrimEnd('.')))")
      if ($null -ne $current -and -not $skippedTests.Contains($current)) { $skippedTests.Add($current) }
    }
  }
  return [pscustomobject]@{ Seed = $seed; Skips = $skips.ToArray(); SkippedTests = $skippedTests.ToArray() }
}

# Tests pluginval runs only when its GUI tests are on (no --skip-gui-tests), named as its JSON
# report names them (2.0.0-beta3). A run with -WithGui is evidence for the editor (DESIGN 13.7: the
# only way the background-thread state test runs) only if its report lists each of these, passed.
# Without them the GUI tests did not run, for example because a stray SKIP_GUI_TESTS reached
# pluginval. A GUI run also adds Editor Automation, Editor stress, Editor DPI Awareness and a locale
# check; these three are the ones T1.10 and T1.12 rely on.
$SpoolPluginvalGuiTests = @('Editor', 'Open editor whilst processing', 'Background thread state')

# Passing: exit code 0, and, read independently of it, a JSON report whose summary counts at least
# one test, all passed, none failed or in error, every listed test "passed", at the strictness
# level asked for. With -WithGui the report must also list each of $SpoolPluginvalGuiTests, and
# none of them may have skipped itself.
function Get-SpoolPluginvalVerdict {
  param([Parameter(Mandatory = $true)]$Run, $Json, [Parameter(Mandatory = $true)][int]$Strictness, [int]$TimeoutMinutes, [switch]$WithGui)
  $console = Read-SpoolPluginvalLog -Lines $Run.Lines
  $problems = Get-SpoolRunProblems -Run $Run -TimeoutMinutes $TimeoutMinutes
  $counts = 'no report'
  if ($null -eq $Json -or $null -eq $Json.summary) {
    $problems.Add('it wrote no readable JSON report')
  } else {
    $s = $Json.summary
    $counts = "$($s.passed) of $($s.tests) tests passed, $($s.failed) failed, $($s.errors) errors"
    if ([int]$s.tests -lt 1) { $problems.Add('its report lists no test') }
    if ([int]$s.failed -ne 0 -or [int]$s.errors -ne 0 -or [int]$s.passed -ne [int]$s.tests) { $problems.Add("its report says $counts") }
    foreach ($t in @($Json.tests)) {
      if ($null -eq $t -or $t.status -eq 'passed') { continue }
      $messages = @($t.messages | ForEach-Object { [string]$_ } | Where-Object { $_ } | Select-Object -First 5)
      $detail = if ($messages.Count -gt 0) { ': ' + ($messages -join ' / ') } else { '' }
      $problems.Add("$($t.status): $($t.name)$detail")
    }
    $level = [string]$Json.properties.strictness_level
    if ($level -ne [string]$Strictness) { $problems.Add("its report gives strictness level '$level', not $Strictness") }
    if ($WithGui) {
      # A listed test that did not pass is already a problem above.
      $listed = @(@($Json.tests) | Where-Object { $null -ne $_ } | ForEach-Object { [string]$_.name })
      foreach ($name in $SpoolPluginvalGuiTests) {
        if ($listed -cnotcontains $name) {
          $problems.Add("its report does not list the GUI test '$name', so pluginval's GUI tests did not run")
        } elseif ($console.SkippedTests -ccontains $name) {
          $problems.Add("the GUI test '$name' skipped itself, so it tested nothing")
        }
      }
    }
  }
  return [pscustomobject]@{ Problems = $problems.ToArray(); Counts = $counts; Seed = $console.Seed; Skips = $console.Skips }
}
