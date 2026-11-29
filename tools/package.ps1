#requires -version 7.0
<#
.SYNOPSIS
    Build and package the portable VisiPilot 0.3.0 Windows x64 release.

.DESCRIPTION
    Reproducible release pipeline for docs/03-architecture.md §10:

      1. configure `mingw1310-release` with the 0.3 release stage marker;
      2. build the engine, tests, Qt IDE and `visipilot_bench` with one MinGW 13.1
         toolchain (run tools/env/build_deps.ps1 once first);
      3. run CTest (release, with TEMP inside the build tree);
      4. stage bin/ + python/ + docs + licenses;
      5. deploy the Qt IDE with windeployqt and the matching MinGW runtime;
      6. zip the directory, extract it to a scratch directory and smoke-test
         `visipilot version`, `import visipilot`, the offscreen IDE self-test and
         `VisiPilot.exe --self-test`.

.PARAMETER SkipBuild
    Reuse the existing build/mingw1310-release tree (still runs CTest unless
    -SkipTests is also given).

.PARAMETER SkipTests
    Skip CTest. Intended only for a quick packaging iteration.

.PARAMETER SkipIde
    Build an engine-only package (CI without Qt). The IDE is then absent from
    bin/ and the IDE smoke is skipped.

.PARAMETER NoZip
    Stage the directory but do not create/verify the zip.

.EXAMPLE
    pwsh -NoProfile -File tools/package.ps1

.EXAMPLE
    pwsh -NoProfile -File tools/package.ps1 -SkipTests -NoZip
