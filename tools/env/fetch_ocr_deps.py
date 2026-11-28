#!/usr/bin/env python3
"""Download and extract the OCR sources/models used by the MinGW bootstrap.

Shell HTTPS is unreliable here (schannel), so all downloads go through Python's
urllib, mirroring tools/env/fetch_opencv.py. Everything lands under build/_deps.

Usage:
    python tools/env/fetch_ocr_deps.py [--only leptonica,tesseract,tessdata]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path

LEPTONICA_VERSION = "1.87.0"
LEPTONICA_URL = (
    "https://codeload.github.com/DanBloomberg/leptonica/tar.gz/refs/tags/"
    f"{LEPTONICA_VERSION}"
)
LEPTONICA_FALLBACK_URL = (
    "https://codeload.github.com/leptonica-org/leptonica/tar.gz/refs/tags/"
    f"{LEPTONICA_VERSION}"
)

TESSERACT_VERSION = "5.5.0"
TESSERACT_URL = (
    "https://codeload.github.com/tesseract-ocr/tesseract/tar.gz/refs/tags/"
    f"{TESSERACT_VERSION}"
)

TESSDATA_MODELS = ("eng", "chi_sim", "fra", "spa", "hin")
TESSDATA_URL = (
    "https://raw.githubusercontent.com/tesseract-ocr/tessdata_fast/main/{name}.traineddata"
)

USER_AGENT = "visipilot-ocr-bootstrap/1.0"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def download(url: str, target: Path, retries: int = 3) -> None:
    """Download url to target atomically; skip if already present and non-empty."""
    if target.is_file() and target.stat().st_size > 0:
        print(f"cached {target.name} ({target.stat().st_size} bytes)")
        return

    partial = target.with_name(target.name + ".part")
    last_error: Exception | None = None
    for attempt in range(1, retries + 1):
        try:
            print(f"downloading {url} (attempt {attempt})")
            request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(request, timeout=180) as response:
                with partial.open("wb") as out:
                    shutil.copyfileobj(response, out)
            partial.replace(target)
            print(f"downloaded {target} ({target.stat().st_size} bytes)")
            return
        except Exception as exc:  # noqa: BLE001 - report and retry any transport error
            last_error = exc
            print(f"  failed: {type(exc).__name__}: {exc}", file=sys.stderr)
            partial.unlink(missing_ok=True)
    raise RuntimeError(f"could not download {url}: {last_error}")


# Leptonica 1.87.0's src/CMakeLists.txt forces the MINGW suffix
# "-<version>.dll" onto the target even for static builds. The result is a valid
# ar archive named *.dll, which confuses manual linking and packaging. Upstream
# fixed this for later releases; restrict the suffix to shared builds here.
LEPTONICA_SUFFIX_OLD = """if(MINGW)
  set_target_properties(
    leptonica PROPERTIES SUFFIX
                         "-${PROJECT_VERSION}${CMAKE_SHARED_LIBRARY_SUFFIX}")
endif(MINGW)
"""

LEPTONICA_SUFFIX_NEW = """if(MINGW AND BUILD_SHARED_LIBS)
  set_target_properties(
    leptonica PROPERTIES SUFFIX
                         "-${PROJECT_VERSION}${CMAKE_SHARED_LIBRARY_SUFFIX}")
