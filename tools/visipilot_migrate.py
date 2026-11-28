#!/usr/bin/env python3
"""Migrate Jython 2.7 / Sikuli scripts to Python 3 + ``visipilot``.

Usage::

    python tools/visipilot_migrate.py [--dry-run] [--write] [--report out.json] <path>...

The command implements docs/04-compatibility.md section 5.2 (rules), 5.3 (exit
codes) and docs/07-implementation-plan.md Step 14.  It is stdlib only and is
meant to ship next to the ``visipilot`` Python package.

Behaviour
---------
* ``--dry-run`` (the default) only reports; ``--write`` rewrites in place.
* A path may be a ``.py`` file or a directory (typically ``*.sikuli``), which is
  searched recursively for ``*.py``.
* Files are parsed with :func:`ast.parse` first.  Rewrite and detection rules
  that need source positions use a string/comment mask built with
  :mod:`tokenize`; when tokenizing fails (Python 2 only syntax such as
  ``ur"..."``), a small hand-written scanner produces the mask.  Files that do
  not parse are handled with per-line regular expressions on the masked lines
  and are re-parsed after rewriting; a remaining syntax error is reported and
  never made worse by the rewrite.
* ``--report`` writes ``{"files": ..., "summary": ...}`` as JSON.

Exit codes
----------
* 0 - no ``error`` issue (``warning``/``info`` are allowed)
* 1 - at least one ``error`` issue, including a remaining syntax error
* 2 - argument or IO error

Backup policy (``--write``)
---------------------------
Before the first rewrite of a file, ``<file>.bak`` receives the original bytes.
An existing ``.bak`` is **never** overwritten: repeated runs keep the first
Python 2 original, even if the file is edited and migrated again.  A file that
needs no rewrite is not touched and gets no ``.bak`` (so a second ``--write`` is
a true no-op).

Deviations from docs/04 section 5.2 (documented, not silent)
------------------------------------------------------------
* ``import sikuli as <alias>`` is rewritten to ``import visipilot as <alias>``
  (the table only names bare ``import sikuli``; keeping the alias is the only
  rewrite that does not break call sites).
* ``print >>stream, ...`` is rewritten to ``print(..., file=stream)``.
* True division (``/`` and ``/=``) is reported once per line and is not
  rewritten; operands that are obviously floats (``1.0``, ``float(x)``) are
  not reported.
* One issue is emitted per ``(line, rule, message)``; several occurrences on a
  single line collapse into one issue.
* Any directory is searched recursively (the docs only require ``*.sikuli``);
  ``__pycache__`` is skipped.  Directories with no ``*.py`` are an argument
  error (exit 2).
* The JSON report uses ``path`` (the schema requested for this tool); Step 14
  prose says ``file``.  Paths are the CLI spelling for explicit files and
  ``<dir>/<relative>`` for directory traversal.
* ``java.lang`` / ``javax.`` / ``org.sikuli`` / ``JRuby`` / VNC-ADB names inside
  string literals are detected too, because Jython reflection is string based.
  No string is ever rewritten (docs section 5.4 non-goal).
* Python 3.14+ (PEP 758) accepts ``except A, B:`` as a tuple of exception types.
  This tool still applies the Jython 2.7 reading ``except E, e`` because the
  input contract targets Jython; a Python 2 tuple-unpacking target such as
  ``except E, (a, b):`` is left untouched for manual migration.
* Source encoding (PEP 263 cookie) and ``\\n`` vs ``\\r\\n`` line endings are
  preserved by ``--write``.
"""

from __future__ import annotations

import argparse
import ast
import io
import json
import os
import re
import sys
import tempfile
import tokenize
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterable, Sequence

# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------

SEVERITY_ERROR = "error"
SEVERITY_WARNING = "warning"
SEVERITY_INFO = "info"

RULE_SIKULI_STAR = "sikuli-import-star"
RULE_SIKULI_IMPORT = "sikuli-import"
RULE_PRINT = "print-statement"
RULE_EXCEPT = "except-comma"
RULE_XRANGE = "xrange"
RULE_UNICODE = "unicode"
RULE_BASESTRING = "basestring"
RULE_RAW_INPUT = "raw_input"
RULE_DIVISION = "division"
RULE_JAVA = "java-api"
RULE_JRUBY = "jruby"
RULE_VNC_ADB = "vnc-adb"
RULE_ORG_SIKULI = "org-sikuli"
RULE_SYNTAX = "syntax-error"
RULE_INTERNAL = "internal-error"

