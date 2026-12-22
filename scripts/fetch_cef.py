#!/usr/bin/env python3
"""Fetch the pinned CEF (Chromium Embedded Framework) binary distribution under build/deps/cef/.

Dependency managed:
- CEF minimal Windows x64 distribution (BSD-3-Clause): downloaded from the official CDN and
  unpacked into a version-independent layout so build scripts never embed a CEF version:
    build/deps/cef/sdk/include/        C++ and C API headers
    build/deps/cef/sdk/libcef_dll/     sources of the libcef_dll_wrapper static library
    build/deps/cef/sdk/Release/        libcef.dll and its import library libcef.lib
    build/deps/cef/sdk/Resources/      locales, ICU data, and resource packs

Environment overrides:
- CASTOR_CEF_ARCHIVE: path to an already downloaded distribution archive. Skips the network
  entirely, which serves offline machines and CI caches.
- CASTOR_CEF_MIRROR_URL: base URL that mirrors the official CDN layout; the pinned archive
  filename is appended.

Uses Python 3 standard library only and exits immediately when cached artifacts match the
pinned version recorded in build/deps/cef/.stamp.json.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DEPS_ROOT = REPO_ROOT / "build" / "deps"
CEF_ROOT = DEPS_ROOT / "cef"
SDK_DIR = CEF_ROOT / "sdk"
DOWNLOADS_DIR = CEF_ROOT / "downloads"
STAMP_FILE = CEF_ROOT / ".stamp.json"

CEF_BASE_URL = "https://cef-builds.spotifycdn.com"
CEF_CHANNEL = "stable"

# Official sha1 digests come from https://cef-builds.spotifycdn.com/index.json; the sha256 and
# byte size below are pinned from the verified download of that artifact.
CEF_ARTIFACTS: dict[tuple[str, str], dict[str, str | int]] = {
    ("win32", "x86_64"): {
        "cef_version": "158.0.7+g8900448+chromium-158.0.8127.108",
        "chromium_version": "158.0.8127.108",
        "archive": "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_windows64_minimal.tar.bz2",
        "sha1": "2b5634cb982bdac9463a161e009240fcb2601726",
        "sha256": "023833365c59078555fc083642083dfdd047213bc91f2fbf54074089bfc3e9af",
        "size": 181219954,
    },
}

MAX_DOWNLOAD_ATTEMPTS = 30
USER_AGENT = "Castor-CefFetcher/1.0"


def host_platform() -> str:
    if sys.platform == "win32":
        return "win32"
    if sys.platform == "darwin":
        return "darwin"
    return "linux"


def host_arch() -> str:
    machine = platform.machine().lower()
    if machine in ("amd64", "x86_64", "x64"):
        return "x86_64"
    if machine in ("arm64", "aarch64"):
        return "aarch64"
    return machine


def pinned_artifact() -> dict[str, str | int]:
    key = (host_platform(), host_arch())
    if key not in CEF_ARTIFACTS:
        supported = ", ".join(f"{p}/{a}" for p, a in CEF_ARTIFACTS)
        raise RuntimeError(
            f"No pinned CEF distribution for {key[0]}/{key[1]}; pinned targets are: {supported}"
        )
    return CEF_ARTIFACTS[key]


def archive_url() -> str:
    base = os.environ.get("CASTOR_CEF_MIRROR_URL", "").strip() or CEF_BASE_URL
    return f"{base.rstrip('/')}/{pinned_artifact()['archive']}"


def expected_stamp() -> dict[str, str]:
    artifact = pinned_artifact()
    return {
        "cef_version": str(artifact["cef_version"]),
        "chromium_version": str(artifact["chromium_version"]),
        "channel": CEF_CHANNEL,
        "platform": host_platform(),
        "arch": host_arch(),
    }


def outputs_ready() -> bool:
    required = (
        SDK_DIR / "include" / "cef_app.h",
        SDK_DIR / "libcef_dll" / "wrapper" / "libcef_dll_wrapper.cc",
        SDK_DIR / "Release" / "libcef.lib",
        SDK_DIR / "Release" / "libcef.dll",
        SDK_DIR / "Resources" / "icudtl.dat",
    )
    return all(path.is_file() for path in required)


def is_cached() -> bool:
    if not STAMP_FILE.is_file() or not outputs_ready():
        return False
    try:
        current = json.loads(STAMP_FILE.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return False
    return current == expected_stamp()


def _digest(path: Path, algo: str) -> str:
    hasher = hashlib.new(algo)
    with path.open("rb") as f:
        while True:
            buf = f.read(1024 * 256)
            if not buf:
                break
            hasher.update(buf)
    return hasher.hexdigest().lower()


def _verify_archive(path: Path) -> None:
    artifact = pinned_artifact()
    actual_size = path.stat().st_size
    if actual_size != artifact["size"]:
        raise RuntimeError(
            f"{path.name} is {actual_size} bytes, expected {artifact['size']}"
        )
    actual_sha1 = _digest(path, "sha1")
    if actual_sha1 != str(artifact["sha1"]):
        raise RuntimeError(f"SHA-1 mismatch for {path.name}: got {actual_sha1}")
    actual_sha256 = _digest(path, "sha256")
    if actual_sha256 != str(artifact["sha256"]):
        raise RuntimeError(f"SHA-256 mismatch for {path.name}: got {actual_sha256}")


def _download_with_curl(url: str, tmp: Path) -> int:
    """Resumes into tmp through curl; returns the curl exit code (0 on success)."""
    curl_bin = shutil.which("curl") or shutil.which("curl.exe")
    if not curl_bin:
        return -1
    # The distribution is large, so the transfer is bounded by stall detection rather than a
    # total time limit: a slow but live link may finish, while a stalled one is cut off and
    # resumed by download_file() from the bytes already on disk.
    cmd = [
        curl_bin,
        "-fL",
        "--http1.1",
        "--connect-timeout",
        "15",
        "--speed-time",
        "60",
        "--speed-limit",
        "1024",
        "-A",
        USER_AGENT,
        "-C",
        "-",
        "-o",
        str(tmp),
        url,
    ]
    res = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return res.returncode


def _download_with_urllib(url: str, tmp: Path) -> None:
    """Streams url into tmp, resuming with a byte-range request when tmp already holds bytes."""
    offset = tmp.stat().st_size if tmp.exists() else 0
    headers = {"User-Agent": USER_AGENT}
    if offset > 0:
        headers["Range"] = f"bytes={offset}-"
    req = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(req, timeout=60) as resp:
        resumed = offset > 0 and resp.status == 206
        with tmp.open("ab" if resumed else "wb") as out:
            shutil.copyfileobj(resp, out, 1024 * 256)


def download_file(url: str, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    print(f"[cef] downloading {url}", flush=True)
    last_err: Exception | None = None
    for attempt in range(1, MAX_DOWNLOAD_ATTEMPTS + 1):
        try:
            code = _download_with_curl(url, tmp)
            if code == 33:
                # Exit 33 = the server rejects byte-range resume; restart without the partial file.
                tmp.unlink(missing_ok=True)
                raise RuntimeError("server rejected byte-range resume; restarting")
            if code != 0:
                if code == -1:
                    _download_with_urllib(url, tmp)
                else:
                    raise RuntimeError(f"curl exited {code}")
            _verify_archive(tmp)
            tmp.replace(dst)
            return
        except Exception as exc:
            last_err = exc
            # A partial file that already exceeds the pinned size, or that has the pinned size but
            # a wrong digest, holds corrupt bytes; resuming it can never succeed.
            artifact = pinned_artifact()
            if tmp.exists() and tmp.stat().st_size >= int(artifact["size"]):
                tmp.unlink(missing_ok=True)
            if attempt == MAX_DOWNLOAD_ATTEMPTS:
                break
            print(
                f"[cef] download attempt {attempt}/{MAX_DOWNLOAD_ATTEMPTS} interrupted "
                f"({exc}); resuming from {tmp.stat().st_size if tmp.exists() else 0} bytes",
                flush=True,
            )
            time.sleep(min(2 * attempt, 15))
    if tmp.exists():
        tmp.unlink(missing_ok=True)
    raise RuntimeError(f"Failed to download {url}: {last_err}")


def ensure_archive() -> Path:
    offline = os.environ.get("CASTOR_CEF_ARCHIVE", "").strip()
    if offline:
        archive = Path(offline).expanduser()
        if not archive.is_file():
            raise RuntimeError(f"CASTOR_CEF_ARCHIVE does not exist: {archive}")
        _verify_archive(archive)
        return archive

    artifact = pinned_artifact()
    archive = DOWNLOADS_DIR / str(artifact["archive"])
    if archive.is_file():
        try:
            _verify_archive(archive)
            return archive
        except RuntimeError as exc:
            print(f"[cef] cached archive is unusable ({exc}); downloading again", flush=True)
            archive.unlink()
    download_file(archive_url(), archive)
    return archive


def _replace_directory(src: Path, dst: Path) -> None:
    """Renames src over dst, tolerating real-time malware scanners.

    Scanners open freshly extracted PE files for a moment, and Windows refuses to rename a
    directory while a file below it is open. The rename is retried until the scanner lets go.
    """
    if dst.exists():
        shutil.rmtree(dst)
    last_exc: PermissionError | None = None
    for _ in range(120):
        try:
            src.replace(dst)
            return
        except PermissionError as exc:
            last_exc = exc
            time.sleep(0.5)
    raise RuntimeError(
        f"Could not move {src} to {dst}; another process is holding extracted SDK files open"
    ) from last_exc


def _extract_single_root_archive(archive: Path, dst_dir: Path) -> None:
    """Unpacks an archive holding exactly one top-level directory into dst_dir."""
    tmp_dir = dst_dir.with_name(dst_dir.name + ".ext")
    if tmp_dir.exists():
        shutil.rmtree(tmp_dir)
    tmp_dir.mkdir(parents=True)

    mode = "r:bz2" if archive.suffix == ".bz2" else "r:xz"
    print(f"[cef] extracting {archive.name}", flush=True)
    with tarfile.open(archive, mode) as tf:
        if hasattr(tarfile, "data_filter"):
            tf.extractall(tmp_dir, filter="data")
        else:
            tf.extractall(tmp_dir)

    entries = [p for p in tmp_dir.iterdir()]
    if len(entries) != 1 or not entries[0].is_dir():
        shutil.rmtree(tmp_dir, ignore_errors=True)
        raise RuntimeError(f"Expected exactly one top-level directory inside {archive.name}")
    _replace_directory(entries[0], dst_dir)
    shutil.rmtree(tmp_dir, ignore_errors=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Fetch the pinned CEF binary distribution")
    parser.add_argument("--force", action="store_true", help="Re-extract even if stamp matches")
    args = parser.parse_args(argv)

    if not args.force and is_cached():
        return 0

    CEF_ROOT.mkdir(parents=True, exist_ok=True)
    archive = ensure_archive()
    _extract_single_root_archive(archive, SDK_DIR)

    if not outputs_ready():
        raise RuntimeError("CEF extraction completed but expected SDK artifacts are missing")

    STAMP_FILE.write_text(json.dumps(expected_stamp(), indent=2) + "\n", encoding="utf-8")
    artifact = pinned_artifact()
    print(
        f"[cef] CEF {artifact['cef_version']} (Chromium {artifact['chromium_version']}) "
        f"ready at {SDK_DIR}",
        flush=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
