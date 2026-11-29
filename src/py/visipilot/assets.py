"""Inspect saved project files without importing or executing their contents."""
import argparse
import ast
import json
import os
from pathlib import Path
import sys
import tokenize

if __package__:
    from .project import entry_for
else:
    from project import entry_for

IMAGE_SUFFIXES = {'.png', '.jpg', '.jpeg', '.bmp', '.webp'}
TARGET_CALLS = {'Pattern', 'find', 'findAll', 'find_all', 'exists', 'wait', 'waitVanish', 'wait_vanish', 'click', 'doubleClick', 'double_click', 'rightClick', 'right_click', 'hover'}


def inspect(folder, *, assets=True):
    root = Path(folder).resolve()
    issues = []
    referenced = set()
    images = set()
    entry = None
    count = 0

    def issue(file, message, line=0, column=0, severity='error'):
        issues.append(dict(file=str(file), line=line, column=column, severity=severity, message=message))

    try:
        entry = entry_for(root).relative_to(root).as_posix()
    except (ValueError, OSError, RuntimeError) as error:
        issue('visipilot.json', str(error))
    if root.is_dir() and root.suffix.lower() == '.vpt':
        for directory, dirs, files in os.walk(root, onerror=lambda error: issue(root, str(error))):
            base = Path(directory)
            dirs[:] = sorted(d for d in dirs if not d.startswith('.') and d != '__pycache__' and not (base / d).is_symlink() and not (base / d).is_junction() and not d.lower().endswith('.vpt'))
            for name in sorted(files):
                path = base / name
                rel = path.relative_to(root).as_posix()
                if path.is_symlink():
                    continue
                if path.suffix.lower() in IMAGE_SUFFIXES:
                    images.add(rel)
                if path.suffix.lower() != '.py':
                    continue
                count += 1
                try:
                    with tokenize.open(path) as source:
                        text = source.read()
                    code = compile(text, rel, 'exec', dont_inherit=True)
                    del code
                    if not assets:
                        continue
                    tree = ast.parse(text, filename=rel)
                except (SyntaxError, ValueError, OSError, UnicodeError) as error:
                    issue(rel, getattr(error, 'msg', str(error)), getattr(error, 'lineno', 0) or 0, getattr(error, 'offset', 0) or 0)
                    continue
                for call in ast.walk(tree):
                    if not isinstance(call, ast.Call):
                        continue
                    func = getattr(call.func, 'id', getattr(call.func, 'attr', ''))
                    if func not in TARGET_CALLS:
                        continue
                    arg = call.args[0] if call.args else next((kw.value for kw in call.keywords if kw.arg in ('target','image','pattern')), None)
                    if not isinstance(arg, ast.Constant) or not isinstance(arg.value, str):
                        continue
                    image = Path(arg.value.replace('\\', '/'))
                    if image.suffix.lower() not in IMAGE_SUFFIXES:
                        continue
                    try:
                        target = (root / image).resolve()
                        if target.is_relative_to(root):
                            referenced.add(target.relative_to(root).as_posix().casefold())
                        if not target.is_file():
                            issue(rel, f'Missing image: {arg.value}', arg.lineno, arg.col_offset + 1)
                    except (OSError, ValueError, RuntimeError) as error:
                        issue(rel, str(error), arg.lineno, arg.col_offset + 1)
    return dict(ok=not issues, entry=entry, scripts=count, diagnostics=issues,
                unused=sorted(i for i in images if i.casefold() not in referenced) if assets else [])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('project')
    parser.add_argument('--json', action='store_true')
    parser.add_argument('--syntax-only', action='store_true')
    args = parser.parse_args(argv)
    result = inspect(args.project, assets=not args.syntax_only)
    if args.json:
        print(json.dumps(result, ensure_ascii=True))
    else:
        print(f"Entry: {result['entry']} | Scripts: {result['scripts']}")
        for row in result['diagnostics']:
            print(f"{row['file']}:{row['line']}:{row['column']} {row['message']}")
        for path in result['unused']:
            print(f'No static reference: {path}')
    return 0 if result['ok'] else 1


if __name__ == '__main__':
    sys.exit(main())
