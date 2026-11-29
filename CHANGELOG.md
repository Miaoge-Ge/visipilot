# Changelog

## [0.3.1] — 2026-11-29

[完整中文升级说明](docs/releases/0.3.1.md)

- The global screenshot hotkey freezes the visible desktop before opening the selection overlay. The selection preview and inserted PNG use the same frame, including popup menus. Capture from the IDE menu still hides the IDE first.
- Blank project templates now quote project names correctly in generated Python, including quotation marks, backslashes and line breaks.

## [0.3.0] — 2026-11-29

### Added

- Version/stage promoted to 0.3.0 / 0.3 across CMake, CLI, IDE and packages.
- `docs/migration.md` for upgrading from 0.2.x and removed OCR APIs.
- `docs/compatibility.md` covering Windows/Python/build/API compatibility.
- `docs/known-issues.md` documenting UAC, OCR, high-contrast and preview limits.
- `docs/README.md` as the documentation index.
- `docs/release-checklist.md` with version/test/package/release gates.
- `SECURITY.md` with reporting and execution-boundary guidance.
- `CONTRIBUTING.md` with build/test/package/commit rules.
- `tools/verify_release.ps1` verifying zip, manifest hash, required files,
  versions, self-test, examples and Python bindings in one run.
- Package includes the release verifier, all docs, examples and installer scripts.
- README links migration/compatibility/known-issues/security/docs.
- Final 0.3.0 release assets and checksums.

## [0.2.9] — 2026-11-29

### Added

- Core examples API with a stable list and source export.
- `examples/hello.py` minimal startup example.
- `examples/login.py` form wait/fill/submit example.
- `examples/capture.py` screenshot example.
- `examples/find_all.py` multi-match iteration example.
- `examples/drag_drop.py` pointer drag example.
- `visipilot examples` lists id/file/title.
- `visipilot examples --json` returns structured metadata.
- `visipilot examples --copy DIR` exports all scripts.
- `examples/README.md` index.
- `docs/quickstart.md` end-to-end first-run guide.
- `docs/troubleshooting.md` install/Python/capture/input diagnostics.
- Package now includes the `examples/` directory.
- Unit tests cover example list, source and export.
- Version 0.2.9 metadata.

## [0.2.8] — 2026-11-29

### Added

- IDE application version now comes from the build version instead of a hard-coded 0.2.0.
- **Preferences → General → UI font size** (8–16 pt, default 10) with immediate apply.
- Removed the fixed 10 pt QSS font size so the configured/DPI font is honored.
- Visible 2 px accent focus outline for inputs, buttons, trees, editors and tabs.
- Accessible names/descriptions for the file browser path/filter/tree.
- Accessible name for the script editor and console.
- Accessible names for script tabs and preferences sections.
- File browser `F5` refresh shortcut.
- File browser `Backspace` parent-directory shortcut.
- Explicit tab order in General preferences.
- Chinese/English accessibility strings.
- `docs/accessibility.md` documents DPI, font size, keyboard, focus and screen-reader behavior.
- IDE self-test checks accessible names, font-size control and shortcuts.
- Version 0.2.8 metadata.

## [0.2.7] — 2026-11-29

### Added

- User-level `install.ps1` (no administrator required) with configurable install dir.
- `install.cmd` double-click wrapper.
- Start menu shortcut creation.
- Optional desktop shortcut (`-DesktopShortcut`).
- Optional per-user PATH entry for `visipilot` (`-AddToPath`).
- HKCU Apps & Features uninstall entry with DisplayVersion/DisplayIcon.
- `uninstall.ps1` with self-delete and user-data preservation.
- `uninstall.cmd` wrapper.
- `check_update.ps1` / `check_update.cmd` GitHub release check.
- Package now ships installer, uninstaller, update checker and `docs/install.md`.
- Installer/uninstaller smoke-tested (shortcut, registry, cleanup).
- Version 0.2.7 metadata.

## [0.2.6] — 2026-11-29

### Added

- CLI `--threads N` sets OpenCV worker threads and Finder slice parallelism.
- CLI `--timings` adds elapsed time to find/click output.
- `find --timings` text output (`time N.Nms`).
- `find --timings --json` adds `timings.total_ms`.
- `click --timings` and `click --timings --json` include find + injection time.
- Python `set_threads(N)` controls matching parallelism at runtime.
- Python `get_threads()` reports the current OpenCV thread count.
- `docs/performance.md` documents timing, thread tuning and benchmarks.
- Python tests cover thread get/set/reset.
- Version 0.2.6 metadata.

