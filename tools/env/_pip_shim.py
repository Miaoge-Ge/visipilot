#!/usr/bin/env python3
"""Run pip with a tempfile.mkdtemp that is compatible with the DSH sandbox.

Why this exists: on this machine Python 3.15 honours the POSIX mode passed to
os.mkdir() by applying a restrictive Windows DACL. tempfile.mkdtemp() creates
its directories with mode 0o700, and the sandboxed process (a restricted token,
not the directory owner) is then denied even the right to create files inside.
pip unpacks every wheel into such a directory, so a plain `pip install` fails
with "Permission denied" on *.whl.metadata.

This shim replaces tempfile.mkdtemp with an implementation that creates the
directory with mode 0o777 (writable by the sandbox token), then delegates to
pip's real entry point. Usage:

    python tools/env/_pip_shim.py install --user aqtinstall gcovr
"""

import os
import random
import string
import sys
import tempfile


def _mkdtemp(suffix: str | None = None, prefix: str | None = None, dir: str | None = None) -> str:
    base = dir if dir is not None else tempfile.gettempdir()
    prefix = "tmp" if prefix is None else prefix
    suffix = "" if suffix is None else suffix
    alphabet = string.ascii_lowercase + string.digits
    for _ in range(1000):
        name = prefix + "".join(random.choice(alphabet) for _ in range(8)) + suffix
        path = os.path.join(base, name)
        try:
            os.mkdir(path, 0o777)
            return path
        except FileExistsError:
            continue
    raise FileExistsError("could not create a unique temporary directory")


tempfile.mkdtemp = _mkdtemp

from pip._internal.cli.main import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
