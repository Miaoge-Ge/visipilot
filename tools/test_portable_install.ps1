#requires -Version 7.0
# Exercise the shipped scripts with Windows PowerShell, as the .cmd wrappers do.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$PackageRoot)
$ErrorActionPreference = 'Stop'
$package = (Resolve-Path -LiteralPath $PackageRoot).Path
$base = Join-Path ([IO.Path]::GetTempPath()) ('visipilot-install-test-' + [guid]::NewGuid().ToString('N'))
$target = Join-Path $base 'installed with spaces'
[IO.Directory]::CreateDirectory($target) | Out-Null
try {
  # Mimic the legacy unversioned installation directory with no inventory.
  Set-Content -LiteralPath (Join-Path $target 'VisiPilot.exe') -Value 'legacy executable fixture'
  Set-Content -LiteralPath (Join-Path $target 'BUILD-INFO.txt') -Value 'VisiPilot 0.3.0'
  Set-Content -LiteralPath (Join-Path $target 'user-project.py') -Value 'user script fixture'
  & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $package 'install.ps1') -InstallDir $target -NoShortcuts -NoRegistry -Quiet
  if ($LASTEXITCODE) { throw 'Legacy upgrade failed.' }
  $backup = Get-ChildItem -LiteralPath $target -Directory -Force -Filter '.visipilot-backup-*' | Select-Object -First 1
  if (-not $backup -or (Get-Content -LiteralPath (Join-Path $backup.FullName 'VisiPilot.exe')) -ne 'legacy executable fixture') { throw 'Missing previous version backup.' }
  Add-Content -LiteralPath (Join-Path $target 'examples/hello.py') -Value '# user edit'
  & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $target 'uninstall.ps1') -Quiet
  if ($LASTEXITCODE) { throw 'Uninstall failed.' }
  if ((Test-Path -LiteralPath (Join-Path $target 'bin/visipilot.exe')) -or
      -not (Test-Path -LiteralPath (Join-Path $target 'user-project.py')) -or
      -not (Select-String -LiteralPath (Join-Path $target 'examples/hello.py') -SimpleMatch '# user edit') -or
      -not (Test-Path -LiteralPath $backup.FullName)) { throw 'Uninstall ownership checks failed.' }
  Write-Host 'PASS legacy upgrade, backup, custom location, ownership-aware uninstall and user data preservation'
} finally {
  if ((Split-Path -Parent $base) -eq ([IO.Path]::GetTempPath()).TrimEnd('\') -and (Split-Path -Leaf $base) -match '^visipilot-install-test-[a-f0-9]{32}$') {
    Remove-Item -LiteralPath $base -Force -Recurse
  }
}
