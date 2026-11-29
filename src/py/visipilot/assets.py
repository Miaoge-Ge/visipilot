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


IMAGE_SUFFIXES = {'.png', '.jpg', '.jpeg', '.bmp', '.gif', '.webp', '.tif', '.tiff'}
PACKAGES = {'visipilot', 'sikuli', '_visipilot'}
# (position, accepted keyword names) for input resources only.
_ONE_TARGET = ((0, ('image', 'target')),)
INPUTS = dict.fromkeys((
    'exist', 'hower', 'find', 'findAll', 'find_all', 'exists', 'wait', 'waitVanish',
    'wait_vanish', 'click', 'middleClick', 'middle_click', 'doubleClick', 'double_click',
    'rightClick', 'right_click', 'hover', 'scroll',
), _ONE_TARGET)
INPUTS['Pattern'] = ((0, ('path',)),)
INPUTS['findInImage'] = INPUTS['find_in_image'] = ((0, ('source_path',)), (1, ('target_path',)))
_UNKNOWN = ('unknown', None)


class _References(ast.NodeVisitor):
    """Track direct API imports and simple straight-line bindings in lexical scopes."""

    def __init__(self, record):
        self.record = record
        self.names = {name: ('api', name) for name in (*INPUTS, 'Screen', 'Region')}

    def binding(self, node):
        if isinstance(node, ast.Name):
            return self.names.get(node.id, _UNKNOWN)
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            return ('text', node.value)
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
            left, right = self.binding(node.left), self.binding(node.right)
            if left[0] == right[0] == 'text' and len(left[1]) + len(right[1]) <= 32767:
                return ('text', left[1] + right[1])
        if isinstance(node, ast.Attribute):
            kind, _ = self.binding(node.value)
            if kind in ('module', 'region'):
                return ('api', node.attr)
        if isinstance(node, ast.Call):
            if self.binding(node.func) in (('api', 'Screen'), ('api', 'Region'), ('api', 'region')):
                return ('region', None)
        return _UNKNOWN

    def visit_Import(self, node):
        for item in node.names:
            name = item.asname or item.name.split('.')[0]
            self.names[name] = ('module', None) if item.name in PACKAGES else _UNKNOWN

    def visit_ImportFrom(self, node):
        for item in node.names:
            if item.name != '*':
                self.names[item.asname or item.name] = (
                    ('api', item.name) if not node.level and node.module in PACKAGES else _UNKNOWN
                )

    def visit_Assign(self, node):
        self.visit(node.value)
        value = self.binding(node.value)
        for target in node.targets:
            self.visit(target)
            if isinstance(target, ast.Name):
                self.names[target.id] = value

    def visit_AnnAssign(self, node):
        if node.value is not None:
            self.visit(node.value)
            self.visit(node.target)
            if isinstance(node.target, ast.Name):
                self.names[node.target.id] = self.binding(node.value)

    def visit_Name(self, node):
        if isinstance(node.ctx, (ast.Store, ast.Del)):
            self.names[node.id] = _UNKNOWN

    def visit_FunctionDef(self, node):
        for expr in (*node.decorator_list, *node.args.defaults, *node.args.kw_defaults):
            if expr is not None:
                self.visit(expr)
        self.names[node.name] = _UNKNOWN
        parent = self.names
        self.names = parent.copy()
        for argument in ast.walk(node.args):
            if isinstance(argument, ast.arg):
                self.names[argument.arg] = _UNKNOWN
        for stmt in node.body:
            self.visit(stmt)
        self.names = parent

    visit_AsyncFunctionDef = visit_FunctionDef

    def visit_ClassDef(self, node):
        self.names[node.name] = _UNKNOWN
        parent = self.names
        self.names = parent.copy()
        self.generic_visit(node)
        self.names = parent

    def visit_If(self, node):
        self.visit(node.test)
        before = self.names.copy()
        for stmt in node.body:
            self.visit(stmt)
        body = self.names
        self.names = before
        for stmt in node.orelse:
            self.visit(stmt)
        self.names = {key: val for key, val in body.items() if self.names.get(key) == val}

    def visit_Call(self, node):
        kind, name = self.binding(node.func)
        if kind == 'api':
            for index, keys in INPUTS.get(name, ()):
                arg = node.args[index] if index < len(node.args) else next(
                    (kw.value for kw in node.keywords if kw.arg in keys), None
                )
                if arg is not None:
                    value_kind, value = self.binding(arg)
                    if value_kind == 'text':
                        self.record(value, arg)
        self.generic_visit(node)


