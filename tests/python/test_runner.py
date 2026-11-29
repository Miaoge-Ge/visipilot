"""Tests for ``python -m visipilot.runner`` (subprocess based, plain Python).

Each case writes a tiny script into a temporary directory, runs it through the
runner with ``sys.executable`` and asserts the exit code and captured output.
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path
import tempfile


def _package_dir() -> str:
    """Directory holding visipilot/ and _visipilot.pyd (the CTest PYTHONPATH)."""
    try:
        import visipilot
    except ImportError:
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        candidate = os.path.join(root, "build", "step13", "src", "py")
        if candidate not in sys.path:
            sys.path.insert(0, candidate)
        import visipilot
    return os.path.dirname(os.path.abspath(visipilot.__file__))


PACKAGE_DIR = _package_dir()
RESULTS: list[tuple[str, bool]] = []


def check(name: str, function) -> None:
    try:
        function()
    except Exception as error:  # noqa: BLE001 - report any assertion/exception
        print(f"FAIL {name}: {error!r}")
        RESULTS.append((name, False))
        return
    print(f"PASS {name}")
    RESULTS.append((name, True))


def _environment() -> dict[str, str]:
    environment = dict(os.environ)
    existing = environment.get("PYTHONPATH", "")
    environment["PYTHONPATH"] = PACKAGE_DIR + (os.pathsep + existing if existing else "")
    environment["VISIPILOT_BACKEND"] = "fake"
    return environment


def _run(args: list[str], workdir: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, *args],
        cwd=workdir,
        env=_environment(),
        capture_output=True,
        text=True,
        timeout=120,
        check=False,
    )


def check_success() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "ok_script.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('print("hello from visipilot script")\n')
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert "[visipilot] running " in completed.stdout, completed.stdout
        assert "ok_script.py" in completed.stdout, completed.stdout
        assert "hello from visipilot script" in completed.stdout, completed.stdout


def check_failure() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "bad_script.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('raise RuntimeError("kaboom")\n')
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 1, (completed.returncode, completed.stdout)
        assert "RuntimeError" in completed.stderr, completed.stderr
        assert "kaboom" in completed.stderr, completed.stderr
        assert "[visipilot] running " in completed.stdout, completed.stdout


def check_sys_exit() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "exit_script.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write("import sys\nsys.exit(7)\n")
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 7, (completed.returncode, completed.stderr)


def check_usage_without_script() -> None:
    with tempfile.TemporaryDirectory() as directory:
        completed = _run(["-m", "visipilot.runner"], directory)
        assert completed.returncode == 2, completed.returncode
        assert "usage:" in completed.stderr, completed.stderr


def check_script_directory_on_sys_path() -> None:
    with tempfile.TemporaryDirectory() as directory:
        helper = os.path.join(directory, "helper_module.py")
        with open(helper, "w", encoding="utf-8") as handle:
            handle.write("VALUE = 41\n")
        script = os.path.join(directory, "main_script.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write("import helper_module\nprint(helper_module.VALUE + 1)\n")
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert "42" in completed.stdout, completed.stdout


def check_injected_click_and_key() -> None:
    """A script using click/Key without imports must resolve them."""
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "injected_click.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('print(callable(click), hasattr(Key, "CTRL"))\n')
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert completed.stdout.splitlines()[-1] == "True True", completed.stdout


def check_injected_type_and_pattern() -> None:
    """``type`` (the SikuliX alias) and ``Pattern`` are injected too."""
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "injected_type.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write("print(callable(type), type(Key.ESC), Pattern.__name__)\n")
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert completed.stdout.splitlines()[-1] == "True None Pattern", completed.stdout


def check_script_name_is_main() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "main_name.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write("print(__name__)\n")
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert completed.stdout.splitlines()[-1] == "__main__", completed.stdout


def check_script_globals_win() -> None:
    """The script's own assignment replaces the injected default."""
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "shadow_click.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('click = "script value"\nprint(click)\n')
        completed = _run(["-m", "visipilot.runner", script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert completed.stdout.splitlines()[-1] == "script value", completed.stdout


def check_log_file() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "logged.py")
        log = os.path.join(directory, "run.log")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('print("logged run")\n')
        completed = _run(["-m", "visipilot.runner", "--log-file", log, script], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert os.path.isfile(log), log
        text = open(log, encoding="utf-8").read()
        assert "script " in text and "logged.py" in text, text
        assert "exit 0" in text, text


def check_log_dir_env() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "env_logged.py")
        logs = os.path.join(directory, "logs")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('print("env log")\n')
        environment = _environment()
        environment["VISIPILOT_LOG_DIR"] = logs
        completed = subprocess.run(
            [sys.executable, "-m", "visipilot.runner", script],
            cwd=directory,
            env=environment,
            capture_output=True,
            text=True,
            timeout=120,
            check=False,
        )
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        files = [name for name in os.listdir(logs) if name.endswith(".log")]
        assert files, os.listdir(logs)
        assert "exit 0" in open(os.path.join(logs, files[0]), encoding="utf-8").read()


def check_quiet_and_verbose() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "quiet.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('print("quiet output")\n')
        quiet = _run(["-m", "visipilot.runner", "--quiet", script], directory)
        assert quiet.returncode == 0, (quiet.returncode, quiet.stderr)
        assert "[visipilot] running " not in quiet.stdout, quiet.stdout
        assert "quiet output" in quiet.stdout, quiet.stdout
        verbose = _run(["-m", "visipilot.runner", "--verbose", script], directory)
        assert verbose.returncode == 0, (verbose.returncode, verbose.stderr)
        assert "[visipilot] running " in verbose.stdout, verbose.stdout


def check_failure_log_and_screenshot() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "failure.py")
        log = os.path.join(directory, "failure.log")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write('raise RuntimeError("diagnosed")\n')
        completed = _run(
            ["-m", "visipilot.runner", "--log-file", log, "--verbose", script], directory
        )
        assert completed.returncode == 1, (completed.returncode, completed.stderr)
        text = open(log, encoding="utf-8").read()
        assert "RuntimeError" in text and "diagnosed" in text, text
        assert "exit 1" in text, text
        if "screenshot " in text:
            shot = text.split("screenshot ", 1)[1].splitlines()[0]
            assert os.path.isfile(shot), shot


