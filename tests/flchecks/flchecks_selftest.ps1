<#
  flchecks_selftest.ps1: the self-test of tools\fl-checks.ps1 (PLAN T3.09), run by ctest as flchecks.selftest.

    powershell -NoProfile -ExecutionPolicy Bypass -File tests\flchecks\flchecks_selftest.ps1
        -WorkDir <build>\tests\flchecks\selftest -BuildDir <build> -DeckBundle <Spool Deck (dev).vst3>

  Nothing of FL runs. The harness's render step is played by fake-fl-render.ps1, which copies WAV fixtures made
  here into place as a command-line render and the Deck would leave them: FL's file, the Deck's prints (through a
  .partial.wav, as print::PrintFile writes them) and the development Deck's log in SPOOL_LOG_DIR. The fixtures are
  made in -WorkDir from spool_wavtool's material: FL's file with the Deck (66 frames longer), without it, with a
  Master fade, with a late detector's head; the sidecars are spool_wavtool prints of them. Every comparison, the
  sidecar rule, the report, -Recheck, the dry runs and the refusals then run as in a real run, with the thresholds of
  tests\fl\expect.json (only the fade's times and the EFFECT row's two lengths are the fixtures'), and the Deck's
  own file print runs in the built Deck (spool_deckprint).

  The EFFECT row ("EFFECT role, Leave remainder") has two more projects in every run. FL's file of
  effect_playout_thru is a song of partials; FL's file of effect_playout is the same song as TAPE plays it at
  RESULT 140 with FL at 150: slowed by the Deck's print code, late by the Deck's 66 frames of latency slowed, and
  running on past the song's end while the backlog plays out. Their Deck logs are the real renders' lines with the
  fixtures' numbers, the STOPPED lines before and after the render included.

    run A  everything as it should be: every check passes, exit 0
    run B  one fault per check: FL's file not the original, the sidecar's head one frame early, the wrong detector,
           a Deck log without its restored state, a post-fader sidecar, TAPE output past the allowed head, no Deck
           log, only a .partial.wav: each check fails for its own reason, exit 1. EFFECT row: FL's file cut at the
           song's end (the backlog message), and the log of a Deck that stopped with the transport (no play-out line)
    run C  the render of one project fails, no new print (an old one is ignored), two new prints (the project's
           folder decides; then a short sidecar), two prints in other folders (no choice): exit 1. EFFECT row: no
           Deck log in either render (the reference cannot be shown to be a THRU render: nothing is compared)
    run D  the renderer refuses the second project (FL opened meanwhile): the rest are not rendered, exit 1
    run E  content faults with the head in place: a sidecar 1 % low (the rms and peak limits), a block lost before
           the fade (the limits before the fade); a Deck saved in TAPE without restoreTape (reopened in THRU,
           waiting for its resume button): no print, and a no-notify file that passes for nothing, exit 1. EFFECT
           row: FL's file 1 % low (the residual limits alone), and a render the host ended during the play-out (no
           STOPPED line before the render's end)
    run F  a lone -80 dBFS click (the peak limit alone), a 24-bit sidecar trimmed by the 1.0 dB its name states
           (the resample is trimmed the same and matches), a Deck saved in THRU, exit 1. EFFECT row: a reference
           that was a TAPE render (nothing is compared), and a play-out of the wrong length (N out of range)
    run G  a sidecar one source frame early (the head check both ways), a print under its complete name whose
           header was never finalised (PRINT INCOMPLETE), and a log restored in THRU and then in TAPE (the last
           "state restored" line decides), exit 1. EFFECT row: FL's file at the wrong speed (the residual)
    runs H to K   the EFFECT row alone (the set cut down to its projects and checks): FL's file too long (the
           length alone) and a Deck that stopped early (the STOPPED line not N s after the stop); FL's file without
           the latency's lag (the lag alone) and a log with two play-outs (the last is checked); a Deck saved in
           THRU (FL's file is the original: the backlog message quotes the reason); a host reset during the
           play-out (the STOPPED line's w is not after the stop's)
  Then -Recheck of run A, the dry run with the real expect.json and no projects (refused), a dry run with
  projects (nothing written), the FL-running refusal, and usage errors: an unknown set, and the fields of the
  EFFECT row's two kinds in expect.json (one missing, one not a number, one negative, no reference, two speeds).

  Exit codes: 0 passed; 1 an assertion failed; 77 skipped (spool_wavtool, spool_deckprint or the Deck not built).
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$WorkDir,
  [Parameter(Mandatory = $true)][string]$BuildDir,
  [string]$DeckBundle,
  [string]$Script,
  [string]$Expect
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Script) { $Script = Join-Path $repo 'tools\fl-checks.ps1' }
if (-not $Expect) { $Expect = Join-Path $repo 'tests\fl\expect.json' }
$fake = Join-Path $PSScriptRoot 'fake-fl-render.ps1'
$wavtool = Join-Path $BuildDir 'tools\spool_wavtool.exe'
$deckprint = Join-Path $BuildDir 'tools\spool_deckprint.exe'
$psExe = (Get-Process -Id $PID).Path

