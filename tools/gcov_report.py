#!/usr/bin/env python3
"""Generate a coverage summary for first-party sources from gcov data.

This project normally uses gcovr, but the bootstrap Windows environment blocks
pip's temporary directory, so this stdlib-only fallback parses gcov's own output.
It is intentionally small: it covers line and branch coverage for files under
<root>/src and writes a text summary plus an optional HTML table.

Exit codes:
  0  report written and thresholds (if any) satisfied
  1  a threshold was not met, or no first-party source was measured
  2  invocation or IO error
"""

from __future__ import annotations

import argparse
import html
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

SOURCE_RE = re.compile(r"^\s*-\s*:\s*0:Source:(.+?)\s*$")
LINE_RE = re.compile(r"^\s*([^:]+):\s*(\d+):")
BRANCH_RE = re.compile(r"^branch\s+(\d+)\s+(.*)$")
BRANCH_TAKEN_RE = re.compile(r"taken\s+(\d+)")


@dataclass
class FileCoverage:
    path: str
    lines: dict[int, bool] = field(default_factory=dict)
    # Keyed by (line, branch index): an inline header is compiled into several
    # translation units, and sum-counting would multiply the denominator.
    branches: dict[tuple[int, int], bool] = field(default_factory=dict)

    def merge(self, other: "FileCoverage") -> None:
        for number, hit in other.lines.items():
            self.lines[number] = self.lines.get(number, False) or hit
        for key, hit in other.branches.items():
            self.branches[key] = self.branches.get(key, False) or hit

    @property
    def line_total(self) -> int:
        return len(self.lines)

    @property
    def line_hit(self) -> int:
        return sum(1 for hit in self.lines.values() if hit)

    @property
    def branch_total(self) -> int:
        return len(self.branches)

    @property
    def branch_hit(self) -> int:
        return sum(1 for hit in self.branches.values() if hit)


def percent(hit: int, total: int) -> str:
    if total == 0:
        return "n/a"
    return f"{100.0 * hit / total:.1f}%"


def normalize(path: str) -> str:
    return str(Path(path).resolve()).replace("\\", "/").lower()


def is_first_party(source: str, src_root: str) -> bool:
    return normalize(source).startswith(normalize(src_root) + "/")


def load_exclusions(path: Path | None, root: Path) -> dict[str, set[int]]:
    """Read ``path:line  # reason`` entries from tests/coverage-exclusions.txt."""
    if path is None or not path.is_file():
        return {}
    excluded: dict[str, set[int]] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        entry = raw.split("#", 1)[0].strip()
        if not entry:
            continue
        match = re.match(r"^(.*?):(\d+)$", entry)
        if match is None:
            print(f"warning: ignoring malformed exclusion '{entry}'", file=sys.stderr)
            continue
        target = (root / match.group(1)).resolve().as_posix()
        excluded.setdefault(target, set()).add(int(match.group(2)))
    return excluded


def parse_gcov_file(
    gcov_path: Path,
    src_root: str,
    cache: dict[str, FileCoverage],
    exclusions: dict[str, set[int]],
) -> None:
    source: str | None = None
    line_hits: dict[int, bool] = {}
    branches: dict[tuple[int, int], bool] = {}
    current_line = 0

    for raw in gcov_path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = SOURCE_RE.match(raw)
        if match:
            source = match.group(1)
            line_hits = {}
            branches = {}
            current_line = 0
            continue
        if source is None:
            continue
        if raw.startswith("branch "):
            # gcov emits compiler-generated exception edges ("(throw)") for
            # stream operations; they are not logical paths and are excluded
            # the same way gcovr's --exclude-throw-branches does.
            if "(throw)" in raw:
                continue
            branch = BRANCH_RE.match(raw)
            if branch is None:
                continue
            index = int(branch.group(1))
            taken = BRANCH_TAKEN_RE.search(branch.group(2))
            hit = bool(taken and int(taken.group(1)) > 0)
            key = (current_line, index)
            branches[key] = branches.get(key, False) or hit
            continue
        match = LINE_RE.match(raw)
        if not match:
            continue
        count_text = match.group(1).strip()
        if count_text in ("-", "====="):
            # '-' is non-executable; '=====' is an exception-only line emitted by
            # GCC (no normal control flow can reach it without an EH event).
            continue
        number = int(match.group(2))
        current_line = number
        stripped = count_text.rstrip("*")
        hit = stripped.isdigit() and int(stripped) > 0
        line_hits[number] = line_hits.get(number, False) or hit

    if source is None:
        return
    candidate = Path(source)
    if not candidate.is_absolute():
        candidate = Path.cwd() / candidate
    candidate = candidate.resolve()
    if not candidate.is_file():
        # Catch2 records some sources as paths relative to its own build tree;
        # they resolve to non-existent <root>/src/catch2/... paths here.
        return
    if "third_party" in candidate.as_posix().lower():
        return
    if not is_first_party(str(candidate), src_root):
        return
    key = candidate.as_posix()
    excluded_lines = exclusions.get(key, set())
    if excluded_lines:
        line_hits = {number: hit for number, hit in line_hits.items() if number not in excluded_lines}
        branches = {
            branch: hit
            for branch, hit in branches.items()
            if branch[0] not in excluded_lines
        }
    entry = cache.setdefault(key, FileCoverage(path=key))
    entry.merge(FileCoverage(path=key, lines=line_hits, branches=branches))