def check_script_arguments() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = os.path.join(directory, "args.py")
        with open(script, "w", encoding="utf-8") as handle:
            handle.write("import sys\nprint(sys.argv[1:])\n")
        completed = _run(["-m", "visipilot.runner", script, "one", "two"], directory)
        assert completed.returncode == 0, (completed.returncode, completed.stderr)
        assert completed.stdout.splitlines()[-1] == "['one', 'two']", completed.stdout


def check_project_and_assets() -> None:
    with tempfile.TemporaryDirectory() as directory:
        bundle = Path(directory, "example.sikuli")
        bundle.mkdir()
        (bundle / "asset.txt").write_text("found", encoding="utf-8")
        (bundle / "example.py").write_text('print(open("asset.txt").read())', encoding="utf-8")
        result = _run(["-m", "visipilot.runner", str(bundle)], directory)
        assert result.returncode == 2 and ".vpt" in result.stderr, result
        root = bundle.rename(Path(directory, "example.vpt"))
        (root / "scripts").mkdir()
        (root / "scripts" / "entry.py").write_text('print(open("asset.txt").read())', encoding="utf-8")
        (root / "visipilot.json").write_text('{"entry":"scripts/entry.py"}', encoding="utf-8")
        result = _run(["-m", "visipilot.runner", str(root)], directory)
        assert result.returncode == 0 and "found" in result.stdout, result


def check_native_project_entry() -> None:
    with tempfile.TemporaryDirectory() as directory:
        bundle = Path(directory, "演示 项目.VPT")
        bundle.mkdir()
        (bundle / "asset.txt").write_text("fallback", encoding="utf-8")
        named = bundle / "演示 项目.py"
        fallback = bundle / "main.py"
        named.write_text('import sys\nprint("named", sys.argv[1])', encoding="utf-8")
        fallback.write_text('print(open("asset.txt").read())', encoding="utf-8")
        args = ["-m", "visipilot.runner", str(bundle) + os.sep, "argument"]
        result = _run(args, directory)
        assert result.returncode == 0 and result.stdout.splitlines()[-1] == "named argument", result
        named.unlink()
        result = _run(args, directory)
        assert result.returncode == 0 and result.stdout.splitlines()[-1] == "fallback", result
        fallback.unlink()
        result = _run(args, directory)
        assert result.returncode == 2 and named.name in result.stderr and "main.py" in result.stderr, result