MESSAGES = {
    RULE_SIKULI_STAR: "`from sikuli import *` now imports from `visipilot`.",
    RULE_SIKULI_IMPORT: "`sikuli` imports now come from the `visipilot` module.",
    RULE_PRINT: "Python 2 `print` statement rewritten as a function call.",
    RULE_EXCEPT: "Python 2 `except E, e` rewritten as `except E as e`.",
    RULE_XRANGE: "`xrange` is `range` on Python 3.",
    RULE_UNICODE: "`unicode` is `str` on Python 3.",
    RULE_BASESTRING: "`basestring` is `str` on Python 3.",
    RULE_RAW_INPUT: "`raw_input` is `input` on Python 3.",
    RULE_DIVISION: (
        "`/` on integers meant floor division on Python 2; review the Python 3 "
        "true-division result before relying on it."
    ),
    RULE_JAVA: "The Java API has no C++ equivalent; rewrite this call manually.",
    RULE_JRUBY: "JRuby integration has no equivalent; rewrite this call manually.",
    RULE_VNC_ADB: "VNCScreen/ADBScreen is not available in v1; use a supported backend.",
    RULE_ORG_SIKULI: "The `org.sikuli` Java API is not migrated; verify the intended Python API.",
    RULE_SYNTAX: "File does not parse as Python 3; remaining syntax errors need manual fixes.",
    RULE_INTERNAL: "The migration rewrite produced invalid Python 3; the file was left unchanged.",
}

# Rewrite regexes operate on masked code: string contents and comments are
# spaces, so a word inside a literal or comment can never match.
STAR_IMPORT_RE = re.compile(r"(?<![\w.])from[ \t]+sikuli[ \t]+import[ \t]+\*")
IMPORT_SIKULI_RE = re.compile(
    r"(?<![\w.])import[ \t]+sikuli\b"
    r"(?P<alias>[ \t]+as[ \t]+[A-Za-z_]\w*)?"
    r"(?=[ \t]*(?:#|;|$))"
)
IMPORT_ALIAS_RE = re.compile(r"as[ \t]+(?P<name>[A-Za-z_]\w*)$")
PRINT_RE = re.compile(r"(?<![\w.])print\b")
BUILTIN_RE = re.compile(r"(?<![\w.])(?P<name>xrange|unicode|basestring|raw_input)\b")
BUILTIN_REPLACEMENTS = {
    RULE_XRANGE: "range",
    RULE_UNICODE: "str",
    RULE_BASESTRING: "str",
    RULE_RAW_INPUT: "input",
}
EXCEPT_LINE_RE = re.compile(r"^([ \t]*)except\b")
IMPORT_LINE_RE = re.compile(r"^[ \t]*(?:from|import)\b")
DEF_PREFIX_RE = re.compile(r"(?:def|class)[ \t]+$")

# Fallback detection (unparseable files) runs on masked code lines.
CHAIN_RE = re.compile(r"(?<![\w.])([A-Za-z_]\w*(?:\.[A-Za-z_]\w*)+)")
BARE_BAD_NAME_RE = re.compile(r"(?<![\w.])(Java|javax|JRuby|VNCScreen|ADBScreen)\b")
DIVISION_RE = re.compile(r"(?<![/*])/(?![/*])")
SIMPLE_STRING_RE = re.compile(
    r"\"\"\"[\s\S]*?\"\"\"|'''[\s\S]*?'''|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'"
)
FUTURE_DIVISION_RE = re.compile(r"^[ \t]*from[ \t]+__future__[ \t]+import[ \t]+.*\bdivision\b")

# Python 3.12+ tokenizes f-strings into start/middle/end tokens; only the
# literal middle part is string content.
FSTRING_MIDDLE = getattr(tokenize, "FSTRING_MIDDLE", None)


# ---------------------------------------------------------------------------
# Data model
# ---------------------------------------------------------------------------


@dataclass(frozen=True)
class Issue:
    """One report entry; ``line`` is 1-based."""

    line: int
    rule: str
    severity: str
    message: str

    def as_dict(self) -> dict[str, object]:
        return {
            "line": self.line,
            "rule": self.rule,
            "severity": self.severity,
            "message": self.message,
        }


@dataclass
class FileResult:
    """Result of analysing (and optionally rewriting) one file."""

    path: str
    issues: list[Issue] = field(default_factory=list)
    changed: bool = False
    written: bool = False

    @property
    def summary(self) -> dict[str, int]:
        return _count_severities(self.issues)


@dataclass(frozen=True)
class _Edit:
    """Replace ``body[start:end]`` with ``replacement``."""

    start: int
    end: int
    replacement: str


class MigrationError(Exception):
    """Argument or IO error; maps to exit code 2."""


