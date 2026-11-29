"""VisiPilot: native visual automation for Python 3.

The compiled part lives in the ``_visipilot`` extension (``_visipilot.pyd`` next
to this package). Two naming surfaces are available:

``native``
    snake_case only: ``click``, ``double_click``, ``right_click``,
    ``middle_click``, ``click_at``, ``type_text``, ``find_all``,
    ``wait_vanish``. The builtin ``type`` is **not** shadowed.

``compat``
    camelCase aliases: ``type``/``typeText``, ``doubleClick``, ``rightClick``,
    ``middleClick``, ``clickAt``, ``findAll``, ``waitVanish``.

``both`` (default)
    union of both, including ``type`` (which shadows the builtin; use
    ``builtins.type`` when needed).

Select with the ``VISIPILOT_API`` environment variable or call
``visipilot.configure_api("native"|"compat"|"both")`` before
``from visipilot import *``. The IDE also exposes this as a preference.
"""

from __future__ import annotations

import os
import sys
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
    drag_drop,
    exists,
    find,
    find_all,
    find_in_image,
    get_threads,
    hotkey,
    hover,
    initialize,
    key,
    middle_click,
    mouse_down,
    mouse_up,
    move_to,
    paste,
    right_click,
    scroll,
    scroll_at,
    set_threads,
    shutdown,
    type_text,
    version,
    wait,
    wait_vanish,
)

from .script_api import Key, WHEEL, exist, exists, getAutoWaitTimeout, setAutoWaitTimeout, typeInput, wait, waitVanish, wheel

__version__ = version()
sleep = _time.sleep

# ---------------------------------------------------------------------------
# Naming surfaces
# ---------------------------------------------------------------------------

_COMMON = [
    "WHEEL",
    "wheel",
    "exist",
    "FindFailed",
    "NotInitialized",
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
    "capture",
    "click",
    "drag_drop",
    "exists",
    "find",
    "find_in_image",
    "get_threads",
    "hotkey",
    "hover",
    "initialize",
    "key",
    "mouse_down",
    "mouse_up",
    "move_to",
    "paste",
    "scroll",
    "scroll_at",
    "set_threads",
    "shutdown",
    "sleep",
    "version",
    "wait",
    "configure_api",
    "__version__",
]

_NATIVE_ONLY = [
    "click_at",
    "double_click",
    "find_all",
    "middle_click",
    "right_click",
    "type_text",
    "wait_vanish",
]

_COMPAT_ONLY = [
    "setAutoWaitTimeout",
    "getAutoWaitTimeout",
    "hower",
    "findInImage",
    "clickAt",
    "doubleClick",
    "dragDrop",
    "findAll",
    "middleClick",
    "mouseDown",
    "mouseUp",
    "moveTo",
    "rightClick",
    "scrollAt",
    "type",
    "typeText",
    "waitVanish",
]

_NATIVE_NAMES = set(_COMMON) | set(_NATIVE_ONLY)
_COMPAT_NAMES = set(_COMMON) | set(_COMPAT_ONLY)

# Keep the real objects so configure_api() can switch back and forth.
_NATIVE_VALUES = {name: globals()[name] for name in _NATIVE_ONLY}
_COMPAT_VALUES = {
    "setAutoWaitTimeout": setAutoWaitTimeout,
    "getAutoWaitTimeout": getAutoWaitTimeout,
    "hower": hover,
    "findInImage": find_in_image,
    "clickAt": click_at,
    "doubleClick": double_click,
    "dragDrop": drag_drop,
    "findAll": find_all,
    "middleClick": middle_click,
    "mouseDown": mouse_down,
    "mouseUp": mouse_up,
    "moveTo": move_to,
    "rightClick": right_click,
    "scrollAt": scroll_at,
    "type": typeInput,
    "typeText": type_text,
    "waitVanish": waitVanish,
}


def _normalize_style(value: str) -> str:
    style = (value or "").strip().lower().replace("_", "-")
    if style in {"native", "snake", "snake-case"}:
        return "native"
    if style in {"compat", "sikuli", "camel", "camel-case"}:
        return "compat"
    if style in {"both", "all", "combined"}:
        return "both"
    print(
        f"visipilot: unknown VISIPILOT_API value {value!r}; using 'both'",
        file=sys.stderr,
    )
    return "both"


def configure_api(style: str) -> str:
    """Select the exported naming surface: native, compat or both.

    Star imports that already happened are not retroactively changed; call this
    before ``from visipilot import *`` (or use ``VISIPILOT_API``). Returns the
    normalized style.
    """
    global _API_STYLE, __all__
    normalized = _normalize_style(style)
    _API_STYLE = normalized

    # Remove everything that belongs to a surface which is not selected.
    for name in _NATIVE_ONLY:
        if normalized == "compat":
            globals().pop(name, None)
        else:
            globals()[name] = _NATIVE_VALUES[name]
    for name in _COMPAT_ONLY:
        if normalized == "native":
            globals().pop(name, None)
        else:
            globals()[name] = _COMPAT_VALUES[name]

    if normalized == "native":
        names = _NATIVE_NAMES
    elif normalized == "compat":
        names = _COMPAT_NAMES
    else:
        names = _NATIVE_NAMES | _COMPAT_NAMES
    __all__ = [name for name in names if name in globals()]
    return normalized


_API_STYLE = _normalize_style(os.environ.get("VISIPILOT_API", "both"))
configure_api(_API_STYLE)
