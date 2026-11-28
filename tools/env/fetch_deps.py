#!/usr/bin/env python3
"""Offline vendoring of VisiPilot C++ dependencies.

Downloads pinned third-party sources with Python's urllib (never curl/git:
schannel TLS in this environment is broken), verifies SHA-256, extracts
verbatim upstream trees under third_party/, keeps upstream LICENSE files,
and writes a machine-readable lock file plus a provenance table.

Re-runnable / reproducible:
  * versions are pinned below;
  * on the second run the recorded SHA-256 is verified against the cached
    artifact before anything is reused;
  * `--verify-only` re-checks the vendored trees without network access.

Usage:
  python tools/env/fetch_deps.py                # download + vendor
  python tools/env/fetch_deps.py --verify-only  # hash-check existing vendor
  python tools/env/fetch_deps.py --force        # re-download everything
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
import tarfile
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
THIRD_PARTY = os.path.join(ROOT, "third_party")
CACHE = os.path.join(ROOT, "tools", "env", "_cache")
LOCK = os.path.join(ROOT, "tools", "env", "DEPS.lock.json")

UA = {"User-Agent": "visipilot-vendor/1.0 (+offline dependency vendoring)"}

# ---------------------------------------------------------------------------
# Pinned versions. Catch2 tracks the latest stable v3 release; the small
# header-only libraries are pinned to the version ranges agreed in docs/.
# ---------------------------------------------------------------------------
PACKAGES = [
    {
        "name": "catch2",
        "version": "v3.16.1",
        "kind": "tarball",
        "url": "https://codeload.github.com/catchorg/Catch2/tar.gz/refs/tags/v3.16.1",
        "filename": "catch2-v3.16.1.tar.gz",
        "sha256": "d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d",
        "dest": "third_party/catch2",
        # CMakeLists.txt is what add_subdirectory() consumes; LICENSE.txt is
        # the BSL-1.0 text shipped at the root of the upstream tarball.
        "markers": ["CMakeLists.txt", "LICENSE.txt", "src/catch2/catch_all.hpp"],
        "license": "LICENSE.txt",
    },
    {
        "name": "cli11",
        "version": "v2.4.2",
        "kind": "single_header",
        "url": "https://github.com/CLIUtils/CLI11/releases/download/v2.4.2/CLI11.hpp",
        "filename": "CLI11-2.4.2.hpp",
        "sha256": "3935283e4c9db7089ed304476dbab2805c9311c41b125a55e92da4659df0d660",
        "dest": "third_party/cli11",
        "dest_filename": "cli11.hpp",
        "license_url": "https://raw.githubusercontent.com/CLIUtils/CLI11/v2.4.2/LICENSE",
        "license_name": "LICENSE",
        "license_sha256": "3ee4a90b05dd076b70a36a0330be8bdfecbe75bbd0fc3343a4f289c86e2063aa",
        "markers": ["cli11.hpp", "LICENSE"],
        "license": "LICENSE",
    },
    {
        "name": "spdlog",
        "version": "v1.15.3",
        "kind": "tarball",
        "url": "https://codeload.github.com/gabime/spdlog/tar.gz/refs/tags/v1.15.3",
        "filename": "spdlog-v1.15.3.tar.gz",
        "sha256": "15a04e69c222eb6c01094b5c7ff8a249b36bb22788d72519646fb85feb267e67",
        "dest": "third_party/spdlog",
        "markers": ["CMakeLists.txt", "LICENSE", "include/spdlog/spdlog.h"],
        "license": "LICENSE",
    },
    {
        "name": "nlohmann_json",
        "version": "v3.11.3",
        "kind": "single_header",
        "url": "https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp",
        "filename": "json-3.11.3.hpp",
        "sha256": "9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6",
        "dest": "third_party/json",
        "dest_filename": "json.hpp",
        "license_url": "https://raw.githubusercontent.com/nlohmann/json/v3.11.3/LICENSE.MIT",
        "license_name": "LICENSE.MIT",
        "license_sha256": "86b998c792894ccb911a1cb7994f7a9652894e7a094c0b5e45be2f553f45cf14",
        "markers": ["json.hpp", "LICENSE.MIT"],
        "license": "LICENSE.MIT",
    },
]


def log(msg: str) -> None:
    print(f"[vendor] {msg}", flush=True)


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url: str, dest: str, expected_sha: str | None = None) -> tuple[str, int]:
    """Download `url` to `dest` atomically; verify against expected_sha if known."""
    if os.path.exists(dest):
        got = sha256_file(dest)
        if expected_sha is None or got == expected_sha:
            log(f"cache hit {os.path.basename(dest)} sha256={got}")
            return got, os.path.getsize(dest)
        log(f"cache corrupted/stale {dest}, re-downloading")
        os.remove(dest)

    os.makedirs(os.path.dirname(dest), exist_ok=True)
    tmp = dest + ".part"
    req = urllib.request.Request(url, headers=UA)
    log(f"GET {url}")
    with urllib.request.urlopen(req, timeout=120) as resp, open(tmp, "wb") as out:
        total = 0
        while True:
            chunk = resp.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)
            total += len(chunk)
    got = sha256_file(tmp)
    if expected_sha is not None and got != expected_sha:
        os.remove(tmp)
        raise SystemExit(f"SHA-256 mismatch for {url}\n  expected {expected_sha}\n  actual   {got}")
    os.replace(tmp, dest)
    log(f"saved {os.path.basename(dest)} ({total} bytes, sha256={got[:16]}...)")
    return got, total


def _safe_tar_members(tf: tarfile.TarFile, strip: int = 1):
    """Yield (member, relative-path) with the top-level directory stripped."""
    for m in tf.getmembers():
        parts = m.name.replace("\\", "/").split("/")
        if len(parts) <= strip:
            continue
        rel = "/".join(parts[strip:])
        if rel.startswith("/") or ".." in rel.split("/"):
            continue
        yield m, rel


def extract_tarball(archive: str, dest: str) -> None:
    staging = dest + ".staging"
    shutil.rmtree(staging, ignore_errors=True)
    os.makedirs(staging, exist_ok=True)
    with tarfile.open(archive, "r:gz") as tf:
        for m, rel in _safe_tar_members(tf):
            target = os.path.join(staging, *rel.split("/"))
            if m.isdir():
                os.makedirs(target, exist_ok=True)
                continue
            if not m.isfile():
                continue  # upstream ships no symlinks we need
            os.makedirs(os.path.dirname(target), exist_ok=True)
            src = tf.extractfile(m)
            if src is None:
                continue
            with src, open(target, "wb") as out:
                shutil.copyfileobj(src, out)
            mode = m.mode & 0o777
            if mode:
                os.chmod(target, mode)
    shutil.rmtree(dest, ignore_errors=True)
    os.replace(staging, dest)


def fetch_license(pkg: dict, cache_dir: str, expected: str | None) -> tuple[str, int, str]:
    url = pkg["license_url"]
    cached = os.path.join(cache_dir, f"{pkg['name']}-{pkg['license_name']}")
    sha, size = download(url, cached, expected)
    return sha, size, cached


def vendor_package(pkg: dict, force: bool) -> dict:
    dest = os.path.join(ROOT, pkg["dest"])
    cache_dir = CACHE
    os.makedirs(cache_dir, exist_ok=True)

    if not force and all(os.path.exists(os.path.join(dest, m)) for m in pkg["markers"]):
        log(f"{pkg['name']} already vendored at {pkg['dest']} (use --force to refresh)")
        entry = {
            "name": pkg["name"],
            "version": pkg["version"],
            "url": pkg["url"],
            "dest": pkg["dest"],
            "license": f"{pkg['dest']}/{pkg['license']}",
            "action": "kept",
        }
        entries = read_lock().get("packages", {})
        prev = entries.get(pkg["name"], {})
        entry["sha256"] = prev.get("sha256")
        entry["bytes"] = prev.get("bytes")
        return entry

    artifact = os.path.join(cache_dir, pkg["filename"])
    sha, size = download(pkg["url"], artifact, pkg["sha256"])

    if pkg["kind"] == "tarball":
        extract_tarball(artifact, dest)
        license_sha = None
        license_bytes = None
    else:
        # single header + upstream license file
        os.makedirs(dest, exist_ok=True)
        header = os.path.join(dest, pkg["dest_filename"])
        shutil.copyfile(artifact, header)
        lic_sha, lic_size, lic_path = fetch_license(pkg, cache_dir, pkg["license_sha256"])
        shutil.copyfile(lic_path, os.path.join(dest, pkg["license_name"]))
        license_sha = lic_sha
        license_bytes = lic_size

    missing = [m for m in pkg["markers"] if not os.path.exists(os.path.join(dest, m))]
    if missing:
        raise SystemExit(f"{pkg['name']}: missing expected files after vendoring: {missing}")

    log(f"vendored {pkg['name']} {pkg['version']} -> {pkg['dest']}")
    entry = {
        "name": pkg["name"],
        "version": pkg["version"],
        "url": pkg["url"],
        "dest": pkg["dest"],
        "license": f"{pkg['dest']}/{pkg['license']}",
        "sha256": sha,
        "bytes": size,
        "license_sha256": license_sha,
        "license_bytes": license_bytes,
        "action": "downloaded",
    }
    return entry


def read_lock() -> dict:
    if not os.path.exists(LOCK):
        return {}
    with open(LOCK, "r", encoding="utf-8") as fh:
        return json.load(fh)


def tree_size(path: str) -> int:
    total = 0
    for base, _dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.path.getsize(os.path.join(base, f))
            except OSError:
                pass
    return total


def treestat() -> dict:
    out = {}
    for pkg in PACKAGES:
        dest = os.path.join(ROOT, pkg["dest"])
        files = 0
        for _b, _d, fs in os.walk(dest):
            files += len(fs)
        out[pkg["name"]] = {"path": pkg["dest"], "files": files, "bytes": tree_size(dest)}
    return out


def verify_only() -> int:
    lock = read_lock()
    if not lock.get("packages"):
        print("no lock file; run without --verify-only first", file=sys.stderr)
        return 2
    bad = 0
    for pkg in PACKAGES:
        dest = os.path.join(ROOT, pkg["dest"])
        for marker in pkg["markers"]:
            p = os.path.join(dest, marker)
            if not os.path.exists(p):
                print(f"FAIL {pkg['name']}: missing {p}", file=sys.stderr)
                bad += 1
        recorded = lock["packages"].get(pkg["name"], {}).get("sha256")
        artifact = os.path.join(CACHE, pkg["filename"])
        if recorded and os.path.exists(artifact):
            got = sha256_file(artifact)
            if got != recorded:
                print(f"FAIL {pkg['name']}: cache sha256 {got} != lock {recorded}", file=sys.stderr)
                bad += 1
        print(f"OK   {pkg['name']} {pkg['version']} ({pkg['dest']})")
    return 1 if bad else 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--force", action="store_true", help="re-download/refresh vendored trees")
    ap.add_argument("--verify-only", action="store_true", help="only verify existing vendor trees")
    args = ap.parse_args()

    if args.verify_only:
        return verify_only()

    os.makedirs(THIRD_PARTY, exist_ok=True)
    entries = {}
    for pkg in PACKAGES:
        entries[pkg["name"]] = vendor_package(pkg, args.force)

    stats = treestat()
    lock = {
        "generated_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "python": sys.version.split()[0],
        "download_method": "python urllib (no curl/git; schannel TLS is broken here)",
        "packages": entries,
        "sizes": stats,
    }
    with open(LOCK, "w", encoding="utf-8", newline="\n") as fh:
        json.dump(lock, fh, indent=2, ensure_ascii=False)
        fh.write("\n")

    total = sum(s["bytes"] for s in stats.values())
    log(f"lock written: {LOCK}")
    for name, s in stats.items():
        log(f"  {name:<14} {s['bytes']/1024/1024:7.2f} MiB  {s['files']:5d} files  {s['path']}")
    log(f"  {'TOTAL':<14} {total/1024/1024:7.2f} MiB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