#>
[CmdletBinding()]
param(
  [string]$Version = "",
  [string]$Stage = "0.3",
  [switch]$SkipBuild,
  [switch]$SkipTests,
  [switch]$SkipIde,
  [switch]$NoZip
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# --------------------------------------------------------------------- paths

$script:Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$script:BuildDir = Join-Path $script:Root "build/mingw1310-release"
$script:DistDir = Join-Path $script:Root "dist"
$script:TmpRoot = Join-Path $script:BuildDir "tmp"
$script:QtRoot = Join-Path $script:Root "third_party/qt/6.8.3/mingw_64"
$script:QtBin = Join-Path $script:QtRoot "bin"
$script:QtMingwBin = Join-Path $script:Root "third_party/qt/Tools/mingw1310_64/bin"
$script:MinGwBin = $script:QtMingwBin
$script:LogPath = Join-Path $script:TmpRoot "package.log"

New-Item -ItemType Directory -Force -Path $script:TmpRoot | Out-Null
$env:TEMP = $script:TmpRoot
$env:TMP = $script:TmpRoot
$env:TMPDIR = $script:TmpRoot
if (Test-Path (Join-Path $script:MinGwBin "g++.exe"))
{
  $env:PATH = "$script:MinGwBin;$env:PATH"
}

function Write-PackageLog
{
  param(
    [Parameter(Mandatory)][string]$Message,
    [ValidateSet("INFO", "WARN", "ERROR")][string]$Level = "INFO"
  )
  $line = "[{0}] {1,-5} {2}" -f (Get-Date -Format "HH:mm:ss"), $Level, $Message
  Add-Content -LiteralPath $script:LogPath -Value $line -Encoding utf8
  $color = switch ($Level)
  {
    "WARN" { "Yellow" }
    "ERROR" { "Red" }
    default { "Gray" }
  }
  Write-Host $line -ForegroundColor $color
}

function Invoke-Native
{
  param(
    [Parameter(Mandatory)][string]$FilePath,
    [string[]]$ArgumentList = @(),
    [string]$Label = $FilePath,
    [int[]]$AllowedExitCodes = @(0),
    [string]$WorkingDirectory = $script:Root
  )
  Write-PackageLog "RUN  $Label"
  Write-PackageLog ("     " + $FilePath + " " + ($ArgumentList -join " "))
  Push-Location -LiteralPath $WorkingDirectory
  try
  {
    & $FilePath @ArgumentList 2>&1 | ForEach-Object {
      $text = ($_ | Out-String).TrimEnd()
      if ($text.Length -gt 0)
      {
        Add-Content -LiteralPath $script:LogPath -Value $text -Encoding utf8
        Write-Host $text
      }
    }
    $exitCode = $LASTEXITCODE
  }
  finally
  {
    Pop-Location
  }
  if ($null -eq $exitCode)
  {
    $exitCode = 0
  }
  if ($exitCode -notin $AllowedExitCodes)
  {
    throw "$Label failed with exit code $exitCode (see $script:LogPath)"
  }
  return
}

function Invoke-Captured
{
  param(
    [Parameter(Mandatory)][string]$FilePath,
    [string[]]$ArgumentList = @(),
    [hashtable]$Environment = @{},
    [string]$WorkingDirectory = $script:Root,
    [int]$TimeoutSeconds = 120
  )

  $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
  $startInfo.FileName = $FilePath
  $startInfo.WorkingDirectory = $WorkingDirectory
  $startInfo.UseShellExecute = $false
  $startInfo.RedirectStandardOutput = $true
  $startInfo.RedirectStandardError = $true
  $startInfo.CreateNoWindow = $true
  foreach ($argument in $ArgumentList)
  {
    $startInfo.ArgumentList.Add($argument)
  }
  foreach ($key in $Environment.Keys)
  {
    $startInfo.Environment[$key] = [string]$Environment[$key]
  }

  $process = [System.Diagnostics.Process]::Start($startInfo)
  if (-not $process.WaitForExit($TimeoutSeconds * 1000))
  {
    try { $process.Kill($true) } catch { }
    throw "timeout after ${TimeoutSeconds}s: $FilePath $($ArgumentList -join ' ')"
  }
  $stdout = $process.StandardOutput.ReadToEnd()
  $stderr = $process.StandardError.ReadToEnd()
  $process.WaitForExit()
  return [pscustomobject]@{
    ExitCode = $process.ExitCode
    StdOut   = $stdout
    StdErr   = $stderr
    Output   = ($stdout + $stderr)
  }
}

function Assert-Condition
{
  param(
    [Parameter(Mandatory)][bool]$Condition,
    [Parameter(Mandatory)][string]$Message
  )
  if (-not $Condition)
  {
    throw $Message
  }
}

function Remove-StageSafe
{
  param([Parameter(Mandatory)][string]$Path)
  $full = [System.IO.Path]::GetFullPath($Path)
  $rootPrefix = [System.IO.Path]::GetFullPath($script:Root).TrimEnd('\') + '\'
  if (-not $full.StartsWith($rootPrefix, [System.StringComparison]::OrdinalIgnoreCase))
  {
    throw "refusing to delete a path outside the workspace: $full"
  }
  if (Test-Path -LiteralPath $full)
  {
    Remove-Item -LiteralPath $full -Recurse -Force
  }
}

# Step 19 is preferred; Step 18 remains the documented fallback. Re-resolve at
# copy time because the IDE build directory may be rebuilt by another job while
# this pipeline is running.
function Resolve-IdeSource
{
  foreach ($candidate in @(
      (Join-Path $script:BuildDir "src/ide/visipilot-ide.exe"),
      (Join-Path $script:Root "build/step21/src/ide/visipilot-ide.exe"),
      (Join-Path $script:Root "build/step19/src/ide/visipilot-ide.exe")
    ))
  {
    if (Test-Path -LiteralPath $candidate)
    {
      return $candidate
    }
  }
  return $null
}

# ------------------------------------------------------------------ preflight

Write-PackageLog "VisiPilot portable package; workspace $script:Root"
Write-PackageLog "TEMP/TMP=$script:TmpRoot"

$cmakeLists = Get-Content -LiteralPath (Join-Path $script:Root "CMakeLists.txt") -Raw
Assert-Condition ($cmakeLists -match 'project\s*\(\s*visipilot\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') `
  "cannot read project(visipilot VERSION ...) from CMakeLists.txt"
$projectVersion = $Matches[1]
if ([string]::IsNullOrWhiteSpace($Version))
{
  $Version = $projectVersion
}
Assert-Condition ($Version -eq $projectVersion) `
  "package version '$Version' differs from project version '$projectVersion'"
Assert-Condition (-not [string]::IsNullOrWhiteSpace($Stage)) "Stage must not be empty"

$packageName = "visipilot-$Version-win64"
$stageDir = Join-Path $script:DistDir $packageName
$zipPath = Join-Path $script:DistDir "$packageName.zip"
$binDir = Join-Path $stageDir "bin"
# Flat import layout: visipilot/, sikuli.py and _visipilot.pyd live at the package
# root, so `python -m visipilot.runner` works from there without PYTHONPATH.
$pythonDir = $stageDir
$docsDir = Join-Path $stageDir "docs"
$licensesDir = Join-Path $stageDir "licenses"

foreach ($tool in @("cmake", "python"))
{
  Assert-Condition ($null -ne (Get-Command $tool -ErrorAction SilentlyContinue)) `
    "required tool '$tool' is not on PATH"
}
Assert-Condition (Test-Path (Join-Path $script:MinGwBin "g++.exe")) `
  "MinGW g++ not found at $script:MinGwBin"
Assert-Condition (Test-Path (Join-Path $script:Root "build/_deps/mingw1310/opencv-build/OpenCVConfig.cmake")) `
  "missing build/_deps/mingw1310/opencv-build/OpenCVConfig.cmake; run tools/env/build_deps.ps1 first"

$ideSource = $null
$launcherSource = Join-Path $script:BuildDir "src/launcher/VisiPilot.exe"
if (-not $SkipIde)
{
  $ideSource = Resolve-IdeSource
  Assert-Condition ($null -ne $ideSource) `
    "no IDE binary in $script:BuildDir; build the release tree or pass -SkipIde"
  Assert-Condition (Test-Path -LiteralPath $launcherSource) `
    "no launcher at $launcherSource; build target visipilot_launcher or pass -SkipIde"
  Assert-Condition (Test-Path (Join-Path $script:QtBin "windeployqt.exe")) `
    "windeployqt not found at $script:QtBin"
  Assert-Condition (Test-Path (Join-Path $script:QtMingwBin "libstdc++-6.dll")) `
    "Qt MinGW 13.1 runtime not found at $script:QtMingwBin"
}

Write-PackageLog "version=$Version stage='$Stage' ide=$ideSource launcher=$launcherSource"

# ---------------------------------------------------------------------- build

if (-not $SkipBuild)
{
  Invoke-Native -FilePath "cmake" -Label "configure release" -ArgumentList @(
    "--preset", "mingw1310-release",
    "-DVISIPILOT_VERSION_STAGE:STRING=$Stage",
    "-DVISIPILOT_BUILD_BENCH=ON"
  )
  $jobs = [Math]::Min(8, [Environment]::ProcessorCount)
  Invoke-Native -FilePath "cmake" -Label "build release" -ArgumentList @(
    "--build", $script:BuildDir, "--parallel", "$jobs"
  )
}

$engineExe = Join-Path $script:BuildDir "src/cli/visipilot.exe"
$pythonBuild = Join-Path $script:BuildDir "src/py"
Assert-Condition (Test-Path $engineExe) "missing $engineExe; run without -SkipBuild"
Assert-Condition (Test-Path (Join-Path $pythonBuild "_visipilot.pyd")) `
  "missing _visipilot.pyd under $pythonBuild"

if (-not $SkipTests)
{
  Invoke-Native -FilePath "ctest" -Label "ctest release" -ArgumentList @(
    "--test-dir", $script:BuildDir,
    "--output-on-failure",
    "--timeout", "900",
    # Serial: the win32 named-mutex tests intentionally collide on global names,
    # so two test processes at once make "failed mutex creation" flaky.
    "--parallel", "1"
  )
}

# --------------------------------------------------------------------- stage

if (Test-Path -LiteralPath $stageDir)
{
  Remove-StageSafe -Path $stageDir
}
if (Test-Path -LiteralPath $zipPath)
{
  Remove-StageSafe -Path $zipPath
}
foreach ($directory in @($stageDir, $binDir, $pythonDir, $licensesDir))
{
  New-Item -ItemType Directory -Force -Path $directory | Out-Null
}

Copy-Item -LiteralPath $engineExe -Destination $binDir

# Release binaries carry the static OpenCV symbol tables; stripping the
# copies keeps the unpacked package under the docs/03 §10 120 MB budget without
# touching the build tree.
$strip = Join-Path $script:MinGwBin "strip.exe"
if (Test-Path -LiteralPath $strip)
{
  Invoke-Native -FilePath $strip -Label "strip engine binary" -ArgumentList @(
    "--strip-all",
    (Join-Path $binDir "visipilot.exe")
  )
}

# Python: flat package layout (<dir>/_visipilot.pyd + visipilot/ + sikuli.py); never
# ship __pycache__ or the build tree.
Copy-Item -LiteralPath (Join-Path $pythonBuild "_visipilot.pyd") -Destination $pythonDir
Copy-Item -LiteralPath (Join-Path $pythonBuild "sikuli.py") -Destination $pythonDir
Copy-Item -LiteralPath (Join-Path $pythonBuild "visipilot") -Destination $pythonDir -Recurse
if (Test-Path -LiteralPath $strip)
{
  Invoke-Native -FilePath $strip -Label "strip Python extension" -ArgumentList @(
    "--strip-all", (Join-Path $pythonDir "_visipilot.pyd")
  )
}
Get-ChildItem -LiteralPath $pythonDir -Recurse -Directory -Filter "__pycache__" -ErrorAction SilentlyContinue |
  ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force }

Copy-Item -LiteralPath (Join-Path $script:Root "README.md") -Destination $stageDir
if (Test-Path -LiteralPath (Join-Path $script:Root "README.zh-CN.md"))
{
  Copy-Item -LiteralPath (Join-Path $script:Root "README.zh-CN.md") -Destination $stageDir
}
Copy-Item -LiteralPath (Join-Path $script:Root "NOTICE") -Destination $stageDir
Copy-Item -LiteralPath (Join-Path $script:Root "CHANGELOG.md") -Destination $stageDir
Copy-Item -LiteralPath (Join-Path $script:Root "LICENSE") -Destination $stageDir
foreach ($rootDoc in @("SECURITY.md", "CONTRIBUTING.md"))
{
  $rootDocPath = Join-Path $script:Root $rootDoc
  if (Test-Path -LiteralPath $rootDocPath)
  {
    Copy-Item -LiteralPath $rootDocPath -Destination $stageDir
  }
}

# Optional documentation tree (removed in the VisiPilot rebrand).
if (Test-Path -LiteralPath (Join-Path $script:Root "docs"))
{
  New-Item -ItemType Directory -Force -Path $docsDir | Out-Null
  Get-ChildItem -LiteralPath (Join-Path $script:Root "docs") -Filter "*.md" |
    ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $docsDir }
}

if (Test-Path -LiteralPath (Join-Path $script:Root "examples"))
{
  Copy-Item -LiteralPath (Join-Path $script:Root "examples") -Destination $stageDir -Recurse -Force
}

# Third-party license texts that are checked in; NOTICE names the rest.
$licenseFiles = @(
  @{ Source = "third_party/cli11/LICENSE"; Name = "CLI11-LICENSE" },
  @{ Source = "third_party/json/LICENSE.MIT"; Name = "nlohmann-json-LICENSE.MIT" },
  @{ Source = "third_party/spdlog/LICENSE"; Name = "spdlog-LICENSE" },
  @{ Source = "third_party/catch2/LICENSE.txt"; Name = "Catch2-LICENSE.txt" },
  @{ Source = "third_party/pybind11-install/pybind11-3.1.0.dist-info/licenses/LICENSE"; Name = "pybind11-LICENSE" }
)
foreach ($license in $licenseFiles)
{
  $source = Join-Path $script:Root $license.Source
  if (Test-Path -LiteralPath $source)
  {
    Copy-Item -LiteralPath $source -Destination (Join-Path $licensesDir $license.Name)
  }
}

# ------------------------------------------------------------------- IDE / Qt

if (-not $SkipIde)
{
  $ideSource = Resolve-IdeSource
  Assert-Condition ($null -ne $ideSource) `
    "the IDE disappeared while packaging; rebuild it or pass -SkipIde"
  Write-PackageLog "IDE source: $ideSource"
  Copy-Item -LiteralPath $ideSource -Destination (Join-Path $binDir "visipilot-ide.exe") -Force

  $env:PATH = "$script:QtBin;$script:QtMingwBin;$env:PATH"
  Invoke-Native -FilePath (Join-Path $script:QtBin "windeployqt.exe") -Label "windeployqt" -ArgumentList @(
    "--release",
    "--no-translations",
    "--no-compiler-runtime",
    # The IDE is a Widgets app: QtNetwork/TLS/Qt Quick input plugins only add
    # weight and the generic touch plugin is not used.
    "--skip-plugin-types", "generic,networkinformation,tls",
    "--dir", $binDir,
    (Join-Path $binDir "visipilot-ide.exe")
  )

  foreach ($runtime in @("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"))
  {
    Copy-Item -LiteralPath (Join-Path $script:QtMingwBin $runtime) -Destination $binDir -Force
  }

  # Offscreen/minimal platform plugins keep the packaged IDE testable in CI and
  # on headless release runners; windeployqt only deploys qwindows by default.
  foreach ($platformPlugin in @("qoffscreen.dll", "qminimal.dll"))
  {
    Copy-Item -LiteralPath (Join-Path $script:QtRoot "plugins/platforms/$platformPlugin") `
      -Destination (Join-Path $binDir "platforms") -Force
  }

  Assert-Condition (Test-Path (Join-Path $binDir "Qt6Widgets.dll")) `
    "windeployqt did not deploy Qt6Widgets.dll"
  Assert-Condition (Test-Path (Join-Path $binDir "platforms/qwindows.dll")) `
    "windeployqt did not deploy platforms/qwindows.dll"
  Assert-Condition (Test-Path (Join-Path $binDir "libstdc++-6.dll")) `
    "Qt MinGW runtime was not copied into bin"

  # GUI-subsystem launcher at the package root: double-clicking it starts
  # bin/visipilot-ide.exe with CREATE_NO_WINDOW, so the console-subsystem IDE does
  # not flash a black window. It forwards command-line arguments and the exit
  # code, so `VisiPilot.exe --self-test` remains scriptable.
  Copy-Item -LiteralPath $launcherSource -Destination (Join-Path $stageDir "VisiPilot.exe") -Force
  Assert-Condition (Test-Path (Join-Path $stageDir "VisiPilot.exe")) `
    "failed to copy the launcher to the package root"
}