foreach ($needed in @($wavtool, $deckprint)) {
  if (-not (Test-Path -LiteralPath $needed -PathType Leaf)) { "SKIPPED: $needed is not built in this tree."; exit 77 }
}
if (-not $DeckBundle) { 'SKIPPED: no -DeckBundle.'; exit 77 }
$DeckBundle = $DeckBundle.Replace('/', '\').TrimEnd('\')
$module = Join-Path $DeckBundle ('Contents\x86_64-win\' + (Split-Path -Leaf $DeckBundle))
if (-not (Test-Path -LiteralPath $module -PathType Leaf)) { "SKIPPED: the Deck is not built in this tree ($module)."; exit 77 }

# A fresh work folder in the build tree. Temporary files (Add-Type's compiler) go there too.
$WorkDir = [System.IO.Path]::GetFullPath($WorkDir)
if (Test-Path -LiteralPath $WorkDir) { Remove-Item -LiteralPath $WorkDir -Recurse -Force }
New-Item -ItemType Directory -Path $WorkDir | Out-Null
$tmp = Join-Path $WorkDir 'tmp'
New-Item -ItemType Directory -Path $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP = $tmp

# ------------------------------------------------------------------------------------------------
# Assertions

$script:Failures = New-Object System.Collections.Generic.List[string]
$script:Passes = 0

function Assert-True {
  param([bool]$Condition, [Parameter(Mandatory = $true)][string]$What)
  if ($Condition) { $script:Passes++; Write-Host "ok    $What" } else { $script:Failures.Add($What); Write-Host "FAIL  $What" }
}

function Assert-Equal {
  param($Actual, $Expected, [Parameter(Mandatory = $true)][string]$What)
  Assert-True ([string]$Actual -eq [string]$Expected) "$What (got '$Actual', expected '$Expected')"
}

function Assert-Like {
  param([string]$Text, [Parameter(Mandatory = $true)][string]$Pattern, [Parameter(Mandatory = $true)][string]$What)
  $shown = if ($Text.Length -gt 300) { $Text.Substring(0, 300) + '...' } else { $Text }
  Assert-True ($Text -like $Pattern) "$What (text: '$shown')"
}

# ------------------------------------------------------------------------------------------------
# Running things

function Invoke-Native {
  param([Parameter(Mandatory = $true)][string]$Exe, [string[]]$Arguments = @())
  $previous = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  try {
    $lines = @(& $Exe @Arguments 2>&1 | ForEach-Object { [string]$_ })
    $code = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $previous
  }
  return [pscustomobject]@{ Code = $code; Text = ($lines -join "`n") }
}

function Invoke-WavTool {
  param([string[]]$Arguments)
  $r = Invoke-Native -Exe $wavtool -Arguments $Arguments
  if ($r.Code -ne 0) { throw "spool_wavtool $($Arguments -join ' ') exited $($r.Code):`n$($r.Text)" }
}

# Runs fl-checks.ps1 in its own PowerShell with these environment variables, and shows its output.
function Invoke-FlChecks {
  param([Parameter(Mandatory = $true)][string]$Label, [string[]]$Arguments, [hashtable]$Environment = @{})
  $saved = @{}
  foreach ($k in $Environment.Keys) {
    $saved[$k] = [Environment]::GetEnvironmentVariable($k)
    [Environment]::SetEnvironmentVariable($k, $Environment[$k])
  }
  try {
    $r = Invoke-Native -Exe $psExe -Arguments (@('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Script) + $Arguments)
  } finally {
    foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
  }
  Write-Host "---- $Label (exit $($r.Code))"
  foreach ($line in ($r.Text -split "`n")) { Write-Host "  | $line" }
  return $r
}

function Read-Report {
  param([Parameter(Mandatory = $true)][string]$ChecksDir)
  $path = Join-Path $ChecksDir 'report.json'
  if (-not (Test-Path -LiteralPath $path)) { return $null }
  return ([System.IO.File]::ReadAllText($path, [System.Text.Encoding]::UTF8) | ConvertFrom-Json)
}

function Get-CheckResult {
  param($Report, [Parameter(Mandatory = $true)][string]$Id)
  if ($null -eq $Report) { return $null }
  return @($Report.checks | Where-Object { $_.id -eq $Id })[0]
}

function Assert-Check {
  param($Report, [Parameter(Mandatory = $true)][string]$Id, [Parameter(Mandatory = $true)][string]$Verdict, [string]$SummaryLike, [string]$Run)
  $c = Get-CheckResult -Report $Report -Id $Id
  if ($null -eq $c) { Assert-True $false "${Run}: the report has the check $Id"; return }
  Assert-Equal $c.verdict $Verdict "${Run}: $Id verdict"
  if ($SummaryLike) { Assert-Like $c.summary $SummaryLike "${Run}: $Id says why" }
}

# ------------------------------------------------------------------------------------------------
# Fixtures: 32-bit float WAV files read, edited and written by a small C# helper.

Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.IO;
using System.Text;

public static class FlChecksFixture
{
    public static float[][] Read(string path, out int rate)
    {
        byte[] b = File.ReadAllBytes(path);
        if (b.Length < 12 || Encoding.ASCII.GetString(b, 0, 4) != "RIFF" || Encoding.ASCII.GetString(b, 8, 4) != "WAVE")
            throw new InvalidDataException(path + " is not a WAV file");
        int channels = 0, bits = 0, tag = 0, dataAt = -1, dataSize = 0;
        rate = 0;
        int i = 12;
        while (i + 8 <= b.Length)
        {
            string id = Encoding.ASCII.GetString(b, i, 4);
            int size = BitConverter.ToInt32(b, i + 4);
            if (id == "fmt ")
            {
                tag = BitConverter.ToUInt16(b, i + 8);
                channels = BitConverter.ToUInt16(b, i + 10);
                rate = BitConverter.ToInt32(b, i + 12);
                bits = BitConverter.ToUInt16(b, i + 22);
                if (tag == 0xFFFE) tag = BitConverter.ToUInt16(b, i + 32);
            }
            else if (id == "data")
            {
                dataAt = i + 8;
                dataSize = Math.Min(size, b.Length - dataAt);
                break;
            }
            i += 8 + size + (size & 1);
        }
        if (tag != 3 || bits != 32 || dataAt < 0 || channels < 1)
            throw new InvalidDataException(path + ": a 32-bit float WAV is needed");
        int frames = dataSize / (4 * channels);
        float[][] x = new float[channels][];
        for (int c = 0; c < channels; ++c) x[c] = new float[frames];
        for (int n = 0; n < frames; ++n)
            for (int c = 0; c < channels; ++c)
                x[c][n] = BitConverter.ToSingle(b, dataAt + 4 * (n * channels + c));
        return x;
    }

    public static void Write(string path, float[][] x, int rate)
    {
        int channels = x.Length, frames = x[0].Length;
        using (var w = new BinaryWriter(File.Create(path)))
        {
            int data = frames * channels * 4;
            w.Write(Encoding.ASCII.GetBytes("RIFF")); w.Write(36 + data); w.Write(Encoding.ASCII.GetBytes("WAVE"));
            w.Write(Encoding.ASCII.GetBytes("fmt ")); w.Write(16); w.Write((short)3); w.Write((short)channels);
            w.Write(rate); w.Write(rate * channels * 4); w.Write((short)(channels * 4)); w.Write((short)32);
            w.Write(Encoding.ASCII.GetBytes("data")); w.Write(data);
            for (int n = 0; n < frames; ++n)
                for (int c = 0; c < channels; ++c)
                    w.Write(x[c][n]);
        }
    }

    // front zero frames before, back zero frames after.
    public static float[][] Pad(float[][] x, int front, int back)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = new float[front + x[c].Length + back];
            Array.Copy(x[c], 0, y[c], front, x[c].Length);
        }
        return y;
    }

    // The first frames only.
    public static float[][] Cut(float[][] x, int frames)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = new float[frames];
            Array.Copy(x[c], 0, y[c], 0, frames);
        }
        return y;
    }

    // A fader fade: unity before start, down to zero at end in a straight line, zero after.
    public static float[][] Fade(float[][] x, int start, int end)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = (float[])x[c].Clone();
            for (int n = start; n < y[c].Length; ++n)
            {
                double g = n >= end ? 0.0 : (double)(end - n) / (end - start);
                y[c][n] = (float)(y[c][n] * g);
            }
        }
        return y;
    }

    // The first frames scaled: another head, as TAPE output before a late render detection.
    public static float[][] Head(float[][] x, int frames, float gain)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = (float[])x[c].Clone();
            for (int n = 0; n < frames && n < y[c].Length; ++n) y[c][n] *= gain;
        }
        return y;
    }

    // frames of noise after the end: a tail still ringing.
    public static float[][] AppendNoise(float[][] x, int frames, float amplitude, int seed)
    {
        var random = new Random(seed);
        float[][] y = Pad(x, 0, frames);
        for (int c = 0; c < y.Length; ++c)
            for (int n = x[c].Length; n < y[c].Length; ++n)
                y[c][n] = (float)((random.NextDouble() * 2.0 - 1.0) * amplitude);
        return y;
    }

    // frames from start set to zero on every channel: a block lost.
    public static float[][] Silence(float[][] x, int start, int frames)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = (float[])x[c].Clone();
            for (int n = start; n < start + frames && n < y[c].Length; ++n) y[c][n] = 0.0f;
        }
        return y;
    }

    // One frame changed on every channel.
    public static float[][] Poke(float[][] x, int frame, float delta)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = (float[])x[c].Clone();
            y[c][frame] += delta;
        }
        return y;
    }

    // The first frames left out: a capture that started that many source frames late.
    public static float[][] Drop(float[][] x, int frames)
    {
        float[][] y = new float[x.Length][];
        for (int c = 0; c < x.Length; ++c)
        {
            y[c] = new float[x[c].Length - frames];
            Array.Copy(x[c], frames, y[c], 0, y[c].Length);
        }
        return y;
    }

    // A WAV file's RIFF and data sizes set back to 0, the placeholders print::PrintFile writes before it finishes:
    // a print that was never finalised.
    public static void Unfinish(string path)
    {
        byte[] b = File.ReadAllBytes(path);
        Array.Copy(BitConverter.GetBytes(0), 0, b, 4, 4);
        int i = 12;
        bool found = false;
        while (i + 8 <= b.Length)
        {
            int size = BitConverter.ToInt32(b, i + 4);
            if (Encoding.ASCII.GetString(b, i, 4) == "data")
            {
                Array.Copy(BitConverter.GetBytes(0), 0, b, i + 4, 4);
                found = true;
                break;
            }
            i += 8 + size + (size & 1);
        }
        if (!found) throw new InvalidDataException(path + " has no data chunk");
        File.WriteAllBytes(path, b);
    }
}
'@

$rate = 48000
$base = Join-Path $WorkDir 'base'
New-Item -ItemType Directory -Path $base | Out-Null
$materialPath = Join-Path $base 'material.wav'
Invoke-WavTool @('generate', '--out', $materialPath, '--rate', "$rate", '--frames', '288000', '--channels', '2', '--random-partials', '48',
                 '--rms', '0.15', '--noise', '0.003', '--seed', '3109', '--format', 'float32')
$readRate = 0
$material = [FlChecksFixture]::Read($materialPath, [ref]$readRate)
$song = [FlChecksFixture]::Pad($material, 24000, 0)        # half a second of silence first, as an empty bar 1
$withDeck = [FlChecksFixture]::Pad($song, 0, 66)            # FL's file with the Deck: 66 frames longer (M5)
$fadeStart = 3.0
$fadeEnd = 4.5
$faded = [FlChecksFixture]::Fade($withDeck, [int]($fadeStart * $rate), [int]($fadeEnd * $rate))

# The EFFECT row's audio. In an EFFECT render at RESULT 140 with FL at 150, FL's file is the song slowed by 140/150 and
# late by the Deck's latency slowed: sample t of it is the song at t x r - 66 x (1 - r), r = 14/15. So the fixture
# is the Deck's print (spool_wavtool print, 150 -> 140) of the same song 66 x (1 - r) = 4.4 frames late. spool_wavtool
# delays its partials by a fraction of a sample exactly, and its fades with them; noise it does not delay, so this
# material has none. The real file comes from the live reader (-113 dBr against the print below 16 kHz); here both
# sides are prints, so the residual is far below the limits and only the faults stand out.
$effectFromBpm = 150
$effectToBpm = 140
$effectSpeed = @('--from-bpm', "$effectFromBpm", '--to-bpm', "$effectToBpm")
$effectLatency = 66
$effectLag = $effectLatency * ($effectFromBpm / $effectToBpm - 1)            # 4.714 frames of FL's file
$effectDelay = ($effectLatency * (1 - $effectToBpm / $effectFromBpm)).ToString('0.######', [System.Globalization.CultureInfo]::InvariantCulture)
$effectMaterial = @('--rate', "$rate", '--frames', '288000', '--channels', '2', '--random-partials', '48', '--rms', '0.15',
                    '--seed', '3109', '--fade', '2400', '--format', 'float32')
$effectOnTimePath = Join-Path $base 'effect-material.wav'
$effectLatePath = Join-Path $base 'effect-material-late.wav'
Invoke-WavTool (@('generate', '--out', $effectOnTimePath) + $effectMaterial)
Invoke-WavTool (@('generate', '--out', $effectLatePath, '--delay', $effectDelay) + $effectMaterial)
$effectSong = [FlChecksFixture]::Pad([FlChecksFixture]::Read($effectOnTimePath, [ref]$readRate), 24000, 0)
$effectSongLate = [FlChecksFixture]::Pad([FlChecksFixture]::Read($effectLatePath, [ref]$readRate), 24000, 0)
$effectStop = $effectSong[0].Length                              # w when the transport stops: the song's end
$thruFl = [FlChecksFixture]::Pad($effectSong, 0, 400)            # FL's THRU file: the song and two ticks of remainder

# Audio printed at a speed by the Deck's print code, read back.
function Get-Printed {
  param([Parameter(Mandatory = $true)]$Audio, [Parameter(Mandatory = $true)][string[]]$Speed)
  $source = Join-Path $base 'printed.source.wav'
  $out = Join-Path $base 'printed.wav'
  if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out }   # a print is never overwritten
  [FlChecksFixture]::Write($source, $Audio, $rate)
  Invoke-WavTool (@('print', '--in', $source, '--out', $out) + $Speed)
  $r = 0
  $printed = [FlChecksFixture]::Read($out, [ref]$r)
  Remove-Item -LiteralPath $source
  Remove-Item -LiteralPath $out
  return ,$printed
}

