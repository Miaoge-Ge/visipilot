# Native dependency bootstrap

The Windows build uses one MinGW toolchain for the engine, Python bindings,
tests and Qt IDE. Qt 6.8.3 ships MinGW 13.1; `build_deps.ps1` compiles the
static dependencies with that same compiler.

## Build the dependency root

```powershell
pwsh tools/env/build_deps.ps1
```

Default output: `build/_deps/mingw1310/`

| Component | Version | Output |
|---|---|---|
| Leptonica | 1.87.0 | `leptonica-install/` |
| Tesseract | 5.5.0 | `tesseract-install/` |
| OpenCV | 4.12.0 | `opencv-build/` (core, imgproc, imgcodecs) |

The script downloads missing sources with `fetch_ocr_deps.py` and
`fetch_opencv.py`, applies the Leptonica static-library naming patch, and
installs static libraries only. CMake finds the tree through
`VISIPILOT_DEPS_ROOT`; the `mingw1310-debug` preset sets it automatically.

## Other scripts

- `fetch_deps.py` — vendored headers (Catch2, CLI11, spdlog, nlohmann/json).
- `fetch_ocr_deps.py` — Leptonica/Tesseract sources and tessdata models.
- `fetch_opencv.py` — OpenCV source archive.
- `probe_qt.py` — Qt/compiler/CRT probe used when bootstrapping the toolchain.
- `DEPS.lock.json` — pinned versions and archive hashes.

Qt itself is not downloaded here; see the repository README for the Qt 6.8.3
MinGW package requirement.
