#requires -version 7.0
<#
.SYNOPSIS
  Verify a packaged VisiPilot release end to end.

.EXAMPLE
  tools/verify_release.ps1 -Version 0.3.0
  tools/verify_release.ps1 -Zip dist/visipilot-0.3.0-win64.zip
#>
[CmdletBinding()]
param(
  [string]$Version = "0.3.0",
  [string]$Zip = "",
  [switch]$KeepTemp
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($Zip))
{
  $Zip = Join-Path $root "dist\visipilot-$Version-win64.zip"
}
$Zip = [System.IO.Path]::GetFullPath($Zip)
$checks = [System.Collections.Generic.List[object]]::new()

function Check([string]$name, [bool]$condition, [string]$detail = "")
{
  $checks.Add([pscustomobject]@{ Name = $name; Ok = $condition; Detail = $detail })
  $mark = if ($condition) { "PASS" } else { "FAIL" }
  $suffix = if ($detail) { " - $detail" } else { "" }
  Write-Host "$mark $name$suffix"
}

function Run([string]$exe, [string[]]$arguments)
{
  $output = & $exe @arguments 2>&1
  return [pscustomobject]@{ Code = $LASTEXITCODE; Output = ($output -join "`n") }
}

Check "zip exists" (Test-Path -LiteralPath $Zip) $Zip
if (-not (Test-Path -LiteralPath $Zip)) { exit 1 }

$manifestPath = [System.IO.Path]::ChangeExtension($Zip, ".json")
Check "manifest exists" (Test-Path -LiteralPath $manifestPath) $manifestPath
$manifest = if (Test-Path -LiteralPath $manifestPath)
{
  Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
}
else
{
  $null
}

$hash = (Get-FileHash -LiteralPath $Zip -Algorithm SHA256).Hash.ToLowerInvariant()
if ($manifest)
{
  Check "sha256 matches manifest" ($hash -eq ([string]$manifest.sha256).ToLowerInvariant()) $hash
  Check "size matches manifest" ((Get-Item -LiteralPath $Zip).Length -eq [int64]$manifest.zip_bytes)
}
else
{
  Check "sha256" $true $hash
}

$temp = Join-Path $env:TEMP ("visipilot-verify-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try
{
  Expand-Archive -LiteralPath $Zip -DestinationPath $temp -Force
  $package = Join-Path $temp "visipilot-$Version-win64"
  Check "package root" (Test-Path -LiteralPath $package) $package

  $required = @(
    "VisiPilot.exe",
    "bin\visipilot.exe",
    "bin\visipilot-ide.exe",
    "_visipilot.pyd",
    "visipilot\runner.py",
    "README.md",
    "README.zh-CN.md",
    "LICENSE",
    "NOTICE",
    "install.ps1",
    "install.cmd",
    "uninstall.ps1",
    "uninstall.cmd",
    "check_update.ps1",
    "docs\quickstart.md",
    "docs\scripting.md",
    "docs\migration.md",
    "docs\known-issues.md",
    "docs\release-checklist.md",
    "examples\hello.py",
    "examples\README.md"
  )
  foreach ($relative in $required)
  {
    Check "contains $relative" (Test-Path -LiteralPath (Join-Path $package $relative))
  }

  $forbidden = Get-ChildItem -LiteralPath $package -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match 'tessdata|libtesseract|leptonica' }
  Check "no OCR runtime data" ($forbidden.Count -eq 0)

  $env:PATH = (Join-Path $package "bin") + ";" + $env:PATH
  $versionResult = Run (Join-Path $package "bin\visipilot.exe") @("version")
  Check "engine version" ($versionResult.Code -eq 0 -and $versionResult.Output -match [regex]::Escape($Version)) $versionResult.Output
  $ideVersion = Run (Join-Path $package "bin\visipilot-ide.exe") @("--version")
  Check "IDE version" ($ideVersion.Code -eq 0 -and $ideVersion.Output -match [regex]::Escape($Version)) $ideVersion.Output
  $selfTest = Run (Join-Path $package "VisiPilot.exe") @("--self-test")
  Check "launcher self-test" ($selfTest.Code -eq 0)
  $examples = Run (Join-Path $package "bin\visipilot.exe") @("examples")
  Check "examples list" ($examples.Code -eq 0 -and $examples.Output -match "hello") $examples.Output

  $env:PYTHONPATH = $package
  $env:VISIPILOT_BACKEND = "fake"
  $pythonCode = "import visipilot; print(visipilot.version()); print(visipilot.get_threads())"
  $python = Run "python" @("-c", $pythonCode)
  Check "python bindings" ($python.Code -eq 0 -and $python.Output -match [regex]::Escape($Version)) $python.Output.Trim()
}
finally
{
  if (-not $KeepTemp)
  {
    Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
  }
  else
  {
    Write-Host "kept $temp"
  }
}

$failed = @($checks | Where-Object { -not $_.Ok })
Write-Host ""
Write-Host "$($checks.Count - $failed.Count)/$($checks.Count) checks passed"
if ($failed.Count -gt 0)
{
  $failed | ForEach-Object { Write-Host "FAILED: $($_.Name) $($_.Detail)" }
  exit 1
}