# FL's file of the EFFECT render: the play-out runs to the end of the slowed song, and FL ends the file 115 frames
# before the slowed reference's end, as measured (2026-12-12: 3,397,600 frames against 3,397,715).
$effectPlayed = Get-Printed -Audio ([FlChecksFixture]::Pad($effectSongLate, 0, 400)) -Speed $effectSpeed
$effectFrames = $effectPlayed[0].Length - 115
$effectFl = [FlChecksFixture]::Cut($effectPlayed, $effectFrames)
$effectStopped = $effectFrames - 305                             # w of the STOPPED line (measured: 305 frames before the file's end)
$effectEnded = $effectFrames + 400                               # w of the render's end
$effectBacklogSeconds = $effectStop * ($effectFromBpm / $effectToBpm - 1) / $rate   # what the stop leaves to play out
$effectPlayoutText = $effectBacklogSeconds.ToString('0.00', [System.Globalization.CultureInfo]::InvariantCulture)
# The faults. Before the play-out fix FL's file ended two ticks after the THRU render's (3,171,600 against 3,171,200).
$effectCut = [FlChecksFixture]::Cut($effectPlayed, $thruFl[0].Length + 400)
$effectLow = [FlChecksFixture]::Head($effectFl, $effectFrames, 0.99)                 # 1 % low throughout
$effectWrongSpeed = Get-Printed -Audio ([FlChecksFixture]::Pad($effectSongLate, 0, 400)) -Speed @('--from-bpm', "$effectFromBpm", '--to-bpm', '139')
$effectTooLong = [FlChecksFixture]::Pad($effectFl, 0, [int](0.3 * $rate))            # 0.3 s of silence after the end
$effectNoLatency = [FlChecksFixture]::Cut((Get-Printed -Audio $thruFl -Speed $effectSpeed), $effectFrames)   # the lag is 0

# A sidecar: the Deck's print of what it captured, made by the Deck's own print code at the set's speed. $Extra adds
# print options: --format int24 --trim-db 1.0 is a 24-bit print the Deck's rule trimmed by 1.0 dB.
function New-Print {
  param([Parameter(Mandatory = $true)]$Audio, [Parameter(Mandatory = $true)][string]$Path, [string[]]$Extra = @())
  $source = "$Path.source.wav"
  [FlChecksFixture]::Write($source, $Audio, $rate)
  Invoke-WavTool (@('print', '--in', $source, '--out', $Path, '--from-bpm', '140', '--to-bpm', '150') + @($Extra | Where-Object { $_ }))
  Remove-Item -LiteralPath $source
}

# One project's fixtures: FL's file, the prints the Deck writes (file|path under the print root), its log, an exit code.
function New-ProjectFixture {
  param([Parameter(Mandatory = $true)][string]$Set, [Parameter(Mandatory = $true)][string]$Name, [Parameter(Mandatory = $true)]$Fl,
        [object[]]$Prints = @(), [string[]]$Log = @(), [string[]]$DefaultLog = @(), [int]$ExitCode = 0)
  $dir = Join-Path (Join-Path $WorkDir "fixtures-$Set") $Name
  New-Item -ItemType Directory -Path $dir -Force | Out-Null
  [FlChecksFixture]::Write((Join-Path $dir 'fl.wav'), $Fl, $rate)
  $lines = New-Object System.Collections.Generic.List[string]
  $i = 0
  foreach ($p in $Prints) {
    $file = "print$i.wav"
    New-Print -Audio $p.Audio -Path (Join-Path $dir $file) -Extra @($p.Extra | Where-Object { $_ })
    $lines.Add("$file|$($p.Target)")
    $i++
  }
  if ($lines.Count -gt 0) { [System.IO.File]::WriteAllLines((Join-Path $dir 'prints.txt'), $lines.ToArray()) }
  if ($Log.Count -gt 0) { [System.IO.File]::WriteAllLines((Join-Path $dir 'deck.log'), $Log) }
  if ($DefaultLog.Count -gt 0) { [System.IO.File]::WriteAllLines((Join-Path $dir 'deck-default.log'), $DefaultLog) }
  if ($ExitCode -ne 0) { [System.IO.File]::WriteAllText((Join-Path $dir 'exit.txt'), "$ExitCode") }
}

function New-PrintSpec { param($Audio, [string]$Target, [string[]]$Extra = @()) return [pscustomobject]@{ Audio = $Audio; Target = $Target; Extra = $Extra } }

# One print of a project's fixtures made unfinished: its RIFF and data sizes are the placeholders (0) a print has
# before PrintFile finalises it, under its complete name.
function Set-PrintUnfinished {
  param([Parameter(Mandatory = $true)][string]$Set, [Parameter(Mandatory = $true)][string]$Name, [int]$Index = 0)
  [FlChecksFixture]::Unfinish((Join-Path (Join-Path (Join-Path $WorkDir "fixtures-$Set") $Name) "print$Index.wav"))
}

# The EFFECT row's two projects for a run: as they should be, but for what the run names. An EFFECT render prints
# nothing, so they have no prints.
function New-EffectFixtures {
  param([Parameter(Mandatory = $true)][string]$Set, $Fl = $effectFl, [string[]]$Log = $logEffect, $ThruFl = $thruFl, [string[]]$ThruLog = $logEffectThru)
  New-ProjectFixture -Set $Set -Name effect_playout -Fl $Fl -Log $Log
  New-ProjectFixture -Set $Set -Name effect_playout_thru -Fl $ThruFl -Log $ThruLog
}

# The development Deck's log lines (plugins\deck\Processor.cpp), as FL's render would leave them: the state the
# project reopened it with (setStateInformation, 11.2), its prepare, and the render it found.
$restoredTape = '2026-12-12 10:30:01.050 [4242] deck #1: state restored: TAPE, speed +119.44 c'
$restoredResume = '2026-12-12 10:30:01.050 [4242] deck #1: state restored: TAPE (reopened in THRU, resume offered), speed +119.44 c'
$restoredThru = '2026-12-12 10:30:01.050 [4242] deck #1: state restored: THRU, speed +119.44 c'
$prepared = '2026-12-12 10:30:01.100 [4242] deck #1: prepared at 48000 Hz, blocks up to 4096'
$detectedOffline = "2026-12-12 10:30:01.104 [4242] deck #1: render detected by the host's offline flag at w=0, MASTER role: FL's file gets the delayed input"
$detectedLate = "2026-12-12 10:30:01.180 [4242] deck #1: render detected by calls faster than real time for 2 s at w=96215, MASTER role: FL's file gets the delayed input"
$logOffline = @($restoredTape, $prepared, $detectedOffline)
$logLate = @($restoredTape, $prepared, $detectedLate)
$logLateNoState = @($prepared, $detectedLate)              # no "state restored" line
$logLateResume = @($restoredResume, $prepared, $detectedLate) # saved in TAPE without restoreTape
$logLateThru = @($restoredThru, $prepared, $detectedLate)     # saved in THRU

# The EFFECT row's logs: the lines of the real renders (2026-12-12, 21:12 and 21:17) with the fixtures' numbers. The
# Deck is STOPPED at w=0 before the render (FL loading the project) and again after it: neither is the play-out's end.
function Get-DeckLog {
  param([string[]]$Lines)
  $i = 0
  return @($Lines | ForEach-Object { '2026-12-12 21:12:18.{0:000} [4242] deck #1: {1}' -f (400 + 2 * $i++), $_ })
}
$effectOpening = @('prepared at 48000 Hz, blocks up to 1024, real time, tail infinite', 'host reset, treated as a seek at w=0',
                   'state IDLE -> STOPPED at w=0', 'ring in use: 60.0 s at w=200', 'released',
                   'prepared at 48000 Hz, blocks up to 4096, offline, tail 60.0 s')
$effectDetected = "render detected by the host's offline flag at w=0, EFFECT role: FL's file gets TAPE"
$effectClosing = @('released', 'prepared at 48000 Hz, blocks up to 1024, real time, tail infinite', 'host reset, treated as a seek at w=0',
                   'state IDLE -> STOPPED at w=0', 'released')
function Get-PlayoutLine { param([long]$At = $effectStop, [string]$Seconds = $effectPlayoutText) return "the transport stopped at w=$At in the EFFECT render: TAPE plays out $Seconds s of slowed audio, then stops" }
function Get-EndedLine { param([long]$At) return "render ended (the host's offline flag) at w=$At" }
# The render's lines between the detection and its end.
function Get-EffectLog {
  param([string[]]$Render, [string]$Restored = 'state restored: TAPE, speed -119.44 c')
  return (Get-DeckLog (@($Restored) + $effectOpening + @($effectDetected, 'state IDLE -> BEHIND at w=0') + $Render + $effectClosing))
}
$logEffect = Get-EffectLog @((Get-PlayoutLine), "state BEHIND -> STOPPED at w=$effectStopped", (Get-EndedLine $effectEnded))
# Before the fix (the afternoon of 2026-12-12): the Deck stopped with the transport, and FL ended the remainder.
$logEffectFlushed = Get-EffectLog @("state BEHIND -> STOPPED at w=$effectStop", (Get-EndedLine ($effectStop + 1200)))
# The Master fader at 0 (21:05): the play-out began, and FL ended the render 600 samples later.
$logEffectEndedEarly = Get-EffectLog @((Get-PlayoutLine), (Get-EndedLine ($effectStop + 600)))
# A play-out of 0.80 s, which the Deck then plays: only its length is wrong.
$logEffectLong = Get-EffectLog @((Get-PlayoutLine -Seconds '0.80'), "state BEHIND -> STOPPED at w=$($effectStop + [int](0.8 * $rate))",
                                 (Get-EndedLine ($effectStop + [int](0.8 * $rate) + 400)))
# The Deck stops 0.2 s into the play-out it announced.
$logEffectStoppedEarly = Get-EffectLog @((Get-PlayoutLine), "state BEHIND -> STOPPED at w=$($effectStop + [int](0.2 * $rate))", (Get-EndedLine $effectEnded))
# A stop and a start during the render, then the stop at the song's end: two play-outs, the first never finished.
$logEffectTwice = Get-EffectLog @((Get-PlayoutLine -At 96000 -Seconds '0.14'), 'state BEHIND -> LOCKED at w=97200', 'state LOCKED -> BEHIND at w=97300',
                                  (Get-PlayoutLine), "state BEHIND -> STOPPED at w=$effectStopped", (Get-EndedLine $effectEnded))
