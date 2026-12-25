#!/usr/bin/env python3
"""Mechanical guardrail linter for Castor.

Every violation prints file:line, the rule violated, and the exact fix.
Run directly via `python tests/lint_repo.py` or `xmake lint`.
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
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
    "gen",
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

# Dependency license compliance policy and xmake.lua extraction patterns
DEFAULT_ALLOWED_STATIC_OR_DYNAMIC_SPDX = frozenset(
    {
        "MIT",
        "BSD-2-Clause",
        "BSD-3-Clause",
        "Apache-2.0",
        "BSL-1.0",
        "ISC",
        "Zlib",
        "Unlicense",
        "CC0-1.0",
        "GPL-2.0-with-GCC-exception",
    }
)
DEFAULT_ALLOWED_DYNAMIC_ONLY_SPDX = frozenset(
    {
        "LGPL-2.1",
        "LGPL-2.1-only",
        "LGPL-2.1-or-later",
        "LGPL-3.0",
        "LGPL-3.0-only",
        "LGPL-3.0-or-later",
        "MPL-2.0",
    }
)
DEFAULT_BANNED_SPDX = frozenset(
    {
        "GPL-2.0",
        "GPL-2.0-only",
        "GPL-2.0-or-later",
        "GPL-3.0",
        "GPL-3.0-only",
        "GPL-3.0-or-later",
        "AGPL-3.0",
        "AGPL-3.0-only",
        "AGPL-3.0-or-later",
        "SSPL-1.0",
        "BUSL-1.1",
        "Proprietary",
        "Commercial",
    }
)
VALID_DEPENDENCY_LINKING = frozenset({"static", "dynamic", "header-only"})
XMAKE_PACKAGE_START_RE = re.compile(r"""\bpackage\s*\(\s*["']([^"']+)["']\s*\)""")
XMAKE_PACKAGE_END_RE = re.compile(r"\bpackage_end\s*\(\s*\)")
XMAKE_SET_LICENSE_RE = re.compile(r"""\bset_license\s*\(\s*["']([^"']+)["']\s*\)""")
XMAKE_ADD_REQUIRES_RE = re.compile(r"\badd_requires\s*\((.*)\)")
XMAKE_STATIC_BUILD_RE = re.compile(r"(?:-DBUILD_SHARED_LIBS=OFF|\bshared\s*=\s*false\b)", re.IGNORECASE)
XMAKE_TARGET_START_RE = re.compile(r"""\btarget\s*\(\s*["']([^"']+)["']\s*\)""")
XMAKE_TARGET_END_RE = re.compile(r"\btarget_end\s*\(\s*\)")
XMAKE_SET_KIND_RE = re.compile(r"""\bset_kind\s*\(\s*["']([^"']+)["']\s*\)""")
XMAKE_DEFAULT_FALSE_RE = re.compile(r"\bset_default\s*\(\s*false\s*\)")

# LikeC4 architecture-to-code drift checks
C4_CODE_ELEMENT_KINDS = frozenset({"desktop", "runtime", "cli", "module", "runtime_module", "ipc"})
C4_PATH_METADATA_KEYS = frozenset({"entry", "files", "bootstrap", "ui", "pipe", "dirs"})
C4_SUBSYSTEM_ROOTS = ("src/app", "src/core", "src/platform", "src/runtime")
C4_ELEMENT_DECL_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\s+['\"]")
C4_METADATA_KV_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s+['\"]([^'\"]+)['\"]")
C4_TAG_RE = re.compile(r"^\s*#([A-Za-z_][A-Za-z0-9_-]*)\b")

QML_SHAPES_RE = re.compile(r"^\s*import\s+QtQuick\.Shapes\b")

# Frozen UI manifest: the exact set of panels/modals approved by the operator.
# A new .qml file under resources/qml/panels/ fails lint until it is approved and
# added here explicitly.
APPROVED_QML_PANELS = frozenset({
    "ActivityPanelStrip.qml",
    "AgentChatPane.qml",
    "AgentModelMatrix.qml",
    "BrowserPane.qml",
    "ChatTranscriptView.qml",
    "CodeViewerPane.qml",
    "CreateWorkspaceDialog.qml",
    "GitGraphPane.qml",
    "MarkdownPane.qml",
    "ModelPickerPopover.qml",
    "NewTabPopover.qml",
    "RightSidebar.qml",
    "SettingsView.qml",
    "Sidebar.qml",
    "SidebarFilesPanel.qml",
    "SidebarGitPanel.qml",
    "SidebarSessionsPanel.qml",
    "SplitNodeView.qml",
    "TabDragOverlay.qml",
    "TabGroupView.qml",
    "TerminalPane.qml",
    "UnsavedChangesDialog.qml",
    "WorkspaceSettingsDialog.qml",
})

# Unicode emoji ranges (symbols, pictographs, dingbats, variation selector-16)
EMOJI_RE = re.compile(
    "["
    "\U0001F300-\U0001FAFF"
    "\U00002600-\U000027BF"
    "\U0000FE0F"
    "]"
)

# Raw color, font, motion, scrollbar, and popup-scrim literals outside approved UI layers
QML_HEX_COLOR_RE = re.compile(r"""["']#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})["']""")
QML_RGBA_RE = re.compile(r"\bQt\.rgba\s*\(")
QML_HARDCODED_FONT_RE = re.compile(
    r"""\b(?:font\.family|monoFont|uiFont)\s*:\s*["'][^"']+["']"""
)
QML_MAGIC_DURATION_RE = re.compile(r"\bduration\s*:\s*[0-9]+\b")
QML_MAGIC_BEZIER_RE = re.compile(r"\bbezierCurve\s*:\s*\[")
QML_RAW_SCROLLBAR_RE = re.compile(r"\bScrollBar\s*\{")
QML_RAW_POPUP_RE = re.compile(r"(?<![A-Za-z0-9_])Popup\s*\{")
QML_RAW_TOOLTIP_RE = re.compile(r"(?<![A-Za-z0-9_])ToolTip\s*\{")
QML_RAW_MENU_RE = re.compile(r"(?<![A-Za-z0-9_])Menu\s*\{")
QML_RAW_SCRIM_RE = re.compile(r"\bcolor\s*:\s*Theme\.modalScrim\b")
QML_MATERIAL_IMPORT_RE = re.compile(r"^\s*import\s+Qcm\.Material\b")

# Hardcoded aesthetic colors and inline CSS spacing literals in C++ sources outside theme/style JSON.
CPP_HEX_COLOR_RE = re.compile(r"""["']#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})["']""")
CPP_CSS_RGBA_RE = re.compile(r"""\brgba\s*\(\s*\d+\s*,\s*\d+\s*,\s*\d+""")
CPP_CSS_METRIC_RE = re.compile(
    r"""(?:\bline-height\s*:\s*\d+%|\bmargin(?:-(?:top|bottom|left|right))?\s*:\s*[1-9]\d*px|\bfont-size\s*:\s*\d+(?:px|%)|\bpadding(?:-(?:top|bottom|left|right))?\s*:\s*[1-9]\d*px)"""
)

# Fake editable-input chrome: read-only display blocks must never mimic editable fields.
FAKE_INPUT_COLOR_RE = re.compile(r"^\s*color\s*:[^;]*\bTheme\.inputBg\b")
FAKE_INPUT_BORDER_RE = re.compile(r"\bborder\.width\s*:\s*1\b")
FAKE_INPUT_RECT_HEADER_RE = re.compile(r"(?:^|[\s:,])Rectangle\s*$")
FAKE_INPUT_INTERACTIVE_RE = re.compile(
    r"\b(?:TextInput|TextEdit|TextArea|MouseArea|TapHandler|CastorTextField)\s*\{"
)

# Unsolicited UI helper fluff, onboarding tutorials, and keyboard hint bars in QML
QML_UI_FLUFF_RE = re.compile(
    r"(↑↓\s*选择|Tab\s*补全|Enter\s*确认|Esc\s*收起|Enter\s*发送|Shift\+Enter|Ctrl\+Enter\s*提交|"
    r"聚焦或输入|下拉选择|留空使用|留空将使用|留空自动|按\s*Tab|按\s*Esc|按\s*Enter|点击以|双击以|"
    r"showFooterHints|\bPress\s+(?:Enter|Esc|Tab)\b|\bClick\s+to\b|\bUse\s+arrows\s+to\b)",
    re.IGNORECASE,
)

# Interactive QML click handler check (excluding frameless window move drag handlers)
MOUSE_AREA_CLICK_RE = re.compile(r"\bonClicked\s*:")

QML_EFFECT_HEADER_RE = re.compile(r"(?<![A-Za-z0-9_])(ShaderEffect|MultiEffect)\s*\{")
QML_TIMER_HEADER_RE = re.compile(r"(?<![A-Za-z0-9_])Timer\s*\{")
QML_INFINITE_LOOP_RE = re.compile(r"\bloops\s*:\s*Animation\.Infinite\b")
QML_SHADER_QSB_RE = re.compile(r"""["'](?:qrc:/)?/?shaders/([A-Za-z0-9_.-]+\.(?:frag|vert))\.qsb["']""")
QML_PROP_KV_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_.]*)\s*:\s*(.+?)\s*;?\s*$")
SKILL_BACKTICK_RE = re.compile(r"`([^`\r\n]+)`")
SKILL_PATH_PREFIXES = ("resources/", "src/", "tests/", "schema/", "docs/")
SKILL_EXACT_PATHS = frozenset({"AGENTS.md", "xmake.lua"})

