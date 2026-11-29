"""Run a VisiPilot script with the native runtime.

Usage::

    python -m visipilot.runner [--log-file PATH] [--verbose|--quiet] script.py [args...]

A ``name.vpt`` directory runs ``name.py``, falling back to ``main.py``.
A .vpt project runs its manifest entry.
The script runs in its own directory (that directory is prepended to
``sys.path`` so ``find("button.png")`` and sibling imports resolve), with
``sys.argv`` rewritten to the script and its arguments. The public ``visipilot``
names (``click``, ``type``/``type_text``, ``exists``, ``wait``, ``find``,
``Pattern``, ``Key``, ``Screen``, ...) are pre-bound in the script globals, so
a runnable script no longer needs ``from visipilot import *``.

Diagnostics:

- ``--log-file PATH`` writes a run log; if omitted, ``VISIPILOT_LOG_DIR`` enables
  an automatic ``runner-<timestamp>-<pid>.log`` in that directory.
- ``--verbose`` prints the log path and lifecycle phases; ``--quiet`` suppresses
  the ``[visipilot] running`` marker (script output is unchanged).
- On an uncaught exception the traceback is written to the log and, when the
  runtime is initialized, a failure screenshot is saved next to the log.
- Exceptions exit 1; ``sys.exit(N)`` is passed through; Ctrl+C exits 130; a normal return exits 0.
"""

from __future__ import annotations

import datetime as _datetime
import os
from pathlib import Path
from .project import entry_for, resource_root
import runpy
import sys
import traceback
import time
import tempfile

#: Printed to stdout before the script starts (an IDE can use it as a run marker).
RUN_PREFIX = "[visipilot] running "


def initial_globals() -> dict[str, object]:
    """Public ``visipilot`` names pre-bound for the script."""
    import visipilot as runtime

    return {name: getattr(runtime, name) for name in runtime.__all__ if hasattr(runtime, name)}


class _RunLog:
    def __init__(self, path: str) -> None:
        self.path = os.path.abspath(path) if path else ""
        self._handle = None
        if not path:
            return
        try:
            parent = os.path.dirname(os.path.abspath(path))
            if parent:
                os.makedirs(parent, exist_ok=True)
            self._handle = open(path, "a", encoding="utf-8", errors="backslashreplace")
        except OSError as error:
            print(f"visipilot.runner: cannot open log {path}: {error}", file=sys.stderr)
            self.path = ""

    def write(self, message: str) -> None:
        if self._handle is not None:
            try:
                self._handle.write(message.rstrip("\n") + "\n")
                self._handle.flush()
            except OSError as error:
                print(f"visipilot.runner: log write failed: {error}", file=sys.stderr)
                self.close()

    def close(self) -> None:
        handle, self._handle = self._handle, None
        if handle is not None:
            try:
                handle.close()
            except OSError as error:
                print(f"visipilot.runner: log close failed: {error}", file=sys.stderr)


def _default_log_path() -> str:
    directory = os.environ.get("VISIPILOT_LOG_DIR", "").strip()
    if not directory:
        return ""
    stamp = _datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    return os.path.join(directory, f"runner-{stamp}-{os.getpid()}.log")


def _save_failure_screenshot(log_path: str) -> str:
    """Best-effort desktop capture for a failed run; never masks the error."""
    if not log_path:
        return ""
    target = None
    try:
        import visipilot as runtime

        base = Path(log_path)
        with tempfile.NamedTemporaryFile(prefix=base.stem + "-failure-", suffix=".png",
                                         dir=base.parent, delete=False) as shot:
            target = Path(shot.name)
        runtime.capture(str(target))
        if target.stat().st_size:
            return str(target)
    except Exception:
        pass
    if target is not None:
        try:
            target.unlink(missing_ok=True)
        except OSError:
            pass
    return ""