# A host reset during the play-out: the count of input samples starts again, and the Deck is STOPPED at w=0.
$logEffectReset = Get-EffectLog @((Get-PlayoutLine), 'host reset, treated as a seek at w=0', 'state BEHIND -> STOPPED at w=0', (Get-EndedLine 800))
# The reference: the Deck in THRU logs the render and no state (it stays IDLE).
$logEffectThru = Get-DeckLog (@('state restored: THRU, speed -119.44 c', 'prepared at 48000 Hz, blocks up to 4096, offline, tail 0.0 s', $effectDetected,
                                (Get-EndedLine ($effectStop + 800)), 'released'))
# The Deck of effect_playout saved in THRU: the same lines.
$logEffectSavedThru = $logEffectThru

$neutralName = 'print_neutral\print_neutral 2026-12-12 1030 [140-150bpm +119c].wav'
$fadeName = 'print_fade\print_fade 2026-12-12 1031 [140-150bpm +119c].wav'
$fadeTrimName = 'print_fade\print_fade 2026-12-12 1031 [140-150bpm +119c] [24b -1.0dB].wav'
$untitledName = 'untitled\untitled 2026-12-12 1032 [140-150bpm +119c].wav'
$oldName = 'print_neutral\print_neutral 2026-12-01 0900 [140-150bpm +119c].wav'

# Run A: everything right. The neutral capture holds 66 frames more than FL's file, a tail still ringing: FL renders L
# frames more than it keeps (M5), so the Deck's input runs on past FL's file.
$captured = [FlChecksFixture]::AppendNoise($withDeck, 66, 0.01, 7)
New-ProjectFixture -Set A -Name print_nodeck -Fl $song
New-ProjectFixture -Set A -Name print_neutral -Fl $withDeck -Prints @(New-PrintSpec $captured $neutralName) -Log $logOffline
New-ProjectFixture -Set A -Name print_fade -Fl $faded -Prints @(New-PrintSpec $withDeck $fadeName) -Log $logOffline
New-ProjectFixture -Set A -Name print_nonotify -Fl ([FlChecksFixture]::Head($withDeck, [int](1.2 * $rate), 0.5)) `
  -Prints @(New-PrintSpec $withDeck $untitledName) -DefaultLog $logLate   # SPOOL_LOG_DIR did not reach this "FL"
New-EffectFixtures -Set A

# Run B: one fault per check.
New-ProjectFixture -Set B -Name print_nodeck -Fl ([FlChecksFixture]::Poke($song, 96000, 0.001))
New-ProjectFixture -Set B -Name print_neutral -Fl $withDeck `
  -Prints @(New-PrintSpec ([FlChecksFixture]::Pad($withDeck, 1, 0)) $neutralName) -Log $logLateNoState
New-ProjectFixture -Set B -Name print_fade -Fl $faded -Prints @(New-PrintSpec $faded $fadeName) -Log $logOffline
New-ProjectFixture -Set B -Name print_nonotify -Fl ([FlChecksFixture]::Head($withDeck, [int](3.5 * $rate), 0.5)) `
  -Prints @(New-PrintSpec $withDeck ($untitledName -replace '\.wav$', '.partial.wav'))
New-EffectFixtures -Set B -Fl $effectCut -Log $logEffectFlushed   # as before the play-out fix

# Run C: renders and prints the rule has to deal with.
$short = [FlChecksFixture]::Cut($withDeck, $withDeck[0].Length - $rate)
New-ProjectFixture -Set C -Name print_nodeck -Fl $song -ExitCode 4
New-ProjectFixture -Set C -Name print_neutral -Fl $withDeck -Log $logOffline
New-ProjectFixture -Set C -Name print_fade -Fl $faded -Log $logOffline `
  -Prints @((New-PrintSpec $withDeck 'other\other 2026-12-12 1031 [140-150bpm +119c].wav'), (New-PrintSpec $short $fadeName))
New-ProjectFixture -Set C -Name print_nonotify -Fl $withDeck -Log $logLate `
  -Prints @((New-PrintSpec $withDeck 'a\a 2026-12-12 1032 [+119c].wav'), (New-PrintSpec $withDeck 'b\b 2026-12-12 1032 [+119c].wav'))
New-EffectFixtures -Set C -Log @() -ThruLog @()   # no Deck log in either render

# Run D: the renderer refuses the second project (FL opened meanwhile): the rest are not rendered.
New-ProjectFixture -Set D -Name print_neutral -Fl $withDeck -Prints @(New-PrintSpec $withDeck $neutralName) -Log $logOffline
New-ProjectFixture -Set D -Name print_nodeck -Fl $song -ExitCode 3
New-ProjectFixture -Set D -Name print_fade -Fl $faded -Prints @(New-PrintSpec $withDeck $fadeName) -Log $logOffline
New-ProjectFixture -Set D -Name print_nonotify -Fl $withDeck -Log $logLate

# Run E: content faults with the head in place, which only the residual limits see, and a Deck saved in TAPE without
# restoreTape: reopened in THRU waiting for its resume button, it prints nothing and plays no TAPE head, so FL's
# no-notify file equals the Deck-free one from the first frame.
New-ProjectFixture -Set E -Name print_nodeck -Fl $song
New-ProjectFixture -Set E -Name print_neutral -Fl $withDeck -Log $logOffline `
  -Prints @(New-PrintSpec ([FlChecksFixture]::Head($captured, $captured[0].Length, 0.99)) $neutralName)  # 1 % low throughout
New-ProjectFixture -Set E -Name print_fade -Fl $faded -Log $logOffline `
  -Prints @(New-PrintSpec ([FlChecksFixture]::Silence($withDeck, [int](1.5 * $rate), 4096)) $fadeName)   # a block lost before the fade
New-ProjectFixture -Set E -Name print_nonotify -Fl $withDeck -Log $logLateResume
New-EffectFixtures -Set E -Fl $effectLow -Log $logEffectEndedEarly

# Run F: a lone click (the peak limit's case: the rms limit averages it away), a 24-bit print the Deck's rule
# trimmed by 1.0 dB as its name states (the harness must trim the resample the same), and a Deck saved in THRU.
New-ProjectFixture -Set F -Name print_nodeck -Fl $song
New-ProjectFixture -Set F -Name print_neutral -Fl $withDeck -Log $logOffline `
  -Prints @(New-PrintSpec ([FlChecksFixture]::Poke($captured, 2 * $rate, 0.0001)) $neutralName)  # -80 dBFS at 2 s
New-ProjectFixture -Set F -Name print_fade -Fl $faded -Log $logOffline `
  -Prints @(New-PrintSpec $withDeck $fadeTrimName @('--format', 'int24', '--trim-db', '1.0'))
New-ProjectFixture -Set F -Name print_nonotify -Fl $withDeck -Log $logLateThru
New-EffectFixtures -Set F -Log $logEffectLong -ThruLog $logEffect   # the reference rendered in TAPE

# Run G: a sidecar one source frame early (the capture's first frame lost: head trim one frame too many, as a late
# fallback block would give), a print under its complete name whose header was never finalised, and a log with two
# "state restored" lines, THRU and then TAPE: the last decides.
New-ProjectFixture -Set G -Name print_nodeck -Fl $song
New-ProjectFixture -Set G -Name print_neutral -Fl $withDeck -Log $logOffline `
  -Prints @(New-PrintSpec ([FlChecksFixture]::Drop($captured, 1)) $neutralName)