class _Issues:
    """Collect issues, de-duplicating identical ``(line, rule, message)``."""

    def __init__(self) -> None:
        self.items: list[Issue] = []
        self._seen: set[tuple[int, str, str]] = set()

    def add(self, line: int, rule: str, severity: str, message: str | None = None) -> None:
        key = (line, rule, message or MESSAGES[rule])
        if key in self._seen:
            return
        self._seen.add(key)
        self.items.append(Issue(line, rule, severity, message or MESSAGES[rule]))

    def sorted(self) -> list[Issue]:
        return sorted(self.items, key=lambda issue: (issue.line, issue.rule, issue.message))


# ---------------------------------------------------------------------------
# Source IO and line handling
# ---------------------------------------------------------------------------


def _split_lines(text: str) -> list[tuple[str, str]]:
    """Split on ``\\n`` only, returning ``(body, line_ending)`` pairs.

    ``str.splitlines`` also splits on form feeds and other separators that may
    legally occur inside string literals, so it is not used here.
    """

    lines: list[tuple[str, str]] = []
    start = 0
    for index, character in enumerate(text):
        if character != "\n":
            continue
        raw = text[start : index + 1]
        if raw.endswith("\r\n"):
            lines.append((raw[:-2], "\r\n"))
        else:
            lines.append((raw[:-1], "\n"))
        start = index + 1
    if start < len(text):
        raw = text[start:]
        if raw.endswith("\r"):
            lines.append((raw[:-1], "\r"))
        else:
            lines.append((raw, ""))
    return lines


def _join_lines(lines: Iterable[tuple[str, str]]) -> str:
    return "".join(body + ending for body, ending in lines)


def _read_source(path: Path) -> tuple[str, str]:
    """Return ``(text, encoding)`` using the PEP 263 cookie when present."""

    data = path.read_bytes()
    try:
        encoding, _ = tokenize.detect_encoding(io.BytesIO(data).readline)
    except (SyntaxError, LookupError):
        encoding = "utf-8"
    try:
        return data.decode(encoding), encoding
    except (UnicodeDecodeError, LookupError):
        try:
            return data.decode("utf-8"), "utf-8"
        except UnicodeDecodeError:
            # Last resort: latin-1 maps every byte, so the file can still be
            # migrated (all replacements are ASCII) and written back verbatim.
            return data.decode("latin-1"), "latin-1"


def _write_bytes(path: Path, data: bytes) -> None:
    """Atomically replace ``path`` so a crash cannot truncate the script."""

    descriptor, temporary = tempfile.mkstemp(
        prefix=path.name + ".", suffix=".tmp", dir=str(path.parent)
    )
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    except BaseException:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        raise


# ---------------------------------------------------------------------------
# Masking: blank string contents and comments while preserving offsets
# ---------------------------------------------------------------------------


def _blank_span(chars: list[str], text: str, line_starts: Sequence[int], start, end) -> None:
    """Blank ``start``..``end`` token positions, keeping newline characters."""

    begin = line_starts[start[0] - 1] + start[1]
    finish = line_starts[end[0] - 1] + end[1]
    for index in range(begin, min(finish, len(chars))):
        if text[index] not in "\r\n":
            chars[index] = " "


def _blank_string_token(
    chars: list[str], text: str, line_starts: Sequence[int], tok: tokenize.TokenInfo
) -> None:
    """Blank a string literal but keep its prefix/quotes so offsets stay sane."""

    value = tok.string
    match = re.match(r"(?i)([rubf]*)('''|\"\"\"|'|\")", value)
    if not match:
        _blank_span(chars, text, line_starts, tok.start, tok.end)
        return
    quote = match.group(2)
    content_start = match.end()
    if value.endswith(quote):
        content_end = len(value) - len(quote)
    else:  # pragma: no cover - tokenize always yields balanced literals
        content_end = len(value)
    if content_end <= content_start:
        return
    begin = line_starts[tok.start[0] - 1] + tok.start[1] + content_start
    finish = line_starts[tok.start[0] - 1] + tok.start[1] + content_end
    for index in range(begin, min(finish, len(chars))):
        if text[index] not in "\r\n":
            chars[index] = " "


def _mask_with_tokenize(text: str) -> list[str] | None:
    """Return masked line bodies, or ``None`` when tokenizing fails."""

    try:
        tokens = list(tokenize.generate_tokens(io.StringIO(text).readline))
    except Exception:
        # tokenize is best effort here: Python 2 syntax, odd line endings and
        # even CPython's C tokenizer raising UnicodeDecodeError all mean we fall
        # back to the conservative scanner rather than failing the migration.
        return None
    chars = list(text)
    line_starts = [0]
    for index, character in enumerate(text):
        if character == "\n":
            line_starts.append(index + 1)
    for tok in tokens:
        if tok.type in (tokenize.COMMENT,):
            _blank_span(chars, text, line_starts, tok.start, tok.end)
        elif tok.type == tokenize.STRING:
            _blank_string_token(chars, text, line_starts, tok)
        elif FSTRING_MIDDLE is not None and tok.type == FSTRING_MIDDLE:
            _blank_span(chars, text, line_starts, tok.start, tok.end)
    return [body for body, _ in _split_lines("".join(chars))]


