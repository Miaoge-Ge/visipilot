# VisiPilot

**A native Windows visual-automation IDE — C++20 + Qt 6, no JVM.**

[中文](README.zh-CN.md) · [Quick start](docs/quickstart.md) · [Scripting](docs/scripting.md) · [Examples](examples/README.md) · [Projects](docs/projects.md) · [Install](docs/install.md) · [Accessibility](docs/accessibility.md) · [Performance](docs/performance.md) · [Troubleshooting](docs/troubleshooting.md) · [Extensibility](docs/extensibility.md) · [License](LICENSE)

VisiPilot combines screen capture, template matching, mouse/keyboard automation, global hotkeys and a script IDE in one native Windows application. Scripts are plain Python 3 and run in your existing interpreter.

## Features

- **Capture & matching** — GDI capture (DIB zero-copy), similarity thresholds, `auto` / `sqdiff` / `ccorr` / `ccoeff`, multi-scale search, `findAll`, per-monitor DPI handling.
- **Regions & screens** — `Screen`, `Region`, `Pattern`, `Match`, image paths and `.sikuli` project directories.
- **CLI** — `find`, `click`, `wait`, `capture`, `type`, `scroll`, `run`; text or JSON output; file-source mode needs no desktop.
- **Python API** — `from visipilot import *`; two selectable naming surfaces (`native` snake_case, `compat` camelCase, or both) via `VISIPILOT_API` / Preferences; bare `click()`/`type()`/`Key` names are pre-bound by the runner; no `initialize()` call needed.
- **IDE** — inline screenshots, syntax highlighting, line numbers, file browser, console, script runner, desktop match preview, global hotkeys, light/dark themes, Chinese/English UI.
- **Input timing** — move delay, press-and-hold duration, double-click interval, post-click delay, key hold/interval, typing interval and scroll delay are configurable from Settings, CLI and Preferences.
- **Scriptable CLI** — `--algorithm`, timing flags, `--json`, stable exit codes.
- **Portable** — `VisiPilot.exe` at the package root starts the IDE without a console window.

## Build

Requirements: Windows 10/11 x64, CMake ≥ 3.25, Qt 6.8.3 (MinGW 13.1), Python 3.15 x64 for the bindings, and static OpenCV.

```powershell
# Qt's MinGW 13.1 toolchain + Qt DLLs must come first on PATH
$env:PATH = "$PWD\third_party\qt\Tools\mingw1310_64\bin;$PWD\third_party\qt\6.8.3\mingw_64\bin;$env:PATH"
$env:TEMP = "$PWD\build\tmp"; $env:TMP = $env:TEMP

cmake --preset mingw1310-debug
cmake --build build/mingw1310-debug --parallel 8
ctest --test-dir build/mingw1310-debug --output-on-failure
```

Release/package:

```powershell
pwsh tools/package.ps1
```

## Quick start

```powershell
# IDE (no console)
.\VisiPilot.exe

# CLI
.\bin\visipilot.exe version
.\bin\visipilot.exe find --image target.png --source screenshot.png --algorithm ccoeff
.\bin\visipilot.exe click --image target.png --click-hold-ms 60

# Python
python -m visipilot.runner script.py
```

```python
from visipilot import *

click("button.png", similar=0.9)
type("hello")
wait("done.png", timeout=5)
```

The runner injects the public names, so a script can also be just:

```python
click("button.png")
type("hello")
```

## Settings

`Settings` is a JSON file (IDE Preferences writes it) with, among others:

```json
{
  "MinSimilarity": 0.7,
  "MoveMouseDelay": 0.5,
  "ClickDelay": 0.0,
  "MouseMoveDelayMs": 250,
  "MouseClickHoldMs": 40,
  "MouseDoubleClickIntervalMs": 120,
  "MousePostClickDelayMs": 20,
  "KeyPressDurationMs": 30,
  "KeyIntervalMs": 20,
  "TextTypingIntervalMs": 10,
  "ScrollDelayMs": 50
}
```

Legacy `MoveMouseDelay` / `ClickDelay` (seconds) remain readable; the millisecond fields take precedence when present. See **Preferences → Mouse/Keyboard** for the same values in the IDE.

## Package layout

```
VisiPilot.exe                 root launcher (GUI subsystem, no console)
bin/visipilot.exe             CLI
bin/visipilot-ide.exe         Qt IDE
visipilot/  sikuli.py  _visipilot.pyd   Python bindings
LICENSE  NOTICE  CHANGELOG.md  README.md  README.zh-CN.md
```

Python scripts require CPython 3.15 x64; the interpreter is not bundled.

OCR is intentionally not included in this build. The engine keeps a clean provider seam so an OCR backend can be added later without changing the capture/matching/input layers.

## Testing

```powershell
ctest --test-dir build/mingw1310-debug --output-on-failure
ctest --test-dir build/mingw1310-debug -R "^ide\." --output-on-failure
```

The suite covers engine/CLI/Python, Finder algorithms, DPI fallback, input timing, the IDE editor/preview/file browser and packaging smoke tests.

## License

MIT — see [LICENSE](LICENSE). Third-party components and their licenses are listed in [NOTICE](NOTICE).
