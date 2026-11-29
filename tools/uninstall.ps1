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
[CmdletBinding(SupportsShouldProcess)]
param(
  [string]$InstallDir = "",
  [switch]$KeepData,
  [switch]$Quiet
)

$ErrorActionPreference = "Stop"
if (-not $InstallDir) {
  if (Test-Path -LiteralPath (Join-Path $PSScriptRoot '.visipilot-install.json')) { $InstallDir = $PSScriptRoot }
  else { $InstallDir = Join-Path $env:LOCALAPPDATA 'Programs/VisiPilot' }
}
$targetFull = [System.IO.Path]::GetFullPath($InstallDir).TrimEnd('\')
# Only inventory-backed installations can be removed. Standalone legacy packages
# remain usable and can be upgraded with the new installer first.
. (Join-Path $PSScriptRoot 'tools/package_files.ps1')
Assert-InstallRoot $targetFull
$receiptPath = Resolve-PayloadPath $targetFull '.visipilot-install.json'
$receipt = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
if ($receipt.product -ne 'VisiPilot' -or $receipt.location -ne $targetFull) { throw 'No matching installation receipt.' }
if (-not $PSCmdlet.ShouldProcess($targetFull, "Remove unmodified VisiPilot files identified by this receipt")) { return }
Assert-ReceiptInventory $receipt $targetFull
$index = Read-PayloadIndex $targetFull
$files = @($index.files | ForEach-Object {
  $path = Resolve-PayloadPath $targetFull $_.path
  if ((Test-Path -LiteralPath $path -PathType Leaf) -and (Get-FileHash -LiteralPath $path).Hash -eq $_.sha256) { $path }
})
$dirs = @{}
foreach ($file in $files) {
  Remove-Item -LiteralPath $file -Force
  $parent = Split-Path -Parent $file
  while ($parent -and $parent -ne $targetFull) { $dirs[$parent] = $true; $parent = Split-Path -Parent $parent }
}
Remove-Item -LiteralPath (Join-Path $targetFull 'package-files.json') -Force
Remove-Item -LiteralPath $receiptPath -Force
foreach ($dir in ($dirs.Keys | Sort-Object Length -Descending)) {
  if (-not (Get-ChildItem -LiteralPath $dir -Force | Select-Object -First 1)) { [IO.Directory]::Delete($dir) }
}
if (-not (Get-ChildItem -LiteralPath $targetFull -Force | Select-Object -First 1)) { [IO.Directory]::Delete($targetFull) }
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\VisiPilot'
if ((Get-ItemProperty -LiteralPath $key -Name InstallLocation -ErrorAction SilentlyContinue).InstallLocation -eq $targetFull) {
  Remove-Item -LiteralPath $key -Force
}
$programs = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
foreach ($directory in @($programs, [Environment]::GetFolderPath('Desktop'))) {
  $shortcut = Join-Path $directory 'VisiPilot.lnk'
  if (Test-Path -LiteralPath $shortcut) {
    $shell = New-Object -ComObject WScript.Shell
    if ($shell.CreateShortcut($shortcut).TargetPath -eq (Join-Path $targetFull 'VisiPilot.exe')) { Remove-Item -LiteralPath $shortcut -Force }
  }
}
$bin = Join-Path $targetFull 'bin'
$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
if ($receipt.ownsPath -and $userPath -and ($userPath -split ';') -contains $bin) {
  [Environment]::SetEnvironmentVariable('Path', ((($userPath -split ';') | Where-Object { $_ -ne $bin }) -join ';'), 'User')
}
if (-not $Quiet)
{
  Write-Host "VisiPilot removed from $targetFull (user data preserved)."
}
