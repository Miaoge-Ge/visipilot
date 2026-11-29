<#
.SYNOPSIS
  Remove a user-level VisiPilot installation.

.DESCRIPTION
  Removes shortcuts, the HKCU Apps & Features entry, the optional PATH entry and
  the install directory. User scripts/settings under %APPDATA%\VisiPilot are
  preserved (this installer never writes user data there).

.PARAMETER InstallDir
  Installation directory; defaults to %LOCALAPPDATA%\Programs\VisiPilot.

.PARAMETER KeepData
  Kept for compatibility; user data is always preserved.

.PARAMETER Quiet
  Suppress progress output.
#>
[CmdletBinding()]
param(
  [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\VisiPilot"),
  [switch]$KeepData,
  [switch]$Quiet
)

$ErrorActionPreference = "Stop"
$targetFull = [System.IO.Path]::GetFullPath($InstallDir).TrimEnd('\')
$scriptPath = $PSCommandPath
$tempScript = Join-Path $env:TEMP ("visipilot-uninstall-" + [guid]::NewGuid().ToString("N") + ".ps1")

# Re-launch from TEMP so the child can delete the install directory containing
# this script. The parent stays alive until the child finishes.
if (-not $env:VISIPILOT_UNINSTALL_CHILD)
{
  Copy-Item -LiteralPath $scriptPath -Destination $tempScript -Force
  $env:VISIPILOT_UNINSTALL_CHILD = "1"
  try
  {
    $childArgs = @(
      "-NoProfile",
      "-ExecutionPolicy", "Bypass",
      "-File", $tempScript,
      "-InstallDir", $targetFull
    )
    if ($KeepData) { $childArgs += "-KeepData" }
    if ($Quiet) { $childArgs += "-Quiet" }
    & powershell.exe @childArgs
    $code = $LASTEXITCODE
  }
  finally
  {
    Remove-Item Env:VISIPILOT_UNINSTALL_CHILD -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $tempScript -Force -ErrorAction SilentlyContinue
  }
  exit $code
}

$programs = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
$startShortcut = Join-Path $programs "VisiPilot.lnk"
if (Test-Path -LiteralPath $startShortcut)
{
  Remove-Item -LiteralPath $startShortcut -Force
}
$desktopShortcut = Join-Path ([Environment]::GetFolderPath("Desktop")) "VisiPilot.lnk"
if (Test-Path -LiteralPath $desktopShortcut)
{
  Remove-Item -LiteralPath $desktopShortcut -Force
}

$uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\VisiPilot"
if (Test-Path $uninstallKey)
{
  Remove-Item -Path $uninstallKey -Recurse -Force
}

$bin = Join-Path $targetFull "bin"
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
if ($userPath)
{
  $parts = @($userPath -split ';' | Where-Object { $_ -and $_.Trim() -ne '' -and $_ -ne $bin })
  [Environment]::SetEnvironmentVariable("Path", ($parts -join ';'), "User")
}

if (Test-Path -LiteralPath $targetFull)
{
  Remove-Item -LiteralPath $targetFull -Recurse -Force
}
if (-not $Quiet)
{
  Write-Host "VisiPilot removed from $targetFull (user data preserved)."
}
