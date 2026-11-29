"""Tests for the ``sikuli`` import shim (``from sikuli import *``).

The shim must export the same names as :mod:`visipilot`, including ``type`` as a
callable alias for ``type_text``. Nothing is typed here: only the names are
checked, so the test never injects input into the desktop.
"""

from __future__ import annotations

import os
import sys

try:
    import visipilot  # noqa: F401
except ImportError:  # pragma: no cover - manual invocation without PYTHONPATH
    _root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    _candidate = os.path.join(_root, "build", "step13", "src", "py")
    if _candidate not in sys.path:
        sys.path.insert(0, _candidate)

_previous_exports = sorted(visipilot.__all__)
import sikuli  # noqa: E402
from sikuli import *  # noqa: E402,F401,F403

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


def check_type_alias() -> None:
    assert callable(type), "type must be callable"
    assert type is type_text, "type must be type_text"
    assert callable(sikuli.type), "sikuli.type must be callable"


def check_shared_surface() -> None:
    for name in ("Screen", "Region", "Pattern", "Match", "Key", "Settings", "ImagePath"):
        assert hasattr(sikuli, name), name
    assert sikuli.Key.CTRL == "CTRL"
    assert callable(sikuli.find)
    assert callable(sikuli.click)
    assert callable(sikuli.exists)
    assert callable(sikuli.wait)


def check_version() -> None:
    assert sikuli.__version__ == visipilot.version(), sikuli.__version__
    assert sikuli.__version__.count(".") == 2, sikuli.__version__


def check_all_names_exist() -> None:
    missing = [name for name in sikuli.__all__ if not hasattr(sikuli, name)]
    assert not missing, missing


def check_visipilot_surface_preserved() -> None:
    assert sorted(visipilot.__all__) == _previous_exports


def main() -> int:
    check("visipilot_surface_preserved", check_visipilot_surface_preserved)
    check("type_alias", check_type_alias)
    check("shared_surface", check_shared_surface)
    check("version", check_version)
    check("all_names_exist", check_all_names_exist)
    failed = [name for name, passed in RESULTS if not passed]
    print(f"{len(RESULTS) - len(failed)}/{len(RESULTS)} checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