# Per-user installer, uninstaller and update checker at the package root.
foreach ($name in @("install.ps1", "install.cmd", "uninstall.ps1", "uninstall.cmd",
                    "check_update.ps1", "check_update.cmd", "verify_release.ps1"))
{
  $sourceScript = Join-Path $script:Root "tools/$name"
  Assert-Condition (Test-Path -LiteralPath $sourceScript) "missing installer script $name"
  Copy-Item -LiteralPath $sourceScript -Destination (Join-Path $stageDir $name) -Force
}

# ------------------------------------------------------------------ metadata

$gxxVersion = (& (Join-Path $script:MinGwBin "g++.exe") --version | Select-Object -First 1)
$qtVersion = if (Test-Path (Join-Path $script:QtBin "Qt6Core.dll"))
{
  (Get-Item (Join-Path $script:QtBin "Qt6Core.dll")).VersionInfo.FileVersion
}
else
{
  "not bundled"
}
$pythonVersion = (& python --version 2>&1 | Out-String).Trim()
$buildInfo = @"
VisiPilot $Version ($Stage)
Built:   $(Get-Date -Format "yyyy-MM-dd HH:mm:ss zzz")
Host:    $env:COMPUTERNAME / $([Environment]::OSVersion.VersionString)
Engine:  $gxxVersion (MinGW 13.1, MSVCRT, static runtime)
Qt IDE:  $qtVersion (MinGW 13.1, MSVCRT, dynamically deployed)
Python:  $pythonVersion (the _visipilot.pyd targets the CPython 3.15 ABI)
CMake:   $((& cmake --version | Select-Object -First 1))
Stage:   $Stage
Layout:  VisiPilot.exe bin/ visipilot/ docs/ licenses/
NOTE:    Double-click VisiPilot.exe for a console-free IDE start (it runs
         bin/visipilot-ide.exe with the portable environment set).
         bin/visipilot-ide.exe needs the Qt6*.dll and platforms/ files next to it.
         For Python imports set VISIPILOT_PYTHON_DIR (visipilot.cmd does it) or
         configure it in the IDE preferences.