New-ProjectFixture -Set G -Name print_fade -Fl $faded -Log $logOffline -Prints @(New-PrintSpec $withDeck $fadeName)
Set-PrintUnfinished -Set G -Name print_fade
New-ProjectFixture -Set G -Name print_nonotify -Fl ([FlChecksFixture]::Head($withDeck, [int](1.2 * $rate), 0.5)) `
  -Prints @(New-PrintSpec $withDeck $untitledName) -Log @($restoredThru, $prepared, $restoredTape, $detectedLate)
New-EffectFixtures -Set G -Fl $effectWrongSpeed

# Runs H to K: the EFFECT row alone. H: FL's file 0.3 s too long, and a Deck that stopped 0.2 s into its play-out.
# I: FL's file without the latency's lag, and two play-outs in the log. J: the Deck saved in THRU, so FL's file is the
# original, as the reference's. K: a host reset during the play-out, FL's file as it should be.
New-EffectFixtures -Set H -Fl $effectTooLong -Log $logEffectStoppedEarly
New-EffectFixtures -Set I -Fl $effectNoLatency -Log $logEffectTwice
New-EffectFixtures -Set J -Fl $thruFl -Log $logEffectSavedThru
New-EffectFixtures -Set K -Log $logEffectReset

# The test projects (stand-ins: the fake renderer never opens them) and the thresholds: the real file's, with the
# fixtures' fade.
$projects = Join-Path $WorkDir 'projects'
New-Item -ItemType Directory -Path $projects | Out-Null
foreach ($n in @('print_neutral', 'print_nodeck', 'print_fade', 'print_nonotify', 'effect_playout', 'effect_playout_thru')) {
  [System.IO.File]::WriteAllText((Join-Path $projects "$n.flp"), 'a stand-in for the self-test, not an FL project')
}

# A copy of a thresholds file, changed by $Edit (which gets the parsed document).
function New-ExpectFile {
  param([Parameter(Mandatory = $true)][string]$From, [Parameter(Mandatory = $true)][string]$Name, [Parameter(Mandatory = $true)][scriptblock]$Edit)
  $doc = [System.IO.File]::ReadAllText($From, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
  & $Edit $doc
  $path = Join-Path $WorkDir "expect-$Name.json"
  [System.IO.File]::WriteAllText($path, ($doc | ConvertTo-Json -Depth 12), (New-Object System.Text.UTF8Encoding $false))
  return $path
}

function Get-ExpectProject { param($Doc, [string]$Name) return @($Doc.sets.ms3.projects | Where-Object { $_.name -eq $Name })[0] }
function Get-ExpectCheck { param($Doc, [string]$Id) return @($Doc.sets.ms3.checks | Where-Object { $_.id -eq $Id })[0] }

# The real thresholds with the fixtures' times: the fade's, and the EFFECT row's two lengths, which follow from the
# song's (6.5 s here, 66 s in tests\fl): the play-out, and how far FL's file must run past the reference's end.
$selftestExpect = New-ExpectFile -From $Expect -Name 'selftest' -Edit {
  param($doc)
  $fadeProject = Get-ExpectProject $doc 'print_fade'
  $fadeProject.fade_start_seconds = $fadeStart
  $fadeProject.fade_end_seconds = $fadeEnd
  (Get-ExpectCheck $doc 'effect.playout').expect_playout_seconds = [double]$effectPlayoutText
  (Get-ExpectCheck $doc 'effect.fl_file').min_extra_seconds = [Math]::Round($effectBacklogSeconds - 0.1, 2)
}
# The same with the EFFECT row alone, for runs H to K, and without the set's render rate: the renderer then gets no
# -SampleRate, render.json records none, and the play-out check takes the rate of FL's file.
$effectExpect = New-ExpectFile -From $selftestExpect -Name 'selftest-effect' -Edit {
  param($doc)
  $doc.sets.ms3.projects = @($doc.sets.ms3.projects | Where-Object { $_.name -like 'effect_*' })
  $doc.sets.ms3.checks = @($doc.sets.ms3.checks | Where-Object { $_.id -like 'effect.*' })
  $doc.sets.ms3.PSObject.Properties.Remove('render_sample_rate')
}

function Get-RunArguments {
  param([Parameter(Mandatory = $true)][string]$Run, [Parameter(Mandatory = $true)][string]$Prints, [string]$ExpectFile = $selftestExpect)
  return @('-Set', 'ms3', '-Expect', $ExpectFile, '-ProjectDir', $projects, '-PrintRoot', $Prints, '-BuildDir', $BuildDir,
           '-DeckBundle', $DeckBundle, '-Out', (Join-Path $WorkDir "run-$Run"), '-RenderScript', $fake,
           '-DefaultLogDir', (Join-Path $WorkDir "default-logs-$Run"))
}

# One run of the EFFECT row alone: no prints are made, so the print root is a folder that never exists.
function Invoke-EffectRun {
  param([Parameter(Mandatory = $true)][string]$Run)
  $prints = Join-Path $WorkDir "prints-$Run"
  $r = Invoke-FlChecks -Label "run $Run" -Arguments (Get-RunArguments -Run $Run -Prints $prints -ExpectFile $effectExpect) `
    -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir "fixtures-$Run"); SPOOL_FLCHECKS_PRINTS = $prints }
  return [pscustomobject]@{ Code = $r.Code; Text = $r.Text; Report = (Read-Report (Join-Path $WorkDir "run-$Run\checks")) }
}

# The reasons one check's summary gives, and those it must not give.
function Assert-Reasons {
  param($Report, [Parameter(Mandatory = $true)][string]$Id, [Parameter(Mandatory = $true)][string]$Run, [string[]]$Has = @(), [string[]]$HasNot = @())
  $c = Get-CheckResult -Report $Report -Id $Id
  $summary = if ($null -eq $c) { '' } else { [string]$c.summary }
  foreach ($h in $Has) { Assert-Like $summary $h "${Run}: $Id gives its reason ($h)" }
  foreach ($n in $HasNot) { Assert-True ($null -ne $c -and $summary -notlike $n) "${Run}: $Id gives no other reason (not $n; summary: $summary)" }
}

function New-PrintRoot {
  param([Parameter(Mandatory = $true)][string]$Run)
  $root = Join-Path $WorkDir "prints-$Run"
  $old = Join-Path $root $oldName
  New-Item -ItemType Directory -Path (Split-Path -Parent $old) -Force | Out-Null
  New-Print -Audio $withDeck -Path $old   # a print from an earlier day: never the sidecar
  return $root
}

# ------------------------------------------------------------------------------------------------
# Run A: everything right.

$printsA = New-PrintRoot -Run A
$r = Invoke-FlChecks -Label 'run A' -Arguments (Get-RunArguments -Run A -Prints $printsA) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-A'); SPOOL_FLCHECKS_PRINTS = $printsA; SPOOL_FLCHECKS_DEFAULT_LOGS = (Join-Path $WorkDir 'default-logs-A') }
$runA = Join-Path $WorkDir 'run-A'
$report = Read-Report (Join-Path $runA 'checks')
Assert-Equal $r.Code 0 'run A: exit code'
Assert-Equal $report.result 'PASS' 'run A: result'
Assert-Check $report 'neutral.deck_removed' 'PASS' '*identical over*66 frames longer*' 'run A'
Assert-Check $report 'neutral.sidecar' 'PASS' '*head lag 0 frames*' 'run A'
Assert-Check $report 'neutral.detector' 'PASS' "*the host's offline flag*" 'run A'
Assert-Check $report 'fade.sidecar' 'PASS' '*in the fade*it differs*' 'run A'
Assert-Check $report 'fade.file_print' 'PASS' "*file print of FL's file equals the resample*" 'run A'
Assert-Check $report 'nonotify.detector' 'PASS' '*calls faster than real time for 2 s*' 'run A'
$c = Get-CheckResult $report 'nonotify.detector'
Assert-True (@($c.notes | Where-Object { $_ -like '*default folder*SPOOL_LOG_DIR did not reach*' }).Count -eq 1) 'run A: a log in the default folder is found, and noted'
Assert-Check $report 'nonotify.fl_file' 'PASS' '*after the head*' 'run A'
Assert-Check $report 'nonotify.sidecar' 'INFO' '*a sidecar appeared*' 'run A'
Assert-Check $report 'neutral.reopened' 'PASS' '*reopened in TAPE at +119.44 c (restoreTape on)*' 'run A'
Assert-Check $report 'fade.reopened' 'PASS' '*reopened in TAPE*' 'run A'
Assert-Check $report 'nonotify.reopened' 'PASS' '*reopened in TAPE*' 'run A'
$c = Get-CheckResult $report 'nonotify.reopened'
Assert-True (@($c.notes | Where-Object { $_ -like '*default folder*SPOOL_LOG_DIR did not reach*' }).Count -eq 1) 'run A: the reopened check reads a log in the default folder too, and notes it'
Assert-Equal $c.measured.mode 'TAPE' 'run A: the restored mode'
Assert-Equal $c.measured.waits_for_resume 'False' 'run A: the Deck does not wait for its resume button'
$c = Get-CheckResult $report 'neutral.deck_removed'
Assert-Equal $c.measured.length_difference 66 'run A: the file with the Deck is 66 frames longer'
$c = Get-CheckResult $report 'neutral.sidecar'
Assert-Equal $c.measured.compare.lag 0 'run A: the sidecar head lag'
Assert-True (([string]$c.measured.sidecar).EndsWith($neutralName)) 'run A: the sidecar is the new print, not the old one'
$c = Get-CheckResult $report 'nonotify.fl_file'
Assert-True ([double]$c.measured.head_seconds -gt 1.19 -and [double]$c.measured.head_seconds -lt 1.21) "run A: the no-notify head ends at 1.2 s (got $($c.measured.head_seconds))"
$c = Get-CheckResult $report 'nonotify.sidecar'
Assert-True (@($c.notes | Where-Object { $_ -like "*'untitled' folder, not 'print_nonotify'*" }).Count -eq 1) 'run A: a print named untitled is found and noted'
$render = [System.IO.File]::ReadAllText((Join-Path $runA 'print_neutral\render.json')) | ConvertFrom-Json
Assert-Equal @($render.prints).Count 1 'run A: one new print in the neutral render (the old print is not new)'
$given = [System.IO.File]::ReadAllText((Join-Path $runA 'print_neutral\fake-render-args.txt'))
Assert-Like $given '*SampleRate=48000*' 'run A: the renderer gets the set''s sample rate'
Assert-Like $given "*SPOOL_LOG_DIR=$(Join-Path $runA 'print_neutral\logs')*" 'run A: the Deck logs into the render''s own folder'
Assert-Equal @($render.logs).Count 1 'run A: the render records the Deck''s log'
$md = [System.IO.File]::ReadAllText((Join-Path $runA 'checks\report.md'))
Assert-True ($md.Contains('Result: **PASS**')) 'run A: report.md says PASS'
Assert-Like $md '*pre-fader line*' 'run A: report.md lists what the FL session checks'
# The EFFECT row.
Assert-Equal $report.required 14 'run A: the required checks, the EFFECT row''s four among them'
Assert-Check $report 'effect.reopened' 'PASS' '*reopened in TAPE at -119.44 c (restoreTape on)*' 'run A'
Assert-Check $report 'effect.detector' 'PASS' "*the host's offline flag*" 'run A'
Assert-Check $report 'effect.playout' 'PASS' "*the transport stopped at w=$effectStop*played out $effectPlayoutText s*STOPPED at w=$effectStopped*before the render's end at w=$effectEnded*" 'run A'
$c = Get-CheckResult $report 'effect.playout'
Assert-Equal $c.measured.stop_w $effectStop 'run A: the play-out line''s w'
Assert-Equal $c.measured.stopped_w $effectStopped 'run A: the STOPPED line after the play-out line, not the one before the render'
Assert-Equal $c.measured.sample_rate 48000 'run A: the render''s sample rate'
Assert-True ([Math]::Abs([double]$c.measured.stopped_after_seconds - ($effectStopped - $effectStop) / $rate) -lt 1e-9) "run A: the play-out's length by the log (got $($c.measured.stopped_after_seconds))"
Assert-Check $report 'effect.fl_file' 'PASS' "*past the reference's end*residual*lag 4.714286 frames*" 'run A'
$c = Get-CheckResult $report 'effect.fl_file'
Assert-True ([Math]::Abs([double]$c.measured.compare.lag - $effectLag) -lt 0.001) "run A: FL's file is late by the latency slowed, $effectLag frames (got $($c.measured.compare.lag))"
Assert-True ([Math]::Abs([double]$c.measured.expected_lag - $effectLag) -lt 1e-9) "run A: the expected lag is 66 x (150/140 - 1) (got $($c.measured.expected_lag))"
Assert-True ([bool]$c.measured.compare.exact -or [double]$c.measured.compare.rms_dbr -lt -100) "run A: the residual is under the limit (rms $($c.measured.compare.rms_dbr) dBr)"
Assert-Equal $c.measured.fl_frames $effectFrames 'run A: the frames of FL''s file'
Assert-Equal $c.measured.reference_frames $thruFl[0].Length 'run A: the frames of the reference'
Assert-Equal $c.measured.slowed_frames $effectPlayed[0].Length 'run A: the frames of the slowed reference'
Assert-True ([Math]::Abs([double]$c.measured.extra_seconds - ($effectFrames - $thruFl[0].Length) / $rate) -lt 1e-9) "run A: how far FL's file runs past the reference's end (got $($c.measured.extra_seconds))"
Assert-Like ([string]$c.measured.reference_restored) '*state restored: THRU, speed -119.44 c*' 'run A: the reference''s THRU line is read'
Assert-True ($md.Contains('| effect.fl_file | EFFECT role, Leave remainder | PASS |')) 'run A: report.md has the EFFECT row'