def _mask_by_scanning(text: str) -> list[str]:
    """Conservative fallback masker for sources ``tokenize`` rejects.

    It understands single/triple quoted strings (including prefixes left
    untouched) and comments.  Nested quotes inside f-string replacement fields
    are not modelled here; ``tokenize`` handles those sources normally.
    """

    chars = list(text)
    index = 0
    length = len(text)
    quote: str | None = None
    triple = False
    while index < length:
        character = text[index]
        if quote is None:
            if character == "#":
                while index < length and text[index] != "\n":
                    if text[index] not in "\r":
                        chars[index] = " "
                    index += 1
                continue
            if character in ("'", '"'):
                quote = character
                triple = text.startswith(character * 3, index)
                index += 3 if triple else 1
                continue
            index += 1
            continue
        # Inside a string literal.
        if character == "\\":
            index += 2
            continue
        if quote is not None and triple and text.startswith(quote * 3, index):
            index += 3
            quote = None
            triple = False
            continue
        if not triple and character == quote:
            index += 1
            quote = None
            continue
        if not triple and character in "\r\n":
            # Unterminated single-line literal: recover at the line break.
            quote = None
            index += 1
            continue
        if character not in "\r\n":
            chars[index] = " "
        index += 1
    return [body for body, _ in _split_lines("".join(chars))]


def _mask_lines(text: str) -> list[str]:
    masked = _mask_with_tokenize(text)
    if masked is None:
        masked = _mask_by_scanning(text)
    return masked


# ---------------------------------------------------------------------------
# Rewrite passes (line local)
# ---------------------------------------------------------------------------


def _apply_edits(body: str, edits: Sequence[_Edit]) -> str:
    """Apply non-overlapping edits to one line body."""

    pieces: list[str] = []
    position = 0
    for edit in sorted(edits, key=lambda item: (item.start, item.end)):
        if edit.start < position:
            continue  # Overlap: keep the earlier edit and drop this one.
        pieces.append(body[position : edit.start])
        pieces.append(edit.replacement)
        position = edit.end
    pieces.append(body[position:])
    return "".join(pieces)


def _pass_imports(lineno: int, body: str, code: str) -> tuple[list[_Edit], list[Issue]]:
    edits: list[_Edit] = []
    issues: list[Issue] = []
    for match in STAR_IMPORT_RE.finditer(code):
        edits.append(_Edit(match.start(), match.end(), "from visipilot import *"))
        issues.append(Issue(lineno, RULE_SIKULI_STAR, SEVERITY_INFO, MESSAGES[RULE_SIKULI_STAR]))
    for match in IMPORT_SIKULI_RE.finditer(code):
        alias_match = IMPORT_ALIAS_RE.search(match.group("alias") or "")
        alias = alias_match.group("name") if alias_match else "sikuli"
        edits.append(_Edit(match.start(), match.end(), f"import visipilot as {alias}"))
        issues.append(
            Issue(lineno, RULE_SIKULI_IMPORT, SEVERITY_INFO, MESSAGES[RULE_SIKULI_IMPORT])
        )
    return edits, issues


def _next_code_index(code: str, start: int) -> int:
    index = start
    while index < len(code) and code[index] in " \t":
        index += 1
    return index


def _statement_end(code: str, start: int) -> int:
    """Index of the top-level ``;`` ending a statement, or ``len(code)``."""

    depth = 0
    index = start
    while index < len(code):
        character = code[index]
        if character in "([{":
            depth += 1
        elif character in ")]}":
            depth = max(0, depth - 1)
        elif character == ";" and depth == 0:
            return index
        index += 1
    return len(code)


def _pass_print(lineno: int, body: str, code: str) -> tuple[list[_Edit], list[Issue]]:
    edits: list[_Edit] = []
    issues: list[Issue] = []
    for match in PRINT_RE.finditer(code):
        cursor = _next_code_index(code, match.end())
        if cursor < len(code) and code[cursor] == "(":
            continue  # Already a call (``print(x)`` or Python 2 ``print (x)``).
        if cursor < len(code) and code[cursor] in ".,:)]}":
            continue  # Attribute/expression use, not a print statement.
        if cursor < len(code) and code[cursor] == "=" and code[cursor + 1 : cursor + 2] != "=":
            continue  # Assignment to a name called print.
        end = _statement_end(code, match.end())
        trimmed = end
        while trimmed > match.end() and code[trimmed - 1] in " \t":
            trimmed -= 1
        if cursor < len(code) and code.startswith(">>", cursor):
            replacement = _rewrite_print_redirect(body, code, cursor, trimmed)
        else:
            replacement = _rewrite_print_statement(body, match.end(), trimmed)
        if replacement is None:
            continue
        edits.append(_Edit(match.start(), trimmed, replacement))
        issues.append(Issue(lineno, RULE_PRINT, SEVERITY_INFO, MESSAGES[RULE_PRINT]))
    return edits, issues


