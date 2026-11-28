"""Report the real download size of the Qt archives aqt fetched for 6.8.3/mingw.

aqt does not log byte counts, and Qt's Updates.xml only publishes a per-package
total (the win64_mingw package bundles eight archives, of which we installed
three). This script rebuilds the exact archive URLs aqt used -- the layout is

    <repo>/<os_target_folder>/<package name>/<Version><archive filename>

-- and reads each size from a one-byte Range request (Content-Range), falling
back to Content-Length. Read-only; no writes.

Usage:
    python tools/env/qt_archive_sizes.py
"""

import sys
import xml.etree.ElementTree as ET

import requests

REPO = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop"

# (label, os_target_folder, package name, archives to measure)
TARGETS = (
    (
        "Qt 6.8.3 win64_mingw",
        "qt6_683/qt6_683",
        "qt.qt6.683.win64_mingw",
        (
            "qtbase-Windows-Windows_10_22H2-Mingw-Windows-Windows_10_22H2-X86_64.7z",
            "qtsvg-Windows-Windows_10_22H2-Mingw-Windows-Windows_10_22H2-X86_64.7z",
            "qttools-Windows-Windows_10_22H2-Mingw-Windows-Windows_10_22H2-X86_64.7z",
        ),
    ),
    (
        "tools win64_mingw1310",
        "tools_mingw1310",
        "qt.tools.win64_mingw1310",
        None,  # discover from the metadata
    ),
)


def fetch_versions(os_target_folder: str, package_name: str) -> str:
    url = f"{REPO}/{os_target_folder}/Updates.xml"
    root = ET.fromstring(requests.get(url, timeout=90).content)
    for pkg in root.iter("PackageUpdate"):
        if pkg.findtext("Name") == package_name:
            return pkg.findtext("Version") or ""
    raise SystemExit(f"package {package_name} not found in {url}")


def fetch_archives(os_target_folder: str, package_name: str) -> list[str]:
    url = f"{REPO}/{os_target_folder}/Updates.xml"
    root = ET.fromstring(requests.get(url, timeout=90).content)
    for pkg in root.iter("PackageUpdate"):
        if pkg.findtext("Name") == package_name:
            raw = (pkg.findtext("DownloadableArchives") or "").replace(" ", "")
            return [a for a in raw.split(",") if a]
    raise SystemExit(f"package {package_name} not found in {url}")


def remote_size(url: str) -> int:
    with requests.get(url, headers={"Range": "bytes=0-0"}, timeout=90, stream=True) as resp:
        if resp.status_code not in (200, 206):
            raise SystemExit(f"HTTP {resp.status_code} for {url}")
        content_range = resp.headers.get("Content-Range", "")
        if "/" in content_range:
            return int(content_range.rsplit("/", 1)[1])
        return int(resp.headers["Content-Length"])


def main() -> int:
    grand = 0
    for label, folder, package, archives in TARGETS:
        version = fetch_versions(folder, package)
        names = archives if archives is not None else tuple(fetch_archives(folder, package))
        print(f"[{label}]  package={package}  version={version}")
        subtotal = 0
        for name in names:
            url = f"{REPO}/{folder}/{package}/{version}{name}"
            size = remote_size(url)
            subtotal += size
            print(f"  {size / 1024 / 1024:8.1f} MB  {name}")
        print(f"  {'-' * 46}\n  {subtotal / 1024 / 1024:8.1f} MB  subtotal\n")
        grand += subtotal
    print(f"GRAND TOTAL {grand / 1024 / 1024:.1f} MB ({grand:,d} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
