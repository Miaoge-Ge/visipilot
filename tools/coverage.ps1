#requires -version 7.0
<#
.SYNOPSIS
    Configure, build, test and report gcov coverage for an VisiPilot CMake preset.

.DESCRIPTION
    Step 1 keeps the dependency set empty, so coverage uses the toolchain's own
    gcov plus gcovr. gcovr is not required to configure or build the project: if
    it is missing, this script still configures, builds and tests with
    --coverage, then explains how to install gcovr and exits with code 3. The
    .gcda files stay in the build tree so the report can be generated later.

.PARAMETER Preset
    CMake configure/build/test preset name. Default: mingw-coverage.

.PARAMETER NoHtml
    Skip the HTML report and only write coverage/summary.txt.

.EXAMPLE
    pwsh tools/coverage.ps1 -Preset mingw-coverage

.NOTES
    Direct invocation of native tools from this shell can fail on the sandboxed
    Windows host because child stdio uses named pipes. Every external command is
    therefore started through Start-Process. Start-Process sometimes reports a
    null ExitCode in this environment, so success is also verified through
    expected artifacts and log contents.
#>
[CmdletBinding()]
param(
    [string]$Preset = 'mingw-coverage',
    [switch]$NoHtml
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repoRoot "build/$Preset"
$coverageDir = Join-Path $repoRoot 'coverage'
$summaryPath = Join-Path $coverageDir 'summary.txt'
$htmlPath = Join-Path $coverageDir 'html/index.html'
$gcovrLog = Join-Path $coverageDir 'gcovr.log'
$ctestLog = Join-Path $coverageDir 'ctest.log'

function Write-Step
{
    param([string]$Message)
    Write-Host "==> $Message" -ForegroundColor Cyan
}

function ConvertTo-ArgumentString
{
    param([string[]]$Arguments)
    $quoted = foreach ($argument in $Arguments)
    {
        if ($argument -match '\s' -or $argument -eq '')
        {
            '"' + ($argument -replace '"', '\"') + '"'
        }
        else
        {
            $argument
        }
    }
    return ($quoted -join ' ')
}

function Invoke-Native
{
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$Description,
        [string]$ExpectedPath,
        [string]$LogPath
    )

    Write-Step $Description
    $startInfo = @{
        FilePath     = $FilePath
        ArgumentList = (ConvertTo-ArgumentString -Arguments $Arguments)
        NoNewWindow  = $true
        Wait         = $true
        PassThru     = $true
    }
    if ($LogPath)
    {
        $startInfo.RedirectStandardOutput = $LogPath
        $startInfo.RedirectStandardError = "$LogPath.err"
    }

    $process = Start-Process @startInfo
    $exitCode = if ($null -ne $process) { $process.ExitCode } else { $null }

    if ($null -ne $exitCode -and $exitCode -ne 0)
    {
        throw "$Description failed with exit code $exitCode"
    }
    if ($ExpectedPath -and -not (Test-Path $ExpectedPath))
    {
        throw "$Description did not produce $ExpectedPath"
    }
}

function Resolve-Gcovr
{
    $command = Get-Command 'gcovr' -ErrorAction SilentlyContinue
    if ($null -ne $command)
    {
        return @{ FilePath = $command.Source; Prefix = @() }
    }

    $python = Get-Command 'python' -ErrorAction SilentlyContinue
    if ($null -ne $python)
    {
        $probeOut = Join-Path $coverageDir 'gcovr-probe.txt'
        $probeErr = Join-Path $coverageDir 'gcovr-probe.err.txt'
        $probe = Start-Process -FilePath $python.Source `
            -ArgumentList '-c "import gcovr; print(gcovr.__version__)"' `
            -NoNewWindow -Wait -PassThru `
            -RedirectStandardOutput $probeOut `
            -RedirectStandardError $probeErr
        $versionText = Get-Content -Path $probeOut -Raw -ErrorAction SilentlyContinue
        $exitCode = if ($null -ne $probe) { $probe.ExitCode } else { $null }
        if (($null -eq $exitCode -or $exitCode -eq 0) -and $versionText -match '\d')
        {
            return @{ FilePath = $python.Source; Prefix = @('-m', 'gcovr') }
        }
    }

    return $null
}

function Resolve-Gcov
{
    $command = Get-Command 'gcov' -ErrorAction SilentlyContinue
    if ($null -ne $command)
    {
        return $command.Source
    }

    $candidate = 'D:/scoop/apps/mingw/current/bin/gcov.exe'
    if (Test-Path $candidate)
    {
        return $candidate
    }

    return $null
}

$cmake = Get-Command 'cmake' -ErrorAction SilentlyContinue
if ($null -eq $cmake)
{
    Write-Error 'cmake was not found on PATH.'
    exit 3
}