endif(MINGW AND BUILD_SHARED_LIBS)
"""


def patch_leptonica_mingw_static(source: Path) -> None:
    """Make the MinGW library suffix apply to shared builds only."""
    target = source / "src" / "CMakeLists.txt"
    text = target.read_text(encoding="utf-8")
    if LEPTONICA_SUFFIX_NEW in text:
        print("leptonica MinGW static-suffix patch already applied")
        return
    if LEPTONICA_SUFFIX_OLD not in text:
        raise RuntimeError(f"unexpected leptonica src/CMakeLists.txt; cannot patch {target}")
    target.write_text(text.replace(LEPTONICA_SUFFIX_OLD, LEPTONICA_SUFFIX_NEW), encoding="utf-8")
    print("patched leptonica MinGW suffix (static builds keep a .a name)")


def extract(archive: Path, deps: Path, expected_dir: Path) -> None:
    if expected_dir.is_dir() and (expected_dir / "CMakeLists.txt").is_file():
        print(f"source already present: {expected_dir}")
        return
    print(f"extracting {archive}")
    with tarfile.open(archive) as tar:
        tar.extractall(deps, filter="data")
    if not (expected_dir / "CMakeLists.txt").is_file():
        raise RuntimeError(f"extraction did not produce {expected_dir}/CMakeLists.txt")
    print(f"extracted to {expected_dir}")


def fetch_leptonica(deps: Path) -> dict:
    archive = deps / f"leptonica-{LEPTONICA_VERSION}.tar.gz"
    source = deps / f"leptonica-{LEPTONICA_VERSION}"
    if source.is_dir() and (source / "CMakeLists.txt").is_file():
        print(f"source already present: {source}")
    else:
        try:
            download(LEPTONICA_URL, archive)
        except RuntimeError as exc:
            print(f"{exc}\ntrying leptonica-org mirror", file=sys.stderr)
            download(LEPTONICA_FALLBACK_URL, archive)
        extract(archive, deps, source)
    patch_leptonica_mingw_static(source)
    return {
        "name": "leptonica",
        "version": LEPTONICA_VERSION,
        "url": LEPTONICA_URL,
        "archive": str(archive),
        "archive_sha256": sha256(archive),
    }


def fetch_tesseract(deps: Path) -> dict:
    archive = deps / f"tesseract-{TESSERACT_VERSION}.tar.gz"
    source = deps / f"tesseract-{TESSERACT_VERSION}"
    if source.is_dir() and (source / "CMakeLists.txt").is_file():
        print(f"source already present: {source}")
    else:
        download(TESSERACT_URL, archive)
        extract(archive, deps, source)
    return {
        "name": "tesseract",
        "version": TESSERACT_VERSION,
        "url": TESSERACT_URL,
        "archive": str(archive),
        "archive_sha256": sha256(archive),
    }


def fetch_tessdata(deps: Path) -> list[dict]:
    tessdata = deps / "tessdata"
    tessdata.mkdir(parents=True, exist_ok=True)
    models = []
    for name in TESSDATA_MODELS:
        target = tessdata / f"{name}.traineddata"
        download(TESSDATA_URL.format(name=name), target)
        models.append(
            {
                "name": f"{name}.traineddata",
                "url": TESSDATA_URL.format(name=name),
                "bytes": target.stat().st_size,
                "sha256": sha256(target),
            }
        )
    return models


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--only",
        default="leptonica,tesseract,tessdata",
        help="comma separated subset of leptonica,tesseract,tessdata",
    )
    args = parser.parse_args()
    wanted = {item.strip() for item in args.only.split(",") if item.strip()}

    root = Path(__file__).resolve().parents[2]
    deps = root / "build" / "_deps"
    deps.mkdir(parents=True, exist_ok=True)

    record: dict = {"sources": [], "models": []}
    if "leptonica" in wanted:
        record["sources"].append(fetch_leptonica(deps))
    if "tesseract" in wanted:
        record["sources"].append(fetch_tesseract(deps))
    if "tessdata" in wanted:
        record["models"] = fetch_tessdata(deps)

    record_path = deps / "ocr-fetch.json"
    if record_path.is_file():
        try:
            previous = json.loads(record_path.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            previous = {"sources": [], "models": []}
        known = {(item["name"], item["version"]) for item in record["sources"]}
        record["sources"] = record["sources"] + [
            item
            for item in previous.get("sources", [])
            if (item["name"], item["version"]) not in known
        ]
        models = {item["name"]: item for item in record["models"]}
        for item in previous.get("models", []):
            models.setdefault(item["name"], item)
        record["models"] = list(models.values())
    record_path.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {record_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
