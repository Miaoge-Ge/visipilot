"""Run a SikuliX-style script with the ``visipilot`` runtime.

Usage::

    python -m visipilot.runner script.py [args...]

The script runs in its own directory (that directory is prepended to
``sys.path`` so ``find("button.png")`` and sibling imports resolve), with
``sys.argv`` rewritten to the script and its arguments. The public ``visipilot``
names (``click``, ``type``/``type_text``, ``exists``, ``wait``, ``find``,
``Pattern``, ``Key``, ``Screen``, ...) are pre-bound in the script globals, so
a runnable script no longer needs ``from visipilot import *``. A script's own
imports and assignments still win over the injected defaults. Exceptions print
a traceback to stderr and the process exits 1; a normal return exits 0 and
``sys.exit(N)`` is passed through.
"""

from __future__ import annotations

import os
import runpy
import sys
import traceback

#: Printed to stdout before the script starts (an IDE can use it as a run marker).
RUN_PREFIX = "[visipilot] running "


def initial_globals() -> dict[str, object]:
    """Public ``visipilot`` names pre-bound for the script.

    ``runpy`` applies the mapping before the script body runs, so
    ``click("x.png")`` works without an import; the script's own module-level
    assignments and imports then replace the injected objects as usual.
    ``__name__`` is set to ``__main__`` by ``runpy`` and is not part of the
    mapping.
    """
    import visipilot as runtime

    return {name: getattr(runtime, name) for name in runtime.__all__ if hasattr(runtime, name)}


def run(path: str, argv: list[str] | None = None) -> int:
    """Execute one script file and return the process exit code."""
    script = os.path.abspath(path)
    if not os.path.isfile(script):
        print(f"visipilot.runner: no such script: {path}", file=sys.stderr)
        return 2

    print(f"{RUN_PREFIX}{script}", flush=True)

    directory = os.path.dirname(script)
    if directory and directory not in sys.path:
        sys.path.insert(0, directory)

    saved_argv = sys.argv
    sys.argv = [script, *(argv or [])]
    initialized = False
    try:
        import visipilot as runtime

        # SikuliX scripts assume a ready runtime: click()/find() must not
        # require an explicit initialize() call. initialize() is idempotent
        # (it shuts down the previous session first), so this also covers a
        # script that initializes itself later.
        runtime.initialize("")
        initialized = True
        runpy.run_path(script, run_name="__main__", init_globals=initial_globals())
    except SystemExit as exit_request:
        code = exit_request.code
        if code is None:
            return 0
        if isinstance(code, int):
            return code
        print(code, file=sys.stderr)
        return 1
    except BaseException:  # noqa: BLE001 - a script may raise anything
        traceback.print_exc()
        return 1
    finally:
        sys.argv = saved_argv
        if initialized:
            try:
                import visipilot as runtime

                runtime.shutdown()
            except Exception:  # noqa: BLE001 - never mask the script result
                pass
    return 0


def main(argv: list[str] | None = None) -> int:
    """Command line entry point for ``python -m visipilot.runner``."""
    args = list(sys.argv[1:] if argv is None else argv)
    if not args:
        print("usage: python -m visipilot.runner <script.py> [args...]", file=sys.stderr)
        return 2
    if args[0] in ("-h", "--help"):
        print("usage: python -m visipilot.runner <script.py> [args...]")
        return 0
    return run(args[0], args[1:])


if __name__ == "__main__":
    sys.exit(main())
