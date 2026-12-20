#!/usr/bin/env python3
"""Fetch and cache the pinned Buf CLI binary under build/deps/buf/.

Uses Python 3 standard library only. Resolves a working `buf` executable on PATH
if it matches the pinned version, or downloads the verified official release
artifact into build/deps/buf/.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import platform
import shutil
import stat
import subprocess
import sys
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
BUF_CACHE_DIR = REPO_ROOT / "build" / "deps" / "buf"

BUF_VERSION = "1.50.0"
BUF_RELEASE_BASE = f"https://github.com/bufbuild/buf/releases/download/v{BUF_VERSION}"
USER_AGENT = "Castor-BufFetcher/1.0"

# Official sha256.txt digests from https://github.com/bufbuild/buf/releases/tag/v1.50.0
BUF_ARTIFACTS: dict[tuple[str, str], tuple[str, str]] = {
    ("win32", "x86_64"): (
        "buf-Windows-x86_64.exe",
        "e12d103361a5ace4f05b9e935873944a5334c441c9d457e78ef7fd6f2a86fd6f",
    ),
    ("win32", "aarch64"): (
        "buf-Windows-arm64.exe",
        "7a1fc94a6408181525bcdaf507680ef4ef80595877a764042fa5b5b3a1fccb44",
    ),
    ("darwin", "x86_64"): (
        "buf-Darwin-x86_64",
        "baaf26b33519fe4494729aab9b02cea449a134ed028b5c21d16ca42734da76e4",
    ),
    ("darwin", "aarch64"): (
        "buf-Darwin-arm64",
        "4a215517d0bcb37c47b9178e2668d7651a7fef9a482cef482227ad09796cdfc0",
    ),
    ("linux", "x86_64"): (
        "buf-Linux-x86_64",
        "154ea883ce098eac4fa106ff9ee4e4964bb97f809dd8ec9c34a432b466ce1494",
    ),
    ("linux", "aarch64"): (
        "buf-Linux-aarch64",
        "5d630153d4d7aae1093f964ed15f1391ce9288f2d4192a4818c18443b3565bbf",
    ),
}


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


def cached_buf_path() -> Path:
    exe_name = "buf.exe" if sys.platform == "win32" else "buf"
    return BUF_CACHE_DIR / exe_name


def _buf_version(buf_bin: str | Path) -> str | None:
    try:
        out = subprocess.check_output(
            [str(buf_bin), "--version"],
            text=True,
            stderr=subprocess.DEVNULL,
            timeout=15,
        ).strip()
        return out or None
    except (OSError, subprocess.SubprocessError):
        return None


def _verify_sha256(path: Path, expected_sha256: str) -> None:
    hasher = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 256)
            if not chunk:
                break
            hasher.update(chunk)
    digest = hasher.hexdigest().lower()
    if digest != expected_sha256.lower():
        raise RuntimeError(
            f"SHA-256 mismatch for {path.name}: got {digest}, expected {expected_sha256}"
        )


def _download_with_curl(url: str, tmp: Path) -> bool:
    curl_bin = shutil.which("curl") or shutil.which("curl.exe")
    if not curl_bin:
        return False
    cmd = [
        curl_bin,
        "-fL",
        "--retry",
        "3",
        "--retry-delay",
        "2",
        "--connect-timeout",
        "15",
        "--max-time",
        "180",
        "-A",
        USER_AGENT,
        "-o",
        str(tmp),
        url,
    ]
    res = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return res.returncode == 0


def _download_artifact(url: str, dst: Path, expected_sha256: str) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    try:
        if not _download_with_curl(url, tmp):
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=60) as resp, tmp.open("wb") as out:
                shutil.copyfileobj(resp, out, 1024 * 256)
        _verify_sha256(tmp, expected_sha256)
        if sys.platform != "win32":
            mode = tmp.stat().st_mode
            tmp.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        tmp.replace(dst)
    except Exception:
        if tmp.exists():
            tmp.unlink(missing_ok=True)
        raise


def ensure_buf(force: bool = False, prefer_path: bool = True) -> Path:
    """Return the path to a working buf binary, downloading it when missing."""
    if not force and prefer_path:
        on_path = shutil.which("buf")
        if on_path and _buf_version(on_path) is not None:
            return Path(on_path)

    dst = cached_buf_path()
    if not force and dst.is_file():
        ver = _buf_version(dst)
        if ver is not None and ver.startswith(BUF_VERSION):
            return dst

    key = (host_platform(), host_arch())
    if key not in BUF_ARTIFACTS:
        raise RuntimeError(f"Unsupported platform/architecture for pinned buf binary: {key}")

    artifact_name, expected_sha256 = BUF_ARTIFACTS[key]
    url = f"{BUF_RELEASE_BASE}/{artifact_name}"
    print(f"[buf] downloading {url}", file=sys.stderr, flush=True)
    _download_artifact(url, dst, expected_sha256)

    ver = _buf_version(dst)
    if ver is None:
        raise RuntimeError(f"Downloaded buf binary failed to execute: {dst}")
    return dst


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Fetch and verify the pinned Buf CLI binary")
    parser.add_argument("--force", action="store_true", help="Re-download even if cached")
    parser.add_argument(
        "--pinned-only",
        action="store_true",
        help="Ignore buf on PATH and ensure the pinned cached binary",
    )
    parser.add_argument(
        "--print-path",
        action="store_true",
        help="Print only the resolved buf executable path to stdout",
    )
    args = parser.parse_args(argv)

    buf_path = ensure_buf(force=args.force, prefer_path=not args.pinned_only)
    if args.print_path:
        print(str(buf_path))
    else:
        ver = _buf_version(buf_path) or "unknown"
        print(f"buf {ver} ready at {buf_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