# Bilingual tombstone, changelog-narration, and milestone-bragging patterns.
# Code comments and active docs must describe what exists now, never git history or deleted items.
TOMBSTONE_PATTERNS: list[tuple[re.Pattern[str], str]] = [
    (
        re.compile(
            r"(当前已落地|已落地|现已落地|已完成落地|奠基版|纪念版|先行版|过渡版|临时版|"
            r"第一阶段|第二阶段|第三阶段|阶段一|阶段二|阶段三|阶段性|"
            r"里程碑|本阶段|下一阶段|后续阶段|本轮|今晚|本次迭代|本次改动|本次修改|本次重构|本次修复)"
        ),
        "Chinese milestone/stage narration is banned; describe current behavior timelessly without phase/release status.",
    ),
    (
        re.compile(
            r"(已移除|已删除|已删掉|已清理|已废弃|已弃用|已下线|已剥离|"
            r"已替换|已改为|已改用|已重构|已迁移|已升级为|已修复|已解决|"
            r"不再使用|不再保留|不再需要|不再依赖|不再通过|不再显示|"
            r"之前是|之前为|之前用|此前|原先|原本|曾经|旧版|旧实现|历史遗留|遗留代码|"
            r"去掉了|删掉了|移除了|替代了|取代了|新增了|修复了|解决了|重构了|优化了|升级了|改成了|换成了|零\s*mock|无\s*mock)",
            re.IGNORECASE,
        ),
        "Chinese tombstone/diff comment is banned; delete references to removed/old behavior (git history owns diffs).",
    ),
    (
        re.compile(
            r"\b(?:Phase\s*[0-9]+(?:\.[0-9]+)?|Milestone\s*[0-9]+(?:\.[0-9]+)?|M[0-9]+\.[0-9]+|"
            r"v0\.[0-9]+(?:\.[0-9]+)?|currently\s+implemented|already\s+implemented|"
            r"landed\s+in|shipped\s+in|added\s+in\s+v?[0-9]|foundation\s+edition|"
            r"this\s+PR|this\s+commit|this\s+refactor|this\s+change|in\s+this\s+wave|in\s+this\s+sprint)\b",
            re.IGNORECASE,
        ),
        "English milestone/version/stage narration is banned; state what the system does now without version/phase labels.",
    ),
    (
        re.compile(
            r"(?:\b(?:removed|deleted|dropped|stripped)\s+(?:the\s+)?(?:old|legacy|previous|mock|fake|unused|dead|redundant|duplicate)\b|"
            r"\b(?:replaced|replaces)\s+(?:the\s+)?(?:old|legacy|previous|Qt|SplitView|Repeater|mock)\b|"
            r"\b(?:replaced\s+with|migrated\s+from|refactored\s+from|moved\s+from|converted\s+from|switched\s+from)\b|"
            r"\b(?:no\s+longer\s+(?:uses?|needs?|has|renders?|shows?|spawns?|reparents?|relies|supports?))\b|"
            r"\b(?:used\s+to\s+(?:be|have|use|render|cause|crash))\b|"
            r"\b(?:previously|formerly|historically)\b|"
            r"\blegacy\s+(?:code|api|impl|implementation|behavior|path|fallback|layout|pane|ui)\b|"
            r"\b(?:zero|no)\s+(?:mock(?:\s+data)?|fake(?:\s+data)?|noisy\s+idle\s+badges)\b|"
            r"\bzero\s+[\"']休眠[\"']|"
            r"\bfixed\s+(?:the\s+)?(?:bug|crash|deadlock|race|issue|leak)\s+where\b|"
            r"\binstead\s+of\s+(?:the\s+)?(?:old|legacy|previous|mock|fake)\b)",
            re.IGNORECASE,
        ),
        "English tombstone/changelog comment is banned; describe current invariants only, never removed or prior code.",
    ),
]

DIR_TREE_HEADING_RE = re.compile(
    r"^\s*#{1,6}\s*(?:目录结构|项目结构|文件结构|仓库结构|代码结构|"
    r"Directory\s+Structure|Project\s+Structure|Repository\s+Structure|Folder\s+Structure|File\s+Tree)\b",
    re.IGNORECASE,
)
DIR_TREE_GLYPH_RE = re.compile(r"[├└]──")

# Internal agent-harness jargon and opaque external product shorthand.
# Comments and docs must be self-contained open-source English explaining real invariants.
INTERNAL_JARGON_PATTERNS: list[tuple[re.Pattern[str], str]] = [
    (
        re.compile(
            r"\b(?:poteto-mode|Level\s+3\s+cage|pstack)\b",
            re.IGNORECASE,
        ),
        "Internal agent-harness/workflow jargon is banned; describe the rule or invariant in plain open-source English.",
    ),
    (
        re.compile(
            r"\b(?:Orca-style|Orca\s+pattern|Orca\s+merging\s+rules|"
            r"Orca\s+security\s+guard|Orca\s+stopped-tombstone|Orca\s+badge)\b",
            re.IGNORECASE,
        ),
        "Opaque external/internal shorthand is banned; state the concrete design or safety invariant directly.",
    ),
]

# Qt headers are forbidden in headless core, IPC, platform, runtime, and CLI units.
ZERO_QT_DIR_PREFIXES = (
    "src/core/contracts/",
    "src/core/json/",
    "src/core/protocol/",
    "src/platform/ipc/",
    "src/platform/process/",
    "src/platform/fs/",
    "src/runtime/",
    "src/cli/",
)

ZERO_QT_FILE_STEMS = {
    "src/core/ring_buffer",
    "src/core/storage/async_writer",
    "src/core/storage/runtime_store",
    "src/core/git/libgit2_service",
    "src/core/text/treesitter_highlighter",
    "src/core/text/transcript_selection",
    "src/platform/pty/win_conpty_raw",
    "src/platform/win_utf8",
}

QT_INCLUDE_RE = re.compile(r'#\s*include\s*[<"](?:Q[A-Z]|Qt)')

NLOHMANN_JSON_RE = re.compile(r"(?:nlohmann/json\.hpp|\bnlohmann_json\b|\bnlohmann::)")
GLAZE_INCLUDE_RE = re.compile(r'#\s*include\s*[<"]glaze/')
GLAZE_ALLOWED_CPP_FILES = {"src/runtime/drivers/codex_protocol.cpp"}

WIN_UTF8_API_RE = re.compile(r"\b(MultiByteToWideChar|WideCharToMultiByte)\b")
WIN_UTF8_ALLOWED_FILES = {"src/platform/win_utf8.h", "src/platform/win_utf8.cpp"}

ENTRYPOINT_RE = re.compile(r"^src/[^/]+/main\.cpp$")
ENTRYPOINT_MAX_LINES = 220

FILE_SIZE_MAX_LINES = 800
# Existing oversized source files are capped at their current line counts until split below 800 lines.
FILE_SIZE_RATCHET: dict[str, int] = {
    "src/app/terminal/terminal_buffer.cpp": 973,
    "src/app/terminal/terminal_item.cpp": 920,
}

HANDROLLED_CLI_RE = re.compile(r"\bargv\s*\[\s*[^\]]")
RAW_FPRINTF_RE = re.compile(r"\b(f?printf|fputs|puts)\s*\(")

# Platform isolation boundary: OS headers, OS #ifdef guards, and OS-specific platform
# implementation headers belong strictly inside OS-specific files under src/platform/
# (and never inside neutral public headers under src/platform/).
PLATFORM_IMPL_PREFIXES = ("win_", "posix_", "macos_", "linux_", "conpty_")
PLATFORM_IMPL_INCLUDE_RE = re.compile(
    r'#\s*include\s*[<"](?:[^>"]*/)?platform/(?:[^>"]+/)?'
    r'(?:win_|posix_|macos_|linux_|conpty_)[^>"]+[>"]'
)
OS_SYSTEM_HEADER_RE = re.compile(
    r'#\s*include\s*[<"](?:'
    r'windows\.h|windowsx\.h|dwmapi\.h|shellapi\.h|shobjidl\.h|shlobj\.h|psapi\.h|'
    r'bcrypt\.h|dwrite(?:_\d+)?\.h|d3d11\.h|dxgi\.h|winsock2?\.h|ws2tcpip\.h|'
    r'winhttp\.h|wininet\.h|commctrl\.h|objbase\.h|combaseapi\.h|tlhelp32\.h|'
    r'dbghelp\.h|io\.h|direct\.h|process\.h|'
    r'unistd\.h|fcntl\.h|dlfcn\.h|pthread\.h|termios\.h|pty\.h|poll\.h|'
    r'sys/[^>"]+|mach/[^>"]+|CoreFoundation/[^>"]+|AppKit/[^>"]+|Cocoa/[^>"]+|'
    r'Carbon/[^>"]+|ApplicationServices/[^>"]+'
    r')[>"]',
    re.IGNORECASE,
)
OS_IFDEF_RE = re.compile(
    r'^\s*#\s*(?:if|ifdef|ifndef|elif)\b.*\b(?:'
    r'_WIN32|_WIN64|WIN32|Q_OS_WIN(?:32|64)?|Q_OS_MAC(?:OS)?|Q_OS_DARWIN|'
    r'Q_OS_LINUX|Q_OS_UNIX|__APPLE__|__MACH__|__linux__|__unix__'
    r')\b'
)

LINTER_SELF_FILES = {"tests/lint_repo.py", "tests/test_lint_repo.py"}


def load_canonical_term_rules(root: Path) -> list[tuple[re.Pattern[str], str, str]]:
    """Load banned ambiguous term aliases from schema/glossary.json."""
    glossary_path = root / "schema" / "glossary.json"
    if not glossary_path.is_file():
        glossary_path = REPO_ROOT / "schema" / "glossary.json"
    if not glossary_path.is_file():
        return []

    data = json.loads(glossary_path.read_text(encoding="utf-8"))
    rules: list[tuple[re.Pattern[str], str, str]] = []
    for entry in data.get("terms", []):
        canonical = entry.get("term", "")
        zh = entry.get("zh", "")
        for alias in entry.get("banned", []):
            if not alias:
                continue
            if alias.isascii():
                pat = re.compile(rf"\b{re.escape(alias)}\b", re.IGNORECASE)
            else:
                pat = re.compile(re.escape(alias))
            rules.append((pat, canonical, zh))
    return rules


def check_canonical_terms(
    rel: str,
    text: str,
    rules: list[tuple[re.Pattern[str], str, str]],
) -> list[str]:
    if not rules:
        return []
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        for pat, canonical, zh in rules:
            m = pat.search(raw)
            if m:
                violations.append(
                    f"{rel}:{idx} [canonical-terms] Ambiguous term '{m.group(0)}'; "
                    f"use '{canonical}' ({zh}) per schema/glossary.json."
                )
    return violations


def extract_comment_only(line: str, style: str) -> str:
    """Return only the comment portion of a source line so string literals and identifiers aren't falsely flagged."""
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
            continue
        if ch in ('"', "'"):
            in_str = True
            quote = ch
            continue
        if style == "c" and ch == "/" and i + 1 < len(line) and line[i + 1] in ("/", "*"):
            return line[i:]
        if style == "hash" and ch == "#":
            return line[i:]
        if style == "lua" and ch == "-" and i + 1 < len(line) and line[i + 1] == "-":
            return line[i:]
    return ""


