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
  $inventoryPath = Join-Path $target 'package-files.json'
  $originalInventory = [IO.File]::ReadAllBytes($inventoryPath)
  Add-Content -LiteralPath $inventoryPath -Value ' '
  & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $target 'uninstall.ps1') -Quiet *> $null
  if (-not $LASTEXITCODE -or -not (Test-Path -LiteralPath (Join-Path $target 'VisiPilot.exe'))) { throw 'Modified inventory should block uninstall before removal.' }
  [IO.File]::WriteAllBytes($inventoryPath, $originalInventory)

  & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $target 'uninstall.ps1') -WhatIf *> $null
  if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $inventoryPath)) { throw 'Uninstall preview changed the installation.' }
  $preview = Join-Path $base 'preview only'
  & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $package 'install.ps1') -InstallDir $preview -NoRegistry -NoShortcuts -WhatIf *> $null
  if ($LASTEXITCODE -or (Test-Path -LiteralPath $preview)) { throw 'Install preview created files.' }

  # Hold the second target open so replacement fails after one successful write.
  $fixture = Join-Path $base 'lock fixture'
  $lockedTarget = Join-Path $base 'locked installation'
  foreach ($dir in @($fixture, (Join-Path $fixture 'tools'), $lockedTarget)) { [IO.Directory]::CreateDirectory($dir) | Out-Null }
  Copy-Item -LiteralPath (Join-Path $package 'install.ps1') -Destination $fixture
  Copy-Item -LiteralPath (Join-Path $package 'tools/package_files.ps1') -Destination (Join-Path $fixture 'tools')
  $rows = foreach ($file in @('VisiPilot.exe','BUILD-INFO.txt','locked.txt')) {
    [IO.File]::WriteAllText((Join-Path $lockedTarget $file), 'original')
    [IO.File]::WriteAllText((Join-Path $fixture $file), "VisiPilot 0.4.0")
    @{path=$file; sha256=(Get-FileHash -LiteralPath (Join-Path $fixture $file)).Hash}
  }
  $fixtureIndex = Join-Path $fixture 'package-files.json'
  function Set-TestInventory($entries) {
    @{product='VisiPilot';version='0.4.0';files=@($entries)} | ConvertTo-Json | Set-Content -LiteralPath $fixtureIndex -Encoding utf8
  }
  Set-TestInventory $rows
  $lock = [IO.File]::Open((Join-Path $lockedTarget 'locked.txt'), 'Open', 'Read', 'Read')
  try {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $fixture 'install.ps1') -InstallDir $lockedTarget -NoRegistry -NoShortcuts -Quiet *> $null
    if (-not $LASTEXITCODE) { throw 'Expected locked-file replacement to fail.' }
  } finally { $lock.Dispose() }
  foreach ($entry in $rows) {
    if ([IO.File]::ReadAllText((Join-Path $lockedTarget $entry.path)) -ne 'original') { throw "Rollback failed for $($entry.path)." }
  }
  . (Join-Path $fixture 'tools/package_files.ps1')
  foreach ($bad in @(@{path='visipilot.EXE';sha256=$rows[0].sha256}, @{path='bad.txt';sha256='short'}, @{path='invalid.';sha256=$rows[0].sha256})) {
    Set-TestInventory ($rows + $bad)
    $rejected = $false
    try { $null = Read-PayloadIndex $fixture } catch { $rejected = $true }
    if (-not $rejected) { throw "Accepted invalid inventory entry: $($bad.path)" }
  }
  Write-Host 'PASS locked-file rollback, altered inventory refusal, dry-run install/uninstall and invalid inventory rejection'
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
