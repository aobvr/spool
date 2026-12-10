<#
  tests\install\hold_module.ps1 - a stand-in for a host with a plugin module loaded, for the tests
  of tools\install.ps1 (PLAN T1.11: "with a dummy process holding a copy of the DLL loaded, the
  script refuses"). Never point it at a module a real host uses.

  powershell -NoProfile -ExecutionPolicy Bypass -File hold_module.ps1 -Path <module> -Ready <file>
             -Release <file> [-NoCode | -ImageResource] [-Seconds 120]

  Loads <module> with LoadLibraryExW and writes "loaded <pid>" to <Ready> ("error <code>" if the
  load fails). Holds the module until <Release> exists or -Seconds have passed, then unloads it and
  exits, so it never outlives a test that forgot it.

  -NoCode maps the module without running any of its code or loading its imports
  (DONT_RESOLVE_DLL_REFERENCES). The image is mapped and listed among the process's modules exactly
  as a host's load is, so a real plugin can be held without starting it.

  -ImageResource maps the module as an image resource (LOAD_LIBRARY_AS_IMAGE_RESOURCE): mapped as an
  image, so the file cannot be opened for writing, as with a real load, but not entered in the
  process's module list. That is all tools\install.ps1 can see of a host whose module list it may
  not read (FL Studio run elevated): only its write probe finds this holder.
#>
param(
  [Parameter(Mandatory = $true)][string]$Path,
  [Parameter(Mandatory = $true)][string]$Ready,
  [Parameter(Mandatory = $true)][string]$Release,
  [switch]$NoCode,
  [switch]$ImageResource,
  [int]$Seconds = 120
)
$ErrorActionPreference = 'Stop'

Add-Type -Namespace SpoolTests -Name ModuleLoader -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);
[DllImport("kernel32.dll", SetLastError = true)]
public static extern bool FreeLibrary(IntPtr module);
'@

# The ready file is written under another name and renamed, so a reader never sees it half written.
function Write-Ready {
  param([string]$Text)
  $tmp = "$Ready.tmp"
  [System.IO.File]::WriteAllText($tmp, $Text)
  [System.IO.File]::Move($tmp, $Ready)
}

if ($NoCode -and $ImageResource) {
  Write-Ready 'error -NoCode and -ImageResource cannot be used together'
  exit 2
}
$flags = [uint32]0
if ($NoCode) { $flags = [uint32]0x1 }           # DONT_RESOLVE_DLL_REFERENCES
if ($ImageResource) { $flags = [uint32]0x20 }   # LOAD_LIBRARY_AS_IMAGE_RESOURCE
$module = [SpoolTests.ModuleLoader]::LoadLibraryExW($Path, [IntPtr]::Zero, $flags)
if ($module -eq [IntPtr]::Zero) {
  Write-Ready "error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
  exit 2
}
Write-Ready "loaded $PID"
$clock = [Diagnostics.Stopwatch]::StartNew()
while (-not (Test-Path -LiteralPath $Release) -and $clock.Elapsed.TotalSeconds -lt $Seconds) { Start-Sleep -Milliseconds 50 }
[void][SpoolTests.ModuleLoader]::FreeLibrary($module)
exit 0