def _split_trailing_comma(expression: str) -> tuple[str, bool]:
    stripped = expression.strip()
    if stripped.endswith(","):
        return stripped[:-1].rstrip(), True
    return stripped, False


def _rewrite_print_statement(body: str, start: int, end: int) -> str | None:
    expression = body[start:end].strip()
    arguments, trailing_comma = _split_trailing_comma(expression)
    if not arguments:
        return "print()" if not trailing_comma else "print(end=' ')"
    if trailing_comma:
        return f"print({arguments}, end=' ')"
    return f"print({arguments})"


def _rewrite_print_redirect(body: str, code: str, cursor: int, end: int) -> str | None:
    """Rewrite ``print >>stream, value`` to ``print(value, file=stream)``."""

    depth = 0
    comma = -1
    index = cursor + 2
    while index < end:
        character = code[index]
        if character in "([{":
            depth += 1
        elif character in ")]}":
            depth = max(0, depth - 1)
        elif character == "," and depth == 0:
            comma = index
            break
        index += 1
    if comma == -1:
        target = body[cursor + 2 : end].strip()
        if not target:
            return None
        return f"print(file={target})"
    target = body[cursor + 2 : comma].strip()
    if not target:
        return None
    arguments = body[comma + 1 : end]
    value, trailing_comma = _split_trailing_comma(arguments)
    extras = []
    if value:
        extras.append(value)
    if trailing_comma:
        extras.append("end=' '")
    extras.append(f"file={target}")
    return f"print({', '.join(extras)})"


def _pass_except(lineno: int, body: str, code: str) -> tuple[list[_Edit], list[Issue]]:
    line_match = EXCEPT_LINE_RE.match(code)
    if not line_match:
        return [], []
    base = line_match.end()
    # Find the colon that ends the except header at bracket depth zero.
    depth = 0
    colon = -1
    index = base
    while index < len(code):
        character = code[index]
        if character in "([{":
            depth += 1
        elif character in ")]}":
            depth = max(0, depth - 1)
        elif character == ":" and depth == 0:
            colon = index
            break
        index += 1
    if colon == -1:
        return [], []
    header = code[base:colon]
    if re.search(r"\bas\b", header):
        return [], []
    # Exactly one top-level comma separates the exception type from the target.
    depth = 0
    commas: list[int] = []
    for offset, character in enumerate(header):
        if character in "([{":
            depth += 1
        elif character in ")]}":
            depth = max(0, depth - 1)
        elif character == "," and depth == 0:
            commas.append(offset)
    if len(commas) != 1:
        return [], []
    relative = commas[0]
    target_start = relative + 1
    while target_start < len(header) and header[target_start] in " \t":
        target_start += 1
    target = header[target_start:].strip()
    if not re.fullmatch(r"[A-Za-z_]\w*", target):
        return [], []  # Python 2 tuple unpacking needs manual work.
    edit = _Edit(base + relative, base + target_start, " as ")
    return [edit], [Issue(lineno, RULE_EXCEPT, SEVERITY_INFO, MESSAGES[RULE_EXCEPT])]


def _pass_builtins(lineno: int, body: str, code: str) -> tuple[list[_Edit], list[Issue]]:
    if IMPORT_LINE_RE.match(code):
        return [], []  # Never rename module/imported names.
    edits: list[_Edit] = []
    issues: list[Issue] = []
    for match in BUILTIN_RE.finditer(code):
        name = match.group("name")
        if DEF_PREFIX_RE.search(code[: match.start()]):
            continue  # A local function/class may deliberately shadow the name.
        after = code[match.end() :]
        if re.match(r"=[^=]", after):
            before = code[: match.start()].rstrip()
            if before.endswith("(") or before.endswith(","):
                continue  # Keyword argument, not the builtin.
        edits.append(_Edit(match.start(), match.end(), BUILTIN_REPLACEMENTS[name]))
        issues.append(Issue(lineno, name, SEVERITY_INFO, MESSAGES[name]))
    return edits, issues


PASSES: tuple[Callable[[int, str, str], tuple[list[_Edit], list[Issue]]], ...] = (
    _pass_imports,
    _pass_print,
    _pass_except,
    _pass_builtins,
)


