#requires -version 7.0
<#
.SYNOPSIS
    Build OpenCV with the MinGW toolchain used by the project.

.DESCRIPTION
    Produces a self-contained static OpenCV under build/_deps/mingw1310 by default.
    Point CMake at it with -DVISIPILOT_DEPS_ROOT=<prefix>; CMakeLists.txt then finds
    OpenCV without any hard-coded compiler paths.

    VisiPilot has no text-recognition dependency, so this bootstrap only builds
    OpenCV (core, imgproc, imgcodecs).

    The same toolchain must compile the dependency and the project. By default
    this script uses the MinGW 13.1 shipped with Qt, which is also what
    CMakePresets.json uses for the full IDE + engine build. Pass
    -ToolchainRoot to use another installed MinGW.

.PARAMETER ToolchainRoot
    Directory that contains gcc.exe, g++.exe and mingw32-make.exe.

.PARAMETER DepsRoot
    Output root for the build/install trees. Defaults to
    build/_deps/mingw1310.

.PARAMETER Jobs
    Parallel make jobs. Defaults to the logical CPU count.

.PARAMETER Clean
    Remove the existing build trees before configuring.
#>
param(
    [string]$ToolchainRoot = "",
    [string]$DepsRoot = "",
    [int]$Jobs = 0,
    [switch]$Clean
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $ToolchainRoot) {
    $ToolchainRoot = Join-Path $repoRoot 'third_party/qt/Tools/mingw1310_64'
}
if (-not $DepsRoot) {
    $DepsRoot = Join-Path $repoRoot 'build/_deps/mingw1310'
}
if ($Jobs -le 0) {
    $Jobs = [Environment]::ProcessorCount
}

$gcc = Join-Path $ToolchainRoot 'bin/gcc.exe'
$gxx = Join-Path $ToolchainRoot 'bin/g++.exe'
$make = Join-Path $ToolchainRoot 'bin/mingw32-make.exe'
foreach ($tool in @($gcc, $gxx, $make)) {
    if (-not (Test-Path -LiteralPath $tool)) {
        throw "Toolchain file not found: $tool (pass -ToolchainRoot <mingw-root>)"
    }
}

$sourceRoot = Join-Path $repoRoot 'build/_deps'
$tmp = Join-Path $DepsRoot 'tmp'
New-Item -ItemType Directory -Force -Path $DepsRoot, $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP = $tmp
$env:TMPDIR = $tmp

function Invoke-Checked {
    param([scriptblock]$Command, [string]$What)
    Write-Host "== $What =="
    & $Command
    if ($LASTEXITCODE -ne 0) {
        throw "$What failed with exit code $LASTEXITCODE"
    }
}

function Ensure-Source {
    param([string]$Path, [scriptblock]$Fetch)
    if (Test-Path -LiteralPath (Join-Path $Path 'CMakeLists.txt')) {
        return
    }
    Write-Host "== fetching $(Split-Path -Leaf $Path) =="
    & $Fetch
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $Path 'CMakeLists.txt'))) {
        throw "could not fetch $Path"
    }
}

$opencvSource = Join-Path $sourceRoot 'opencv-4.12.0'
Ensure-Source $opencvSource { python (Join-Path $repoRoot 'tools/env/fetch_opencv.py') }

$opencvBuild = Join-Path $DepsRoot 'opencv-build'

if ($Clean) {
    Remove-Item -Recurse -Force -LiteralPath $opencvBuild -ErrorAction SilentlyContinue
}

Invoke-Checked {
    cmake -S $opencvSource -B $opencvBuild -G 'MinGW Makefiles' `
        -DCMAKE_BUILD_TYPE=Release `
        "-DCMAKE_C_COMPILER=$gcc" "-DCMAKE_CXX_COMPILER=$gxx" "-DCMAKE_MAKE_PROGRAM=$make" `
        -DBUILD_LIST='core,imgproc,imgcodecs' -DBUILD_SHARED_LIBS=OFF `
        -DWITH_IPP=OFF -DWITH_OPENCL=OFF -DWITH_FFMPEG=OFF -DWITH_OPENEXR=OFF `
        -DWITH_JASPER=OFF -DWITH_WEBP=OFF -DWITH_TIFF=OFF -DWITH_PROTOBUF=OFF `
        -DBUILD_PROTOBUF=OFF -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF `
        -DBUILD_EXAMPLES=OFF -DBUILD_DOCS=OFF -DBUILD_opencv_apps=OFF `
        -DBUILD_opencv_python3=OFF -DBUILD_JAVA=OFF
} 'configure OpenCV'
Invoke-Checked { cmake --build $opencvBuild --parallel $Jobs } 'build OpenCV'

Write-Host ''
Write-Host "Dependencies built with $ToolchainRoot"
Write-Host "  VISIPILOT_DEPS_ROOT=$DepsRoot"
Write-Host "  Configure with: cmake --preset mingw1310-debug"
