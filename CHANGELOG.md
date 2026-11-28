# Changelog

## [0.2.0] — 2026-11-28

First VisiPilot release.

### Added

- Native C++20/Qt 6 visual automation IDE for Windows: capture, template
  matching (`auto` / SQDIFF / CCORR / CCOEFF), regions/screens, CLI,
  Python bindings and script runner.
- Portable package with `VisiPilot.exe` root launcher (GUI subsystem, no
  console), Qt 6.8.3 runtime and CPython 3.15 bindings.
- Configurable mouse/keyboard timing: move delay, click hold, double-click
  interval, post-click delay, key press/interval, typing interval and scroll
  delay.
- IDE: inline images, desktop match preview with threshold slider, file
  browser, integrated console, global hotkeys, light/dark themes, Chinese and
  English UI.
- CTest suite covering engine, CLI, Python, DPI fallback, input timing and IDE.

### Removed

- OCR for this build: `OcrEngine`/text-search code, Tesseract/Leptonica
  linkage, `tessdata` models, the CLI `ocr` command and Python/IDE OCR
  surfaces. The engine keeps an extension seam so an OCR provider can be
  reintroduced later without touching capture/matching/input.

### License

MIT. Third-party licenses are listed in `NOTICE`.
