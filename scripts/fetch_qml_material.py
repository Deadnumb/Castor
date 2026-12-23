#!/usr/bin/env python3
"""Fetch and build the pinned QmlMaterial (MIT + Apache-2.0) Qt 6.9 QML module under build/deps/qml_material/.

Produces a version-independent install tree under build/deps/qml_material/install/:
  bin/                  qml_material.dll, qml_material_layouts.dll (Windows)
  lib/                  import libraries / shared libraries
  qml/Qcm/Material/     Qcm.Material & Qcm.Material.Layouts QML plugins, qmldir, qmltypes, QML files

Exits immediately when build/deps/qml_material/.stamp.json matches the pinned commit and Qt SDK.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DEPS_ROOT = REPO_ROOT / "build" / "deps"
QM_ROOT = DEPS_ROOT / "qml_material"
SRC_DIR = QM_ROOT / "src"
BUILD_DIR = QM_ROOT / "build"
INSTALL_DIR = QM_ROOT / "install"
STAMP_FILE = QM_ROOT / ".stamp.json"

QM_REPO_URL = "https://github.com/hypengw/QmlMaterial.git"
QM_PINNED_COMMIT = "dcf1d0d1ed94e588e27fb715de0ca5abb7152f93"


def resolve_qt_dir(cli_qt: str | None) -> Path:
    if cli_qt:
        p = Path(cli_qt)
        if p.is_dir():
            return p
    env_qt = os.environ.get("QT_DIR", "").strip()
    if env_qt and Path(env_qt).is_dir():
        return Path(env_qt)
    xmake_conf = REPO_ROOT / ".xmake" / "windows" / "x64" / "xmake.conf"
    if xmake_conf.is_file():
        for line in xmake_conf.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.strip().startswith("qt ="):
                val = line.split("=", 1)[1].strip().strip(",\"'[]")
                if val and Path(val).is_dir():
                    return Path(val)
    for cand in (
        Path(r"C:\Qt\6.9.0\msvc2022_64"),
        Path(r"C:\Qt\6.9.1\msvc2022_64"),
        Path(r"C:\Qt\6.8.3\msvc2022_64"),
    ):
        if cand.is_dir():
            return cand
    raise RuntimeError("Qt 6 SDK not found; pass --qt <Qt6Dir> or set QT_DIR.")


def expected_stamp(qt_dir: Path) -> dict[str, str]:
    return {
        "commit": QM_PINNED_COMMIT,
        "qt_dir": str(qt_dir.resolve()),
        "platform": sys.platform,
        "arch": platform.machine().lower(),
        "build_type": "Release",
    }


def outputs_ready() -> bool:
    qml_mod = INSTALL_DIR / "qml" / "Qcm" / "Material"
    if not (qml_mod / "qmldir").is_file() or not (qml_mod / "qml_material.qmltypes").is_file():
        return False
    if sys.platform == "win32":
        required_libs = (
            INSTALL_DIR / "lib" / "qml_material.lib",
            INSTALL_DIR / "lib" / "qml_materialplugin.lib",
            INSTALL_DIR / "lib" / "qml_material_layouts.lib",
            INSTALL_DIR / "lib" / "qml_material_layoutsplugin.lib",
            INSTALL_DIR / "lib" / "material_color.lib",
        )
        init_objs = list((INSTALL_DIR / "init").glob("*.obj")) if (INSTALL_DIR / "init").is_dir() else []
        return all(p.is_file() for p in required_libs) and len(init_objs) >= 6
    return True


def is_cached(qt_dir: Path) -> bool:
    if not STAMP_FILE.is_file() or not outputs_ready():
        return False
    try:
        saved = json.loads(STAMP_FILE.read_text(encoding="utf-8"))
    except Exception:
        return False
    return saved == expected_stamp(qt_dir)


def ensure_source() -> None:
    QM_ROOT.mkdir(parents=True, exist_ok=True)
    if (SRC_DIR / ".git").is_dir():
        head = subprocess.run(
            ["git", "-C", str(SRC_DIR), "rev-parse", "HEAD"],
            capture_output=True,
            text=True,
        ).stdout.strip()
        if head == QM_PINNED_COMMIT:
            return
        shutil.rmtree(SRC_DIR, ignore_errors=True)
    elif SRC_DIR.exists():
        shutil.rmtree(SRC_DIR, ignore_errors=True)

    subprocess.run(
        ["git", "clone", "--depth", "1", QM_REPO_URL, str(SRC_DIR)],
        check=True,
    )
    head = subprocess.run(
        ["git", "-C", str(SRC_DIR), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    if head != QM_PINNED_COMMIT:
        subprocess.run(["git", "-C", str(SRC_DIR), "fetch", "--depth", "1", "origin", QM_PINNED_COMMIT], check=True)
        subprocess.run(["git", "-C", str(SRC_DIR), "checkout", QM_PINNED_COMMIT], check=True)


def patch_platform_cmake() -> None:
    cm_path = SRC_DIR / "CMakeLists.txt"
    text = cm_path.read_text(encoding="utf-8")
    changed = False
    needle = "\nfind_package(PkgConfig REQUIRED)\n"
    if needle in text:
        text = text.replace(needle, "\nif(UNIX AND NOT APPLE)\n  find_package(PkgConfig REQUIRED)\nendif()\n", 1)
        changed = True
    unix_block = "  if(UNIX)\n   if(ANDROID)\n"
    if unix_block in text and "elseif(APPLE)" not in text:
        mac_patch = (
            "  if(UNIX)\n"
            "   if(APPLE)\n"
            "      set(QM_ICON_FILL_0_FONT_FILE\n"
            "          assets/MaterialSymbolsRounded.wght_400.opsz_24.fill_0.ttf)\n"
            "      set(QM_ICON_FILL_1_FONT_FILE\n"
            "          assets/MaterialSymbolsRounded.wght_400.opsz_24.fill_1.ttf)\n"
            "      list(APPEND SOURCES src/platform/win/win.cpp)\n"
            "      list(APPEND SOURCES src/dialog/file_dialog_stub.cpp)\n"
            "   elseif(ANDROID)\n"
        )
        text = text.replace(unix_block, mac_patch, 1)
        changed = True
    if changed:
        cm_path.write_text(text, encoding="utf-8")


def find_vcvars64() -> Path | None:
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / (
        r"Microsoft Visual Studio\Installer\vswhere.exe"
    )
    if vswhere.is_file():
        res = subprocess.run(
            [str(vswhere), "-latest", "-prerelease", "-property", "installationPath"],
            capture_output=True,
            text=True,
        )
        vs_root = res.stdout.strip()
        if vs_root:
            cand = Path(vs_root) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
            if cand.is_file():
                return cand
    for cand in (
        Path(r"D:\Visual Studio 2026\VC\Auxiliary\Build\vcvars64.bat"),
        Path(r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"),
        Path(r"C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"),
    ):
        if cand.is_file():
            return cand
    return None


def build_and_install(qt_dir: Path, jobs: int) -> None:
    cmake_exe = shutil.which("cmake")
    ninja_exe = shutil.which("ninja")
    if not cmake_exe:
        raise RuntimeError("cmake not found on PATH; required to build QmlMaterial.")
    if not ninja_exe:
        raise RuntimeError("ninja not found on PATH; required to build QmlMaterial.")

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    if INSTALL_DIR.exists():
        shutil.rmtree(INSTALL_DIR, ignore_errors=True)
    INSTALL_DIR.mkdir(parents=True, exist_ok=True)

    configure_args = [
        cmake_exe,
        "-S",
        str(SRC_DIR),
        "-B",
        str(BUILD_DIR),
        "-G",
        "Ninja",
        f"-DCMAKE_MAKE_PROGRAM={ninja_exe}",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_PREFIX_PATH={qt_dir}",
        f"-DCMAKE_INSTALL_PREFIX={INSTALL_DIR}",
        "-DQML_INSTALL_DIR=qml",
        "-DQML_MATERIAL_BUILD_TYPE=SHARED",
        "-DQM_BUILD_EXAMPLE=OFF",
        "-DQM_BUILD_TESTS=OFF",
        "-DQM_USE_PCH=ON",
    ]
    build_args = [cmake_exe, "--build", str(BUILD_DIR), "--parallel", str(jobs)]
    install_args = [cmake_exe, "--install", str(BUILD_DIR)]

    if sys.platform == "win32":
        if not (BUILD_DIR / "qml_material.lib").is_file():
            vcvars = find_vcvars64()
            if not vcvars:
                raise RuntimeError("Visual Studio vcvars64.bat not found.")
            def q(s: str) -> str:
                return f'"{s}"' if (" " in s or ";" in s) else s
            bat_path = BUILD_DIR / "build_qml_material.bat"
            bat_lines = [
                "@echo off",
                f'call "{vcvars}" >nul || exit /b 1',
                " ".join(q(a) for a in configure_args) + " || exit /b 1",
                " ".join(q(a) for a in build_args) + " || exit /b 1",
            ]
            bat_path.write_text("\r\n".join(bat_lines) + "\r\n", encoding="utf-8")
            subprocess.run(["cmd.exe", "/d", "/c", str(bat_path)], check=True)

        # Stage static libraries, Qt QML resource/plugin init objects, QML metadata, and headers.
        lib_dir = INSTALL_DIR / "lib"
        init_dir = INSTALL_DIR / "init"
        qml_dst = INSTALL_DIR / "qml" / "Qcm"
        inc_dst = INSTALL_DIR / "include"
        lib_dir.mkdir(parents=True, exist_ok=True)
        init_dir.mkdir(parents=True, exist_ok=True)

        for rel_lib in (
            Path("qml_material.lib"),
            Path("qml_material_layouts.lib"),
            Path("qml_modules/Qcm/Material/qml_materialplugin.lib"),
            Path("qml_modules/Qcm/Material/Layouts/qml_material_layoutsplugin.lib"),
            Path("third_party/material_color.lib"),
        ):
            src_lib = BUILD_DIR / rel_lib
            if not src_lib.is_file():
                raise RuntimeError(f"Expected built library missing: {src_lib}")
            shutil.copy2(src_lib, lib_dir / src_lib.name)

        for obj in sorted(BUILD_DIR.rglob("*_init.cpp.obj")):
            shutil.copy2(obj, init_dir / obj.name)

        qml_src = BUILD_DIR / "qml_modules" / "Qcm"
        if qml_src.is_dir():
            shutil.copytree(qml_src, qml_dst, dirs_exist_ok=True)
        if (SRC_DIR / "include").is_dir():
            shutil.copytree(SRC_DIR / "include", inc_dst, dirs_exist_ok=True)
    else:
        subprocess.run(configure_args, check=True)
        subprocess.run(build_args, check=True)
        subprocess.run(install_args, check=True)

    if not outputs_ready():
        raise RuntimeError(f"QmlMaterial install completed but expected outputs missing under {INSTALL_DIR}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Fetch and build pinned QmlMaterial Qt 6 module.")
    parser.add_argument("--qt", default=None, help="Path to Qt 6 SDK root.")
    parser.add_argument("--jobs", type=int, default=6, help="Parallel build jobs (default: 6).")
    parser.add_argument("--force", action="store_true", help="Force rebuild even if cached.")
    args = parser.parse_args()

    qt_dir = resolve_qt_dir(args.qt)
    if not args.force and is_cached(qt_dir):
        return 0

    ensure_source()
    patch_platform_cmake()
    build_and_install(qt_dir, max(1, args.jobs))
    STAMP_FILE.write_text(json.dumps(expected_stamp(qt_dir), indent=2) + "\n", encoding="utf-8")
    print(f"OK QmlMaterial {QM_PINNED_COMMIT[:10]} installed to {INSTALL_DIR}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
