#!/usr/bin/env python3
"""Probe Qt's online repository metadata for MinGW availability (no Qt download).

Uses only Python urllib (curl/git TLS is broken in this environment) and parses
the same Updates.xml files that aqtinstall consumes. For every requested Qt
version it prints:
  * the win64_mingw package display name (the GCC version Qt was built with),
  * the toolchain dependency package (qt.tools.win64_mingwNNNN),
  * the bundled MinGW runtime archive name (msvcrt vs ucrt, SEH, posix),
  * compressed/uncompressed download sizes when available.

Usage: python tools/env/probe_qt.py [--json]
"""

from __future__ import annotations

import json
import re
import sys
import urllib.request

UA = {"User-Agent": "visipilot-qt-probe/1.0"}
BASE = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop"

# version -> repository directory. 6.8-6.10 use a nested <repo>/<repo>/ layout;
# 6.11+ use <repo>/<repo>_mingw/ and publish separate per-arch metadata dirs.
VERSIONS = {
    "6.5.3": "qt6_653",
    "6.7.3": "qt6_673",
    "6.8.3": "qt6_683",
    "6.9.3": "qt6_693",
    "6.10.3": "qt6_6103",
    "6.11.3": "qt6_6113",
    "6.12.1": "qt6_6121",
}


def fetch(url: str) -> str:
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=60) as resp:
        return resp.read().decode("utf-8", "replace")


def find_package(xml: str, name: str) -> str | None:
    m = re.search(rf"<Name>{re.escape(name)}</Name>.*?</PackageUpdate>", xml, re.S)
    return m.group(0) if m else None


def tag(block: str, name: str) -> str | None:
    m = re.search(rf"<{name}>(.*?)</{name}>", block, re.S)
    return m.group(1) if m else None


def probe_version(version: str, repo: str) -> dict:
    xml = None
    for path in (f"{repo}/{repo}_mingw", f"{repo}/{repo}", repo):
        try:
            xml = fetch(f"{BASE}/{path}/Updates.xml")
            break
        except Exception:
            continue
    if xml is None:
        return {"version": version, "error": "metadata not found"}

    archs = sorted(
        set(re.findall(r"<Name>qt\.qt6\.\d+\.([A-Za-z0-9_]+)</Name>", xml))
    )
    pkg = find_package(xml, f"qt.qt6.{version.replace('.', '')}.win64_mingw")
    if pkg is None:
        return {"version": version, "archs": archs, "error": "win64_mingw package missing"}

    archives = (tag(pkg, "DownloadableArchives") or "").split(",")
    runtime = [a.strip() for a in archives if "runtime" in a]
    update_file = re.search(r'<UpdateFile CompressedSize="(\d+)"[^>]*UncompressedSize="(\d+)"', pkg)
    return {
        "version": version,
        "repo": repo,
        "display_name": tag(pkg, "DisplayName"),
        "package": tag(pkg, "Version"),
        "release_date": tag(pkg, "ReleaseDate"),
        "dependencies": tag(pkg, "Dependencies"),
        "mingw_runtime": runtime,
        "compressed_bytes": int(update_file.group(1)) if update_file else None,
        "uncompressed_bytes": int(update_file.group(2)) if update_file else None,
        "archs": [a for a in archs if "mingw" in a or "msvc" in a],
    }


def probe_tool(tool: str) -> dict:
    try:
        xml = fetch(f"{BASE}/{tool}/Updates.xml")
    except Exception as exc:  # noqa: BLE001
        return {"tool": tool, "error": str(exc)}
    names = sorted(
        set(re.findall(r"<Name>(qt\.tools\.[A-Za-z0-9_]*mingw[A-Za-z0-9_]*)</Name>", xml))
    )
    out = {"tool": tool, "packages": names}
    pkg = find_package(xml, names[0]) if names else None
    if pkg:
        update_file = re.search(r'<UpdateFile CompressedSize="(\d+)"[^>]*UncompressedSize="(\d+)"', pkg)
        if update_file:
            out["compressed_bytes"] = int(update_file.group(1))
            out["uncompressed_bytes"] = int(update_file.group(2))
        out["display_name"] = tag(pkg, "DisplayName")
    return out


def main() -> int:
    results = [probe_version(v, r) for v, r in VERSIONS.items()]
    tools = [probe_tool(t) for t in ("tools_mingw1310", "tools_mingw1510")]
    payload = {"qt": results, "tools": tools}

    if "--json" in sys.argv:
        print(json.dumps(payload, indent=2, ensure_ascii=False))
        return 0

    for r in results:
        print(f"Qt {r['version']}:")
        if "error" in r:
            print(f"  ERROR: {r['error']}  archs={r.get('archs')}")
            continue
        print(f"  display_name : {r['display_name']}")
        print(f"  package      : {r['package']}  ({r['release_date']})")
        print(f"  dependencies : {r['dependencies']}")
        print(f"  mingw runtime: {r['mingw_runtime']}")
        if r["uncompressed_bytes"]:
            print(
                f"  size         : {r['compressed_bytes']/1e6:.0f} MB compressed / "
                f"{r['uncompressed_bytes']/1e6:.0f} MB unpacked"
            )
        print(f"  mingw archs  : {[a for a in r['archs'] if 'mingw' in a]}")
    for t in tools:
        print(f"Tool {t['tool']}: {t.get('packages') or t.get('error')}")
        if t.get("uncompressed_bytes"):
            print(
                f"  {t.get('display_name')} : {t['compressed_bytes']/1e6:.0f} MB compressed / "
                f"{t['uncompressed_bytes']/1e6:.0f} MB unpacked"
            )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
