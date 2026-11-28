"""SikuliX import shim.

Existing Jython scripts start with ``from sikuli import *``. With ``sikuli.py``
on ``PYTHONPATH`` (it is copied next to ``_visipilot.pyd``) that line keeps working
and provides the same names as :mod:`visipilot`, including the ``type`` alias.
"""

from __future__ import annotations

import visipilot as sikuli  # noqa: F401  (kept as a compatibility alias)
from visipilot import *  # noqa: F401,F403
from visipilot import __version__, type_text  # noqa: F401

# Overwrite the builtin inside this module so ``from sikuli import *`` exports
# the SikuliX spelling (compatibility §4.4).
type = type_text

__all__ = list(getattr(sikuli, "__all__", ()))
if "type" not in __all__:
    __all__.append("type")
