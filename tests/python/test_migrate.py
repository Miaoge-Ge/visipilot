"""Tests for ``tools/visipilot_migrate.py`` (stdlib only, no pytest).

Run directly::

    python tests/python/test_migrate.py

or through CTest as ``python.migrate``.  The working directory is the repository
root, but every test that needs mutable files copies the samples to a temporary
directory (``$TEMP`` / ``$TMP``, put under ``build/step14/tmp`` by the build
instructions) and never edits ``tests/migrate/samples`` itself.
"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import py_compile
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "visipilot_migrate.py"
SAMPLES = ROOT / "tests" / "migrate" / "samples"
EXPECTED = ROOT / "tests" / "migrate" / "expected" / "reports.json"
PYTHON = sys.executable
SEVERITIES = {"error", "warning", "info"}


def run_tool(*arguments: object, cwd: Path = ROOT) -> subprocess.CompletedProcess[str]:
    command = [PYTHON, str(TOOL), *(str(argument) for argument in arguments)]
    return subprocess.run(
        command,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )


def load_report(path: Path) -> dict:
    with path.open(encoding="utf-8") as stream:
        return json.load(stream)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copy_samples(destination: Path) -> list[Path]:
    destination.mkdir(parents=True, exist_ok=True)
    copied: list[Path] = []
    for sample in sorted(SAMPLES.glob("*.py")):
        target = destination / sample.name
        shutil.copy2(sample, target)
        copied.append(target)
    return copied


def tree_hashes(directory: Path) -> dict[str, str]:
    return {path.name: sha256(path) for path in sorted(directory.glob("*")) if path.is_file()}


def load_migrator_module():
    spec = importlib.util.spec_from_file_location("visipilot_migrate", TOOL)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class MigrateReportTests(unittest.TestCase):
    """The dry-run report, exit codes and JSON schema."""

    def test_samples_report_matches_expected(self) -> None:
        before = tree_hashes(SAMPLES)
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-report-") as temporary:
            report_path = Path(temporary) / "report.json"
            # Run from inside the sample directory and pass ".", so report paths
            # are stable bare names on every platform.
            process = run_tool("--report", report_path, ".", cwd=SAMPLES)
            self.assertEqual(process.returncode, 1, process.stderr)
            report = load_report(report_path)

        self.assertEqual(
            report["summary"], {"error": 8, "warning": 5, "info": 15}
        )
        actual = {entry["path"]: entry["issues"] for entry in report["files"]}
        expected = load_report(EXPECTED)
        self.assertEqual(sorted(actual), sorted(expected))
        self.assertEqual(actual, expected)

        for entry in report["files"]:
            for issue in entry["issues"]:
                self.assertEqual(set(issue), {"line", "rule", "severity", "message"})
                self.assertIn(issue["severity"], SEVERITIES)
                self.assertIsInstance(issue["line"], int)
                self.assertGreaterEqual(issue["line"], 1)
                self.assertTrue(issue["rule"])
                self.assertTrue(issue["message"])

        # The default mode is a dry run.
        self.assertEqual(tree_hashes(SAMPLES), before)
        self.assertEqual(list(SAMPLES.glob("*.bak")), [])

    def test_clean_script_exits_zero(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-clean-") as temporary:
            report_path = Path(temporary) / "report.json"
            process = run_tool("--report", report_path, SAMPLES / "normal.py")
            self.assertEqual(process.returncode, 0, process.stderr)
            report = load_report(report_path)
        self.assertEqual(report["summary"], {"error": 0, "warning": 0, "info": 0})
        self.assertEqual(report["files"][0]["issues"], [])

    def test_argument_and_io_errors_exit_two(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-args-") as temporary:
            directory = Path(temporary)
            notes = directory / "notes.txt"
            notes.write_text("not python\n", encoding="utf-8")

            cases = [
                ("missing path", ("does-not-exist.py",)),
                ("not a .py file", (notes,)),
                ("dry-run and write", ("--dry-run", "--write", SAMPLES / "normal.py")),
                (
                    "missing report directory",
                    ("--report", directory / "missing" / "report.json", SAMPLES / "normal.py"),
                ),
                ("no paths", ()),
            ]
            for description, arguments in cases:
                with self.subTest(description=description):
                    process = run_tool(*arguments)
                    self.assertEqual(process.returncode, 2, process.stderr)

    def test_directory_without_python_files_exits_two(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-empty-") as temporary:
            process = run_tool(temporary)
            self.assertEqual(process.returncode, 2, process.stderr)


class MigrateWriteTests(unittest.TestCase):
    """--write, backups, compilation and idempotency."""

    def test_write_backs_up_compiles_and_is_idempotent(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-write-") as temporary:
            work = Path(temporary) / "work"
            copy_samples(work)
            sentinel = "KEEP-FIRST-BACKUP"
            (work / "print_statement.py.bak").write_text(sentinel, encoding="utf-8")

            first_report = Path(temporary) / "first.json"
            process = run_tool("--write", "--report", first_report, ".", cwd=work)
            self.assertEqual(process.returncode, 1, process.stderr)

            # An existing .bak is never overwritten; a new one keeps the original.
            self.assertEqual(
                (work / "print_statement.py.bak").read_text(encoding="utf-8"), sentinel
            )
            self.assertEqual(
                (work / "except_comma.py.bak").read_bytes(),
                (SAMPLES / "except_comma.py").read_bytes(),
            )

            print_source = (work / "print_statement.py").read_text(encoding="utf-8")
            self.assertIn('print("total:", total)', print_source)
            self.assertIn("print(total, end=' ')", print_source)
            self.assertNotIn('print "total:"', print_source)
            # String contents and Chinese comments are left untouched.
            self.assertIn("中文注释", print_source)
            self.assertIn("print x 出现在字符串里", print_source)

            exception_source = (work / "except_comma.py").read_text(encoding="utf-8")
            self.assertIn("except ValueError as error:", exception_source)
            self.assertEqual(exception_source.count("except "), 2)

            # A genuinely broken file is not rewritten and gets no backup.
            self.assertEqual(
                (work / "syntax_error.py").read_bytes(),
                (SAMPLES / "syntax_error.py").read_bytes(),
            )
            self.assertFalse((work / "syntax_error.py.bak").exists())
            # A clean file needs no rewrite and gets no backup.
            self.assertFalse((work / "normal.py.bak").exists())

            for path in sorted(work.glob("*.py")):
                if path.name == "syntax_error.py":
                    with self.assertRaises(py_compile.PyCompileError):
                        py_compile.compile(str(path), doraise=True)
                else:
                    py_compile.compile(str(path), doraise=True)

            after_first = tree_hashes(work)
            second_report = Path(temporary) / "second.json"
            second = run_tool("--write", "--report", second_report, ".", cwd=work)
            self.assertEqual(second.returncode, 1, second.stderr)
            self.assertEqual(tree_hashes(work), after_first, "second --write changed files")
            self.assertEqual(load_report(second_report)["summary"]["info"], 0)
            # The sentinel still survives a second --write.
            self.assertEqual(
                (work / "print_statement.py.bak").read_text(encoding="utf-8"), sentinel
            )

    def test_write_preserves_encodings_and_line_endings(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-encoding-") as temporary:
            work = Path(temporary)

            utf8_sample = work / "print_statement.py"
            shutil.copy2(SAMPLES / "print_statement.py", utf8_sample)
            crlf = work / "crlf.py"
            crlf.write_bytes(b'print "crlf"\r\nvalue = 1\r\n')
            gbk = work / "gbk.py"
            gbk.write_bytes(
                "# -*- coding: gbk -*-\n# 中文注释\nprint \"你好\"\n".encode("gbk")
            )

            for path in (utf8_sample, crlf, gbk):
                process = run_tool("--write", path)
                self.assertEqual(process.returncode, 0, process.stderr)

            self.assertIn("中文注释", utf8_sample.read_text(encoding="utf-8"))
            self.assertEqual(
                crlf.read_bytes(), b'print("crlf")\r\nvalue = 1\r\n'
            )
            gbk_text = gbk.read_text(encoding="gbk")
            self.assertIn("# 中文注释", gbk_text)
            self.assertIn('print("你好")', gbk_text)
            py_compile.compile(str(gbk), doraise=True)
            py_compile.compile(str(utf8_sample), doraise=True)


class MigrateSafetyTests(unittest.TestCase):
    """Syntax errors and directory traversal."""

    def test_syntax_error_is_reported_and_not_made_worse(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-syntax-") as temporary:
            work = Path(temporary)
            broken = work / "broken.py"
            shutil.copy2(SAMPLES / "syntax_error.py", broken)

            process = run_tool("--write", "--report", work / "report.json", broken)
            self.assertEqual(process.returncode, 1, process.stderr)
            self.assertEqual(broken.read_bytes(), (SAMPLES / "syntax_error.py").read_bytes())
            self.assertFalse((work / "broken.py.bak").exists())
            issues = load_report(work / "report.json")["files"][0]["issues"]
            self.assertEqual(
                [(issue["line"], issue["rule"]) for issue in issues],
                [(1, "syntax-error")],
            )

    def test_partial_rewrite_keeps_remaining_syntax_error(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-partial-") as temporary:
            work = Path(temporary)
            mixed = work / "mixed.py"
            original = b'def broken(:\n    pass\nprint "hello"\n'
            mixed.write_bytes(original)

            process = run_tool("--write", "--report", work / "report.json", mixed)
            self.assertEqual(process.returncode, 1, process.stderr)
            migrated = mixed.read_text(encoding="utf-8")
            self.assertIn('print("hello")', migrated)
            self.assertTrue(migrated.startswith("def broken(:"))
            self.assertEqual((work / "mixed.py.bak").read_bytes(), original)
            issues = load_report(work / "report.json")["files"][0]["issues"]
            rules = [(issue["line"], issue["rule"]) for issue in issues]
            self.assertIn((1, "syntax-error"), rules)
            self.assertNotIn("internal-error", {rule for _, rule in rules})
            with self.assertRaises(py_compile.PyCompileError):
                py_compile.compile(str(mixed), doraise=True)

    def test_sikuli_directory_is_searched_recursively(self) -> None:
        with tempfile.TemporaryDirectory(prefix="visipilot-migrate-sikuli-") as temporary:
            project = Path(temporary) / "project"
            bundle = project / "demo.sikuli"
            (bundle / "sub").mkdir(parents=True)
            (bundle / "__pycache__").mkdir()
            (bundle / "top.py").write_text('print "top"\n', encoding="utf-8")
            (bundle / "sub" / "nested.py").write_text(
                'from sikuli import *\nprint "nested"\n', encoding="utf-8"
            )
            (bundle / "notes.txt").write_text("ignored\n", encoding="utf-8")
            (bundle / "__pycache__" / "cached.py").write_text(
                'print "cached"\n', encoding="utf-8"
            )

            report_path = project / "report.json"
            process = run_tool("--report", report_path, "demo.sikuli", cwd=project)
            self.assertEqual(process.returncode, 0, process.stderr)
            report = load_report(report_path)
            paths = {Path(entry["path"]) for entry in report["files"]}
            self.assertEqual(
                paths,
                {Path("demo.sikuli/top.py"), Path("demo.sikuli/sub/nested.py")},
            )

            process = run_tool("--write", "demo.sikuli", cwd=project)
            self.assertEqual(process.returncode, 0, process.stderr)
            self.assertIn('print("top")', (bundle / "top.py").read_text(encoding="utf-8"))
            nested = (bundle / "sub" / "nested.py").read_text(encoding="utf-8")
            self.assertIn("from visipilot import *", nested)
            self.assertIn('print("nested")', nested)
            py_compile.compile(str(bundle / "sub" / "nested.py"), doraise=True)
            # The excluded __pycache__ file was not migrated.
            self.assertIn(
                'print "cached"',
                (bundle / "__pycache__" / "cached.py").read_text(encoding="utf-8"),
            )


class MigrateRuleUnitTests(unittest.TestCase):
    """Rule details that are cheaper to assert in-process than via samples."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.module = load_migrator_module()

    def analyze(self, source: str):
        return self.module.analyze_source(source)

    def test_print_redirect_and_aliased_import(self) -> None:
        source = 'import sys\nimport sikuli as sk\nprint >>sys.stderr, "boom"\nprint >>sys.stderr\n'
        analysis = self.analyze(source)
        self.assertIn("import visipilot as sk", analysis.new_text)
        self.assertIn('print("boom", file=sys.stderr)', analysis.new_text)
        self.assertIn("print(file=sys.stderr)", analysis.new_text)
        compile(analysis.new_text, "<redirect>", "exec")

    def test_strings_comments_and_builtin_type_are_untouched(self) -> None:
        source = (
            '# print x 与 xrange 是注释\n'
            'text = "print x xrange unicode basestring raw_input"\n'
            'kind = type("text")\n'
            'print("already a call")\n'
        )
        analysis = self.analyze(source)
        self.assertEqual(analysis.new_text, source)
        self.assertEqual(analysis.issues, [])

    def test_floor_division_does_not_warn(self) -> None:
        analysis = self.analyze("value = 4 // 2\nratio = 4 / 2.0\n")
        rules = [issue.rule for issue in analysis.issues]
        self.assertNotIn("division", rules)

    def test_true_division_warns_once_per_line(self) -> None:
        analysis = self.analyze("value = (4 / 2) + (8 / 4)\n")
        divisions = [issue for issue in analysis.issues if issue.rule == "division"]
        self.assertEqual(len(divisions), 1)
        self.assertEqual(divisions[0].severity, "warning")

    def test_rewrite_is_idempotent(self) -> None:
        source = 'from sikuli import *\nfor i in xrange(3):\n    print i,\n'
        first = self.analyze(source)
        second = self.analyze(first.new_text)
        self.assertEqual(second.new_text, first.new_text)
        self.assertFalse(
            [issue for issue in second.issues if issue.severity == "info"]
        )

    def test_except_tuple_unpacking_is_left_for_manual_migration(self) -> None:
        # Python 2 allowed ``except E, (a, b):``; the target is not a plain
        # name, so the rewrite must not touch it (and must not corrupt it).
        source = "try:\n    pass\nexcept ValueError, (first, second):\n    pass\n"
        analysis = self.analyze(source)
        self.assertEqual(analysis.new_text, source)
        rules = {issue.rule for issue in analysis.issues}
        self.assertNotIn("except-comma", rules)

    def test_unknown_org_sikuli_is_a_warning_and_vnc_is_an_error(self) -> None:
        source = "from org.sikuli.script import Screen\nfrom org.sikuli.script import VNCScreen\n"
        analysis = self.analyze(source)
        issues = {(issue.line, issue.rule, issue.severity) for issue in analysis.issues}
        self.assertIn((1, "org-sikuli", "warning"), issues)
        self.assertIn((2, "vnc-adb", "error"), issues)


if __name__ == "__main__":
    unittest.main(verbosity=2)