def _iter_comment_targets(text: str, comment_style: str | None, include_py_docstrings: bool = False) -> Iterable[tuple[int, str]]:
    in_block_comment = False
    docstring_delim: str | None = None
    for idx, raw in enumerate(text.splitlines(), 1):
        if comment_style is None:
            target = raw
        elif comment_style == "c":
            if in_block_comment:
                end = raw.find("*/")
                if end != -1:
                    target = raw[: end + 2]
                    in_block_comment = False
                else:
                    target = raw
            else:
                target = extract_comment_only(raw, "c")
                if "/*" in target and "*/" not in target[target.find("/*") + 2 :]:
                    in_block_comment = True
        elif comment_style == "hash" and include_py_docstrings:
            if docstring_delim is not None:
                target = raw
                if docstring_delim in raw:
                    docstring_delim = None
            else:
                stripped = raw.lstrip()
                matched_delim = None
                for delim in ('"""', "'''"):
                    if stripped.startswith(delim) or stripped.startswith("r" + delim):
                        matched_delim = delim
                        break
                if matched_delim is not None:
                    target = raw
                    first = raw.find(matched_delim)
                    if matched_delim not in raw[first + 3 :]:
                        docstring_delim = matched_delim
                else:
                    target = extract_comment_only(raw, "hash")
        else:
            target = extract_comment_only(raw, comment_style)

        if target:
            yield idx, target


def check_tombstones(rel: str, text: str, comment_style: str | None) -> list[str]:
    violations: list[str] = []
    for idx, target in _iter_comment_targets(text, comment_style):
        for pat, msg in TOMBSTONE_PATTERNS:
            m = pat.search(target)
            if m:
                violations.append(f"{rel}:{idx} [no-tombstones] Matched '{m.group(0)}'. {msg}")
    return violations


def check_internal_jargon(rel: str, text: str, comment_style: str | None) -> list[str]:
    violations: list[str] = []
    for idx, target in _iter_comment_targets(text, comment_style, include_py_docstrings=True):
        for pat, msg in INTERNAL_JARGON_PATTERNS:
            m = pat.search(target)
            if m:
                violations.append(f"{rel}:{idx} [no-internal-jargon] Matched '{m.group(0)}'. {msg}")
    return violations


def check_markdown_doc(rel: str, text: str) -> list[str]:
    violations = check_tombstones(rel, text, comment_style=None)
    violations.extend(check_internal_jargon(rel, text, comment_style=None))
    for idx, raw in enumerate(text.splitlines(), 1):
        if DIR_TREE_HEADING_RE.search(raw) or DIR_TREE_GLYPH_RE.search(raw):
            violations.append(
                f"{rel}:{idx} [no-dir-tree] Hand-maintained directory tree is banned; "
                f"remove it so docs stay concise and never drift out of sync with the repo."
            )
    return violations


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


def _parse_qml_blocks(text: str) -> list[dict[str, object]]:
    """Parse QML object blocks with their direct property bindings (ignoring nested sub-blocks)."""
    blocks: list[dict[str, object]] = []
    stack: list[dict[str, object]] = []
    depth = 0
    in_block_comment = False

    for line_no, raw in enumerate(text.splitlines(), 1):
        code_parts: list[str] = []
        i = 0
        n = len(raw)
        while i < n:
            if in_block_comment:
                end = raw.find("*/", i)
                if end == -1:
                    i = n
                else:
                    in_block_comment = False
                    i = end + 2
                continue
            ch = raw[i]
            if ch in {'"', "'"}:
                quote = ch
                start = i
                i += 1
                while i < n and raw[i] != quote:
                    if raw[i] == "\\" and i + 1 < n:
                        i += 2
                    else:
                        i += 1
                if i < n:
                    i += 1
                code_parts.append(raw[start:i])
                continue
            if ch == "/" and i + 1 < n and raw[i + 1] == "/":
                break
            if ch == "/" and i + 1 < n and raw[i + 1] == "*":
                in_block_comment = True
                i += 2
                continue
            code_parts.append(ch)
            i += 1

        code = "".join(code_parts)
        stripped = code.strip()
        if not stripped:
            continue

        # Record direct property bindings on the innermost active block before brace changes.
        if stack and "{" not in stripped and "}" not in stripped:
            props = stack[-1]["props"]
            assert isinstance(props, dict)
            for stmt in stripped.split(";"):
                m_prop = QML_PROP_KV_RE.match(stmt)
                if m_prop:
                    props[m_prop.group(1)] = m_prop.group(2).strip()
            continue

        # Handle single-line blocks like `Timer { interval: 16; repeat: true }` cleanly.
        in_str: str | None = None
        escaped = False
        seg_start = 0
        for idx, ch in enumerate(code):
            if escaped:
                escaped = False
                continue
            if in_str:
                if ch == "\\":
                    escaped = True
                elif ch == in_str:
                    in_str = None
                continue
            if ch in {'"', "'"}:
                in_str = ch
                continue
            if ch == "{":
                header = code[seg_start:idx].strip()
                depth += 1
                blk: dict[str, object] = {
                    "header": header,
                    "line": line_no,
                    "depth": depth,
                    "props": {},
                }
                stack.append(blk)
                blocks.append(blk)
                seg_start = idx + 1
            elif ch == "}":
                tail = code[seg_start:idx].strip()
                if stack and tail:
                    props = stack[-1]["props"]
                    assert isinstance(props, dict)
                    for stmt in tail.split(";"):
                        m_prop = QML_PROP_KV_RE.match(stmt)
                        if m_prop:
                            props[m_prop.group(1)] = m_prop.group(2).strip()
                if stack:
                    stack.pop()
                if depth > 0:
                    depth -= 1
                seg_start = idx + 1

        tail = code[seg_start:].strip()
        if stack and tail:
            props = stack[-1]["props"]
            assert isinstance(props, dict)
            for stmt in tail.split(";"):
                m_prop = QML_PROP_KV_RE.match(stmt)
                if m_prop:
                    props[m_prop.group(1)] = m_prop.group(2).strip()

    return blocks


def _is_dynamic_gate(expr: str | None) -> bool:
    if expr is None:
        return False
    cleaned = expr.strip()
    return bool(cleaned) and cleaned != "true"


def check_qml_idle_gpu_burn(rel: str, text: str) -> list[str]:
    violations: list[str] = []
    for blk in _parse_qml_blocks(text):
        header = str(blk["header"])
        line_no = int(blk["line"])
        props = blk["props"]
        assert isinstance(props, dict)

        if props.get("loops", "").strip() == "Animation.Infinite":
            if not _is_dynamic_gate(props.get("running")):
                violations.append(
                    f"{rel}:{line_no} [qml-no-idle-gpu-burn] Animation.Infinite requires a dynamic "
                    f"'running:' gate (not missing or constant true) so hidden items burn zero GPU frames."
                )

        if QML_EFFECT_HEADER_RE.search(header + " {"):
            gates = (props.get("visible"), props.get("enabled"), props.get("shadowEnabled"))
            if not any(_is_dynamic_gate(g) for g in gates):
                violations.append(
                    f"{rel}:{line_no} [qml-no-idle-gpu-burn] ShaderEffect/MultiEffect requires a dynamic "
                    f"'visible:', 'enabled:', or 'shadowEnabled:' gate (not missing or constant true)."
                )
    return violations


def check_qml_timer_animation(rel: str, text: str) -> list[str]:
    violations: list[str] = []
    for blk in _parse_qml_blocks(text):
        header = str(blk["header"])
        line_no = int(blk["line"])
        props = blk["props"]
        assert isinstance(props, dict)

        if not QML_TIMER_HEADER_RE.search(header + " {"):
            continue
        repeat_val = props.get("repeat", "").strip().lower()
        interval_raw = props.get("interval", "").strip()
        if repeat_val == "true" and re.fullmatch(r"\d+", interval_raw):
            interval_ms = int(interval_raw)
            if interval_ms <= 50:
                violations.append(
                    f"{rel}:{line_no} [qml-no-timer-animation] Repeating Timer with interval {interval_ms}ms "
                    f"is banned for animations; use NumberAnimation, SpringAnimation, or FrameAnimation."
                )
    return violations


def _extract_xmake_shaders(xmake_text: str) -> set[str]:
    m = re.search(r"\blocal\s+shaders\s*=\s*\{([^}]*)\}", xmake_text, re.DOTALL)
    if not m:
        return set()
    return set(re.findall(r"""["']([A-Za-z0-9_.-]+\.(?:frag|vert))["']""", m.group(1)))


def check_qml_shader_registered(
    root: Path,
    rel: str,
    text: str,
    registered_shaders: set[str] | None,
) -> list[str]:
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        for m in QML_SHADER_QSB_RE.finditer(code):
            shader_src = m.group(1)
            src_path = root / "resources" / "shaders" / shader_src
            if not src_path.is_file():
                violations.append(
                    f"{rel}:{idx} [qml-shader-registered] Referenced shader '{shader_src}.qsb' has no "
                    f"source file at resources/shaders/{shader_src}."
                )
            if registered_shaders is not None and shader_src not in registered_shaders:
                violations.append(
                    f"{rel}:{idx} [qml-shader-registered] Shader '{shader_src}' is not registered in "
                    f"xmake.lua's shader compilation list."
                )
    return violations


def check_skill_ref_drift(root: Path) -> list[str]:
    skills_dir = root / ".agents" / "skills"
    if not skills_dir.is_dir():
        return []
    violations: list[str] = []
    for skill_md in sorted(skills_dir.glob("*/SKILL.md")):
        rel = skill_md.relative_to(root).as_posix()
        text = skill_md.read_text(encoding="utf-8", errors="replace")
        for idx, raw in enumerate(text.splitlines(), 1):
            for m in SKILL_BACKTICK_RE.finditer(raw):
                token = m.group(1).strip()
                if not token or any(ch in token for ch in ("*", "<", ">", "$", "{", "}", " ")):
                    continue
                if not (token in SKILL_EXACT_PATHS or token.startswith(SKILL_PATH_PREFIXES)):
                    continue
                cleaned = re.sub(r"(?:#L\d+(?:-L\d+)?|:\d+(?::\d+)?)$", "", token).rstrip("/")
                if not cleaned:
                    continue
                if not (root / cleaned).exists():
                    violations.append(
                        f"{rel}:{idx} [skill-ref-drift] Backticked path '{token}' does not exist in the repository."
                    )
    return violations


def check_qml_panel_manifest(root: Path) -> list[str]:
    """Enforce the frozen resources/qml/panels/ manifest of operator-approved panels.

    Gate on the repository's qmllint marker (same as check_qmllint) so minimal
    synthetic test fixtures stay exempt from repository-level UI governance.
    """
    if not (root / ".qmllint.ini").is_file():
        return []
    panels_dir = root / "resources" / "qml" / "panels"
    if not panels_dir.is_dir():
        return []
    return [
        f"resources/qml/panels/{panel.name}:1 [qml-panel-manifest] Panel file is not on the "
        f"approved panel manifest; obtain explicit operator UI approval before registering a "
        f"new panel or modal, then add the exact filename to APPROVED_QML_PANELS in tests/lint_repo.py."
        for panel in sorted(panels_dir.glob("*.qml"))
        if panel.name not in APPROVED_QML_PANELS
    ]