# ---------------------------------------------------------------------------
# Detection rules
# ---------------------------------------------------------------------------


def _is_jruby_segment(segment: str) -> bool:
    return segment.lower().startswith("jruby")


def _classify_dotted(dotted: str, lineno: int, issues: _Issues) -> None:
    segments = dotted.split(".")
    if any(segment in ("VNCScreen", "ADBScreen") for segment in segments):
        issues.add(lineno, RULE_VNC_ADB, SEVERITY_ERROR)
        return
    if any(_is_jruby_segment(segment) for segment in segments):
        issues.add(lineno, RULE_JRUBY, SEVERITY_ERROR)
        return
    root = segments[0]
    if root in ("Java", "javax") or (root == "java" and len(segments) >= 2):
        issues.add(lineno, RULE_JAVA, SEVERITY_ERROR)
        return
    if len(segments) >= 2 and root == "System" and segments[1] == "out":
        issues.add(lineno, RULE_JAVA, SEVERITY_ERROR)
        return
    if dotted.startswith("org.sikuli"):
        issues.add(lineno, RULE_ORG_SIKULI, SEVERITY_WARNING)


def _classify_string(value: str, lineno: int, issues: _Issues) -> None:
    if "VNCScreen" in value or "ADBScreen" in value:
        issues.add(lineno, RULE_VNC_ADB, SEVERITY_ERROR)
    elif "JRuby" in value or "org.jruby" in value.lower():
        issues.add(lineno, RULE_JRUBY, SEVERITY_ERROR)
    elif "org.sikuli" in value:
        issues.add(lineno, RULE_ORG_SIKULI, SEVERITY_WARNING)
    elif "java.lang" in value or "javax." in value:
        issues.add(lineno, RULE_JAVA, SEVERITY_ERROR)


def _classify_import(module: str, names: Sequence[str], lineno: int, issues: _Issues) -> None:
    if not module:
        return
    if any(name in ("VNCScreen", "ADBScreen") for name in names):
        issues.add(lineno, RULE_VNC_ADB, SEVERITY_ERROR)
        return
    lowered = module.lower()
    if lowered.startswith("org.jruby") or any(
        _is_jruby_segment(segment) for segment in module.split(".")
    ):
        issues.add(lineno, RULE_JRUBY, SEVERITY_ERROR)
        return
    root = module.split(".")[0]
    if root in ("java", "javax", "Java"):
        issues.add(lineno, RULE_JAVA, SEVERITY_ERROR)
        return
    if module == "org.sikuli" or module.startswith("org.sikuli."):
        issues.add(lineno, RULE_ORG_SIKULI, SEVERITY_WARNING)


def _dotted(node: ast.AST) -> str | None:
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        base = _dotted(node.value)
        if base is not None:
            return base + "." + node.attr
    return None


def _is_floatish(node: ast.AST) -> bool:
    if isinstance(node, ast.Constant) and isinstance(node.value, float):
        return True
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.USub, ast.UAdd)):
        return _is_floatish(node.operand)
    if isinstance(node, ast.Call):
        function = node.func
        name = ""
        if isinstance(function, ast.Name):
            name = function.id
        elif isinstance(function, ast.Attribute):
            name = function.attr
        if name in ("float", "Decimal", "Fraction"):
            return True
    return False


def _detect_from_ast(tree: ast.AST, issues: _Issues) -> None:
    parents: dict[ast.AST, ast.AST] = {}
    for node in ast.walk(tree):
        for child in ast.iter_child_nodes(node):
            parents[child] = node

    future_division = False
    for node in ast.walk(tree):
        if isinstance(node, ast.ImportFrom) and node.module == "__future__":
            if any(alias.name == "division" for alias in node.names):
                future_division = True

    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                _classify_import(alias.name, [], node.lineno, issues)
        elif isinstance(node, ast.ImportFrom):
            if node.level:  # relative import, not a Java module
                continue
            _classify_import(
                node.module or "",
                [alias.name for alias in node.names],
                node.lineno,
                issues,
            )

    for node in ast.walk(tree):
        if isinstance(node, ast.Attribute):
            parent = parents.get(node)
            if isinstance(parent, ast.Attribute) and parent.value is node:
                continue
            dotted = _dotted(node)
            if dotted:
                _classify_dotted(dotted, node.lineno, issues)
        elif isinstance(node, ast.Name):
            parent = parents.get(node)
            if isinstance(parent, ast.Attribute) and parent.value is node:
                continue
            _classify_dotted(node.id, node.lineno, issues)
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            _classify_string(node.value, node.lineno, issues)

    if future_division:
        return
    for node in ast.walk(tree):
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Div):
            if not (_is_floatish(node.left) or _is_floatish(node.right)):
                issues.add(node.lineno, RULE_DIVISION, SEVERITY_WARNING)
        elif isinstance(node, ast.AugAssign) and isinstance(node.op, ast.Div):
            if not _is_floatish(node.value):
                issues.add(node.lineno, RULE_DIVISION, SEVERITY_WARNING)