## [0.2.5] — 2026-11-29

### Added

- Core project scaffolding (`create_project`) with stable templates and manifest.
- `blank`, `login` and `capture` project templates.
- `visipilot templates` lists templates in text or JSON.
- `visipilot init DIR [--name NAME] [--template ID] [--json]` creates a project.
- `visipilot.json` records name, template, entry and format version.
- IDE **File → New Project…** (`Ctrl+Shift+N`) with directory/name/template dialogs.
- New projects open `main.py` and move the file browser root to the project.
- Project scaffolds include `README.md` and `images/README.txt`.
- `docs/projects.md` documents CLI and IDE project workflows.
- Unit tests for template ids, scaffold files, duplicate protection and unknown templates.
- Version 0.2.5 metadata.

## [0.2.4] — 2026-11-29

### Added

- `visipilot run script.py [args...]` executes a script through
  `visipilot.runner` and passes the child exit code through.
- `run --python PATH` selects the interpreter; `VISIPILOT_PYTHON_EXE` is the
  fallback.
- `run --log-file PATH` forwards runner diagnostics.
- `run --json` captures child output and emits `{ok, exit_code, script, output}`.
- `run` validates the script path and returns `ScriptError` instead of the old
  “Step 13” placeholder.
- `find --retries N` retries a failed live search.
- `click --retries N` retries the find step before clicking.
- `find`/`click` `--retry-interval-ms` controls the delay between attempts.
- Source-image `find`/`click` stays single-shot (no misleading desktop retry).
- CLI tests updated for the real `run` error path.
- Version 0.2.4 metadata and runner docs.

## [0.2.3] — 2026-11-29

### Added

- Runner `--log-file PATH` writes start metadata, script path, cwd, argv,
  version, failure traceback and final exit code.
- `VISIPILOT_LOG_DIR` enables automatic `runner-<timestamp>-<pid>.log` files.
- Runner `--verbose` prints the log path and lifecycle phases.
- Runner `--quiet` suppresses the `[visipilot] running` marker.
- Failure diagnostics save a `*-failure.png` screenshot next to the log when a
  desktop capture is available.
- Uncaught exceptions are written to the log with the full traceback while
  still printing to stderr and exiting 1.
- Runner option parsing supports `--`, script arguments and clear unknown-option
  errors before the script starts.
- Runner tests now cover log files, log directories, quiet/verbose, failure
  diagnostics and argument passing.
- `docs/scripting.md` documents runner diagnostics and log locations.
- Version 0.2.3 metadata.

## [0.2.2] — 2026-11-29

### Added

- `Ctrl+D` duplicates the current line or the active selection.
- `Ctrl+Shift+K` deletes the current line.
- `Alt+Up` / `Alt+Down` moves the current line up/down.
- `Ctrl+/` toggles `# ` comments on the selected lines.
- `Ctrl+=` / `Ctrl++` / `Ctrl+-` / `Ctrl+0` zoom in, out and reset.
- `Ctrl+G` jumps to a line number.
- `Ctrl+F` finds text, wrapping from the end.
- `Ctrl+H` replaces all matches.
- `Ctrl+L` selects the current line.
- `Enter` keeps the current indentation and adds one level after a `:` line.
- Editor shortcut documentation (`docs/editor-shortcuts.md`) and regression checks.

## [0.2.1] — 2026-11-29

### Added

- `scroll(image, delta=1)` and `scroll_at(x, y, delta=1)` for image-relative and
  absolute wheel input.
- `move_to(x, y)` and `mouse_down` / `mouse_up` for explicit press/release
  sequences.
- `drag_drop(from_x, from_y, to_x, to_y, hold_ms=-1, button="left")` backed by
  real `mouse_down` → move → `mouse_up` in `AutomationActor`.
- `Region::dragDrop(Region, Region)` / `dragDrop(Match, Match)` now perform the
  real drag instead of returning `NotInitialized`.
- `key(*keys)` / `hotkey(*keys)` for key combinations such as
  `key("CTRL", "S")`.
- CLI `click --dry-run` reports the found target without injecting input.
- CLI `doctor [--json]` prints version, paths, settings, OCR/plugin status.
- Python `native` / `compat` / `both` surface selector via `VISIPILOT_API`,
  `configure_api()` and the IDE General preference.
- CLI tests use version-agnostic regexes; Region tests cover the real drag
  event sequence.
- Version bumped to 0.2.1 with docs and package metadata.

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
