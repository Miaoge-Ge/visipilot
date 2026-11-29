<#
.SYNOPSIS
  User-level VisiPilot installer (no administrator required).

.DESCRIPTION
  Copies this portable package to a per-user directory, creates shortcuts and
  registers an Apps & Features uninstall entry under HKCU. User settings in
  %APPDATA%\VisiPilot are never touched.

.PARAMETER InstallDir
  Target directory. Default: %LOCALAPPDATA%\Programs\VisiPilot

.PARAMETER DesktopShortcut
  Also create a desktop shortcut.

.PARAMETER AddToPath
  Add <InstallDir>\bin to the per-user PATH (enables `visipilot` from any shell).

.PARAMETER NoRegistry
  Skip the HKCU uninstall entry.

.PARAMETER Quiet
  Suppress progress output.
#>
[CmdletBinding()]
param(
  [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\VisiPilot"),
  [switch]$DesktopShortcut,
  [switch]$AddToPath,
  [switch]$NoRegistry,
  [switch]$Quiet
)

$ErrorActionPreference = "Stop"
$source = Split-Path -Parent $MyInvocation.MyCommand.Path
$launcher = Join-Path $source "VisiPilot.exe"
if (-not (Test-Path -LiteralPath $launcher))
{
  throw "VisiPilot.exe not found next to install.ps1; run the installer from the package root."
}

$sourceFull = [System.IO.Path]::GetFullPath($source).TrimEnd('\')
$targetFull = [System.IO.Path]::GetFullPath($InstallDir).TrimEnd('\')
if ($sourceFull -eq $targetFull)
{
  throw "InstallDir is the portable package itself; copy it to a different folder to install."
}
if ($targetFull.StartsWith($sourceFull + '\', [System.StringComparison]::OrdinalIgnoreCase))
{
  throw "InstallDir must not be inside the portable package."
}

$version = "0.0.0"
$buildInfo = Join-Path $source "BUILD-INFO.txt"
if (Test-Path -LiteralPath $buildInfo)
{
  $match = Select-String -LiteralPath $buildInfo -Pattern 'VisiPilot\s+([0-9]+\.[0-9]+\.[0-9]+)' |
    Select-Object -First 1
  if ($match -and $match.Matches.Count -gt 0)
  {
    $version = $match.Matches[0].Groups[1].Value
  }
}

if (-not $Quiet)
{
  Write-Host "Installing VisiPilot $version to $targetFull"
}
New-Item -ItemType Directory -Force -Path $targetFull | Out-Null
Copy-Item -Path (Join-Path $source "*") -Destination $targetFull -Recurse -Force
New-Item -ItemType Directory -Force -Path (Join-Path $targetFull "bin") | Out-Null

$exe = Join-Path $targetFull "VisiPilot.exe"
$shell = New-Object -ComObject WScript.Shell
$programs = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
New-Item -ItemType Directory -Force -Path $programs | Out-Null
$startShortcut = $shell.CreateShortcut((Join-Path $programs "VisiPilot.lnk"))
$startShortcut.TargetPath = $exe
$startShortcut.WorkingDirectory = $targetFull
$startShortcut.IconLocation = "$exe,0"
$startShortcut.Description = "VisiPilot visual automation IDE"
$startShortcut.Save()

if ($DesktopShortcut)
{
  $desktop = [Environment]::GetFolderPath("Desktop")
  $desktopShortcut = $shell.CreateShortcut((Join-Path $desktop "VisiPilot.lnk"))
  $desktopShortcut.TargetPath = $exe
  $desktopShortcut.WorkingDirectory = $targetFull
  $desktopShortcut.IconLocation = "$exe,0"
  $desktopShortcut.Save()
}

if (-not $NoRegistry)
{
  $uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\VisiPilot"
  New-Item -Path $uninstallKey -Force | Out-Null
  Set-ItemProperty -Path $uninstallKey -Name "DisplayName" -Value "VisiPilot"
  Set-ItemProperty -Path $uninstallKey -Name "DisplayVersion" -Value $version
  Set-ItemProperty -Path $uninstallKey -Name "Publisher" -Value "VisiPilot"
  Set-ItemProperty -Path $uninstallKey -Name "InstallLocation" -Value $targetFull
  Set-ItemProperty -Path $uninstallKey -Name "DisplayIcon" -Value "$exe,0"
  $uninstallScript = Join-Path $targetFull "uninstall.ps1"
  $uninstallCommand = "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$uninstallScript`" -InstallDir `"$targetFull`""
  Set-ItemProperty -Path $uninstallKey -Name "UninstallString" -Value $uninstallCommand
  Set-ItemProperty -Path $uninstallKey -Name "QuietUninstallString" -Value "$uninstallCommand -Quiet"
}

if ($AddToPath)
{
  $bin = Join-Path $targetFull "bin"
  $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
  $parts = @($userPath -split ';' | Where-Object { $_ -and $_.Trim() -ne '' })
  if ($parts -notcontains $bin)
  {
    [Environment]::SetEnvironmentVariable("Path", (($parts + $bin) -join ';'), "User")
    if (-not $Quiet)
    {
      Write-Host "Added $bin to the user PATH (new shells only)."
    }
  }
}

if (-not $Quiet)
{
  Write-Host "Installed VisiPilot $version"
  Write-Host "Start menu: VisiPilot.lnk"
  Write-Host "Uninstall:  $targetFull\uninstall.ps1"
}