New-Item -ItemType Directory -Force -Path $coverageDir | Out-Null

Invoke-Native -FilePath $cmake.Source `
    -Arguments @('--preset', $Preset) `
    -Description "Configure preset $Preset" `
    -ExpectedPath (Join-Path $buildDir 'CMakeCache.txt')

Invoke-Native -FilePath $cmake.Source `
    -Arguments @('--build', '--preset', $Preset) `
    -Description "Build preset $Preset" `
    -ExpectedPath (Join-Path $buildDir 'src/cli/visipilot.exe')

Invoke-Native -FilePath 'ctest' `
    -Arguments @('--preset', $Preset, '--output-on-failure') `
    -Description "Run tests for preset $Preset" `
    -LogPath $ctestLog

$ctestText = Get-Content -Path $ctestLog -Raw -ErrorAction SilentlyContinue
Get-Content -Path $ctestLog -ErrorAction SilentlyContinue | Write-Host
if ($ctestText -notmatch '100% tests passed')
{
    throw "ctest did not report 100% passing; see $ctestLog"
}

$gcov = Resolve-Gcov
if ($null -eq $gcov)
{
    Write-Error 'gcov was not found. Add the MinGW bin directory to PATH or install MinGW.'
    exit 3
}

$gcovr = Resolve-Gcovr
if ($null -eq $gcovr)
{
    Write-Host ''
    Write-Host 'gcovr is not installed; falling back to the stdlib gcov summary.' -ForegroundColor Yellow
    $python = Get-Command 'python' -ErrorAction SilentlyContinue
    if ($null -eq $python)
    {
        Write-Error 'gcovr is missing and python was not found for the gcov summary fallback.'
        exit 3
    }

    $reportScript = Join-Path $repoRoot 'tools/gcov_report.py'
    $reportArguments = @(
        $reportScript,
        '--build-dir', $buildDir,
        '--root', $repoRoot,
        '--out', $coverageDir,
        '--gcov', $gcov
    )
    if (-not $NoHtml)
    {
        $reportArguments += '--html'
    }
    $exclusions = Join-Path $repoRoot 'tests/coverage-exclusions.txt'
    if (Test-Path $exclusions)
    {
        $reportArguments += @('--exclusions', $exclusions)
    }

    $reportProcess = Start-Process -FilePath $python.Source `
        -ArgumentList (ConvertTo-ArgumentString -Arguments $reportArguments) `
        -NoNewWindow -Wait -PassThru

    if ($null -ne $reportProcess -and $null -ne $reportProcess.ExitCode -and $reportProcess.ExitCode -ne 0)
    {
        Write-Error "gcov summary failed with exit code $($reportProcess.ExitCode)"
        exit 1
    }
    if (-not (Test-Path $summaryPath))
    {
        Write-Error "gcov summary did not produce $summaryPath"
        exit 1
    }

    Write-Host ''
    Write-Step "Coverage summary: $summaryPath"
    Get-Content -Path $summaryPath | Write-Host
    if (-not $NoHtml)
    {
        Write-Step "HTML report: $htmlPath"
    }
    exit 0
}

$gcovrArguments = @(
    '--root', $repoRoot,
    '--filter', 'src/.*',
    '--exclude-throw-branches',
    '--gcov-executable', $gcov,
    '--txt', $summaryPath,
    '--print-summary'
)

if (-not $NoHtml)
{
    $gcovrArguments += @('--html-details', $htmlPath)
}

$gcovrArguments += $buildDir

Write-Step 'Generate coverage report'
$gcovrProcess = Start-Process -FilePath $gcovr.FilePath `
    -ArgumentList (ConvertTo-ArgumentString -Arguments (@($gcovr.Prefix) + $gcovrArguments)) `
    -NoNewWindow -Wait -PassThru `
    -RedirectStandardOutput $gcovrLog `
    -RedirectStandardError (Join-Path $coverageDir 'gcovr.err.log')

Get-Content -Path $gcovrLog -ErrorAction SilentlyContinue | Write-Host

if ($null -ne $gcovrProcess -and $null -ne $gcovrProcess.ExitCode -and $gcovrProcess.ExitCode -ne 0)
{
    Write-Error "gcovr failed with exit code $($gcovrProcess.ExitCode); see $gcovrLog"
    exit 1
}

if (-not (Test-Path $summaryPath))
{
    Write-Error "gcovr did not produce $summaryPath; see $gcovrLog"
    exit 1
}

Write-Host ''
Write-Step "Coverage summary: $summaryPath"
Get-Content -Path $summaryPath | Write-Host
if (-not $NoHtml)
{
    Write-Step "HTML report: $htmlPath"
}
