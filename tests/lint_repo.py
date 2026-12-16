#!/usr/bin/env python3
"""Mechanical guardrail linter for Castor (poteto-mode Level 3 cage).

Every violation prints file:line, the rule violated, and the exact fix.
Run directly via `python tests/lint_repo.py` or `xmake lint`.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import Iterable

REPO_ROOT = Path(__file__).resolve().parent.parent

SKIP_DIRS = {
    ".git",
    ".xmake",
    ".audit",
    "build",
    "bin",
    "obj",
    "__pycache__",
}

BANNED_STACK_PATTERNS: list[tuple[re.Pattern[str], str]] = [
    (
        re.compile(r"\b(QWebEngine\w*|QtWebEngine\w*|WebEngineView|QWebView|xterm\.js)\b"),
        "WebView/Electron/xterm.js is banned; use native Qt 6 Quick and CastorTerminal (src/terminal/).",
    ),
    (
        re.compile(r"\b(EmptyWorkingSet|SetProcessWorkingSetSize)\b"),
        "Fake working-set trimming is banned; report honest OS PrivateWorkingSetSize in src/platform/.",
    ),
    (
        re.compile(r"(?i)([A-Za-z]:[\\/]+Users[\\/]+|[A-Za-z]:[\\/]+VibeProject[\\/]+)"),
        "Hardcoded personal path is banned; resolve via QStandardPaths, QDir::currentPath(), or env vars.",
    ),
]

GPL_QT_MODULES_RE = re.compile(
    r"\b(QtCharts|QtDataVisualization|QtVirtualKeyboard|QtWaylandCompositor|QtQuick3D)\b"
)

QML_SHAPES_RE = re.compile(r"^\s*import\s+QtQuick\.Shapes\b")

# Unicode emoji ranges (symbols, pictographs, dingbats, variation selector-16)
EMOJI_RE = re.compile(
    "["
    "\U0001F300-\U0001FAFF"
    "\U00002600-\U000027BF"
    "\U0000FE0F"
    "]"
)

# Raw color literals in QML outside Theme.qml
QML_HEX_COLOR_RE = re.compile(r"""["']#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})["']""")
QML_RGBA_RE = re.compile(r"\bQt\.rgba\s*\(")

# Interactive QML click handler check (excluding frameless window move drag handlers)
MOUSE_AREA_CLICK_RE = re.compile(r"\bonClicked\s*:")


def strip_line_comment(line: str) -> str:
    in_str = False
    quote = ""
    escaped = False
    for i, ch in enumerate(line):
        if escaped:
            escaped = False
            continue
        if in_str:
            if ch == "\\":
                escaped = True
            elif ch == quote:
                in_str = False
        else:
            if ch in ('"', "'"):
                in_str = True
                quote = ch
            elif ch == "/" and i + 1 < len(line) and line[i + 1] == "/":
                return line[:i]
    return line


def iter_files(root: Path) -> Iterable[Path]:
    for path in sorted(root.rglob("*")):
        if any(part in SKIP_DIRS for part in path.relative_to(root).parts):
            continue
        if path.is_file():
            yield path


CASTOR_UI_CONTROLS = ("CastorIconButton", "CastorButton", "CastorTreeRow")


def check_qml_accessibility(path: Path, rel: str, lines: list[str]) -> list[str]:
    """Ensure interactive QML blocks expose objectName + accessible naming."""
    violations: list[str] = []
    in_ui_kit = "resources/qml/ui/" in rel or "resources/qml/components/" in rel
    if in_ui_kit:
        return violations

    def find_enclosing_brace(start_line: int, start_col: int | None) -> tuple[int, int]:
        depth = 0
        for i in range(start_line, -1, -1):
            code = strip_line_comment(lines[i])
            if i == start_line and start_col is not None:
                code = code[:start_col]
            for col in range(len(code) - 1, -1, -1):
                ch = code[col]
                if ch == "}":
                    depth += 1
                elif ch == "{":
                    if depth == 0:
                        return i, col
                    depth -= 1
        return 0, 0

    for idx, raw in enumerate(lines):
        code = strip_line_comment(raw)
        m = MOUSE_AREA_CLICK_RE.search(code)
        if not m:
            continue

        open_line, open_col = find_enclosing_brace(idx, m.start())
        header = strip_line_comment(lines[open_line])[:open_col].strip()
        is_castor_control = any(header.endswith(ctrl) for ctrl in CASTOR_UI_CONTROLS)

        if is_castor_control:
            block = "\n".join(strip_line_comment(l) for l in lines[open_line : idx + 3])
            has_obj = bool(re.search(r"\bobjectName\s*:", block))
            has_acc = bool(re.search(r"\b(accessibleName|Accessible\.name|text|label)\s*:", block))
        else:
            parent_line, _ = find_enclosing_brace(open_line, open_col)
            block = "\n".join(strip_line_comment(l) for l in lines[parent_line : idx + 3])
            has_obj = bool(re.search(r"\bobjectName\s*:", block))
            has_acc = bool(re.search(r"\bAccessible\.name\s*:", block))

        if not has_obj or not has_acc:
            missing = []
            if not has_obj:
                missing.append("objectName")
            if not has_acc:
                missing.append("accessibleName" if is_castor_control else "Accessible.name")
            violations.append(
                f"{rel}:{idx + 1} [qml-a11y] Interactive control missing {', '.join(missing)}; "
                f"add objectName and Accessible.name (or accessibleName/text/label on resources/qml/ui/ controls)."
            )
    return violations


def lint_repo(root: Path) -> list[str]:
    violations: list[str] = []

    for path in iter_files(root):
        rel = path.relative_to(root).as_posix()

        # 1. Hard ban on CMakeLists.txt anywhere
        if path.name.lower() == "cmakelists.txt":
            violations.append(
                f"{rel}:1 [no-cmake] CMakeLists.txt is banned; configure builds strictly in xmake.lua."
            )
            continue

        # 2. Check xmake.lua for GPL-only Qt modules & banned patterns
        if rel == "xmake.lua":
            text = path.read_text(encoding="utf-8", errors="replace")
            for idx, raw in enumerate(text.splitlines(), 1):
                if "--" in raw:
                    code = raw.split("--", 1)[0]
                else:
                    code = raw
                if GPL_QT_MODULES_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [no-gpl-qt] GPL-only Qt module is banned; stick to LGPLv3 Qt6 modules."
                    )
                for pat, msg in BANNED_STACK_PATTERNS:
                    if pat.search(code):
                        violations.append(f"{rel}:{idx} [banned-api] {msg}")
            continue

        # 3. Check C++ sources under src/
        if rel.startswith("src/") and path.suffix in {".h", ".hpp", ".cpp", ".cc"}:
            text = path.read_text(encoding="utf-8", errors="replace")
            for idx, raw in enumerate(text.splitlines(), 1):
                code = strip_line_comment(raw)
                for pat, msg in BANNED_STACK_PATTERNS:
                    if pat.search(code):
                        violations.append(f"{rel}:{idx} [banned-api] {msg}")
            continue

        # 4. Check QML sources under resources/qml/
        if rel.startswith("resources/qml/") and path.suffix == ".qml":
            text = path.read_text(encoding="utf-8", errors="replace")
            lines = text.splitlines()
            is_theme = path.name == "Theme.qml"

            for idx, raw in enumerate(lines, 1):
                code = strip_line_comment(raw)
                if QML_SHAPES_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [no-qtquick-shapes] QtQuick.Shapes bloats RAM; use VectorIcon (CastorIconProvider)."
                    )
                if EMOJI_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [no-emoji-ui] Emoji glyphs are banned in UI; use monochrome VectorIcon."
                    )
                for pat, msg in BANNED_STACK_PATTERNS:
                    if pat.search(code):
                        violations.append(f"{rel}:{idx} [banned-api] {msg}")
                if not is_theme:
                    if QML_HEX_COLOR_RE.search(code) or QML_RGBA_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [theme-tokens-only] Hardcoded color outside Theme.qml; "
                            f"move this token into resources/qml/Theme.qml and reference Theme.<token>."
                        )

            violations.extend(check_qml_accessibility(path, rel, lines))

    return violations


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Castor mechanical repository linter")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="Repository root to inspect")
    args = parser.parse_args(argv)

    violations = lint_repo(args.root.resolve())
    if violations:
        for v in violations:
            print(f"FAIL {v}", file=sys.stderr)
        print(f"\nLint failed with {len(violations)} violation(s).", file=sys.stderr)
        return 1

    print("PASS castor lint_repo: 0 violations.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
