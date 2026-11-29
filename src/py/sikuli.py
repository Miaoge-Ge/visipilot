"""Compatibility import shim.

Scripts that start with ``from sikuli import *`` get the camelCase surface
(``type``/``typeText``, ``doubleClick``, ``rightClick``, ``findAll``, ...)
regardless of the process-wide ``VISIPILOT_API`` setting.
"""

from __future__ import annotations

import visipilot as sikuli
from visipilot.script_api import typeInput as type_text

# Build the shim from the preserved aliases, independently of the naming
# surface chosen by a host application importing visipilot in this process.
__all__ = sorted(sikuli._COMPAT_NAMES | {"type_text"})
for _name in sikuli._COMMON:
    globals()[_name] = getattr(sikuli, _name)
globals().update(sikuli._COMPAT_VALUES)