def _detect_from_lines(
    lines: Sequence[tuple[str, str]], masked: Sequence[str], issues: _Issues
) -> None:
    """Regex fallback used when :func:`ast.parse` rejects the source."""

    future_division = False
    for index, (body, _) in enumerate(lines):
        lineno = index + 1
        code = masked[index] if index < len(masked) else body
        if code != body and len(code) != len(body):  # pragma: no cover - defensive
            code = body
        if FUTURE_DIVISION_RE.match(code):
            future_division = True
        for match in CHAIN_RE.finditer(code):
            _classify_dotted(match.group(1), lineno, issues)
        for match in BARE_BAD_NAME_RE.finditer(code):
            _classify_dotted(match.group(1), lineno, issues)
        # Strings are blanked in ``code``; scan the raw line but only accept a
        # match that starts on a quote that survives masking (so comments are
        # skipped, because masking blanks them completely).
        for match in SIMPLE_STRING_RE.finditer(body):
            if match.start() < len(code) and code[match.start()] in "'\"":
                _classify_string(match.group(0), lineno, issues)
        if not future_division and DIVISION_RE.search(code):
            issues.add(lineno, RULE_DIVISION, SEVERITY_WARNING)


# ---------------------------------------------------------------------------
# Per-file analysis
# ---------------------------------------------------------------------------


@dataclass
class _Analysis:
    issues: list[Issue]
    new_text: str
    writable: bool


def _syntax_line(error: BaseException) -> int:
    line = getattr(error, "lineno", None)
    return line if isinstance(line, int) and line > 0 else 1


def analyze_source(text: str) -> _Analysis:
    """Apply all rewrite passes and collect issues for one source string."""

    issues = _Issues()

    tree: ast.AST | None = None
    original_error: BaseException | None = None
    try:
        tree = ast.parse(text)
    except (SyntaxError, ValueError, RecursionError) as error:
        original_error = error

    new_text = text
    for pass_function in PASSES:
        lines = _split_lines(new_text)
        masked = _mask_lines(new_text)
        changed = False
        output: list[tuple[str, str]] = []
        for index, (body, ending) in enumerate(lines):
            code = masked[index] if index < len(masked) else body
            if len(code) != len(body):  # pragma: no cover - defensive alignment
                code = body
            edits, new_issues = pass_function(index + 1, body, code)
            for issue in new_issues:
                issues.add(issue.line, issue.rule, issue.severity, issue.message)
            if edits:
                body = _apply_edits(body, edits)
                changed = True
            output.append((body, ending))
        if changed:
            new_text = _join_lines(output)

    if tree is not None:
        _detect_from_ast(tree, issues)
    else:
        _detect_from_lines(_split_lines(text), _mask_lines(text), issues)

    writable = True
    final_error: BaseException | None = None
    try:
        ast.parse(new_text)
    except (SyntaxError, ValueError, RecursionError) as error:
        final_error = error

    if final_error is not None:
        if tree is not None:
            # We only rewrite sources that parsed, so this is a tool bug.  Do
            # not write a file we made worse.
            issues.add(1, RULE_INTERNAL, SEVERITY_ERROR)
            writable = False
        elif original_error is not None:
            issues.add(_syntax_line(final_error), RULE_SYNTAX, SEVERITY_ERROR)
    return _Analysis(issues.sorted(), new_text, writable)


def process_file(label: str, path: Path, *, write: bool) -> FileResult:
    try:
        text, encoding = _read_source(path)
    except OSError as error:
        raise MigrationError(f"cannot read {label}: {error}") from error

    analysis = analyze_source(text)
    result = FileResult(path=label, issues=analysis.issues, changed=analysis.new_text != text)
    if not (write and result.changed and analysis.writable):
        return result

    try:
        encoded = analysis.new_text.encode(encoding)
        backup = path.with_name(path.name + ".bak")
        if backup.exists():
            if not backup.is_file():
                raise MigrationError(f"backup path is not a file: {backup}")
        else:
            _write_bytes(backup, text.encode(encoding))
        _write_bytes(path, encoded)
    except (OSError, UnicodeEncodeError) as error:
        raise MigrationError(f"cannot write {label}: {error}") from error
    result.written = True
    return result


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def _collect_targets(raw_paths: Sequence[str]) -> list[tuple[str, Path]]:
    """Expand CLI paths to ``(report_label, filesystem_path)`` pairs."""

    targets: list[tuple[str, Path]] = []
    seen: set[Path] = set()
    for raw in raw_paths:
        path = Path(raw)
        if not path.exists():
            raise MigrationError(f"path does not exist: {raw}")
        if path.is_dir():
            files = sorted(
                candidate
                for candidate in path.rglob("*.py")
                if candidate.is_file() and "__pycache__" not in candidate.parts
            )
            if not files:
                raise MigrationError(f"no .py files under directory: {raw}")
            for candidate in files:
                relative = os.path.relpath(candidate, path)
                _append_target(
                    targets,
                    seen,
                    os.path.normpath(os.path.join(raw, relative)),
                    candidate,
                )
        elif path.is_file():
            if path.suffix.lower() != ".py":
                raise MigrationError(f"not a .py file: {raw}")
            _append_target(targets, seen, os.path.normpath(raw), path)
        else:
            raise MigrationError(f"unsupported path: {raw}")
    return targets


