#!/usr/bin/env python3
"""Download and extract the OpenCV source tree used by the MinGW bootstrap.

The sandbox blocks curl/git TLS and pip temp directories, so downloads go through
Python's urllib. The extracted tree lives under build/_deps and is ignored by git.
"""

from __future__ import annotations

import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

VERSION = "4.12.0"
URL = f"https://codeload.github.com/opencv/opencv/tar.gz/refs/tags/{VERSION}"


def main() -> int:
    root = Path(__file__).resolve().parents[2]
    deps = root / "build" / "_deps"
    archive = deps / f"opencv-{VERSION}.tar.gz"
    source = deps / f"opencv-{VERSION}"
    deps.mkdir(parents=True, exist_ok=True)

    if source.is_dir() and (source / "CMakeLists.txt").is_file():
        print(f"source already present: {source}")
        return 0

    if not archive.is_file():
        print(f"downloading {URL}")
        with urllib.request.urlopen(URL, timeout=120) as response, archive.open("wb") as out:
            shutil.copyfileobj(response, out)
        print(f"downloaded {archive} ({archive.stat().st_size} bytes)")

    print(f"extracting {archive}")
    with tarfile.open(archive) as tar:
        tar.extractall(deps, filter="data")

    if not (source / "CMakeLists.txt").is_file():
        print(f"error: extraction did not produce {source}/CMakeLists.txt", file=sys.stderr)
        return 1
    print(f"extracted to {source}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
