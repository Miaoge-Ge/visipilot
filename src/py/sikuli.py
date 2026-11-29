"""Compatibility import shim.

Scripts that start with ``from sikuli import *`` get the camelCase surface
(``type``/``typeText``, ``doubleClick``, ``rightClick``, ``findAll``, ...)
regardless of the process-wide ``VISIPILOT_API`` setting.
"""

from __future__ import annotations

import visipilot as sikuli
from _visipilot import type_text

# The shim always presents the compatibility spelling.
sikuli.configure_api("compat")
from visipilot import *  # noqa: F401,F403

__all__ = list(getattr(sikuli, "__all__", ()))
if "type_text" not in __all__:
    __all__.append("type_text")