def check_embedded_state() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = Path(directory, "project", "main.py")
        script.parent.mkdir()
        script.write_text('import sys, os\nassert sys.path[0] == os.getcwd()\nsys.path.clear()\nos.chdir("..")\nraise SystemExit(9)', encoding="utf-8")
        probe = ('from visipilot.runner import run\nimport os, sys\n'
                 'before = os.getcwd(), list(sys.path), list(sys.argv)\n'
                 'assert run("project/main.py") == 9\n'
                 'assert (os.getcwd(), sys.path, sys.argv) == before')
        result = _run(["-c", probe], directory)
        assert result.returncode == 0, result


def check_log_path_and_script_collision() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = Path(directory, "project", "main.py")
        script.parent.mkdir()
        source = ('import os, visipilot\nfrom pathlib import Path\n'
                  'visipilot.capture = lambda path: Path(path).write_bytes(b"image")\n'
                  'raise RuntimeError("test")\n')
        script.write_text(source, encoding="utf-8")
        result = _run(["-m", "visipilot.runner", "--log-file", str(script), str(script)], directory)
        assert result.returncode == 2 and "input script" in result.stderr, result
        assert script.read_text(encoding="utf-8") == source
        result = _run(["-m", "visipilot.runner", "--log-file", "logs/run.log", str(script)], directory)
        assert result.returncode == 1, result
        log = Path(directory, "logs", "run.log").read_text(encoding="utf-8")
        assert f"cwd {script.parent}" in log and "exit 1" in log, log
        assert list(Path(directory, "logs").glob("run-failure-*.png")), log


def check_exit_diagnostics() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = Path(directory, "main.py")
        for source, code, text in [("raise KeyboardInterrupt", 130, "interrupted"),
                                   ('raise SystemExit("config missing")', 1, "config missing")]:
            script.write_text(source, encoding="utf-8")
            result = _run(["-m", "visipilot.runner", "--log-file", "run.log", str(script)], directory)
            assert result.returncode == code and text in result.stderr, result
            log = Path(directory, "run.log").read_text(encoding="utf-8")
            assert text in log and f"exit {code}" in log, log


def check_repeatable_run_logs() -> None:
    with tempfile.TemporaryDirectory() as directory:
        script = Path(directory, "main.py")
        script.write_text('raise RuntimeError("expected")', encoding="utf-8")
        args = ["-m", "visipilot.runner", "--no-failure-screenshot", "--log-file=run.log", str(script), "secret_argument"]
        for _ in range(2):
            assert _run(args, directory).returncode == 1
        text = Path(directory, "run.log").read_text(encoding="utf-8")
        assert text.count("duration_ms ") == 2 and text.count("exit 1") == 2, text
        assert "secret_argument" not in text and not list(Path(directory).glob("*.png"))
        for invalid in [["--log-file="], ["--log-file", "--quiet"], ["--verbose", "--quiet"], ["--log-file=helper.py"], ["--log-file=visipilot.json"]]:
            assert _run(["-m", "visipilot.runner", *invalid, str(script)], directory).returncode == 2
        fake = Path(directory, "not-python.txt")
        fake.write_text('raise SystemExit(42)')
        assert _run(["-m", "visipilot.runner", str(fake)], directory).returncode == 2


def main() -> int:
    check("repeatable_run_logs", check_repeatable_run_logs)
    check("project_and_assets", check_project_and_assets)
    check("native_project_entry", check_native_project_entry)
    check("embedded_state", check_embedded_state)
    check("log_and_script_collision", check_log_path_and_script_collision)
    check("exit_diagnostics", check_exit_diagnostics)
    check("success", check_success)
    check("failure", check_failure)
    check("sys_exit", check_sys_exit)
    check("usage_without_script", check_usage_without_script)
    check("script_directory_on_sys_path", check_script_directory_on_sys_path)
    check("injected_click_and_key", check_injected_click_and_key)
    check("injected_type_and_pattern", check_injected_type_and_pattern)
    check("script_name_is_main", check_script_name_is_main)
    check("script_globals_win", check_script_globals_win)
    check("log_file", check_log_file)
    check("log_dir_env", check_log_dir_env)
    check("quiet_and_verbose", check_quiet_and_verbose)
    check("failure_log_and_screenshot", check_failure_log_and_screenshot)
    check("script_arguments", check_script_arguments)
    failed = [name for name, passed in RESULTS if not passed]
    print(f"{len(RESULTS) - len(failed)}/{len(RESULTS)} checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