def collect(
    build_dir: Path,
    src_root: Path,
    gcov: str,
    exclusions: dict[str, set[int]],
) -> dict[str, FileCoverage]:
    cache: dict[str, FileCoverage] = {}
    gcno_files = sorted(build_dir.rglob("*.gcno"))
    if not gcno_files:
        return cache
    # Keep gcov's working directories inside the build tree. The Windows sandbox
    # denies chmod/cleanup of temp directories created with 0700, so a
    # TemporaryDirectory would raise on exit even after a successful parse.
    work_root = build_dir / "_gcov_work"
    work_root.mkdir(parents=True, exist_ok=True)
    for index, gcno in enumerate(gcno_files):
        work = work_root / f"{index:03d}_{gcno.stem}"
        work.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [gcov, "-b", "-c", str(gcno)],
            cwd=work,
            check=False,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for gcov_file in work.glob("*.gcov"):
            parse_gcov_file(gcov_file, str(src_root), cache, exclusions)
    return cache


def write_text(cache: dict[str, FileCoverage], out: Path, root: Path) -> None:
    lines = ["VisiPilot coverage (gcov)", f"root: {root}", ""]
    rows = sorted(cache.values(), key=lambda item: item.path)
    total_lines = sum(item.line_total for item in rows)
    total_hit = sum(item.line_hit for item in rows)
    total_branches = sum(item.branch_total for item in rows)
    total_branch_hit = sum(item.branch_hit for item in rows)

    for item in rows:
        relative = item.path
        try:
            relative = str(Path(item.path).relative_to(root)).replace("\\", "/")
        except ValueError:
            pass
        lines.append(
            f"{relative:<45} lines {item.line_hit:>4}/{item.line_total:<4} "
            f"{percent(item.line_hit, item.line_total):>7}   "
            f"branches {item.branch_hit:>4}/{item.branch_total:<4} "
            f"{percent(item.branch_hit, item.branch_total):>7}"
        )

    lines.append("")
    lines.append(
        f"TOTAL lines {total_hit}/{total_lines} {percent(total_hit, total_lines)}   "
        f"branches {total_branch_hit}/{total_branches} "
        f"{percent(total_branch_hit, total_branches)}"
    )
    lines.append("note: compiler exception edges (branch ... (throw)) are excluded")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))


def write_html(cache: dict[str, FileCoverage], out: Path, root: Path) -> None:
    rows = sorted(cache.values(), key=lambda item: item.path)
    body = []
    for item in rows:
        relative = html.escape(item.path.replace(str(root), "").lstrip("\\/"))
        body.append(
            "<tr>"
            f"<td>{relative}</td>"
            f"<td>{item.line_hit}/{item.line_total}</td>"
            f"<td>{percent(item.line_hit, item.line_total)}</td>"
            f"<td>{item.branch_hit}/{item.branch_total}</td>"
            f"<td>{percent(item.branch_hit, item.branch_total)}</td>"
            "</tr>"
        )
    document = (
        "<!doctype html><meta charset='utf-8'><title>VisiPilot coverage</title>"
        "<style>body{font-family:system-ui,sans-serif;margin:2rem}"
        "table{border-collapse:collapse}td,th{border:1px solid #ccc;padding:.35rem .6rem}"
        "th{background:#f3f3f3}</style>"
        "<h1>VisiPilot coverage</h1>"
        "<table><tr><th>file</th><th>lines</th><th>line %</th>"
        "<th>branches</th><th>branch %</th></tr>"
        + "".join(body)
        + "</table>"
    )
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(document, encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--root", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--gcov", default="gcov")
    parser.add_argument("--exclusions", type=Path, default=None)
    parser.add_argument("--min-line", type=float, default=0.0)
    parser.add_argument("--min-branch", type=float, default=0.0)
    parser.add_argument("--html", action="store_true")
    args = parser.parse_args()

    src_root = args.root / "src"
    if not src_root.is_dir():
        print(f"error: source directory not found: {src_root}", file=sys.stderr)
        return 2

    cache = collect(
        args.build_dir,
        src_root,
        args.gcov,
        load_exclusions(args.exclusions, args.root),
    )
    if not cache:
        print("error: no first-party .gcno data found", file=sys.stderr)
        return 1

    summary = args.out / "summary.txt"
    write_text(cache, summary, args.root)
    if args.html:
        write_html(cache, args.out / "html" / "index.html", args.root)

    total_lines = sum(item.line_total for item in cache.values())
    total_hit = sum(item.line_hit for item in cache.values())
    total_branches = sum(item.branch_total for item in cache.values())
    total_branch_hit = sum(item.branch_hit for item in cache.values())
    line_pct = 100.0 * total_hit / total_lines if total_lines else 100.0
    branch_pct = (
        100.0 * total_branch_hit / total_branches if total_branches else 100.0
    )

    failed = False
    if line_pct + 1e-9 < args.min_line:
        print(
            f"error: line coverage {line_pct:.1f}% < {args.min_line:.1f}%",
            file=sys.stderr,
        )
        failed = True
    if branch_pct + 1e-9 < args.min_branch:
        print(
            f"error: branch coverage {branch_pct:.1f}% < {args.min_branch:.1f}%",
            file=sys.stderr,
        )
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
