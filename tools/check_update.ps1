<#
.SYNOPSIS
  Check GitHub for a newer VisiPilot release.

.EXAMPLE
  .\check_update.ps1
  .\check_update.ps1 -Json
#>
[CmdletBinding()]
param(
  [string]$Repo = "Miaoge-Ge/visipilot",
  [Alias("-json")][switch]$Json
)

$ErrorActionPreference = "Stop"
$source = Split-Path -Parent $MyInvocation.MyCommand.Path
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

try
{
  $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" `
    -Headers @{ "User-Agent" = "VisiPilot-Update-Check"; "Accept" = "application/vnd.github+json" } `
    -TimeoutSec 20
}
catch
{
  $message = "update check failed: $($_.Exception.Message)"
  if ($Json)
  {
    [pscustomobject]@{ ok = $false; error = $message; current = $version } |
      ConvertTo-Json -Compress
  }
  else
  {
    [Console]::Error.WriteLine($message)
  }
  exit 2
}

$latest = [string]$release.tag_name
$latest = $latest.TrimStart('v')
$available = $false
try
{
  $available = ([version]$latest -gt [version]$version)
}
catch
{
  $available = ($latest -ne $version)
}

$asset = $release.assets | Where-Object { $_.name -eq "visipilot-$latest-win64.zip" } | Select-Object -First 1
if ($Json)
{
  [pscustomobject]@{
    ok = $true
    current = $version
    latest = $latest
    available = $available
    url = [string]$release.html_url
    asset = [string]$asset.browser_download_url
  } | ConvertTo-Json -Compress
  exit 0
}

if ($available)
{
  Write-Host "VisiPilot $latest is available (installed: $version)"
  Write-Host $release.html_url
}
else
{
  Write-Host "VisiPilot is up to date ($version)"
}