# ------------------------------------------------------------------------------------------------
# Run B: one fault per check.

$printsB = New-PrintRoot -Run B
$r = Invoke-FlChecks -Label 'run B' -Arguments (Get-RunArguments -Run B -Prints $printsB) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-B'); SPOOL_FLCHECKS_PRINTS = $printsB }
$report = Read-Report (Join-Path $WorkDir 'run-B\checks')
Assert-Equal $r.Code 1 'run B: exit code'
Assert-Equal $report.result 'FAIL' 'run B: result'
Assert-Check $report 'neutral.deck_removed' 'FAIL' '*from frame 96000*' 'run B'
Assert-Check $report 'neutral.sidecar' 'FAIL' '*head is not aligned*' 'run B'
$c = Get-CheckResult $report 'neutral.sidecar'
Assert-True ($c.summary -notlike '*residual*') "run B: the sidecar one frame early fails on its head alone (summary: $($c.summary))"
Assert-Check $report 'neutral.detector' 'FAIL' "*calls faster than real time*expected*the host's offline flag*" 'run B'
Assert-Check $report 'fade.sidecar' 'FAIL' '*does not differ*before the Master fader*' 'run B'
Assert-Check $report 'fade.file_print' 'PASS' '' 'run B'
Assert-Check $report 'nonotify.detector' 'FAIL' '*no log from the development Deck in print_nonotify\logs or the default log folder*' 'run B'
Assert-Check $report 'nonotify.fl_file' 'FAIL' '*after the first 2.5 s too*' 'run B'
Assert-Check $report 'nonotify.sidecar' 'INFO' '*PRINT INCOMPLETE*' 'run B'
$c = Get-CheckResult $report 'neutral.sidecar'
Assert-True ([Math]::Abs([double]$c.measured.compare.lag - 14.0 / 15.0) -lt 0.01) "run B: a capture one source frame early is 14/15 of a print frame off (got $($c.measured.compare.lag))"
Assert-Check $report 'neutral.reopened' 'FAIL' '*no "state restored" line*' 'run B'
Assert-Check $report 'fade.reopened' 'PASS' '' 'run B'
Assert-Check $report 'nonotify.reopened' 'FAIL' '*no log from the development Deck in print_nonotify\logs*' 'run B'
# The EFFECT row as before the play-out fix: FL's file ends two ticks after the reference's, and the Deck stopped
# with the transport.
Assert-Check $report 'effect.fl_file' 'FAIL' "the slowed backlog was cut: FL's file ends 0.008 s after the reference's end*" 'run B'
Assert-Reasons $report 'effect.fl_file' 'run B' -HasNot @('*residual*', '*the lag is*', '*s apart*', '*THRU render*')
$c = Get-CheckResult $report 'effect.fl_file'
Assert-True ([Math]::Abs([double]$c.measured.compare.lag - $effectLag) -lt 0.001) "run B: what there is of the cut file is in place (lag $($c.measured.compare.lag))"
Assert-Check $report 'effect.playout' 'FAIL' "*no play-out line*did not play*state BEHIND -> STOPPED at w=$effectStop*" 'run B'
Assert-Reasons $report 'effect.playout' 'run B' -HasNot @('*during the play-out*', '*expected*')
Assert-Check $report 'effect.reopened' 'PASS' '' 'run B'
Assert-Check $report 'effect.detector' 'PASS' '' 'run B'

# ------------------------------------------------------------------------------------------------
# Run C: a failed render, no new print, two prints the project's folder decides, two it cannot.

$printsC = New-PrintRoot -Run C
$r = Invoke-FlChecks -Label 'run C' -Arguments (Get-RunArguments -Run C -Prints $printsC) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-C'); SPOOL_FLCHECKS_PRINTS = $printsC }
$report = Read-Report (Join-Path $WorkDir 'run-C\checks')
Assert-Equal $r.Code 1 'run C: exit code'
Assert-Check $report 'neutral.deck_removed' 'NOT RUN' '*render of print_nodeck failed (exit 4*' 'run C'
Assert-Check $report 'nonotify.fl_file' 'NOT RUN' '*render of print_nodeck failed*' 'run C'
Assert-Check $report 'neutral.sidecar' 'FAIL' '*no print appeared*' 'run C'
Assert-Like (Get-CheckResult $report 'neutral.sidecar').summary '*no print appeared*is the Deck armed*restoreTape on*' 'run C: with the Deck reopened in TAPE, no print asks what else to look at'
Assert-Check $report 'fade.sidecar' 'FAIL' '*s apart, more than 0.5 s*' 'run C'
Assert-Check $report 'nonotify.sidecar' 'INFO' '*2 prints appeared*cannot choose*' 'run C'
$c = Get-CheckResult $report 'fade.sidecar'
Assert-True (@($c.notes | Where-Object { $_ -like "*2 prints appeared*'print_fade' folder is taken*" }).Count -eq 1) 'run C: of two new prints, the one in the project''s folder is taken'
# The EFFECT row without a Deck log: nothing shows the reference was a THRU render, so nothing is compared.
Assert-Check $report 'effect.fl_file' 'FAIL' '*effect_playout_thru cannot be shown to be a THRU render*no log from the development Deck in effect_playout_thru\logs*Nothing was compared*' 'run C'
Assert-True (-not (Test-Path -LiteralPath (Join-Path $WorkDir 'run-C\checks\effect.fl_file.compare.json'))) 'run C: without the reference''s log no comparison is made'
Assert-Check $report 'effect.playout' 'FAIL' '*no log from the development Deck in effect_playout\logs*' 'run C'
Assert-Check $report 'effect.reopened' 'FAIL' '*no log from the development Deck in effect_playout\logs*' 'run C'
Assert-Check $report 'effect.detector' 'FAIL' '*no log from the development Deck in effect_playout\logs*' 'run C'

# ------------------------------------------------------------------------------------------------
# Run D: a refusal stops the renders.

$printsD = New-PrintRoot -Run D
$r = Invoke-FlChecks -Label 'run D' -Arguments (Get-RunArguments -Run D -Prints $printsD) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-D'); SPOOL_FLCHECKS_PRINTS = $printsD }
$report = Read-Report (Join-Path $WorkDir 'run-D\checks')
Assert-Equal $r.Code 1 'run D: exit code'
Assert-Like $r.Text '*Stopped      the renderer refused print_nodeck*' 'run D: says it stopped'
Assert-True (-not (Test-Path -LiteralPath (Join-Path $WorkDir 'run-D\print_fade'))) 'run D: the projects after the refusal are not rendered'
Assert-Check $report 'neutral.sidecar' 'PASS' '' 'run D'
Assert-Check $report 'fade.sidecar' 'NOT RUN' '*print_fade was not rendered*' 'run D'
Assert-Check $report 'fade.reopened' 'NOT RUN' '*print_fade was not rendered*' 'run D'
Assert-Check $report 'effect.playout' 'NOT RUN' '*effect_playout was not rendered*' 'run D'
Assert-Check $report 'effect.fl_file' 'NOT RUN' '*effect_playout was not rendered*effect_playout_thru was not rendered*' 'run D'

# ------------------------------------------------------------------------------------------------
# Run E: content faults with the head in place; a Deck saved in TAPE without restoreTape.

