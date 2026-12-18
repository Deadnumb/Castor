#!/usr/bin/env python3
"""Fetch and build pinned terminal runtime dependencies under build/deps/.

Dependencies managed:
- Microsoft.Windows.Console.ConPTY (Windows only): extracts win-x64 conpty.dll
  and OpenConsole.exe into build/deps/conpty/.
- Portable Zig 0.17.0 (when a matching zig binary is not already on PATH):
  cached under build/deps/zig/.
- Ghostty libghostty-vt (C API <ghostty/vt.h>): downloaded from a pinned commit
  and compiled with ReleaseFast into build/deps/libghostty-vt/.

Uses Python 3 standard library only and exits immediately when cached artifacts
match the pinned versions recorded in build/deps/.stamp.json.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DEPS_ROOT = REPO_ROOT / "build" / "deps"
STAMP_FILE = DEPS_ROOT / ".stamp.json"

CONPTY_VERSION = "1.25.261109001"
CONPTY_URL = (
    "https://api.nuget.org/v3-flatcontainer/microsoft.windows.console.conpty/"
    f"{CONPTY_VERSION}/microsoft.windows.console.conpty.{CONPTY_VERSION}.nupkg"
)

ZIG_VERSION = "0.17.0"
GHOSTTY_TAG = "vt-1.1.0"
GHOSTTY_COMMIT = "62d5ea833c7cb469d5c67e75c5c7616433d5b4ba"
LIBGHOSTTY_VT_VERSION = "1.1.0"
LIBGHOSTTY_VT_URL = (
    f"https://release.files.ghostty.org/libghostty-vt/{LIBGHOSTTY_VT_VERSION}/"
    f"libghostty-vt-{LIBGHOSTTY_VT_VERSION}.tar.gz"
)
LIBGHOSTTY_VT_SHA256 = "e6bc7f1299b57c74c61fbf8d8a05cc102974d0a848731dae568bb7a362eee570"
LIBGHOSTTY_VT_DEPS_URL = (
    f"https://release.files.ghostty.org/libghostty-vt/{LIBGHOSTTY_VT_VERSION}/"
    f"libghostty-vt-{LIBGHOSTTY_VT_VERSION}-deps.tar.gz"
)
LIBGHOSTTY_VT_DEPS_SHA256 = "a4165a3ad16193a0740eb77d1b1379d43cfd90f42d42a89bf74ce21794eb5ac8"

MAX_BUILD_JOBS = 4
USER_AGENT = "Castor-DepsFetcher/1.0"


def host_arch() -> str:
    machine = platform.machine().lower()
    if machine in ("amd64", "x86_64", "x64"):
        return "x86_64"
    if machine in ("arm64", "aarch64"):
        return "aarch64"
    return machine


def expected_stamp() -> dict[str, str]:
    return {
        "conpty_version": CONPTY_VERSION,
        "zig_version": ZIG_VERSION,
        "ghostty_tag": GHOSTTY_TAG,
        "ghostty_commit": GHOSTTY_COMMIT,
        "platform": sys.platform,
        "arch": host_arch(),
    }


def outputs_ready() -> bool:
    vt_dir = DEPS_ROOT / "libghostty-vt"
    header = vt_dir / "include" / "ghostty" / "vt.h"
    if not header.is_file():
        return False

    if sys.platform == "win32":
        conpty_dir = DEPS_ROOT / "conpty"
        if not (conpty_dir / "conpty.dll").is_file():
            return False
        if not (conpty_dir / "OpenConsole.exe").is_file():
            return False
        has_static = (vt_dir / "lib" / "ghostty-vt-static.lib").is_file()
        has_shared = (vt_dir / "lib" / "ghostty-vt.lib").is_file() and (
            (vt_dir / "bin" / "ghostty-vt.dll").is_file()
            or (vt_dir / "lib" / "ghostty-vt.dll").is_file()
        )
        return has_static or has_shared

    lib_dir = vt_dir / "lib"
    return (
        (lib_dir / "libghostty-vt.a").is_file()
        or (lib_dir / "libghostty-vt.so").is_file()
        or (lib_dir / "libghostty-vt.dylib").is_file()
    )


def is_cached() -> bool:
    if not STAMP_FILE.is_file() or not outputs_ready():
        return False
    try:
        current = json.loads(STAMP_FILE.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return False
    return current == expected_stamp()


def _download_range_chunk(url: str, start: int, end: int) -> bytes:
    expected_len = end - start + 1
    last_err: Exception | None = None
    for _ in range(3):
        try:
            req = urllib.request.Request(
                url,
                headers={"User-Agent": USER_AGENT, "Range": f"bytes={start}-{end}"},
            )
            with urllib.request.urlopen(req, timeout=60) as resp:
                data = resp.read()
            if len(data) == expected_len:
                return data
            last_err = RuntimeError(
                f"Short range read for {url}: got {len(data)}, expected {expected_len}"
            )
        except Exception as exc:
            last_err = exc
    raise RuntimeError(f"Chunk {start}-{end} failed: {last_err}")


def _probe_range_support(url: str) -> int:
    try:
        req = urllib.request.Request(
            url,
            headers={"User-Agent": USER_AGENT, "Range": "bytes=0-0"},
        )
        with urllib.request.urlopen(req, timeout=20) as resp:
            if resp.status == 206:
                cr = resp.headers.get("Content-Range", "")
                if "/" in cr:
                    total_str = cr.rsplit("/", 1)[-1].strip()
                    if total_str.isdigit():
                        return int(total_str)
    except Exception:
        pass
    return 0


def _try_parallel_download(url: str, tmp: Path, total_size: int, workers: int = 8) -> bool:
    chunk_size = 2 * 1024 * 1024
    ranges = [
        (offset, min(offset + chunk_size - 1, total_size - 1))
        for offset in range(0, total_size, chunk_size)
    ]
    with tmp.open("wb") as out:
        out.truncate(total_size)
    done_bytes = 0
    next_pct = 20
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        future_map = {
            pool.submit(_download_range_chunk, url, start, end): start
            for start, end in ranges
        }
        with tmp.open("r+b") as out:
            for fut in concurrent.futures.as_completed(future_map):
                start = future_map[fut]
                chunk = fut.result()
                out.seek(start)
                out.write(chunk)
                done_bytes += len(chunk)
                pct = int(done_bytes * 100 // total_size)
                if pct >= next_pct:
                    print(f"[deps]   {pct}% ({done_bytes // (1024 * 1024)}/{total_size // (1024 * 1024)} MB)", flush=True)
                    next_pct = min(100, ((pct // 20) + 1) * 20)
    return True


def _verify_sha256(path: Path, expected_sha256: str) -> None:
    hasher = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            buf = f.read(1024 * 256)
            if not buf:
                break
            hasher.update(buf)
    if hasher.hexdigest().lower() != expected_sha256.lower():
        raise RuntimeError(
            f"SHA-256 mismatch for {path.name}: got {hasher.hexdigest()}, expected {expected_sha256}"
        )


def _download_with_curl(url: str, tmp: Path) -> bool:
    curl_bin = shutil.which("curl") or shutil.which("curl.exe")
    if not curl_bin:
        return False

    for attempt in range(1, 6):
        cmd = [
            curl_bin,
            "-fL",
            "--http1.1",
            "--connect-timeout",
            "15",
            "--max-time",
            "180",
            "--speed-time",
            "20",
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
        res = subprocess.run(cmd)
        if res.returncode == 0:
            return True
        # Exit 33 = HTTP server doesn't support byte ranges; restart cleanly without -C -.
        if res.returncode == 33 and tmp.exists():
            tmp.unlink(missing_ok=True)
        print(f"[deps] curl attempt {attempt}/5 exited {res.returncode} for {url}", flush=True)
    return False


def download_file(url: str, dst: Path, expected_sha256: str | None = None) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    print(f"[deps] downloading {url}", flush=True)
    try:
        total_size = _probe_range_support(url)
        downloaded = False
        if total_size >= 2 * 1024 * 1024:
            try:
                downloaded = _try_parallel_download(url, tmp, total_size, workers=8)
            except Exception as exc:
                print(f"[deps] parallel range fallback: {exc}", flush=True)
                downloaded = False

        if not downloaded:
            downloaded = _download_with_curl(url, tmp)

        if not downloaded:
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=30) as resp, tmp.open("wb") as out:
                while True:
                    chunk = resp.read(1024 * 256)
                    if not chunk:
                        break
                    out.write(chunk)

        if expected_sha256:
            _verify_sha256(tmp, expected_sha256)
        tmp.replace(dst)
    except Exception:
        if tmp.exists():
            tmp.unlink(missing_ok=True)
        raise


def fetch_zig_release_sha256(target_key: str) -> str | None:
    try:
        req = urllib.request.Request(
            "https://ziglang.org/download/index.json",
            headers={"User-Agent": USER_AGENT},
        )
        with urllib.request.urlopen(req, timeout=20) as resp:
            index = json.loads(resp.read().decode("utf-8"))
        entry = index.get(ZIG_VERSION, {}).get(target_key, {})
        shasum = entry.get("shasum")
        return str(shasum) if shasum else None
    except Exception:
        return None


def fetch_zig_mirror_urls(filename: str) -> list[str]:
    preferred = [
        "https://zig.chainsafe.dev",
        "https://zigmirror.com",
        "https://pkg.earth/zig",
        "https://pkg.hexops.org/zig",
        "https://fs.liujiacai.net/zigbuilds",
        "https://ziglang.freetls.fastly.net",
    ]
    mirrors: list[str] = []
    try:
        req = urllib.request.Request(
            "https://ziglang.org/download/community-mirrors.txt",
            headers={"User-Agent": USER_AGENT},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            for line in resp.read().decode("utf-8", errors="replace").splitlines():
                m = line.strip().rstrip("/")
                if m and not m.startswith("#"):
                    mirrors.append(m)
    except Exception:
        pass

    ordered: list[str] = []
    for base in preferred + mirrors:
        if base not in ordered:
            ordered.append(base)
    urls = [f"{base}/{filename}" for base in ordered]
    urls.append(f"https://ziglang.org/download/{ZIG_VERSION}/{filename}")
    return urls


def ensure_conpty() -> None:
    if sys.platform != "win32":
        return

    conpty_dir = DEPS_ROOT / "conpty"
    dll_dst = conpty_dir / "conpty.dll"
    openconsole_dst = conpty_dir / "OpenConsole.exe"
    if dll_dst.is_file() and openconsole_dst.is_file():
        return

    archive = DEPS_ROOT / "downloads" / f"conpty-{CONPTY_VERSION}.nupkg"
    if not archive.is_file():
        download_file(CONPTY_URL, archive)

    conpty_dir.mkdir(parents=True, exist_ok=True)
    arch_tag = "arm64" if host_arch() == "aarch64" else "x64"

    found_dll = False
    found_openconsole = False
    with zipfile.ZipFile(archive, "r") as zf:
        for info in zf.infolist():
            norm = info.filename.replace("\\", "/").lower()
            parts = norm.split("/")
            base = parts[-1]
            matches_arch = f"win-{arch_tag}" in parts or arch_tag in parts
            if not matches_arch:
                continue
            if base == "conpty.dll" and not found_dll:
                with zf.open(info, "r") as src, dll_dst.open("wb") as dst:
                    shutil.copyfileobj(src, dst)
                found_dll = True
            elif base == "openconsole.exe" and not found_openconsole:
                with zf.open(info, "r") as src, openconsole_dst.open("wb") as dst:
                    shutil.copyfileobj(src, dst)
                found_openconsole = True

    if not (found_dll and found_openconsole):
        raise RuntimeError(
            f"ConPTY {CONPTY_VERSION} nupkg missing {arch_tag} conpty.dll or OpenConsole.exe"
        )
    print(f"[deps] extracted ConPTY {CONPTY_VERSION} ({arch_tag}) -> {conpty_dir}", flush=True)


def check_zig_version(zig_bin: str) -> bool:
    try:
        out = subprocess.check_output([zig_bin, "version"], text=True, timeout=15).strip()
    except (OSError, subprocess.SubprocessError):
        return False
    return out.startswith(ZIG_VERSION)


def ensure_zig() -> Path:
    path_zig = shutil.which("zig")
    if path_zig and check_zig_version(path_zig):
        return Path(path_zig)

    zig_root = DEPS_ROOT / "zig"
    exe_name = "zig.exe" if sys.platform == "win32" else "zig"
    arch = host_arch()

    if sys.platform == "win32":
        target_key = f"{arch}-windows"
        pkg_name = f"zig-{target_key}-{ZIG_VERSION}"
        ext = "zip"
    elif sys.platform == "darwin":
        target_key = f"{arch}-macos"
        pkg_name = f"zig-{target_key}-{ZIG_VERSION}"
        ext = "tar.xz"
    else:
        target_key = f"{arch}-linux"
        pkg_name = f"zig-{target_key}-{ZIG_VERSION}"
        ext = "tar.xz"

    zig_bin = zig_root / pkg_name / exe_name
    if zig_bin.is_file() and check_zig_version(str(zig_bin)):
        return zig_bin

    filename = f"{pkg_name}.{ext}"
    archive = DEPS_ROOT / "downloads" / filename
    if not archive.is_file():
        expected_sha = fetch_zig_release_sha256(target_key)
        last_err: Exception | None = None
        for url in fetch_zig_mirror_urls(filename):
            try:
                download_file(url, archive, expected_sha256=expected_sha)
                last_err = None
                break
            except Exception as exc:
                print(f"[deps] mirror failed ({url}): {exc}", flush=True)
                last_err = exc
        if last_err is not None:
            raise RuntimeError(f"Failed to download {filename}: {last_err}") from last_err

    zig_root.mkdir(parents=True, exist_ok=True)
    extract_dir = zig_root / pkg_name
    if extract_dir.exists():
        shutil.rmtree(extract_dir)

    print(f"[deps] extracting {archive.name}", flush=True)
    if ext == "zip":
        with zipfile.ZipFile(archive, "r") as zf:
            zf.extractall(zig_root)
    else:
        with tarfile.open(archive, "r:xz") as tf:
            tf.extractall(zig_root)

    if not zig_bin.is_file():
        raise RuntimeError(f"Expected Zig executable at {zig_bin}")
    return zig_bin


def _extract_tar_gz(archive: Path, dst_dir: Path) -> None:
    with tarfile.open(archive, "r:gz") as tf:
        if hasattr(tarfile, "data_filter"):
            tf.extractall(dst_dir, filter="data")
        else:
            tf.extractall(dst_dir)


def _extract_single_root_tarball(archive: Path, dst_dir: Path, expected_child: str) -> None:
    tmp_dir = dst_dir.with_name(dst_dir.name + ".ext")
    if tmp_dir.exists():
        shutil.rmtree(tmp_dir)
    if dst_dir.exists():
        shutil.rmtree(dst_dir)
    tmp_dir.mkdir(parents=True, exist_ok=True)
    print(f"[deps] extracting {archive.name}", flush=True)
    _extract_tar_gz(archive, tmp_dir)
    entries = [p for p in tmp_dir.iterdir()]
    if len(entries) == 1 and entries[0].is_dir() and (entries[0] / expected_child).exists():
        entries[0].replace(dst_dir)
        shutil.rmtree(tmp_dir, ignore_errors=True)
    elif (tmp_dir / expected_child).exists():
        tmp_dir.replace(dst_dir)
    else:
        raise RuntimeError(f"Expected {expected_child} inside extracted {archive.name}")


def ensure_ghostty_source() -> tuple[Path, Path]:
    src_dir = DEPS_ROOT / "g"
    deps_dir = DEPS_ROOT / "gd"
    ver_marker = src_dir / ".castor_ver"
    deps_marker = deps_dir / ".castor_ver"

    src_ok = (
        (src_dir / "build.zig").is_file()
        and ver_marker.is_file()
        and ver_marker.read_text(encoding="utf-8").strip() == LIBGHOSTTY_VT_VERSION
    )
    if not src_ok:
        archive = DEPS_ROOT / "downloads" / f"libghostty-vt-{LIBGHOSTTY_VT_VERSION}.tar.gz"
        if not archive.is_file():
            download_file(LIBGHOSTTY_VT_URL, archive, expected_sha256=LIBGHOSTTY_VT_SHA256)
        _extract_single_root_tarball(archive, src_dir, "build.zig")
        ver_marker.write_text(LIBGHOSTTY_VT_VERSION + "\n", encoding="utf-8")

    deps_ok = (
        deps_dir.is_dir()
        and deps_marker.is_file()
        and deps_marker.read_text(encoding="utf-8").strip() == LIBGHOSTTY_VT_VERSION
    )
    if not deps_ok:
        deps_archive = DEPS_ROOT / "downloads" / f"libghostty-vt-{LIBGHOSTTY_VT_VERSION}-deps.tar.gz"
        if not deps_archive.is_file():
            download_file(LIBGHOSTTY_VT_DEPS_URL, deps_archive, expected_sha256=LIBGHOSTTY_VT_DEPS_SHA256)
        if deps_dir.exists():
            shutil.rmtree(deps_dir)
        tmp_dir = DEPS_ROOT / "gd.ext"
        if tmp_dir.exists():
            shutil.rmtree(tmp_dir)
        tmp_dir.mkdir(parents=True, exist_ok=True)
        print(f"[deps] extracting {deps_archive.name}", flush=True)
        _extract_tar_gz(deps_archive, tmp_dir)
        entries = [p for p in tmp_dir.iterdir()]
        if len(entries) == 1 and entries[0].is_dir():
            entries[0].replace(deps_dir)
            shutil.rmtree(tmp_dir, ignore_errors=True)
        else:
            tmp_dir.replace(deps_dir)
        deps_marker.write_text(LIBGHOSTTY_VT_VERSION + "\n", encoding="utf-8")

    return src_dir, deps_dir


def build_libghostty_vt(zig_bin: Path, src_dir: Path, zig_deps_dir: Path) -> None:
    out_dir = DEPS_ROOT / "libghostty-vt"
    if out_dir.exists():
        shutil.rmtree(out_dir)

    local_cache = DEPS_ROOT / "zc"
    global_cache = DEPS_ROOT / "zg"
    local_cache.mkdir(parents=True, exist_ok=True)
    global_cache.mkdir(parents=True, exist_ok=True)

    cmd = [
        str(zig_bin),
        "build",
        "--system",
        str(zig_deps_dir),
        "-Demit-lib-vt",
        "-Doptimize=ReleaseFast",
        f"-j{MAX_BUILD_JOBS}",
        "--cache-dir",
        str(local_cache),
        "--prefix",
        str(out_dir),
    ]
    if sys.platform == "win32":
        target = "aarch64-windows-msvc" if host_arch() == "aarch64" else "x86_64-windows-msvc"
        cmd.append(f"-Dtarget={target}")

    env = os.environ.copy()
    env["ZIG_GLOBAL_CACHE_DIR"] = str(global_cache)

    print(f"[deps] building libghostty-vt ({GHOSTTY_TAG} @ {GHOSTTY_COMMIT[:12]})", flush=True)
    subprocess.run(cmd, cwd=str(src_dir), env=env, check=True)

    # Normalize DLL location so both bin/ and lib/ lookup styles work cleanly.
    bin_dll = out_dir / "bin" / "ghostty-vt.dll"
    lib_dll = out_dir / "lib" / "ghostty-vt.dll"
    if bin_dll.is_file() and not lib_dll.is_file():
        shutil.copy2(bin_dll, lib_dll)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Fetch and build Castor terminal dependencies")
    parser.add_argument("--force", action="store_true", help="Rebuild even if stamp matches")
    args = parser.parse_args(argv)

    if not args.force and is_cached():
        return 0

    DEPS_ROOT.mkdir(parents=True, exist_ok=True)
    ensure_conpty()
    zig_bin = ensure_zig()
    src_dir, zig_deps_dir = ensure_ghostty_source()
    build_libghostty_vt(zig_bin, src_dir, zig_deps_dir)

    if not outputs_ready():
        raise RuntimeError("Dependency build completed but expected artifacts are missing")

    STAMP_FILE.write_text(json.dumps(expected_stamp(), indent=2) + "\n", encoding="utf-8")
    print("[deps] terminal dependencies ready", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
