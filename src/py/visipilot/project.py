"""Native project entry and resource directory rules."""
import json
from pathlib import Path


def entry_for(folder: Path) -> Path:
    root = folder.resolve()
    if root.suffix.lower() != '.vpt':
        raise ValueError(f'Expected a .vpt project directory: {root}')
    manifest = root / 'visipilot.json'
    if manifest.exists() or manifest.is_symlink():
        if not manifest.resolve().is_relative_to(root):
            raise ValueError('visipilot.json points outside the project')
        data = json.loads(manifest.read_text(encoding='utf-8-sig'))
        value = data.get('entry') if isinstance(data, dict) else None
        if not isinstance(value, str) or not value.strip():
            raise ValueError('visipilot.json requires a nonempty entry')
        rel = Path(value)
        if rel.anchor or '..' in rel.parts or rel.suffix.lower() != '.py':
            raise ValueError(f'Invalid relative Python entry: {value}')
        choices = [root / rel]
    else:
        choices = [root / (root.stem + '.py'), root / 'main.py']
    for candidate in choices:
        if not candidate.resolve().is_relative_to(root):
            raise ValueError(f'Entry points outside the project: {candidate}')
        if candidate.is_file():
            return candidate
    raise ValueError('Missing entry: ' + ' or '.join(str(item) for item in choices))


def resource_root(script: Path) -> Path:
    return next((parent for parent in script.parents if parent.suffix.lower() == '.vpt'), script.parent)