$printsE = New-PrintRoot -Run E
$r = Invoke-FlChecks -Label 'run E' -Arguments (Get-RunArguments -Run E -Prints $printsE) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-E'); SPOOL_FLCHECKS_PRINTS = $printsE }
$report = Read-Report (Join-Path $WorkDir 'run-E\checks')
Assert-Equal $r.Code 1 'run E: exit code'
Assert-Equal $report.result 'FAIL' 'run E: result'
Assert-Check $report 'neutral.sidecar' 'FAIL' '*rms residual*dBr is above -100.00 dBr*peak residual*dBr is above -90.00 dBr*' 'run E'
$c = Get-CheckResult $report 'neutral.sidecar'
Assert-True ($c.summary -notlike '*head is not aligned*' -and $c.summary -notlike '*s apart*') "run E: a sidecar 1 % low fails on its residual alone (summary: $($c.summary))"
Assert-True ([Math]::Abs([double]$c.measured.compare.rms_dbr + 40.0) -lt 0.1) "run E: 1 % low is a residual of -40 dBr (got $($c.measured.compare.rms_dbr))"
Assert-True ([Math]::Abs([double]$c.measured.compare.lag) -lt 0.001) "run E: its head is in place (lag $($c.measured.compare.lag))"
Assert-Check $report 'fade.sidecar' 'FAIL' '*before the fade: rms residual*is above -100.00 dBr*' 'run E'
$c = Get-CheckResult $report 'fade.sidecar'
Assert-True ($c.summary -notlike '*head is not aligned*' -and $c.summary -notlike '*does not differ*' -and $c.summary -notlike '*s apart*') "run E: a block lost before the fade fails on the residual before the fade alone (summary: $($c.summary))"
Assert-Check $report 'fade.file_print' 'PASS' '' 'run E'
Assert-Check $report 'neutral.reopened' 'PASS' '' 'run E'
Assert-Check $report 'nonotify.reopened' 'FAIL' '*saved in TAPE without restoreTape*reopened in THRU waiting for its resume button*' 'run E'
$c = Get-CheckResult $report 'nonotify.reopened'
Assert-Equal $c.measured.waits_for_resume 'True' 'run E: the Deck waits for its resume button'
# What nonotify.reopened guards: with no TAPE head FL's file passes for nothing.
Assert-Check $report 'nonotify.fl_file' 'PASS' '*from the first frame*' 'run E'
Assert-Check $report 'nonotify.sidecar' 'INFO' '*no print appeared*saved in TAPE without restoreTape*state restored: TAPE (reopened in THRU*' 'run E'
# The EFFECT row: FL's file 1 % low, and a render the host ended 600 samples into the play-out.
Assert-Check $report 'effect.fl_file' 'FAIL' '*rms residual*dBr is above -100.00 dBr*peak residual*dBr is above -90.00 dBr*' 'run E'
Assert-Reasons $report 'effect.fl_file' 'run E' -HasNot @('*backlog was cut*', '*the lag is*', '*s apart*')
$c = Get-CheckResult $report 'effect.fl_file'
Assert-True ([Math]::Abs([double]$c.measured.compare.rms_dbr + 40.0) -lt 0.1) "run E: FL's file 1 % low is a residual of -40 dBr (got $($c.measured.compare.rms_dbr))"
Assert-Check $report 'effect.playout' 'FAIL' "*no STOPPED line before the render's end*ended the render during the play-out*w=$($effectStop + 600), 600 samples*" 'run E'
Assert-Reasons $report 'effect.playout' 'run E' -HasNot @('*no play-out line*', '*expected*')
$c = Get-CheckResult $report 'effect.playout'
Assert-True ($null -eq $c.measured.stopped_w) "run E: the STOPPED line after the render's end is not the play-out's (got '$($c.measured.stopped_w)')"

# ------------------------------------------------------------------------------------------------
# Run F: a lone click; a 24-bit sidecar trimmed by the 1.0 dB its name states; a Deck saved in THRU.

$printsF = New-PrintRoot -Run F
$r = Invoke-FlChecks -Label 'run F' -Arguments (Get-RunArguments -Run F -Prints $printsF) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-F'); SPOOL_FLCHECKS_PRINTS = $printsF }
$report = Read-Report (Join-Path $WorkDir 'run-F\checks')
Assert-Equal $r.Code 1 'run F: exit code'
Assert-Equal $report.result 'FAIL' 'run F: result'
Assert-Check $report 'neutral.sidecar' 'FAIL' '*peak residual*is above -90.00 dBr*' 'run F'
$c = Get-CheckResult $report 'neutral.sidecar'
Assert-True ($c.summary -notlike '*rms residual*' -and $c.summary -notlike '*head is not aligned*') "run F: a lone -80 dBFS click fails on the peak limit alone (summary: $($c.summary))"
Assert-True ($null -ne $c.measured.compare.rms_dbr -and [double]$c.measured.compare.rms_dbr -lt -100) "run F: the click's rms residual is under the rms limit (got $($c.measured.compare.rms_dbr) dBr)"
Assert-Check $report 'fade.sidecar' 'PASS' '*in the fade*it differs*' 'run F'
$c = Get-CheckResult $report 'fade.sidecar'
Assert-True (@($c.notes | Where-Object { $_ -like "*name states a 24-bit trim of 1.0 dB*" }).Count -eq 1) 'run F: the trim in the sidecar''s name is read'
Assert-True (([string]$c.measured.resample).EndsWith('print_fade.resample-trim10.wav')) "run F: the resample is trimmed by the name's 1.0 dB (got $($c.measured.resample))"
Assert-Equal $c.measured.sidecar_format 'int24' 'run F: the trimmed sidecar is a 24-bit print'
Assert-True ([bool]$c.measured.before_fade.exact -or [double]$c.measured.before_fade.rms_dbr -lt -100) "run F: before the fade the trimmed resample matches the 24-bit print to its rounding (rms residual $($c.measured.before_fade.rms_dbr) dBr)"
Assert-Check $report 'fade.file_print' 'PASS' '' 'run F'
Assert-Check $report 'nonotify.reopened' 'FAIL' '*saved in THRU, so it reopened with its print arming off*' 'run F'
Assert-Check $report 'nonotify.sidecar' 'INFO' '*no print appeared*saved in THRU*' 'run F'
# The EFFECT row: the reference was a TAPE render, so nothing is compared; and a play-out of 0.80 s.
Assert-Check $report 'effect.fl_file' 'FAIL' '*effect_playout_thru was not a THRU render*state restored: TAPE, speed -119.44 c*Nothing was compared*' 'run F'
Assert-Reasons $report 'effect.fl_file' 'run F' -HasNot @('*backlog was cut*', '*residual*', '*the lag is*')
Assert-True (-not (Test-Path -LiteralPath (Join-Path $WorkDir 'run-F\checks\effect.fl_file.compare.json'))) 'run F: against a TAPE reference no comparison is made'
Assert-Check $report 'effect.playout' 'FAIL' "*plays out 0.80 s*expected $effectPlayoutText s*" 'run F'
Assert-Reasons $report 'effect.playout' 'run F' -HasNot @('*no play-out line*', '*no STOPPED line*', '*s after the stop*')

# ------------------------------------------------------------------------------------------------
# Run G: an early sidecar; a complete-named print with an unfinished header; the last "state restored" line decides.

