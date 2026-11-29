"""VisiPilot: SikuliX-compatible screen automation for Python 3.

The compiled part lives in the ``_visipilot`` extension (``_visipilot.pyd`` next to this
package). This module re-exports the public API explicitly so ``from visipilot
import *`` gives scripts the same surface as ``from sikuli import *``.

Typical script::

    from visipilot import *

    initialize()
    click("file_menu.png")
    type("report_today.csv")          # type is an alias for type_text
    assert exists("export_complete.png", 10)

``type`` deliberately shadows the Python builtin (compatibility §4.4); use
``builtins.type`` when the builtin is needed, or call ``visipilot.type_text``.
"""

from __future__ import annotations

import time as _time

from _visipilot import (
    Color,
    FindFailed,
    ImagePath,
    Key,
    KeyModifier,
    Location,
    Match,
    NotInitialized,
    Offset,
    Pattern,
    Region,
    Screen,
    Settings,
    capture,
    click,
    click_at,
    double_click,
    exists,
    find,
    find_all,
    find_in_image,
    hover,
    initialize,
    middle_click,
    paste,
    right_click,
    shutdown,
    type_text,
    version,
    wait,
    wait_vanish,
)

__version__ = version()

# ---------------------------------------------------------------------------
# SikuliX spelling aliases (compatibility §4.3)
# ---------------------------------------------------------------------------

#: ``type`` is an alias for :func:`type_text`; it shadows the builtin on
#: ``from visipilot import *`` exactly like SikuliX does.
type = type_text
typeText = type_text
doubleClick = double_click
rightClick = right_click
middleClick = middle_click
clickAt = click_at
waitVanish = wait_vanish
findAll = find_all
sleep = _time.sleep

__all__ = [
    # exceptions
    "FindFailed",
    "NotInitialized",
    # classes
    "Color",
    "ImagePath",
    "Key",
    "KeyModifier",
    "Location",
    "Match",
    "Offset",
    "Pattern",
    "Region",
    "Screen",
    "Settings",
    # lifecycle / pure helpers
    "capture",
    "find_in_image",
    "initialize",
    "shutdown",
    "version",
    # screen actions (snake_case)
    "click",
    "click_at",
    "double_click",
    "exists",
    "find",
    "find_all",
    "hover",
    "middle_click",
    "paste",
    "right_click",
    "type_text",
    "wait",
    "wait_vanish",
    # SikuliX spelling
    "doubleClick",
    "findAll",
    "middleClick",
    "clickAt",
    "rightClick",
    "sleep",
    "type",
    "typeText",
    "waitVanish",
    "__version__",
]