def check_cpp_aesthetic_hardcoding(rel: str, text: str) -> list[str]:
    """Enforce config-driven styling in C++ renderers: zero hardcoded UI colors or CSS spacing."""
    if not rel.startswith("src/") or rel.startswith("src/testing/"):
        return []
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        if CPP_HEX_COLOR_RE.search(code) or CPP_CSS_RGBA_RE.search(code):
            violations.append(
                f"{rel}:{idx} [cpp-no-hardcoded-ui-colors] Hardcoded UI/Markdown color literal in C++; "
                f"move aesthetic colors into resources/themes/vercel.css (Theme.qml) or "
                f"resources/themes/markdown-style.json (MarkdownStyleRegistry)."
            )
        if CPP_CSS_METRIC_RE.search(code):
            violations.append(
                f"{rel}:{idx} [cpp-no-hardcoded-css-metrics] Hardcoded inline CSS spacing/typography "
                f"metric in C++; read values from MarkdownStyleRegistry "
                f"(resources/themes/markdown-style.json, schema/markdown-style.schema.json)."
            )
    return violations


def check_markdown_style_config(root: Path) -> list[str]:
    """Validate bundled resources/themes/markdown-style.json against its schema and QRC registration."""
    schema_path = root / "schema" / "markdown-style.schema.json"
    config_path = root / "resources" / "themes" / "markdown-style.json"
    if not schema_path.is_file() and not config_path.is_file():
        return []
    violations: list[str] = []
    if not schema_path.is_file():
        violations.append(
            "schema/markdown-style.schema.json:1 [markdown-style-config] Missing Markdown style schema."
        )
        return violations
    if not config_path.is_file():
        violations.append(
            "resources/themes/markdown-style.json:1 [markdown-style-config] Missing bundled default "
            "Markdown style config."
        )
        return violations

    try:
        schema = json.loads(schema_path.read_text(encoding="utf-8"))
        cfg = json.loads(config_path.read_text(encoding="utf-8"))
    except Exception as exc:
        violations.append(
            f"resources/themes/markdown-style.json:1 [markdown-style-config] Invalid JSON: {exc}"
        )
        return violations

    if importlib.util.find_spec("jsonschema") is not None:
        import jsonschema  # type: ignore[import-not-found]
        validator = jsonschema.Draft202012Validator(schema)
        for err in validator.iter_errors(cfg):
            loc = ".".join(str(p) for p in err.path) or "<root>"
            violations.append(
                f"resources/themes/markdown-style.json:1 [markdown-style-config] Schema violation at "
                f"{loc}: {err.message}"
            )
    else:
        for req in ("version", "preset", "typography", "palettes"):
            if req not in cfg:
                violations.append(
                    f"resources/themes/markdown-style.json:1 [markdown-style-config] Missing required key '{req}'."
                )

    qrc_path = root / "resources" / "resources.qrc"
    if qrc_path.is_file():
        qrc_text = qrc_path.read_text(encoding="utf-8", errors="replace")
        if "<file>themes/markdown-style.json</file>" not in qrc_text:
            violations.append(
                "resources/resources.qrc:1 [markdown-style-config] Bundle "
                "<file>themes/markdown-style.json</file> in resources/resources.qrc so defaults load via qrc:/."
            )
    return violations


def check_qml_m3_foundation(root: Path) -> list[str]:
    """Verify Qcm.Material color tokens, icons, analytic shadows, and font priority stay intact."""
    if not (root / ".qmllint.ini").is_file():
        return []
    violations: list[str] = []

    theme_qml = root / "resources" / "qml" / "Theme.qml"
    if theme_qml.is_file():
        text = theme_qml.read_text(encoding="utf-8", errors="replace")
        if "import Qcm.Material" not in text or "MD.Token.color" not in text:
            violations.append(
                "resources/qml/Theme.qml:1 [qml-m3-foundation] Theme.qml must import Qcm.Material "
                "and bind surface/accent tokens from MD.Token.color."
            )

    vector_icon = root / "resources" / "qml" / "components" / "VectorIcon.qml"
    if vector_icon.is_file():
        text = vector_icon.read_text(encoding="utf-8", errors="replace")
        if "import Qcm.Material" not in text or "MD.Icon" not in text:
            violations.append(
                "resources/qml/components/VectorIcon.qml:1 [qml-m3-foundation] VectorIcon.qml must "
                "render standard UI glyphs through Qcm.Material MD.Icon."
            )

    for rel in ("resources/qml/ui/CastorPopup.qml", "resources/qml/ui/CastorSurface.qml"):
        p = root / rel
        if p.is_file():
            code = "\n".join(strip_line_comment(line) for line in p.read_text(encoding="utf-8", errors="replace").splitlines())
            if "MD.ElevationRectangle" not in code or "MultiEffect" in code:
                violations.append(
                    f"{rel}:1 [qml-m3-foundation] Elevated UI primitives must use "
                    f"MD.ElevationRectangle analytic GPU shadows rather than offscreen MultiEffect."
                )

    win_ui = root / "src" / "platform" / "desktop" / "win_platform_ui.cpp"
    if win_ui.is_file():
        text = win_ui.read_text(encoding="utf-8", errors="replace")
        idx_var = text.find("Segoe UI Variable Text")
        idx_yahei = text.find("Microsoft YaHei UI")
        if idx_var < 0 or (idx_yahei >= 0 and idx_yahei < idx_var):
            violations.append(
                "src/platform/desktop/win_platform_ui.cpp:1 [qml-m3-foundation] Windows default "
                "UI font stack must prioritize 'Segoe UI Variable Text' ahead of 'Microsoft YaHei UI'."
            )

    return violations


def _find_enclosing_brace(lines: list[str], start_line: int, start_col: int | None) -> tuple[int, int]:
    """Locate the '{' opening the block enclosing the given position."""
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


def _qml_block_text(lines: list[str], open_line: int, open_col: int) -> str:
    """Return comment-stripped text spanning the block opened at (open_line, open_col)."""
    parts: list[str] = []
    depth = 0
    for i in range(open_line, len(lines)):
        code = strip_line_comment(lines[i])
        buf: list[str] = []
        for j in range(open_col if i == open_line else 0, len(code)):
            ch = code[j]
            buf.append(ch)
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return "".join(parts) + "".join(buf)
        parts.append("".join(buf))
        parts.append("\n")
    return "".join(parts)


def check_no_fake_input_chrome(rel: str, text: str) -> list[str]:
    """Ban read-only display blocks styled as editable inputs in panels/.

    A Rectangle using the editable-field styling (color: Theme.inputBg with a 1px border)
    must contain an interactive child (TextInput/TextEdit/TextArea/MouseArea/TapHandler/
    CastorTextField); otherwise it is a fake input box around a static value.
    """
    if not rel.startswith("resources/qml/panels/"):
        return []
    violations: list[str] = []
    lines = text.splitlines()
    for idx, raw in enumerate(lines):
        code = strip_line_comment(raw)
        if not FAKE_INPUT_COLOR_RE.match(code):
            continue
        open_line, open_col = _find_enclosing_brace(lines, idx, None)
        header = strip_line_comment(lines[open_line])[:open_col].strip()
        if not FAKE_INPUT_RECT_HEADER_RE.search(header):
            continue
        block = _qml_block_text(lines, open_line, open_col)
        if not FAKE_INPUT_BORDER_RE.search(block):
            continue
        if FAKE_INPUT_INTERACTIVE_RE.search(block):
            continue
        violations.append(
            f"{rel}:{idx + 1} [no-fake-input-chrome] Rectangle styled as an editable input "
            f"(color: Theme.inputBg with border.width: 1) without an interactive child; render "
            f"read-only values as flat badges (Theme.centerSubtleBg, border.width: 0) or host a "
            f"TextInput/CastorTextField inside the box."
        )
    return violations


STATIC_DIVIDER_EXEMPT_RE = re.compile(r"//\s*static-divider\s*:\s*\S+")
CASTOR_DIVIDER_HEADER_RE = re.compile(r"(?:^|[\s:;])CastorDivider\s*\{")
CASTOR_POPUP_ROOT_RE = re.compile(r"^\s*CastorPopup\s*\{", re.MULTILINE)


def check_qml_static_pane_divider(rel: str, text: str) -> list[str]:
    """Require pane-splitting dividers under resources/qml/panels/ to use CastorSplitSash.

    Static CastorDivider hairlines remain allowed for fixed toolbar/header bottom borders,
    inset card-row rules, transient popup menu separators, or lines carrying an explicit
    `// static-divider: <reason>` justification when resizing is genuinely unreasonable.
    """
    if not rel.startswith("resources/qml/panels/"):
        return []
    is_popup = bool(CASTOR_POPUP_ROOT_RE.search(text))
    violations: list[str] = []
    lines = text.splitlines()
    for idx, raw in enumerate(lines):
        code = strip_line_comment(raw)
        if "component " in code and "CastorDivider" in code:
            continue
        m = CASTOR_DIVIDER_HEADER_RE.search(code)
        if not m:
            continue
        open_col = code.find("{", m.start())
        block = _qml_block_text(lines, idx, open_col)
        # Exempt fixed toolbar/header bottom hairlines and inset card-row rules.
        if re.search(r"\b(?:anchors\.)?bottom\s*:\s*parent\.bottom\b", block):
            continue
        if re.search(r"\bLayout\.(?:leftMargin|rightMargin|topMargin|bottomMargin)\s*:", block):
            continue
        is_vertical = bool(re.search(r"\bvertical\s*:\s*true\b", block))
        is_top_split = bool(re.search(r"\b(?:anchors\.)?top\s*:\s*parent\.top\b", block)) and not is_vertical
        is_full_layout_split = (not is_popup) and bool(re.search(r"\bLayout\.fillWidth\s*:\s*true\b", block))
        if not (is_vertical or is_top_split or is_full_layout_split):
            continue
        prev_line = lines[idx - 1] if idx > 0 else ""
        if STATIC_DIVIDER_EXEMPT_RE.search(raw) or STATIC_DIVIDER_EXEMPT_RE.search(prev_line):
            continue
        violations.append(
            f"{rel}:{idx + 1} [qml-static-pane-divider] Static CastorDivider separates sibling panes "
            f"without interactive resizing; replace with CastorSplitSash (resources/qml/ui/CastorSplitSash.qml) "
            f"or add `// static-divider: <reason>` when resizing is genuinely unreasonable."
        )
    return violations


