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
$version = $null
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
  if (-not $version) { throw 'Cannot identify the installed version from BUILD-INFO.txt.' }
  if ($Repo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') { throw 'Specify the repository as owner/name.' }
  $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" `
    -Headers @{ "User-Agent" = "VisiPilot-Update-Check"; "Accept" = "application/vnd.github+json" } `
    -TimeoutSec 20
  if ($release.tag_name -notmatch '^v?(\d+\.\d+\.\d+)$') { throw "Unsupported release tag: $($release.tag_name)" }
  $latest = $Matches[1]
  $available = ([version]$latest -gt [version]$version)
  $asset = $release.assets | Where-Object { $_.name -eq "visipilot-$latest-win64.zip" } | Select-Object -First 1
  if (-not $asset.browser_download_url) { throw "Release $latest has no Windows x64 package." }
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
elseif ([version]$version -gt [version]$latest)
{
  Write-Host "Installed VisiPilot $version is newer than the latest published release ($latest)."
}
else
{
  Write-Host "VisiPilot is up to date ($version)"
}