"@
Set-Content -LiteralPath (Join-Path $stageDir "BUILD-INFO.txt") -Value $buildInfo -Encoding utf8

$portableReadme = @"
双击 VisiPilot.exe 启动 IDE（无控制台）
VisiPilot $Version portable package
===============================

Double-click VisiPilot.exe to start the IDE without a console window. The
launcher finds bin\visipilot-ide.exe, sets the portable environment and returns
the IDE exit code; command-line flags such as --self-test are forwarded.

Install for the current user (no administrator required):
    install.cmd
    install.cmd -DesktopShortcut -AddToPath
    powershell -File install.ps1 -InstallDir D:\Apps\VisiPilot

The installer copies to %LOCALAPPDATA%\Programs\VisiPilot by default, creates a
Start menu shortcut and an Apps & Features uninstall entry. User settings under
%APPDATA%\VisiPilot are not touched.

Uninstall:
    uninstall.cmd
    (or Apps & Features -> VisiPilot)

Check for a newer release:
    check_update.cmd
    check_update.cmd --json

Run the IDE with a console (diagnostics / command-line flags):
    visipilot-ide.cmd
    (bin\visipilot-ide.exe also auto-detects the package root)

Run the engine:
    bin\visipilot.exe --help
    bin\visipilot.exe version
    bin\visipilot.exe capture --out screen.png