def run(
    path: str,
    argv: list[str] | None = None,
    *,
    log_file: str = "",
    verbose: bool = False,
    quiet: bool = False,
    failure_screenshot: bool = True,
) -> int:
    """Execute one script file and return the process exit code."""
    script = os.path.abspath(path)
    if os.path.isdir(script):
        try:
            script = str(entry_for(Path(script)))
        except (OSError, ValueError, RuntimeError) as error:
            print(f"visipilot.runner: {error}", file=sys.stderr)
            return 2
    if not os.path.isfile(script):
        print(f"visipilot.runner: no such script: {script}", file=sys.stderr)
        return 2

    if Path(script).suffix.lower() != ".py":
        print(f"visipilot.runner: expected a .py script: {script}", file=sys.stderr)
        return 2
    started = time.monotonic()
    log_path = log_file or _default_log_path()
    if log_path and os.path.exists(log_path) and os.path.samefile(log_path, script):
        print(f"visipilot.runner: log file is the input script: {script}", file=sys.stderr)
        return 2
    if log_path and (Path(log_path).suffix.lower() in {".py", ".pyw"} or Path(log_path).name.lower() == "visipilot.json"):
        print(f"visipilot.runner: choose a log path outside project source files: {log_path}", file=sys.stderr)
        return 2
    directory = str(resource_root(Path(script)))
    saved_cwd = os.getcwd()
    log = _RunLog(log_path)
    if log.path:
        log.write(f"start {_datetime.datetime.now().isoformat(timespec='seconds')}")
        log.write(f"script {script}")
        log.write(f"cwd {directory}")
        log.write(f"argument_count {len(argv or [])}")
        try:
            import visipilot as runtime

            log.write(f"version {runtime.version()}")
        except Exception:  # noqa: BLE001 - version is optional metadata
            pass
        if verbose:
            print(f"[visipilot] log {log.path}", flush=True)

    if not quiet:
        print(f"{RUN_PREFIX}{script}", flush=True)

    saved_path = sys.path
    search = list(dict.fromkeys([os.path.dirname(script), directory]))
    sys.path = search + [entry for entry in saved_path if entry not in search]

    saved_argv = sys.argv
    sys.argv = [script, *(argv or [])]
    initialized = False
    exit_code = 0
    try:
        os.chdir(directory)
        import visipilot as runtime

        # Scripts assume a ready runtime: click()/find() must not require an
        # explicit initialize() call. initialize() is idempotent.
        runtime.initialize("")
        initialized = True
        if verbose:
            print("[visipilot] running script", flush=True)
        runpy.run_path(script, run_name="__main__", init_globals=initial_globals())
    except SystemExit as exit_request:
        code = exit_request.code
        if code is None:
            exit_code = 0
        elif isinstance(code, int):
            exit_code = code
        else:
            print(code, file=sys.stderr)
            log.write(str(code))
            exit_code = 1
    except KeyboardInterrupt:
        print("visipilot.runner: interrupted", file=sys.stderr)
        log.write("interrupted")
        exit_code = 130
    except BaseException:  # noqa: BLE001 - a script may raise anything
        exit_code = 1
        traceback_text = traceback.format_exc()
        traceback.print_exc()
        log.write("failure")
        log.write(traceback_text)
        shot = _save_failure_screenshot(log.path) if failure_screenshot and initialized else ""
        if shot:
            log.write(f"screenshot {shot}")
        if verbose and shot:
            print(f"[visipilot] failure screenshot {shot}", flush=True)
    finally:
        sys.argv = saved_argv
        sys.path = saved_path
        os.chdir(saved_cwd)
        if initialized:
            try:
                import visipilot as runtime

                runtime.shutdown()
            except Exception:  # noqa: BLE001 - never mask the script result
                pass
        log.write(f"duration_ms {round((time.monotonic() - started) * 1000)}")
        log.write(f"exit {exit_code}")
        if verbose and log.path:
            print(f"[visipilot] exit {exit_code}", flush=True)
        log.close()
    return exit_code


def main(argv: list[str] | None = None) -> int:
    """Command line entry point for ``python -m visipilot.runner``."""
    args = list(sys.argv[1:] if argv is None else argv)
    log_file = ""
    verbose = False
    quiet = False
    failure_screenshot = True
    index = 0
    while index < len(args):
        item = args[index]
        if item in ("-h", "--help"):
            print(
                "usage: python -m visipilot.runner [--log-file PATH] "
                "[--verbose|--quiet] [--no-failure-screenshot] <script.py|project.vpt> [args...]"
            )
            return 0
        if item == "--no-failure-screenshot":
            failure_screenshot = False
            index += 1
            continue
        if item.startswith("--log-file="):
            log_file = item.partition("=")[2]
            if not log_file:
                print("visipilot.runner: --log-file requires a path", file=sys.stderr)
                return 2
            index += 1
            continue
        if item == "--log-file":
            if index + 1 >= len(args) or not args[index + 1] or args[index + 1].startswith("--"):
                print("visipilot.runner: --log-file requires a path", file=sys.stderr)
                return 2
            log_file = args[index + 1]
            index += 2
            continue
        if item == "--verbose":
            verbose = True
            index += 1
            continue
        if item == "--quiet":
            quiet = True
            index += 1
            continue
        if item == "--":
            index += 1
            break
        if item.startswith("-"):
            print(f"visipilot.runner: unknown option {item}", file=sys.stderr)
            return 2
        break
    if index >= len(args):
        print(
            "usage: python -m visipilot.runner [--log-file PATH] "
            "[--verbose|--quiet] [--no-failure-screenshot] <script.py|project.vpt> [args...]",
            file=sys.stderr,
        )
        return 2
    if quiet and verbose:
        print("visipilot.runner: choose either --quiet or --verbose", file=sys.stderr)
        return 2
    return run(args[index], args[index + 1:], log_file=log_file, verbose=verbose, quiet=quiet,
               failure_screenshot=failure_screenshot)


if __name__ == "__main__":
    sys.exit(main())