$printsG = New-PrintRoot -Run G
$r = Invoke-FlChecks -Label 'run G' -Arguments (Get-RunArguments -Run G -Prints $printsG) `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-G'); SPOOL_FLCHECKS_PRINTS = $printsG }
$report = Read-Report (Join-Path $WorkDir 'run-G\checks')
Assert-Equal $r.Code 1 'run G: exit code'
Assert-Equal $report.result 'FAIL' 'run G: result'
Assert-Check $report 'neutral.sidecar' 'FAIL' '*head is not aligned*print frames early*' 'run G'
$c = Get-CheckResult $report 'neutral.sidecar'
Assert-True ([Math]::Abs([double]$c.measured.compare.lag + 14.0 / 15.0) -lt 0.01) "run G: a capture one source frame late makes the sidecar 14/15 of a print frame early (got $($c.measured.compare.lag))"
Assert-True ($c.summary -notlike '*residual*') "run G: the early sidecar fails on its head alone (summary: $($c.summary))"
Assert-Check $report 'fade.sidecar' 'FAIL' '*header is incomplete (PRINT INCOMPLETE)*' 'run G'
$c = Get-CheckResult $report 'fade.sidecar'
Assert-True ($c.summary -notlike '*does not differ*' -and $c.summary -notlike '*head is not aligned*' -and $c.summary -notlike '*before the fade: rms*') "run G: the unfinished print fails on its header alone (summary: $($c.summary))"
Assert-Check $report 'nonotify.reopened' 'PASS' '*reopened in TAPE*' 'run G'
$c = Get-CheckResult $report 'nonotify.reopened'
Assert-Equal @($c.measured.restored).Count 2 'run G: both "state restored" lines are read'
Assert-Equal $c.measured.mode 'TAPE' 'run G: the last "state restored" line decides the mode'
Assert-Check $report 'neutral.reopened' 'PASS' '' 'run G'
# The EFFECT row: FL's file slowed to 139, not 140. It runs past the reference's end, so the backlog is not "cut".
Assert-Check $report 'effect.fl_file' 'FAIL' '*rms residual*dBr is above -100.00 dBr*' 'run G'
Assert-Reasons $report 'effect.fl_file' 'run G' -HasNot @('*backlog was cut*')
$c = Get-CheckResult $report 'effect.fl_file'
Assert-True ([double]$c.measured.compare.rms_dbr -gt -20) "run G: at the wrong speed the residual is near the signal (got $($c.measured.compare.rms_dbr) dBr)"
Assert-Check $report 'effect.playout' 'PASS' '' 'run G'

# ------------------------------------------------------------------------------------------------
# Runs H to K: the EFFECT row alone.

$run = Invoke-EffectRun -Run H
Assert-Equal $run.Code 1 'run H: exit code'
Assert-Equal $run.Report.required 4 'run H: the EFFECT row''s four checks alone'
Assert-Check $run.Report 'effect.fl_file' 'FAIL' "*s apart, more than 0.1 s*" 'run H'
Assert-Reasons $run.Report 'effect.fl_file' 'run H' -HasNot @('*backlog was cut*', '*residual*', '*the lag is*')
Assert-Check $run.Report 'effect.playout' 'FAIL' "*STOPPED 0.200 s after the stop*not the $effectPlayoutText s*" 'run H'
Assert-Reasons $run.Report 'effect.playout' 'run H' -HasNot @('*no play-out line*', '*no STOPPED line*', '*expected*')

$run = Invoke-EffectRun -Run I
Assert-Equal $run.Code 1 'run I: exit code'
Assert-Check $run.Report 'effect.fl_file' 'FAIL' '*the lag is 0 frames*expected 4.714286*66 frames of latency*' 'run I'
Assert-Reasons $run.Report 'effect.fl_file' 'run I' -HasNot @('*backlog was cut*', '*residual*', '*s apart*')
Assert-Check $run.Report 'effect.playout' 'PASS' "*the transport stopped at w=$effectStop*" 'run I'
$c = Get-CheckResult $run.Report 'effect.playout'
Assert-True (@($c.notes | Where-Object { $_ -like '*2 play-out lines*the last*' }).Count -eq 1) 'run I: of two play-outs the last is checked, and noted'
$render = [System.IO.File]::ReadAllText((Join-Path $WorkDir 'run-I\effect_playout\render.json')) | ConvertFrom-Json
Assert-Equal $render.sample_rate 0 'run I: the set gives no render rate, so render.json records none'
Assert-Equal $c.measured.sample_rate 48000 'run I: the play-out check then takes the rate of FL''s file'

$run = Invoke-EffectRun -Run J
Assert-Equal $run.Code 1 'run J: exit code'
Assert-Check $run.Report 'effect.reopened' 'FAIL' '*saved in THRU*' 'run J'
Assert-Check $run.Report 'effect.fl_file' 'FAIL' "the slowed backlog was cut: FL's file ends 0.000 s after the reference's end*the Deck was saved in THRU*plays no TAPE*" 'run J'
Assert-Check $run.Report 'effect.playout' 'FAIL' '*no play-out line*' 'run J'
Assert-Reasons $run.Report 'effect.playout' 'run J' -HasNot @('*state * -> STOPPED*')

$run = Invoke-EffectRun -Run K
Assert-Equal $run.Code 1 'run K: exit code'
Assert-Check $run.Report 'effect.playout' 'FAIL' "*the STOPPED line (w=0) does not come after the stop (w=$effectStop)*" 'run K'
Assert-Reasons $run.Report 'effect.playout' 'run K' -HasNot @('*no STOPPED line*', '*s after the stop*', '*expected*')
Assert-Check $run.Report 'effect.fl_file' 'PASS' '' 'run K'

# ------------------------------------------------------------------------------------------------
# -Recheck: run A's renders checked again, into a new folder.

$r = Invoke-FlChecks -Label 'recheck of run A' -Arguments @('-Set', 'ms3', '-Expect', $selftestExpect, '-ProjectDir', $projects,
  '-PrintRoot', $printsA, '-BuildDir', $BuildDir, '-DeckBundle', $DeckBundle, '-Recheck', $runA)
Assert-Equal $r.Code 0 'recheck: exit code'
$rechecks = @(Get-ChildItem -LiteralPath $runA -Directory -Filter 'checks-*')
Assert-Equal $rechecks.Count 1 'recheck: a new checks folder'
if ($rechecks.Count -eq 1) {
  $report = Read-Report $rechecks[0].FullName
  Assert-Equal $report.result 'PASS' 'recheck: result'
  Assert-Check $report 'effect.playout' 'PASS' "*STOPPED at w=$effectStopped*" 'recheck'
  Assert-Check $report 'effect.fl_file' 'PASS' "*past the reference's end*" 'recheck'
  Assert-True (Test-Path -LiteralPath (Join-Path $rechecks[0].FullName 'effect.fl_file.compare.json')) 'recheck: the EFFECT row''s comparison is made again, in the new folder'
}

# ------------------------------------------------------------------------------------------------
# Dry runs and refusals.

$empty = Join-Path $WorkDir 'no-projects'
New-Item -ItemType Directory -Path $empty | Out-Null
$r = Invoke-FlChecks -Label 'dry run, the real expect.json, no projects' -Arguments @('-Set', 'ms3', '-DryRun', '-ProjectDir', $empty, '-BuildDir', $BuildDir)
Assert-Equal $r.Code 3 'dry run without projects: refused'
Assert-Like $r.Text '*REFUSED: The test projects of set ''ms3'' do not exist yet*print_neutral.flp*print_nodeck.flp*print_fade.flp*print_nonotify.flp*effect_playout.flp*effect_playout_thru.flp*Nothing was rendered*' 'dry run without projects: names every missing project'

$printsDry = Join-Path $WorkDir 'prints-dry'
$r = Invoke-FlChecks -Label 'dry run with projects' -Arguments @('-Set', 'ms3', '-Expect', $selftestExpect, '-ProjectDir', $projects,
  '-PrintRoot', $printsDry, '-BuildDir', $BuildDir, '-DeckBundle', $DeckBundle, '-Out', (Join-Path $WorkDir 'run-dry'), '-RenderScript', $fake, '-DryRun') `
  -Environment @{ SPOOL_FLCHECKS_FIXTURES = (Join-Path $WorkDir 'fixtures-A'); SPOOL_FLCHECKS_PRINTS = $printsDry }
Assert-Equal $r.Code 0 'dry run with projects: exit code'
Assert-Like $r.Text '*Would check  fade.file_print*Dry run: nothing rendered, compared or written.*' 'dry run with projects: says what it would do'
Assert-Like $r.Text "*Would check  effect.playout: the Deck's log in the render of effect_playout*play-out*$effectPlayoutText s*STOPPED*" 'dry run with projects: what the play-out check would read'
Assert-Like $r.Text "*Would check  effect.fl_file: FL's file of effect_playout against effect_playout_thru's slowed*16000 Hz*66 frames of latency*" 'dry run with projects: what the EFFECT file check would compare'
Assert-True (-not (Test-Path -LiteralPath (Join-Path $WorkDir 'run-dry'))) 'dry run with projects: no run folder'
Assert-True (-not (Test-Path -LiteralPath $printsDry)) 'dry run with projects: no print written'

# FL running: the stand-in for FL64 is this PowerShell's own process name, which is running now. Refused before any
# renderer is called.
$self = (Get-Process -Id $PID).ProcessName
$r = Invoke-FlChecks -Label 'FL running' -Arguments @('-Set', 'ms3', '-Expect', $selftestExpect, '-ProjectDir', $projects,
  '-BuildDir', $BuildDir, '-Out', (Join-Path $WorkDir 'run-fl'), '-DryRun', '-FlProcessName', $self)
Assert-Equal $r.Code 3 'FL running: refused'
Assert-Like $r.Text "*REFUSED: FL Studio is running ($self.exe, process*" 'FL running: says so'
Assert-True (-not (Test-Path -LiteralPath (Join-Path $WorkDir 'run-fl'))) 'FL running: nothing written'

$r = Invoke-FlChecks -Label 'unknown set' -Arguments @('-Set', 'nosuch', '-Expect', $selftestExpect, '-BuildDir', $BuildDir)
Assert-Equal $r.Code 2 'unknown set: usage error'
Assert-Like $r.Text "*There is no set 'nosuch'*" 'unknown set: says so'

# The new kinds' fields in expect.json: each is needed and is a number; the file check names two projects with one
# speed. A usage error names the check and the field before anything is rendered.
function Assert-ExpectUsage {
  param([Parameter(Mandatory = $true)][string]$Name, [Parameter(Mandatory = $true)][scriptblock]$Edit, [Parameter(Mandatory = $true)][string]$Like)
  $file = New-ExpectFile -From $selftestExpect -Name "usage-$Name" -Edit $Edit
  $out = Join-Path $WorkDir "run-usage-$Name"
  $r = Invoke-FlChecks -Label "usage: $Name" -Arguments @('-Set', 'ms3', '-Expect', $file, '-ProjectDir', $projects, '-BuildDir', $BuildDir,
    '-Out', $out, '-RenderScript', $fake, '-DryRun')
  Assert-Equal $r.Code 2 "usage, ${Name}: exit code"
  Assert-Like $r.Text $Like "usage, ${Name}: says which check and field"
  Assert-True ($r.Text -notlike '*Would render*') "usage, ${Name}: refused before any render is planned"
}
Assert-ExpectUsage -Name 'playout-missing' -Like "*USAGE ERROR: Check 'effect.playout' (log_playout) needs expect_playout_seconds*" -Edit {
  param($doc)
  (Get-ExpectCheck $doc 'effect.playout').PSObject.Properties.Remove('expect_playout_seconds') }
Assert-ExpectUsage -Name 'playout-a-list' -Like "*USAGE ERROR: Check 'effect.playout' (log_playout): expect_playout_seconds must be a number, not a list*" -Edit {
  param($doc)
  (Get-ExpectCheck $doc 'effect.playout').expect_playout_seconds = @(4.72) }
Assert-ExpectUsage -Name 'file-not-a-number' -Like "*USAGE ERROR: Check 'effect.fl_file' (slowed_original): max_rms_dbr must be a number, not 'quiet'*" -Edit {
  param($doc)
  (Get-ExpectCheck $doc 'effect.fl_file').max_rms_dbr = 'quiet' }
Assert-ExpectUsage -Name 'file-negative' -Like "*USAGE ERROR: Check 'effect.fl_file' (slowed_original): max_lag_error must not be negative*" -Edit {
  param($doc)
  (Get-ExpectCheck $doc 'effect.fl_file').max_lag_error = -0.05 }
Assert-ExpectUsage -Name 'file-no-reference' -Like "*USAGE ERROR: Check 'effect.fl_file' (slowed_original) needs a reference*" -Edit {
  param($doc)
  (Get-ExpectCheck $doc 'effect.fl_file').PSObject.Properties.Remove('reference') }
Assert-ExpectUsage -Name 'file-two-speeds' -Like "*USAGE ERROR: Check 'effect.fl_file' (slowed_original): effect_playout and effect_playout_thru give different speeds*" -Edit {
  param($doc)
  (Get-ExpectProject $doc 'effect_playout_thru').speed.to_bpm = 141 }

# ------------------------------------------------------------------------------------------------

Write-Host ''
if ($script:Failures.Count -gt 0) {
  Write-Host "flchecks self-test FAILED: $($script:Failures.Count) of $($script:Passes + $script:Failures.Count) assertions"
  foreach ($f in $script:Failures) { Write-Host "  $f" }
  exit 1
}
Write-Host "flchecks self-test passed: $($script:Passes) assertions"
exit 0