Run a Python script with the bundled bindings:
    visipilot-run.cmd C:\path\to\script.py

Python bindings: the package contains _visipilot.pyd built for CPython 3.15
(x64). It is not a bundled interpreter; install matching Python 3.15 x64.
The visipilot/ package and _visipilot.pyd sit in this directory, so from here
these work without setting PYTHONPATH:
    python -c "import visipilot; print(visipilot.__version__)"
    python -m visipilot.runner C:\path\to\script.py

From another working directory, add this package root to PYTHONPATH:
    set PYTHONPATH=%CD%;%PYTHONPATH%

The visipilot.cmd, visipilot-ide.cmd and visipilot-run.cmd launchers
in this directory set the right variables for you; bin\visipilot.exe remains
usable directly for capture/find/click.

Known limitations: UAC secure desktop and higher-integrity windows cannot be
captured or driven (documented in docs/03-architecture.md section 11).
"@
Set-Content -LiteralPath (Join-Path $stageDir "README-PORTABLE.txt") -Value $portableReadme -Encoding utf8

$engineLauncher = @"
@echo off
setlocal
set "VISIPILOT_PYTHON_DIR=%~dp0"
set "PYTHONPATH=%~dp0;%PYTHONPATH%"
"%~dp0bin\visipilot.exe" %*
exit /b %ERRORLEVEL%
"@
Set-Content -LiteralPath (Join-Path $stageDir "visipilot.cmd") -Value $engineLauncher -Encoding ascii