def check_qml_accessibility(path: Path, rel: str, lines: list[str]) -> list[str]:
    """Ensure interactive QML blocks expose objectName + accessible naming."""
    violations: list[str] = []
    in_ui_kit = "resources/qml/ui/" in rel or "resources/qml/components/" in rel
    if in_ui_kit:
        return violations

    for idx, raw in enumerate(lines):
        code = strip_line_comment(raw)
        m = MOUSE_AREA_CLICK_RE.search(code)
        if not m:
            continue

        open_line, open_col = _find_enclosing_brace(lines, idx, m.start())
        header = strip_line_comment(lines[open_line])[:open_col].strip()
        is_castor_control = any(header.endswith(ctrl) for ctrl in CASTOR_UI_CONTROLS)

        if is_castor_control:
            block = "\n".join(strip_line_comment(l) for l in lines[open_line : idx + 3])
            has_obj = bool(re.search(r"\bobjectName\s*:", block))
            has_acc = bool(re.search(r"\b(accessibleName|Accessible\.name|text|label)\s*:", block))
        else:
            parent_line, _ = _find_enclosing_brace(lines, open_line, open_col)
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


def check_no_qt_in_core(rel: str, text: str) -> list[str]:
    in_scope = rel.startswith(ZERO_QT_DIR_PREFIXES) or rel.rsplit(".", 1)[0] in ZERO_QT_FILE_STEMS
    if not in_scope:
        return []
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        m = QT_INCLUDE_RE.search(code)
        if m:
            violations.append(
                f"{rel}:{idx} [no-qt-in-core] Qt header include matching '{m.group(0)}' is banned "
                f"in core, platform, runtime, and CLI modules; use standard C++20 APIs."
            )
    return violations


def check_single_win_utf8(rel: str, text: str) -> list[str]:
    if rel in WIN_UTF8_ALLOWED_FILES:
        return []
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        m = WIN_UTF8_API_RE.search(code)
        if m:
            violations.append(
                f"{rel}:{idx} [single-win-utf8] Direct call to '{m.group(1)}' is banned outside "
                f"src/platform/win_utf8.h; include \"platform/win_utf8.h\" and use "
                f"castor::platform::utf8ToWide, wideToUtf8, utf8ToPath, or getEnvUtf8."
            )
    return violations


def check_slim_entrypoint(rel: str, text: str) -> list[str]:
    if not ENTRYPOINT_RE.match(rel):
        return []
    line_count = len(text.splitlines())
    if line_count > ENTRYPOINT_MAX_LINES:
        return [
            f"{rel}:{line_count} [slim-entrypoint] Entrypoint has {line_count} lines "
            f"(limit {ENTRYPOINT_MAX_LINES}); move subsystem wiring or formatting out of "
            f"main.cpp into a dedicated module under src/."
        ]
    return []


def check_file_size_budget(rel: str, text: str) -> list[str]:
    line_count = len(text.splitlines())
    cap = FILE_SIZE_RATCHET.get(rel, FILE_SIZE_MAX_LINES)
    if line_count <= cap:
        return []
    if rel in FILE_SIZE_RATCHET:
        return [
            f"{rel}:{line_count} [file-size-budget] File has {line_count} lines "
            f"(ratchet cap {cap}, target <= {FILE_SIZE_MAX_LINES}); do not grow this file "
            f"beyond its ratchet cap; extract a cohesive module to shrink it below 800 lines."
        ]
    return [
        f"{rel}:{line_count} [file-size-budget] File has {line_count} lines "
        f"(limit {FILE_SIZE_MAX_LINES}); split into smaller cohesive modules under 800 lines."
    ]


def check_no_handrolled_cli(rel: str, text: str) -> list[str]:
    if not ENTRYPOINT_RE.match(rel):
        return []
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        if HANDROLLED_CLI_RE.search(code):
            violations.append(
                f"{rel}:{idx} [no-handrolled-cli] Manual argv indexing is banned in entrypoints; "
                f"parse arguments with CLI::App from <CLI/CLI.hpp>."
            )
    return violations


def check_no_raw_fprintf_in_runtime(rel: str, text: str) -> list[str]:
    if not rel.startswith("src/runtime/"):
        return []
    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        m = RAW_FPRINTF_RE.search(code)
        if m:
            violations.append(
                f"{rel}:{idx} [no-raw-fprintf-in-runtime] Raw C stdio call '{m.group(1)}()' is "
                f"banned in src/runtime/; use spdlog::info/warn/error from <spdlog/spdlog.h>."
            )
    return violations


def _is_neutral_platform_header(rel: str) -> bool:
    if not rel.startswith("src/platform/"):
        return False
    p = Path(rel)
    if p.suffix not in {".h", ".hpp"}:
        return False
    return not p.name.startswith(PLATFORM_IMPL_PREFIXES)


def check_json_stack_discipline(rel: str, text: str) -> list[str]:
    violations: list[str] = []
    glaze_allowed = (
        (rel.startswith("src/core/json/") and rel.endswith(".cpp"))
        or rel in GLAZE_ALLOWED_CPP_FILES
    )
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        if NLOHMANN_JSON_RE.search(code):
            violations.append(
                f"{rel}:{idx} [no-nlohmann-json] nlohmann_json is banned; use castor::json::JsonValue "
                f"(src/core/json/json_value.h) or typed codecs in src/core/json/."
            )
        if not glaze_allowed and GLAZE_INCLUDE_RE.search(code):
            violations.append(
                f"{rel}:{idx} [glaze-isolated] Direct <glaze/...> include is banned outside castor_json "
                f".cpp files; route JSON serialization through src/core/json/."
            )
    return violations


