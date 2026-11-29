"""Script-facing input and waiting operations, using seconds for all timeouts."""
from enum import IntEnum
import math
from numbers import Real
import time

import _visipilot as _engine


class _KeyStroke(str):
    """A key name that keeps its identity when combined with another key."""

    def __add__(self, other):
        if not isinstance(other, str):
            return NotImplemented
        separator = '' if self.endswith('+') or other.startswith('+') else '+'
        return _KeyStroke(str(self) + separator + other)


class Key:
    """Named keys. For example, type(Key.WIN + 'D') presses Win+D."""


for _name in dir(_engine.Key):
    if _name.isupper():
        setattr(Key, _name, _KeyStroke(getattr(_engine.Key, _name)))


class WHEEL(IntEnum):
    UP = 1
    DOWN = -1


def _seconds(value):
    if isinstance(value, bool) or not isinstance(value, Real):
        raise TypeError('timeout must be a number of seconds')
    seconds = float(value)
    if not math.isfinite(seconds) or seconds < 0:
        raise ValueError('timeout must be finite and nonnegative')
    return seconds


def setAutoWaitTimeout(time_out):
    """Set the default image lookup timeout for the current runtime, in seconds."""
    _engine.Settings.AutoWaitTimeout = _seconds(time_out)


def getAutoWaitTimeout():
    return _engine.Settings.AutoWaitTimeout


def typeInput(value):
    if isinstance(value, _KeyStroke):
        return _engine.key(*value.split('+'))
    return _engine.type_text(value)


def wheel(direction, steps=1):
    if not isinstance(direction, WHEEL):
        raise ValueError('direction must be WHEEL.UP or WHEEL.DOWN')
    if isinstance(steps, bool) or not isinstance(steps, int) or steps < 0:
        raise ValueError('steps must be a nonnegative integer')
    if steps:
        _engine._wheel(int(direction) * steps)


def wait(image, timeout=None, algorithm=''):
    """wait(seconds) sleeps. wait(image, timeout) returns a Match or raises FindFailed."""
    if isinstance(image, Real):
        if timeout is not None or algorithm:
            raise TypeError('wait(seconds) accepts only the delay')
        return time.sleep(_seconds(image))
    return _engine.wait(image, getAutoWaitTimeout() if timeout is None else _seconds(timeout), algorithm)


def exists(image, timeout=None, algorithm=''):
    """Return whether a template is visible within the given or global timeout."""
    return _engine.exists(image, getAutoWaitTimeout() if timeout is None else _seconds(timeout), algorithm)


def exist(image, timeout=None, algorithm=''):
    """Require a match. Return the Match, or raise FindFailed when missing."""
    return _engine.wait(image, getAutoWaitTimeout() if timeout is None else _seconds(timeout), algorithm)


def waitVanish(image, timeout=None, algorithm=''):
    return _engine.wait_vanish(image, getAutoWaitTimeout() if timeout is None else _seconds(timeout), algorithm)