$ideLauncher = @"
@echo off
setlocal
set "VISIPILOT_PYTHON_DIR=%~dp0"
set "VISIPILOT_PYTHONPATH=%~dp0"
"%~dp0bin\visipilot-ide.exe" %*
exit /b %ERRORLEVEL%
"@
if (-not $SkipIde)
{
  Set-Content -LiteralPath (Join-Path $stageDir "visipilot-ide.cmd") -Value $ideLauncher -Encoding ascii
}

$runLauncher = @"
@echo off
setlocal
set "VISIPILOT_PYTHON_DIR=%~dp0"
set "PYTHONPATH=%~dp0;%PYTHONPATH%"
python -m visipilot.runner %*
exit /b %ERRORLEVEL%
"@
Set-Content -LiteralPath (Join-Path $stageDir "visipilot-run.cmd") -Value $runLauncher -Encoding ascii

# --------------------------------------------------------------- exclusions

$badFiles = Get-ChildItem -LiteralPath $stageDir -Recurse -File | Where-Object {
  $_.Extension -in @(".a", ".lib", ".obj", ".o", ".pdb", ".ilk", ".exp", ".ninja") -or
  $_.Name -in @("CMakeCache.txt", "CMakeFiles", "build.ninja", "compile_commands.json") -or
  $_.FullName -match '\\build\\|\\tests?\\|\\src\\'
}
if ($badFiles)
{
  $names = ($badFiles | ForEach-Object { $_.FullName.Substring($stageDir.Length + 1) }) -join ", "
  throw "package contains build/source/test artifacts: $names"
}