def check_platform_isolation(rel: str, text: str) -> list[str]:
    in_platform = rel.startswith("src/platform/")
    if in_platform and not _is_neutral_platform_header(rel):
        return []

    violations: list[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        code = strip_line_comment(raw)
        m_impl = PLATFORM_IMPL_INCLUDE_RE.search(code)
        if m_impl:
            hit = m_impl.group(0).strip()
            violations.append(
                f"{rel}:{idx} [no-platform-impl-import] OS-specific platform include '{hit}' "
                f"is banned here; include a platform-neutral header under src/platform/ "
                f"(e.g. platform/desktop/platform_ui.h, platform/fs/mmap_file.h, "
                f"platform/ipc/local_ipc.h, platform/process/process_tree.h, "
                f"platform/pty/raw_pty.h) and wire OS sources in xmake.lua."
            )
        m_hdr = OS_SYSTEM_HEADER_RE.search(code)
        if m_hdr:
            hit = m_hdr.group(0).strip()
            violations.append(
                f"{rel}:{idx} [no-os-headers-outside-platform] Raw OS header '{hit}' is banned "
                f"outside OS-specific files in src/platform/; encapsulate OS calls behind a "
                f"platform-neutral header under src/platform/ and select OS .cpp files in xmake.lua."
            )
        m_ifdef = OS_IFDEF_RE.search(code)
        if m_ifdef:
            hit = code.strip()
            violations.append(
                f"{rel}:{idx} [no-os-ifdef-outside-platform] OS preprocessor guard '{hit}' is "
                f"banned outside OS-specific files in src/platform/; move OS branches behind "
                f"a platform-neutral interface in src/platform/ and select files in xmake.lua."
            )

    return violations


def _resolve_buf_binary(root: Path) -> Path | None:
    for candidate in (root / "scripts" / "fetch_buf.py", REPO_ROOT / "scripts" / "fetch_buf.py"):
        if candidate.is_file():
            spec = importlib.util.spec_from_file_location("castor_fetch_buf", candidate)
            if spec and spec.loader:
                mod = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(mod)
                return mod.ensure_buf()
    on_path = shutil.which("buf")
    return Path(on_path) if on_path else None


def _normalized_hash_map(directory: Path) -> dict[str, str]:
    if not directory.is_dir():
        return {}
    result: dict[str, str] = {}
    for path in sorted(directory.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(directory).as_posix()
        norm = path.read_bytes().replace(b"\r\n", b"\n")
        result[rel] = hashlib.sha256(norm).hexdigest()
    return result


def _contracts_input_digest(root: Path) -> str:
    h = hashlib.sha256()
    for cfg in ("buf.yaml", "buf.gen.yaml"):
        p = root / cfg
        if p.is_file():
            h.update(cfg.encode("utf-8") + b"\0")
            h.update(p.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    for rel, digest in sorted(_normalized_hash_map(root / "contracts").items()):
        h.update(rel.encode("utf-8") + b"=" + digest.encode("ascii") + b"\n")
    return h.hexdigest()


def check_theme_codegen(root: Path) -> list[str]:
    css_path = root / "resources" / "themes" / "vercel.css"
    if not css_path.is_file():
        return []

    importer_path = root / "tools" / "import_tweakcn_theme.py"
    if not importer_path.is_file():
        importer_path = REPO_ROOT / "tools" / "import_tweakcn_theme.py"
    if not importer_path.is_file():
        return ["resources/themes/vercel.css:1 [theme-codegen-drift] tools/import_tweakcn_theme.py is missing."]

    spec = importlib.util.spec_from_file_location("castor_theme_importer", importer_path)
    if spec is None or spec.loader is None:
        return ["resources/themes/vercel.css:1 [theme-codegen-drift] Failed to load tools/import_tweakcn_theme.py."]
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)

    try:
        theme = mod.parse_theme_css(css_path.read_text(encoding="utf-8"), name="vercel")
    except Exception as exc:
        return [f"resources/themes/vercel.css:1 [theme-codegen-drift] Invalid theme CSS: {exc}"]

    expected_outputs = (
        ("resources/themes/vercel.json", mod.render_theme_json(theme)),
        ("resources/qml/ThemePalette.js", mod.render_qml_palette_js(theme)),
    )
    violations: list[str] = []
    for rel_out, expected_text in expected_outputs:
        out_path = root / rel_out
        if not out_path.is_file():
            violations.append(
                f"{rel_out}:1 [theme-codegen-drift] Missing generated theme artifact; "
                f"run `python tools/import_tweakcn_theme.py`."
            )
            continue
        actual_text = out_path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
        if actual_text != expected_text:
            violations.append(
                f"{rel_out}:1 [theme-codegen-drift] Generated theme artifact drifted from "
                f"resources/themes/vercel.css; run `python tools/import_tweakcn_theme.py`."
            )
    return violations


def _resolve_qmllint(root: Path) -> tuple[Path | None, list[str]]:
    import_paths: list[str] = []
    qmllint_bin: Path | None = None
    exe = "qmllint.exe" if sys.platform == "win32" else "qmllint"

    qt_dir_env = os.environ.get("QT_DIR", "").strip()
    if qt_dir_env:
        qt_dir = Path(qt_dir_env)
        cand = qt_dir / "bin" / exe
        if cand.is_file():
            qmllint_bin = cand
        if (qt_dir / "qml").is_dir():
            import_paths.append(str(qt_dir / "qml"))

    for ini_root in (root, REPO_ROOT):
        qmlls_ini = ini_root / ".qmlls.ini"
        if not qmlls_ini.is_file():
            continue
        for line in qmlls_ini.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("importPaths="):
                raw_paths = line.split("=", 1)[1].strip()
                sep = ";" if ";" in raw_paths else ":"
                for entry in raw_paths.split(sep):
                    entry = entry.strip()
                    if not entry:
                        continue
                    p = Path(entry)
                    if p.is_dir() and str(p) not in import_paths:
                        import_paths.append(str(p))
                    if qmllint_bin is None:
                        cand = p.parent / "bin" / exe
                        if cand.is_file():
                            qmllint_bin = cand
        if qmllint_bin is not None:
            break

    if qmllint_bin is None:
        on_path = shutil.which("qmllint")
        if on_path:
            qmllint_bin = Path(on_path)
            qt_qml = qmllint_bin.parent.parent / "qml"
            if qt_qml.is_dir() and str(qt_qml) not in import_paths:
                import_paths.append(str(qt_qml))

    build_qml = root / "build" / "qml"
    if build_qml.is_dir() and str(build_qml) not in import_paths:
        import_paths.append(str(build_qml))

    return qmllint_bin, import_paths


def check_qmllint(root: Path) -> list[str]:
    if not (root / ".qmllint.ini").is_file():
        return []
    qml_dir = root / "resources" / "qml"
    if not qml_dir.is_dir():
        return []
    qml_files = sorted(p for p in qml_dir.rglob("*.qml") if p.is_file())
    if not qml_files:
        return []

    qmllint_bin, import_paths = _resolve_qmllint(root)
    if qmllint_bin is None:
        return []

    cmd = [str(qmllint_bin), "--json", "-"]
    for inc in import_paths:
        cmd.extend(["-I", inc])
    cmd.extend(str(p) for p in qml_files)

    try:
        res = subprocess.run(
            cmd,
            cwd=str(root),
            capture_output=True,
            text=True,
            timeout=30,
        )
    except subprocess.TimeoutExpired:
        return ["resources/qml:1 [qmllint] qmllint timed out after 30s."]

    violations: list[str] = []
    stdout = res.stdout.strip()
    if stdout.startswith("{"):
        try:
            payload = json.loads(stdout)
            for entry in payload.get("files", []):
                fname = entry.get("filename", "")
                try:
                    rel = Path(fname).resolve().relative_to(root.resolve()).as_posix()
                except Exception:
                    rel = fname.replace("\\", "/")
                for warn in entry.get("warnings", []):
                    wtype = str(warn.get("type", "")).lower()
                    if wtype in {"warning", "critical", "fatal", "error"}:
                        line = warn.get("line", 1) or 1
                        wid = warn.get("id", "qmllint")
                        msg = str(warn.get("message", "")).strip()
                        violations.append(f"{rel}:{line} [qmllint] ({wid}) {msg}")
        except json.JSONDecodeError:
            if res.returncode != 0:
                violations.append(f"resources/qml:1 [qmllint] {(res.stderr or stdout).strip()}")
    elif res.returncode != 0:
        detail = (res.stderr or stdout or "qmllint exited non-zero").strip()
        violations.append(f"resources/qml:1 [qmllint] {detail}")

    return violations


def check_buf_contracts(root: Path) -> list[str]:
    if not (root / "buf.yaml").is_file():
        return []

    violations: list[str] = []
    try:
        buf_bin = _resolve_buf_binary(root)
    except Exception as exc:
        return [f"buf.yaml:1 [buf-lint] Failed to locate or fetch buf CLI: {exc}"]

    if buf_bin is None:
        return ["buf.yaml:1 [buf-lint] buf CLI not found and scripts/fetch_buf.py unavailable."]

    lint_res = subprocess.run(
        [str(buf_bin), "lint"],
        cwd=str(root),
        capture_output=True,
        text=True,
        timeout=60,
    )
    if lint_res.returncode != 0:
        detail = (lint_res.stdout + "\n" + lint_res.stderr).strip()
        for line in detail.splitlines() or ["buf lint failed"]:
            violations.append(f"buf.yaml:1 [buf-lint] {line.strip()}")

    has_git_contracts = False
    if (root / ".git").exists():
        probe = subprocess.run(
            ["git", "cat-file", "-e", "HEAD:contracts"],
            cwd=str(root),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=15,
        )
        has_git_contracts = probe.returncode == 0

    if has_git_contracts:
        brk_res = subprocess.run(
            [str(buf_bin), "breaking", "--against", ".git#subdir=contracts"],
            cwd=str(root),
            capture_output=True,
            text=True,
            timeout=60,
        )
        if brk_res.returncode != 0:
            detail = (brk_res.stdout + "\n" + brk_res.stderr).strip()
            for line in detail.splitlines() or ["buf breaking failed"]:
                violations.append(f"buf.yaml:1 [buf-breaking] {line.strip()}")

    gen_dir = root / "gen"
    if (root / "buf.gen.yaml").is_file() and gen_dir.is_dir():
        input_digest = _contracts_input_digest(root)
        manifest_path = root / "build" / "deps" / "buf" / "codegen_manifest.json"
        expected: dict[str, str] | None = None

        if (root / "build").is_dir() and manifest_path.is_file():
            try:
                cached = json.loads(manifest_path.read_text(encoding="utf-8"))
                if (
                    isinstance(cached, dict)
                    and cached.get("input_digest") == input_digest
                    and isinstance(cached.get("files"), dict)
                    and cached["files"]
                ):
                    expected = {str(k): str(v) for k, v in cached["files"].items()}
            except (OSError, json.JSONDecodeError):
                expected = None

        if expected is None:
            with tempfile.TemporaryDirectory() as tmp:
                tmp_root = Path(tmp)
                gen_res: subprocess.CompletedProcess[str] | None = None
                for attempt in range(3):
                    out_gen = tmp_root / "gen"
                    if out_gen.exists():
                        shutil.rmtree(out_gen)
                    gen_res = subprocess.run(
                        [str(buf_bin), "generate", "-o", str(tmp_root)],
                        cwd=str(root),
                        capture_output=True,
                        text=True,
                        timeout=120,
                    )
                    if gen_res.returncode == 0:
                        break
                    if attempt < 2:
                        time.sleep(1.5 * (attempt + 1))

                if gen_res is None or gen_res.returncode != 0:
                    detail = ((gen_res.stderr or gen_res.stdout) if gen_res else "buf generate failed").strip()
                    violations.append(f"buf.gen.yaml:1 [buf-codegen-drift] buf generate failed: {detail}")
                else:
                    expected = _normalized_hash_map(tmp_root / "gen")
                    if (root / "build").is_dir() and expected:
                        manifest_path.parent.mkdir(parents=True, exist_ok=True)
                        manifest_path.write_text(
                            json.dumps({"input_digest": input_digest, "files": expected}, indent=2) + "\n",
                            encoding="utf-8",
                        )

        if expected is not None:
            actual = _normalized_hash_map(gen_dir)
            missing = sorted(set(expected) - set(actual))
            extra = sorted(set(actual) - set(expected))
            changed = sorted(k for k in set(expected) & set(actual) if expected[k] != actual[k])
            for rel in missing:
                violations.append(
                    f"gen/{rel}:1 [buf-codegen-drift] Missing generated file; run `buf generate`."
                )
            for rel in extra:
                violations.append(
                    f"gen/{rel}:1 [buf-codegen-drift] Unexpected stale generated file; run `buf generate`."
                )
            for rel in changed:
                violations.append(
                    f"gen/{rel}:1 [buf-codegen-drift] Generated file drifted from contracts/; run `buf generate`."
                )

    return violations


def _is_hard_banned_spdx(spdx: str) -> bool:
    s = spdx.strip()
    if not s:
        return True
    low = s.lower()
    if low in {"proprietary", "commercial", "unlicensed"}:
        return True
    if re.search(r"\b(?:agpl|sspl|busl)\b", low):
        return True
    # Standalone GPL (not LGPL) without an explicit linking/GCC exception.
    if re.search(r"(?<![a-z])gpl\b", low) and "exception" not in low:
        return True
    return False


def _extract_lua_top_level_strings(arg_text: str) -> list[str]:
    result: list[str] = []
    brace_depth = 0
    i = 0
    n = len(arg_text)
    while i < n:
        ch = arg_text[i]
        if ch == "{":
            brace_depth += 1
            i += 1
        elif ch == "}":
            if brace_depth > 0:
                brace_depth -= 1
            i += 1
        elif ch in {"'", '"'}:
            quote = ch
            i += 1
            start = i
            while i < n and arg_text[i] != quote:
                if arg_text[i] == "\\" and i + 1 < n:
                    i += 2
                else:
                    i += 1
            if brace_depth == 0:
                result.append(arg_text[start:i])
            i += 1
        else:
            i += 1
    return result


def _normalize_xmake_pkg_name(spec: str) -> str:
    token = re.split(r"[\s<>=~^]", spec.strip(), maxsplit=1)[0]
    if "::" in token:
        token = token.split("::", 1)[1]
    return token.strip()


def check_dependency_licenses(root: Path, xmake_text: str | None) -> list[str]:
    violations: list[str] = []
    manifest_rel = "schema/dependency-licenses.json"
    manifest_path = root / manifest_rel

    allowed_any: set[str] = set(DEFAULT_ALLOWED_STATIC_OR_DYNAMIC_SPDX)
    allowed_dynamic: set[str] = set(DEFAULT_ALLOWED_DYNAMIC_ONLY_SPDX)
    banned: set[str] = set(DEFAULT_BANNED_SPDX)
    registry: dict[str, dict[str, str]] | None = None

    if manifest_path.is_file():
        registry = {}
        try:
            data = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            violations.append(
                f"{manifest_rel}:1 [dependency-license] Invalid JSON in dependency license registry: {exc}."
            )
            return violations

        if not isinstance(data, dict):
            violations.append(
                f"{manifest_rel}:1 [dependency-license] Registry root must be a JSON object."
            )
            return violations

        policy = data.get("policy")
        if not isinstance(policy, dict):
            violations.append(
                f"{manifest_rel}:1 [dependency-license] Missing 'policy' object in registry."
            )
        else:
            raw_any = policy.get("allowed_static_or_dynamic")
            raw_dyn = policy.get("allowed_dynamic_only")
            raw_ban = policy.get("banned")
            if isinstance(raw_any, list) and all(isinstance(x, str) for x in raw_any):
                allowed_any = set(raw_any)
            else:
                violations.append(
                    f"{manifest_rel}:1 [dependency-license] policy.allowed_static_or_dynamic must be a string list."
                )
            if isinstance(raw_dyn, list) and all(isinstance(x, str) for x in raw_dyn):
                allowed_dynamic = set(raw_dyn)
            else:
                violations.append(
                    f"{manifest_rel}:1 [dependency-license] policy.allowed_dynamic_only must be a string list."
                )
            if isinstance(raw_ban, list) and all(isinstance(x, str) for x in raw_ban):
                banned = set(raw_ban) | set(DEFAULT_BANNED_SPDX)
            else:
                violations.append(
                    f"{manifest_rel}:1 [dependency-license] policy.banned must be a string list."
                )

            for lic in sorted(allowed_any | allowed_dynamic):
                if _is_hard_banned_spdx(lic) or lic in banned:
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Strong-copyleft or proprietary license "
                        f"'{lic}' cannot be listed as allowed; remove it from policy."
                    )

        deps = data.get("dependencies")
        if not isinstance(deps, list):
            violations.append(
                f"{manifest_rel}:1 [dependency-license] Missing 'dependencies' array in registry."
            )
        else:
            for item in deps:
                if not isinstance(item, dict):
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Each dependency entry must be an object."
                    )
                    continue
                name = str(item.get("name", "")).strip()
                spdx = str(item.get("spdx", "")).strip()
                linking = str(item.get("linking", "")).strip()
                if not name or not spdx or not linking:
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Dependency entry '{name or '<unnamed>'}' "
                        f"must specify non-empty 'name', 'spdx', and 'linking'."
                    )
                    continue
                if name in registry:
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Duplicate dependency '{name}' in registry."
                    )
                    continue
                registry[name] = {"spdx": spdx, "linking": linking}

                if linking not in VALID_DEPENDENCY_LINKING:
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Dependency '{name}' has invalid linking "
                        f"'{linking}'; use one of {sorted(VALID_DEPENDENCY_LINKING)}."
                    )
                if _is_hard_banned_spdx(spdx) or spdx in banned:
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Banned license '{spdx}' for dependency "
                        f"'{name}'; strong-copyleft (GPL/AGPL/SSPL) and proprietary libraries are forbidden."
                    )
                elif spdx in allowed_dynamic:
                    if linking != "dynamic":
                        violations.append(
                            f"{manifest_rel}:1 [dependency-license] Weak-copyleft dependency '{name}' "
                            f"({spdx}) must use linking='dynamic' (DLL/SO), not '{linking}'."
                        )
                elif spdx not in allowed_any:
                    violations.append(
                        f"{manifest_rel}:1 [dependency-license] Unapproved SPDX license '{spdx}' for "
                        f"dependency '{name}'; choose a permissive license or dynamically linked LGPL/MPL."
                    )

    if xmake_text is None:
        return violations

    current_pkg: str | None = None
    pkg_start_line = 0
    pkg_license: str | None = None
    pkg_license_line = 0
    pkg_has_static_build = False

    for idx, raw in enumerate(xmake_text.splitlines(), 1):
        code = raw.split("--", 1)[0]

        m_pkg = XMAKE_PACKAGE_START_RE.search(code)
        if m_pkg:
            current_pkg = m_pkg.group(1).strip()
            pkg_start_line = idx
            pkg_license = None
            pkg_license_line = 0
            pkg_has_static_build = False

        if current_pkg is not None and XMAKE_STATIC_BUILD_RE.search(code):
            pkg_has_static_build = True

        m_lic = XMAKE_SET_LICENSE_RE.search(code)
        if m_lic:
            spdx = m_lic.group(1).strip()
            if current_pkg is not None:
                pkg_license = spdx
                pkg_license_line = idx
            if _is_hard_banned_spdx(spdx) or spdx in banned:
                violations.append(
                    f"xmake.lua:{idx} [dependency-license] Banned license '{spdx}' in set_license(); "
                    f"strong-copyleft (GPL/AGPL/SSPL) and proprietary libraries are forbidden."
                )
            elif spdx not in allowed_any and spdx not in allowed_dynamic:
                violations.append(
                    f"xmake.lua:{idx} [dependency-license] Unapproved SPDX license '{spdx}' in set_license(); "
                    f"use an approved license from {manifest_rel}."
                )

        if current_pkg is not None and XMAKE_PACKAGE_END_RE.search(code):
            if pkg_license is None:
                violations.append(
                    f"xmake.lua:{pkg_start_line} [dependency-license] Custom package '{current_pkg}' "
                    f"must declare set_license(\"<SPDX>\") and register in {manifest_rel}."
                )
            else:
                if pkg_license in allowed_dynamic and pkg_has_static_build:
                    violations.append(
                        f"xmake.lua:{pkg_license_line} [dependency-license] Weak-copyleft package "
                        f"'{current_pkg}' ({pkg_license}) cannot build statically; enable shared library linking."
                    )
                if registry is None:
                    violations.append(
                        f"xmake.lua:{pkg_start_line} [dependency-license] Missing {manifest_rel} "
                        f"to verify package '{current_pkg}'."
                    )
                elif current_pkg not in registry:
                    violations.append(
                        f"xmake.lua:{pkg_start_line} [dependency-license] Custom package '{current_pkg}' "
                        f"is missing from {manifest_rel}; register its verified SPDX license and linking mode."
                    )
                elif registry[current_pkg]["spdx"] != pkg_license:
                    violations.append(
                        f"xmake.lua:{pkg_license_line} [dependency-license] Package '{current_pkg}' declares "
                        f"'{pkg_license}' in xmake.lua but '{registry[current_pkg]['spdx']}' in {manifest_rel}."
                    )
            current_pkg = None

        m_req = XMAKE_ADD_REQUIRES_RE.search(code)
        if m_req:
            specs = _extract_lua_top_level_strings(m_req.group(1))
            for spec in specs:
                pkg_name = _normalize_xmake_pkg_name(spec)
                if not pkg_name:
                    continue
                if registry is None:
                    violations.append(
                        f"xmake.lua:{idx} [dependency-license] Missing {manifest_rel} for add_requires('{pkg_name}')."
                    )
                elif pkg_name not in registry:
                    violations.append(
                        f"xmake.lua:{idx} [dependency-license] Unregistered dependency '{pkg_name}'; "
                        f"verify its SPDX license and add it to {manifest_rel}."
                    )
                else:
                    reg_spdx = registry[pkg_name]["spdx"]
                    if reg_spdx in allowed_dynamic and XMAKE_STATIC_BUILD_RE.search(code):
                        violations.append(
                            f"xmake.lua:{idx} [dependency-license] Weak-copyleft dependency '{pkg_name}' "
                            f"({reg_spdx}) cannot be statically linked; remove shared = false."
                        )

    return violations


