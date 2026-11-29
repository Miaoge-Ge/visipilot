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
[CmdletBinding(SupportsShouldProcess)]
param(
  [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\VisiPilot"),
  [switch]$DesktopShortcut,
  [switch]$AddToPath,
  [switch]$NoRegistry,
  [switch]$NoShortcuts,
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
if ($sourceFull.StartsWith($targetFull + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'InstallDir must not contain the package.' }
. (Join-Path $source 'tools/package_files.ps1')
Assert-InstallRoot $targetFull
if (-not $PSCmdlet.ShouldProcess($targetFull, "Install VisiPilot $version")) { return }
$receipt = Resolve-PayloadPath $targetFull '.visipilot-install.json'
$ownsPath = $false
if (Test-Path -LiteralPath $receipt) {
  $previous = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
  if ($previous.product -ne 'VisiPilot' -or $previous.location -ne $targetFull) { throw 'Install receipt belongs to a different location.' }
  Assert-ReceiptInventory $previous $targetFull
  $ownsPath = [bool]$previous.ownsPath
}
$index = Read-PayloadIndex $source
if ($index.version -ne $version) { throw "Build information ($version) and file inventory ($($index.version)) disagree." }
$indexName = 'package-files.json'
$entries = @($index.files) + @([pscustomobject]@{ path = $indexName; sha256 = (Get-FileHash -LiteralPath (Join-Path $source $indexName)).Hash })
if ((Test-Path -LiteralPath $targetFull) -and (Get-ChildItem -LiteralPath $targetFull -Force | Select-Object -First 1) -and
    -not ((Test-Path -LiteralPath (Join-Path $targetFull 'VisiPilot.exe')) -and (Test-Path -LiteralPath (Join-Path $targetFull 'BUILD-INFO.txt')))) {
  throw 'InstallDir is occupied by another application or user files.'
}
$backup = Join-Path $targetFull ('.visipilot-backup-' + [guid]::NewGuid().ToString('N'))
foreach ($entry in $entries) {
  $sourceFile = Resolve-PayloadPath $source $entry.path
  if ((Get-FileHash -LiteralPath $sourceFile).Hash -ne $entry.sha256) { throw "Package file differs from inventory: $sourceFile" }
  $destination = Resolve-PayloadPath $targetFull $entry.path
  if ([IO.Directory]::Exists($destination)) { throw "An existing directory occupies the package file path: $destination" }
}
[IO.Directory]::CreateDirectory($targetFull) | Out-Null
$applied = [Collections.Generic.List[object]]::new()
try {
  foreach ($entry in $entries) {
    $target = Resolve-PayloadPath $targetFull $entry.path
    $existed = [IO.File]::Exists($target)
    if ($existed -and (Get-FileHash -LiteralPath $target).Hash -eq $entry.sha256) { continue }
    $parent = Split-Path -Parent $target
    [IO.Directory]::CreateDirectory($parent) | Out-Null
    $staged = Join-Path $parent ('.visipilot-stage-' + [guid]::NewGuid().ToString('N'))
    try {
      [IO.File]::Copy((Resolve-PayloadPath $source $entry.path), $staged)
      if ((Get-FileHash -LiteralPath $staged).Hash -ne $entry.sha256) { throw "Staged file verification failed: $target" }
      $saved = $null
      if ($existed) {
        $saved = Join-Path $backup $entry.path
        [IO.Directory]::CreateDirectory((Split-Path -Parent $saved)) | Out-Null
        [IO.File]::Replace($staged, $target, $saved)
      } else {
        [IO.File]::Move($staged, $target)
      }
      $applied.Add([pscustomobject]@{ target = $target; saved = $saved })
    } finally {
      if ([IO.File]::Exists($staged)) { [IO.File]::Delete($staged) }
    }
  }
} catch {
  for ($i = $applied.Count - 1; $i -ge 0; $i--) {
    $change = $applied[$i]
    if ($change.saved) { [IO.File]::Copy($change.saved, $change.target, $true) }
    else { [IO.File]::Delete($change.target) }
  }
  throw
}
if (-not $Quiet -and (Test-Path -LiteralPath $backup)) { Write-Host "Previous file versions: $backup" }

$exe = Join-Path $targetFull "VisiPilot.exe"
if (-not $NoShortcuts) {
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
    $ownsPath = $true
    if (-not $Quiet)
    {
      Write-Host "Added $bin to the user PATH (new shells only)."
    }
  }
}

[ordered]@{ product = 'VisiPilot'; location = $targetFull; ownsPath = $ownsPath; inventorySha256 = (Get-FileHash -LiteralPath (Join-Path $targetFull $indexName)).Hash } |
  ConvertTo-Json | Set-Content -LiteralPath $receipt -Encoding UTF8

if (-not $Quiet)
{
  Write-Host "Installed VisiPilot $version"
  if (-not $NoShortcuts) { Write-Host "Start menu: VisiPilot.lnk" }
  Write-Host "Uninstall:  $targetFull\uninstall.ps1"
}