$required = @(
  "bin/visipilot.exe",
  "_visipilot.pyd",
  "sikuli.py",
  "visipilot/__init__.py",
  "LICENSE", "NOTICE", "README.md", "CHANGELOG.md"
)
if (-not $SkipIde)
{
  $required += "bin/visipilot-ide.exe"
  $required += "VisiPilot.exe"
}
foreach ($relative in $required)
{
  Assert-Condition (Test-Path -LiteralPath (Join-Path $stageDir $relative)) `
    "package is missing $relative"
}

# One MinGW 13.1 runtime is shipped for the engine, Python module and IDE.
$objdump = Join-Path $script:MinGwBin "objdump.exe"
if (Test-Path $objdump)
{
  if (-not $SkipIde)
  {
    # The root launcher must be a GUI-subsystem executable; a console subsystem
    # would contradict the no-black-window promise of README-PORTABLE.txt.
    $launcherSubsystem = (& $objdump -p (Join-Path $stageDir "VisiPilot.exe") |
      Select-String "Subsystem") -join "`n"
    Assert-Condition ($launcherSubsystem -match "Windows GUI") `
      "VisiPilot.exe is not a Windows GUI subsystem binary: $launcherSubsystem"
  }
}

$unpackedBytes = [int64](Get-ChildItem -LiteralPath $stageDir -Recurse -File |
  Measure-Object -Property Length -Sum).Sum
Write-PackageLog ("staged {0:N0} bytes in {1}" -f $unpackedBytes, $stageDir)
$unpackedBudget = 120MB
if ($unpackedBytes -gt $unpackedBudget)
{
  Write-PackageLog ("unpacked size {0:N0} bytes exceeds the docs/03 §10 120 MB budget" -f $unpackedBytes) "WARN"
}

# -------------------------------------------------------------------- zip

$zipBytes = 0
$sha256 = ""
if (-not $NoZip)
{
  Write-PackageLog "creating $zipPath"
  Compress-Archive -Path $stageDir -DestinationPath $zipPath -CompressionLevel Optimal -Force
  Assert-Condition (Test-Path -LiteralPath $zipPath) "zip was not created"
  $zipBytes = (Get-Item -LiteralPath $zipPath).Length
  $sha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash
  Set-Content -LiteralPath "$zipPath.sha256" -Value "$sha256  $packageName.zip" -Encoding ascii
  Write-PackageLog ("zip {0:N0} bytes sha256={1}" -f $zipBytes, $sha256)
}

# ----------------------------------------------------------------- verify

$smoke = [ordered]@{}
$verifyDir = $null
if (-not $NoZip)
{
  $verifyDir = Join-Path $script:TmpRoot ("verify-" + (Get-Date -Format "yyyyMMdd-HHmmss"))
  if (Test-Path -LiteralPath $verifyDir)
  {
    Remove-StageSafe -Path $verifyDir
  }
  New-Item -ItemType Directory -Force -Path $verifyDir | Out-Null
  Write-PackageLog "extracting to $verifyDir"
  Expand-Archive -LiteralPath $zipPath -DestinationPath $verifyDir -Force
  $packageRoot = Join-Path $verifyDir $packageName
  if (-not (Test-Path -LiteralPath (Join-Path $packageRoot "bin/visipilot.exe")))
  {
    $packageRoot = $verifyDir
  }
  Assert-Condition (Test-Path -LiteralPath (Join-Path $packageRoot "bin/visipilot.exe")) `
    "extracted package has no bin/visipilot.exe"

  $systemPath = "$env:SystemRoot\System32;$env:SystemRoot"
  $cleanEnginePath = "$(Join-Path $packageRoot 'bin');$systemPath"

  # Engine version without the build-tree MinGW runtime on PATH.
  $versionRun = Invoke-Captured -FilePath (Join-Path $packageRoot "bin/visipilot.exe") `
    -ArgumentList @("version") -Environment @{ PATH = $cleanEnginePath } `
    -WorkingDirectory $packageRoot
  $smoke["visipilot version exit"] = $versionRun.ExitCode
  $smoke["visipilot version"] = $versionRun.Output.Trim()
  Assert-Condition ($versionRun.ExitCode -eq 0) "visipilot version failed: $($versionRun.Output)"
  Assert-Condition ($versionRun.Output -match [regex]::Escape("visipilot $Version")) `
    "unexpected visipilot version output: $($versionRun.Output)"

  $pythonExe = (Get-Command python).Source
  $pythonRoot = Split-Path -Parent $pythonExe
  $pythonRun = Invoke-Captured -FilePath $pythonExe `
    -ArgumentList @("-c", "import visipilot; print(visipilot.__version__)") `
    -Environment @{
      PATH = "$pythonRoot;$cleanEnginePath"
      PYTHONPATH = ""
    } -WorkingDirectory $packageRoot
  $smoke["python import exit"] = $pythonRun.ExitCode
  $smoke["python import"] = $pythonRun.Output.Trim()
  Assert-Condition ($pythonRun.ExitCode -eq 0) "import visipilot failed: $($pythonRun.Output)"
  Assert-Condition ($pythonRun.Output.Trim() -eq $Version) `
    "unexpected visipilot.__version__: $($pythonRun.Output)"

  if (-not $SkipIde)
  {
    $ideRun = Invoke-Captured -FilePath (Join-Path $packageRoot "bin/visipilot-ide.exe") `
      -ArgumentList @("--self-test") -Environment @{
        PATH = "$(Join-Path $packageRoot 'bin');$cleanEnginePath"
        QT_QPA_PLATFORM = "offscreen"
        QT_QPA_FONTDIR = "C:/Windows/Fonts"
        # Force qInfo/qWarning to stderr even though this process has no console
        # of its own (otherwise Qt routes them to OutputDebugString).
        QT_LOGGING_TO_CONSOLE = "1"
        QT_FORCE_STDERR_LOGGING = "1"
        TEMP = (Join-Path $verifyDir "tmp")
        TMP = (Join-Path $verifyDir "tmp")
      } -WorkingDirectory $packageRoot -TimeoutSeconds 60
    $smoke["ide self-test exit"] = $ideRun.ExitCode
    $smoke["ide self-test"] = $ideRun.Output.Trim()
    Assert-Condition ($ideRun.ExitCode -eq 0) "IDE --self-test failed: $($ideRun.Output)"
    if ([string]::IsNullOrWhiteSpace($ideRun.Output))
    {
      # Step 19 may be linked as a GUI-subsystem binary, in which case qInfo is
      # not attached to this console; exit code 0 is the contract.
      Write-PackageLog "IDE --self-test exited 0 without console output (GUI subsystem)" "WARN"
    }
    elseif ($ideRun.Output -notmatch "self-test")
    {
      Write-PackageLog "IDE --self-test exited 0 but printed no familiar diagnostic: $($ideRun.Output)" "WARN"
    }

    # Root launcher smoke: VisiPilot.exe is a GUI-subsystem binary (no console
    # window) but forwards --self-test to the IDE and returns its exit code.
    $launcherRun = Invoke-Captured -FilePath (Join-Path $packageRoot "VisiPilot.exe") `
      -ArgumentList @("--self-test") -Environment @{
        PATH = "$(Join-Path $packageRoot 'bin');$cleanEnginePath"
        QT_QPA_PLATFORM = "offscreen"
        QT_QPA_FONTDIR = "C:/Windows/Fonts"
        QT_LOGGING_TO_CONSOLE = "1"
        QT_FORCE_STDERR_LOGGING = "1"
        TEMP = (Join-Path $verifyDir "tmp")
        TMP = (Join-Path $verifyDir "tmp")
      } -WorkingDirectory $packageRoot -TimeoutSeconds 90
    $smoke["launcher self-test exit"] = $launcherRun.ExitCode
    $smoke["launcher self-test"] = $launcherRun.Output.Trim()
    Assert-Condition ($launcherRun.ExitCode -eq 0) `
      "VisiPilot.exe --self-test failed: $($launcherRun.Output)"
  }

  $smokeText = $smoke.GetEnumerator() | ForEach-Object { "{0}: {1}" -f $_.Key, $_.Value }
  Set-Content -LiteralPath (Join-Path $script:DistDir "$packageName.SMOKE.txt") -Value $smokeText -Encoding utf8
}

# ----------------------------------------------------------------- summary

$summary = [ordered]@{
  package       = $packageName
  version       = $Version
  stage         = $Stage
  built_at      = (Get-Date -Format "o")
  ide_source    = if ($ideSource) { $ideSource } else { "skipped" }
  zip           = if ($NoZip) { "not created" } else { $zipPath }
  zip_bytes     = $zipBytes
  unpacked_bytes = $unpackedBytes
  sha256        = $sha256
  files         = (Get-ChildItem -LiteralPath $stageDir -Recurse -File).Count
  smoke         = $smoke
  log           = $script:LogPath
}
$summaryPath = Join-Path $script:DistDir "$packageName.json"
Set-Content -LiteralPath $summaryPath -Value ($summary | ConvertTo-Json -Depth 6) -Encoding utf8

Write-PackageLog ("DONE zip={0:N0} bytes unpacked={1:N0} bytes files={2}" -f $zipBytes, $unpackedBytes, $summary.files)
Write-Host ""
Write-Host "Package summary:" -ForegroundColor Green
$summary | ConvertTo-Json -Depth 6 | Write-Host
exit 0