def _extract_xmake_production_binaries(xmake_text: str) -> set[str]:
    targets: set[str] = set()
    cur_name: str | None = None
    cur_kind: str | None = None
    cur_non_default = False

    for raw in xmake_text.splitlines():
        code = raw.split("--", 1)[0]
        m_start = XMAKE_TARGET_START_RE.search(code)
        if m_start:
            cur_name = m_start.group(1).strip()
            cur_kind = None
            cur_non_default = False
            continue
        if cur_name is None:
            continue
        m_kind = XMAKE_SET_KIND_RE.search(code)
        if m_kind:
            cur_kind = m_kind.group(1).strip()
        if XMAKE_DEFAULT_FALSE_RE.search(code):
            cur_non_default = True
        if XMAKE_TARGET_END_RE.search(code):
            if (
                cur_kind == "binary"
                and not cur_non_default
                and not cur_name.endswith(("_tests", "_bench"))
            ):
                targets.add(cur_name)
            cur_name = None
            cur_kind = None
            cur_non_default = False
    return targets


def _strip_c4_comment(line: str) -> str:
    in_quote: str | None = None
    i = 0
    n = len(line)
    while i < n:
        ch = line[i]
        if in_quote:
            if ch == "\\" and i + 1 < n:
                i += 2
                continue
            if ch == in_quote:
                in_quote = None
            i += 1
            continue
        if ch in {"'", '"'}:
            in_quote = ch
            i += 1
            continue
        if ch == "/" and i + 1 < n and line[i + 1] == "/":
            return line[:i]
        i += 1
    return line


def _brace_delta(code: str) -> int:
    in_quote: str | None = None
    delta = 0
    i = 0
    n = len(code)
    while i < n:
        ch = code[i]
        if in_quote:
            if ch == "\\" and i + 1 < n:
                i += 2
                continue
            if ch == in_quote:
                in_quote = None
            i += 1
            continue
        if ch in {"'", '"'}:
            in_quote = ch
        elif ch == "{":
            delta += 1
        elif ch == "}":
            delta -= 1
        i += 1
    return delta