def _append_target(
    targets: list[tuple[str, Path]], seen: set[Path], label: str, path: Path
) -> None:
    resolved = path.resolve()
    if resolved in seen:
        return
    seen.add(resolved)
    targets.append((label, path))


def _count_severities(issues: Iterable[Issue]) -> dict[str, int]:
    counts = {SEVERITY_ERROR: 0, SEVERITY_WARNING: 0, SEVERITY_INFO: 0}
    for issue in issues:
        counts[issue.severity] += 1
    return counts


def build_report(results: Sequence[FileResult]) -> dict[str, object]:
    files = [
        {"path": result.path, "issues": [issue.as_dict() for issue in result.issues]}
        for result in results
    ]
    summary = {SEVERITY_ERROR: 0, SEVERITY_WARNING: 0, SEVERITY_INFO: 0}
    for result in results:
        for severity, count in result.summary.items():
            summary[severity] += count
    return {"files": files, "summary": summary}


def _write_report(path: Path, report: dict[str, object]) -> None:
    if path.is_dir():
        raise MigrationError(f"report path is a directory: {path}")
    if not path.parent.exists():
        raise MigrationError(f"report directory does not exist: {path.parent}")
    try:
        with path.open("w", encoding="utf-8", newline="\n") as stream:
            json.dump(report, stream, ensure_ascii=False, indent=2)
            stream.write("\n")
    except OSError as error:
        raise MigrationError(f"cannot write report {path}: {error}") from error


def _print_results(results: Sequence[FileResult], *, write: bool) -> None:
    for result in results:
        for issue in result.issues:
            print(
                f"{result.path}:{issue.line}: {issue.severity}: "
                f"{issue.rule}: {issue.message}"
            )
        if write and result.written:
            print(f"{result.path}: rewritten (backup: {result.path}.bak)")
        elif write and result.changed:
            print(f"{result.path}: needs manual fixes, not rewritten")
    summary = {SEVERITY_ERROR: 0, SEVERITY_WARNING: 0, SEVERITY_INFO: 0}
    for result in results:
        for severity, count in result.summary.items():
            summary[severity] += count
    print(
        f"summary: {summary[SEVERITY_ERROR]} error(s), "
        f"{summary[SEVERITY_WARNING]} warning(s), "
        f"{summary[SEVERITY_INFO]} info(s) in {len(results)} file(s)"
    )


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="visipilot-migrate",
        description=(
            "Migrate Jython 2.7 / Sikuli scripts to Python 3. The default is a "
            "dry run; use --write to rewrite files in place (a .bak keeps the "
            "original and is never overwritten)."
        ),
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--dry-run",
        action="store_true",
        help="report only, do not modify files (default)",
    )
    mode.add_argument(
        "--write",
        action="store_true",
        help="rewrite files in place, creating <file>.bak on the first change",
    )
    parser.add_argument(
        "--report",
        metavar="out.json",
        help="write the machine-readable report to this JSON file",
    )
    parser.add_argument(
        "paths",
        nargs="+",
        metavar="path",
        help="a .py file or a directory (*.sikuli) searched recursively for *.py",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    args = _build_parser().parse_args(argv)
    try:
        targets = _collect_targets(args.paths)
        results = [process_file(label, path, write=args.write) for label, path in targets]
        report = build_report(results)
        _print_results(results, write=args.write)
        if args.report:
            _write_report(Path(args.report), report)
    except MigrationError as error:
        print(f"visipilot-migrate: error: {error}", file=sys.stderr)
        return 2
    except OSError as error:  # Defensive: unexpected IO failure still maps to 2.
        print(f"visipilot-migrate: error: {error}", file=sys.stderr)
        return 2
    return 1 if report["summary"][SEVERITY_ERROR] else 0


if __name__ == "__main__":
    raise SystemExit(main())