def _scripts_and_images(root, issue, entry):
    seen_entry = False

    def walk_error(error):
        where = Path(error.filename or root)
        issue(where.relative_to(root) if where.is_relative_to(root) else where, str(error), code='read-error')

    for directory, dirs, files in os.walk(root, onerror=walk_error):
        base = Path(directory)
        dirs[:] = sorted(name for name in dirs
                         if not name.startswith('.') and name != '__pycache__'
                         and not name.lower().endswith('.vpt')
                         and not (base / name).is_symlink() and not os.path.isjunction(base / name)
                         and not (base / name / 'pyvenv.cfg').is_file())
        for name in sorted(files):
            path = base / name
            if path.suffix.lower() in IMAGE_SUFFIXES | {'.py'} and not path.is_symlink() and path.is_file():
                if path == entry:
                    seen_entry = True
                yield path
    if entry is not None and not seen_entry:
        # The manifest may explicitly choose a hidden directory or an internal symlink.
        yield entry


def inspect(folder, *, assets=True):
    issues, referenced, images = [], set(), set()
    entry, count = None, 0

    def issue(file, message, line=0, column=0, severity='error', code='invalid-project'):
        issues.append(dict(file=str(file).replace('\\', '/'), line=line, column=column,
                           severity=severity, message=message, code=code))

    root = Path(folder).absolute()
    try:
        root = root.resolve()
        if not root.is_dir():
            raise ValueError(f'Project directory does not exist: {root}')
        entry = entry_for(root).relative_to(root).as_posix()
    except json.JSONDecodeError as error:
        issue('visipilot.json', error.msg, error.lineno, error.colno, code='manifest-json')
    except (ValueError, OSError, RuntimeError) as error:
        issue('visipilot.json' if root.is_dir() else '.', str(error))

    if root.is_dir() and root.suffix.lower() == '.vpt':
        for path in _scripts_and_images(root, issue, root / entry if entry is not None else None):
            rel = path.relative_to(root).as_posix()
            if path.suffix.lower() != '.py':
                if assets:
                    images.add(rel)
                continue
            count += 1
            try:
                with tokenize.open(path) as source:
                    text = source.read()
                # Compiling also catches errors that ast.parse accepts, e.g. a top-level return.
                compile(text, rel, 'exec', dont_inherit=True)
                if not assets:
                    continue
                tree = ast.parse(text, filename=rel)
            except (SyntaxError, ValueError, OSError, UnicodeError, RecursionError) as error:
                issue(rel, getattr(error, 'msg', str(error)), getattr(error, 'lineno', 0) or 0,
                      getattr(error, 'offset', 0) or 0, code='script-error')
                continue
            lines = text.split('\n')

            def record(value, expr):
                # Python AST columns count UTF-8 bytes. The IDE displays character columns.
                column = len(lines[expr.lineno - 1].encode('utf-8')[:expr.col_offset].decode('utf-8')) + 1
                def report(message, code, severity='error'):
                    issue(rel, message, expr.lineno, column, severity, code)
                if not value or '\x00' in value:
                    report('Empty image path or embedded NUL', 'invalid-path')
                    return
                image = Path(os.path.normpath(value.replace('\\', '/')))
                if not image.is_absolute() and (image.anchor or image.parts[:1] == ('..',)):
                    report(f'Image path escapes its search directory: {value}', 'invalid-path')
                    return
                try:
                    target = (root / image).resolve()
                    if not target.is_file():
                        report(f'Missing image: {value}', 'missing-image')
                    elif target.is_relative_to(root):
                        referenced.add(os.path.normcase(target.relative_to(root).as_posix()))
                    else:
                        report(f'Image is outside the project: {value}', 'external-image', 'warning')
                except (OSError, ValueError, RuntimeError) as error:
                    report(str(error), 'invalid-path')

            _References(record).visit(tree)

    return dict(ok=all(row['severity'] != 'error' for row in issues), entry=entry, scripts=count,
                diagnostics=issues, unused=sorted(i for i in images if os.path.normcase(i) not in referenced))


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
            print(f"{row['file']}:{row['line']}:{row['column']} {row['severity']} [{row['code']}] {row['message']}")
        for path in result['unused']:
            print(f'No static reference: {path}')
    return 0 if result['ok'] else 1


if __name__ == '__main__':
    sys.exit(main())