def check_architecture_drift(root: Path, xmake_text: str | None) -> list[str]:
    arch_dir = root / "docs" / "architecture"
    if not arch_dir.is_dir():
        return []

    c4_files = sorted(arch_dir.glob("*.c4"))
    if not c4_files:
        return [
            "docs/architecture:1 [architecture-drift] docs/architecture/ exists without any .c4 model file."
        ]

    violations: list[str] = []
    all_anchored_paths: set[str] = set()
    implemented_targets: dict[str, tuple[str, int]] = {}

    for c4_path in c4_files:
        rel = c4_path.relative_to(root).as_posix()
        lines = c4_path.read_text(encoding="utf-8", errors="replace").splitlines()

        depth = 0
        model_depth: int | None = None
        elem_stack: list[dict[str, object]] = []
        meta_depth: int | None = None

        for idx, raw in enumerate(lines, 1):
            code = _strip_c4_comment(raw)
            stripped = code.strip()
            delta = _brace_delta(code)

            if model_depth is None and re.match(r"^model\s*\{", stripped):
                model_depth = depth + 1
                depth += delta
                continue

            if model_depth is not None:
                if meta_depth is not None and elem_stack:
                    m_kv = C4_METADATA_KV_RE.match(code)
                    if m_kv:
                        key, val = m_kv.group(1), m_kv.group(2)
                        cur_elem = elem_stack[-1]
                        if key in C4_PATH_METADATA_KEYS:
                            paths_list = cur_elem["paths"]
                            assert isinstance(paths_list, list)
                            for part in val.split(","):
                                cleaned = part.strip().replace("\\", "/")
                                if cleaned:
                                    paths_list.append((cleaned, idx))
                        elif key == "target":
                            targets_list = cur_elem["targets"]
                            assert isinstance(targets_list, list)
                            for part in val.split(","):
                                cleaned = part.strip()
                                if cleaned:
                                    targets_list.append((cleaned, idx))
                else:
                    if elem_stack and re.match(r"^metadata\s*\{", stripped):
                        meta_depth = depth + 1
                    else:
                        m_elem = C4_ELEMENT_DECL_RE.match(code)
                        if m_elem and "{" in code:
                            elem_stack.append(
                                {
                                    "id": m_elem.group(1),
                                    "kind": m_elem.group(2),
                                    "line": idx,
                                    "depth": depth + 1,
                                    "tags": set(),
                                    "paths": [],
                                    "targets": [],
                                }
                            )
                        elif elem_stack:
                            m_tag = C4_TAG_RE.match(code)
                            if m_tag:
                                tags_set = elem_stack[-1]["tags"]
                                assert isinstance(tags_set, set)
                                tags_set.add(m_tag.group(1))

            depth += delta

            if meta_depth is not None and depth < meta_depth:
                meta_depth = None

            while elem_stack and depth < int(elem_stack[-1]["depth"]):
                elem = elem_stack.pop()
                elem_id = str(elem["id"])
                elem_kind = str(elem["kind"])
                elem_line = int(elem["line"])
                tags = elem["tags"]
                paths = elem["paths"]
                targets = elem["targets"]
                assert isinstance(tags, set) and isinstance(paths, list) and isinstance(targets, list)

                for path_str, line_no in paths:
                    norm = path_str.rstrip("/")
                    target_path = root / norm
                    if not target_path.exists():
                        violations.append(
                            f"{rel}:{line_no} [architecture-drift] Stale path '{path_str}' on element "
                            f"'{elem_id}' does not exist; update docs/architecture/*.c4 to match the codebase."
                        )
                    else:
                        all_anchored_paths.add(norm)

                if "implemented" in tags:
                    if elem_kind in C4_CODE_ELEMENT_KINDS and not paths:
                        violations.append(
                            f"{rel}:{elem_line} [architecture-drift] Implemented element '{elem_id}' ({elem_kind}) "
                            f"must anchor to real repo files in metadata {{ files/entry '...' }}."
                        )
                    for t_name, line_no in targets:
                        implemented_targets[t_name] = (rel, line_no)

            if model_depth is not None and depth < model_depth:
                model_depth = None

    if xmake_text is not None:
        prod_bins = _extract_xmake_production_binaries(xmake_text)
        for bin_name in sorted(prod_bins):
            if bin_name not in implemented_targets:
                violations.append(
                    f"xmake.lua:1 [architecture-drift] Production binary target '{bin_name}' is not anchored in "
                    f"docs/architecture/*.c4; add metadata {{ target '{bin_name}' }} to an #implemented element."
                )
        for t_name, (t_rel, t_line) in sorted(implemented_targets.items()):
            if t_name not in prod_bins:
                violations.append(
                    f"{t_rel}:{t_line} [architecture-drift] Architecture target '{t_name}' does not match any "
                    f"production binary target in xmake.lua."
                )

    for sub_root_rel in C4_SUBSYSTEM_ROOTS:
        sub_root = root / sub_root_rel
        if not sub_root.is_dir():
            continue
        for child in sorted(sub_root.iterdir()):
            if not child.is_dir() or child.name.startswith(".") or child.name == "__pycache__":
                continue
            has_source = any(
                p.is_file() and p.suffix in {".h", ".hpp", ".cpp", ".cc"}
                for p in child.rglob("*")
            )
            if not has_source:
                continue
            sub_rel = child.relative_to(root).as_posix()
            covered = any(
                ap == sub_rel or ap.startswith(sub_rel + "/")
                for ap in all_anchored_paths
            )
            if not covered:
                violations.append(
                    f"{sub_rel}:1 [architecture-drift] Source subsystem '{sub_rel}' is not mapped in "
                    f"docs/architecture/*.c4; anchor it under metadata {{ files '...' }}."
                )

    return violations


def lint_repo(root: Path) -> list[str]:
    violations: list[str] = []
    term_rules = load_canonical_term_rules(root)
    xmake_path = root / "xmake.lua"
    xmake_text: str | None = xmake_path.read_text(encoding="utf-8", errors="replace") if xmake_path.is_file() else None
    registered_shaders: set[str] | None = _extract_xmake_shaders(xmake_text) if xmake_text is not None else None

    for path in iter_files(root):
        rel = path.relative_to(root).as_posix()

        # 1. Hard ban on CMakeLists.txt anywhere
        if path.name.lower() == "cmakelists.txt":
            violations.append(
                f"{rel}:1 [no-cmake] CMakeLists.txt is banned; configure builds strictly in xmake.lua."
            )
            continue

        # 2. Check xmake.lua for GPL-only Qt modules, banned patterns, and tombstone comments
        if rel == "xmake.lua":
            text = path.read_text(encoding="utf-8", errors="replace")
            xmake_text = text
            for idx, raw in enumerate(text.splitlines(), 1):
                if "--" in raw:
                    code = raw.split("--", 1)[0]
                else:
                    code = raw
                if GPL_QT_MODULES_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [no-gpl-qt] GPL-only Qt module is banned; stick to LGPLv3 Qt6 modules."
                    )
                if NLOHMANN_JSON_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [no-nlohmann-json] nlohmann_json is banned; use glaze via castor_json."
                    )
                for pat, msg in BANNED_STACK_PATTERNS:
                    if pat.search(code):
                        violations.append(f"{rel}:{idx} [banned-api] {msg}")
            violations.extend(check_tombstones(rel, text, comment_style="lua"))
            violations.extend(check_internal_jargon(rel, text, comment_style="lua"))
            continue

        # 3. Check C++ / C# sources under src/ and tests/
        if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".cs"}:
            text = path.read_text(encoding="utf-8", errors="replace")
            if rel.startswith("src/"):
                for idx, raw in enumerate(text.splitlines(), 1):
                    code = strip_line_comment(raw)
                    for pat, msg in BANNED_STACK_PATTERNS:
                        if pat.search(code):
                            violations.append(f"{rel}:{idx} [banned-api] {msg}")
                if path.suffix in {".h", ".hpp", ".cpp", ".cc"}:
                    violations.extend(check_no_qt_in_core(rel, text))
                    violations.extend(check_single_win_utf8(rel, text))
                    violations.extend(check_slim_entrypoint(rel, text))
                    violations.extend(check_file_size_budget(rel, text))
                    violations.extend(check_no_handrolled_cli(rel, text))
                    violations.extend(check_no_raw_fprintf_in_runtime(rel, text))
                    violations.extend(check_platform_isolation(rel, text))
                    violations.extend(check_cpp_aesthetic_hardcoding(rel, text))
            if path.suffix in {".h", ".hpp", ".cpp", ".cc"}:
                violations.extend(check_json_stack_discipline(rel, text))
            violations.extend(check_tombstones(rel, text, comment_style="c"))
            violations.extend(check_internal_jargon(rel, text, comment_style="c"))
            violations.extend(check_canonical_terms(rel, text, term_rules))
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
                if QML_UI_FLUFF_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [no-ui-fluff] Unsolicited UI helper caption or keyboard tutorial hint is banned; "
                        f"keep controls self-evident without instructional copy."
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
                    if QML_HARDCODED_FONT_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-hardcoded-font] Hardcoded font family outside Theme.qml; "
                            f"use Theme.uiFont, Theme.monoFont, or terminalPrefs.fontFamily."
                        )
                    if QML_MAGIC_DURATION_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-magic-motion] Hardcoded animation duration outside Theme.qml; "
                            f"use Theme.motion* duration tokens."
                        )
                    if QML_MAGIC_BEZIER_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-magic-easing] Inline bezierCurve array outside Theme.qml; "
                            f"use Theme.ease*Curve tokens."
                        )
                if rel.startswith("resources/qml/panels/") and QML_MATERIAL_IMPORT_RE.search(code):
                    violations.append(
                        f"{rel}:{idx} [qml-m3-layering] Panels must not import Qcm.Material directly; "
                        f"compose Theme.qml, VectorIcon, and resources/qml/ui/ primitives instead."
                    )
                if not rel.startswith("resources/qml/ui/"):
                    if QML_RAW_SCROLLBAR_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-raw-scrollbar] Raw ScrollBar is banned outside resources/qml/ui/; "
                            f"use CastorScrollBar for consistent overlay scrollbars."
                        )
                    if QML_RAW_POPUP_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-raw-popup] Raw Popup is banned outside resources/qml/ui/; "
                            f"use CastorPopup for unified spring physics and elevation shadow."
                        )
                    if QML_RAW_TOOLTIP_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-raw-tooltip] Raw ToolTip is banned outside resources/qml/ui/; "
                            f"use CastorTooltip or CastorIconButton.tooltipText."
                        )
                    if QML_RAW_MENU_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-raw-menu] Raw Menu is banned outside resources/qml/ui/; "
                            f"use Main.qml's shared CastorContextMenu via contextMenuHost.openContextMenu()."
                        )
                    if QML_RAW_SCRIM_RE.search(code):
                        violations.append(
                            f"{rel}:{idx} [qml-no-raw-popup-backdrop] Manual modalScrim overlay is banned outside "
                            f"resources/qml/ui/; host modals inside CastorPopup."
                        )

            violations.extend(check_file_size_budget(rel, text))
            violations.extend(check_qml_accessibility(path, rel, lines))
            violations.extend(check_qml_idle_gpu_burn(rel, text))
            violations.extend(check_qml_timer_animation(rel, text))
            violations.extend(check_no_fake_input_chrome(rel, text))
            violations.extend(check_qml_static_pane_divider(rel, text))
            violations.extend(check_qml_shader_registered(root, rel, text, registered_shaders))
            violations.extend(check_tombstones(rel, text, comment_style="c"))
            violations.extend(check_internal_jargon(rel, text, comment_style="c"))
            violations.extend(check_canonical_terms(rel, text, term_rules))
            continue

        # 5. Check Python scripts (excluding linter & its own unit tests)
        if path.suffix == ".py" and rel not in LINTER_SELF_FILES:
            text = path.read_text(encoding="utf-8", errors="replace")
            violations.extend(check_tombstones(rel, text, comment_style="hash"))
            violations.extend(check_internal_jargon(rel, text, comment_style="hash"))
            violations.extend(check_canonical_terms(rel, text, term_rules))
            continue

        # 6. Check every Markdown doc in the repository for tombstones, stage narration, and volatile directory trees
        if path.suffix == ".md":
            text = path.read_text(encoding="utf-8", errors="replace")
            violations.extend(check_markdown_doc(rel, text))
            violations.extend(check_canonical_terms(rel, text, term_rules))

    violations.extend(check_dependency_licenses(root, xmake_text))
    violations.extend(check_architecture_drift(root, xmake_text))
    violations.extend(check_skill_ref_drift(root))
    violations.extend(check_qml_panel_manifest(root))
    violations.extend(check_qml_m3_foundation(root))
    violations.extend(check_markdown_style_config(root))
    violations.extend(check_theme_codegen(root))
    violations.extend(check_qmllint(root))
    violations.extend(check_buf_contracts(root))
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
