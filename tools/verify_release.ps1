#requires -version 7.0
<#
.SYNOPSIS
  Verify a packaged VisiPilot release end to end.

.EXAMPLE
  tools/verify_release.ps1 -Version 0.4.0
  tools/verify_release.ps1 -Zip dist/0.4.0/visipilot-0.4.0-win64.zip
#>
[CmdletBinding()]
param(
  [string]$Version = "",
  [string]$Zip = "",
  [switch]$KeepTemp
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($Zip))
{
  if (-not $Version) { $Version = '0.4.0' }
  $filename = "visipilot-$Version-win64.zip"
  $Zip = @( (Join-Path $root "dist/$Version/$filename"), (Join-Path $root "dist/$filename"),
            (Join-Path $root $filename) ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
  if (-not $Zip) { throw "Cannot find $filename. Provide -Zip to verify another location." }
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
  $start = [Diagnostics.ProcessStartInfo]::new()
  $start.FileName = $exe
  $start.WorkingDirectory = $temp
  $start.UseShellExecute = $false
  $start.RedirectStandardOutput = $true
  $start.RedirectStandardError = $true
  foreach ($argument in $arguments) { $start.ArgumentList.Add($argument) }
  $start.Environment['QT_QPA_PLATFORM'] = 'offscreen'
  $start.Environment['PYTHONDONTWRITEBYTECODE'] = '1'
  $start.Environment['VISIPILOT_BACKEND'] = 'fake'
  $start.Environment['PATH'] = (Join-Path $package 'bin') + ';' + $env:PATH
  $process = [Diagnostics.Process]::Start($start)
  try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(30000)) {
      $process.Kill($true)
      throw "Release smoke timed out after 30 seconds: $exe"
    }
    return [pscustomobject]@{ Code = $process.ExitCode; Output = ($stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()).Trim() }
  } finally { $process.Dispose() }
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

if (-not $Version) { $Version = [string]$manifest.version }
Check "manifest version" ($manifest.version -eq $Version -and $Version -match '^\d+\.\d+\.\d+$')
$checksum = Get-Content -LiteralPath "$Zip.sha256" -Raw -ErrorAction SilentlyContinue
$filename = [IO.Path]::GetFileName($Zip)
Check "checksum sidecar" ($checksum -and $checksum.Trim() -eq "$hash  $filename")
if ($checks | Where-Object { -not $_.Ok }) { throw 'Archive integrity check failed before extraction.' }

$temp = Join-Path $env:TEMP ("visipilot-verify-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $temp | Out-Null
try
{
  $archive = [IO.Compression.ZipFile]::OpenRead($Zip)
  try {
    $prefix = [IO.Path]::GetFileNameWithoutExtension($Zip) + '/'
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $archive.Entries) {
      $name = $entry.FullName.Replace('\', '/')
      if (-not $name.StartsWith($prefix, [StringComparison]::Ordinal) -or -not $seen.Add($name) -or
          ($name.TrimEnd('/') -split '/') -match '^(\.|\.\.|)$|[. ]$|[:*?"<>|\x00-\x1f]') {
        throw "Unexpected or ambiguous ZIP entry: $name"
      }
    }
  } finally { $archive.Dispose() }
  Expand-Archive -LiteralPath $Zip -DestinationPath $temp -Force
  $package = Join-Path $temp ([IO.Path]::GetFileNameWithoutExtension($Zip))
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
    "examples\hello.py",
    "examples\README.md"
  )
  if ([version]$Version -ge [version]'0.3.1') {
    $required += @('docs/guides/scripting.md','docs/guides/quickstart.md','docs/reference/known-issues.md','docs/maintenance/release-checklist.md',"docs/releases/$Version.md")
  }
  foreach ($relative in $required)
  {
    Check "contains $relative" (Test-Path -LiteralPath (Join-Path $package $relative))
  }

  $forbidden = Get-ChildItem -LiteralPath $package -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match 'tessdata|libtesseract|leptonica' }
  Check "no OCR runtime data" ($forbidden.Count -eq 0)

  if ([version]$Version -ge [version]'0.3.1') {
    $index = Get-Content -LiteralPath (Join-Path $package 'package-files.json') -Raw | ConvertFrom-Json
    $actualFiles = @(Get-ChildItem -LiteralPath $package -Recurse -File | Where-Object { $_.FullName -ne (Join-Path $package 'package-files.json') })
    $expected = @{}
    foreach ($entry in $index.files) { $expected[$entry.path] = $entry.sha256 }
    $mismatches = @($actualFiles | Where-Object { $expected[[IO.Path]::GetRelativePath($package, $_.FullName).Replace('\','/')] -ne (Get-FileHash -LiteralPath $_.FullName).Hash })
    Check 'payload inventory and hashes' ($index.product -eq 'VisiPilot' -and $index.version -eq $Version -and $index.files.Count -eq $expected.Count -and $expected.Count -eq $actualFiles.Count -and $mismatches.Count -eq 0)
  }
  if ($checks | Where-Object { -not $_.Ok }) { throw 'Package content check failed before launching binaries.' }
  $versionResult = Run (Join-Path $package "bin\visipilot.exe") @("version")
  Check "engine version" ($versionResult.Code -eq 0 -and $versionResult.Output -match ('^visipilot ' + [regex]::Escape($Version) + '(?:\s|$)')) $versionResult.Output
  $ideVersion = Run (Join-Path $package "bin\visipilot-ide.exe") @("--version")
  Check "IDE version" ($ideVersion.Code -eq 0 -and $ideVersion.Output -match ('(?:^|\s)' + [regex]::Escape($Version) + '$')) $ideVersion.Output
  $selfTest = Run (Join-Path $package "VisiPilot.exe") @("--self-test")
  Check "launcher self-test" ($selfTest.Code -eq 0)
  $examples = Run (Join-Path $package "bin\visipilot.exe") @("examples")
  Check "examples list" ($examples.Code -eq 0 -and $examples.Output -match "hello") $examples.Output

  $pythonCode = 'import pathlib,sys; root=pathlib.Path(sys.argv[1]); sys.path.insert(0,str(root)); import visipilot,_visipilot; assert all(pathlib.Path(m.__file__).resolve().is_relative_to(root) for m in (visipilot,_visipilot)); print(visipilot.version())'
  $python = Run "python" @("-I", "-B", "-c", $pythonCode, $package)
  Check "python bindings loaded from extracted package" ($python.Code -eq 0 -and $python.Output -eq $Version) $python.Output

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
