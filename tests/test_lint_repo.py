#!/usr/bin/env python3
"""Self-tests proving every lint_repo.py rule fails on a real violation."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import lint_repo


class TestLintRepo(unittest.TestCase):
    def _run_on_tree(self, files: dict[str, str]) -> list[str]:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel, content in files.items():
                p = root / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(content, encoding="utf-8")
            return lint_repo.lint_repo(root)

    def test_catches_cmake(self) -> None:
        v = self._run_on_tree({"CMakeLists.txt": "project(bad)\n"})
        self.assertTrue(any("[no-cmake]" in x for x in v), v)

    def test_catches_gpl_qt_module(self) -> None:
        v = self._run_on_tree({"xmake.lua": 'add_frameworks("QtCore", "QtCharts")\n'})
        self.assertTrue(any("[no-gpl-qt]" in x for x in v), v)

    def test_catches_empty_working_set_and_personal_path(self) -> None:
        v = self._run_on_tree({
            "src/platform/bad.cpp": (
                'void f() { EmptyWorkingSet(0); const char *p = "C:\\\\Users\\\\alice\\\\x"; }\n'
            )
        })
        self.assertEqual(len(v), 2, v)

    def test_catches_qml_shapes_emoji_hex_and_missing_a11y(self) -> None:
        v = self._run_on_tree({
            "resources/qml/panels/Bad.qml": (
                'import QtQuick\n'
                'import QtQuick.Shapes\n'
                'Rectangle {\n'
                '    color: "#FFFFFF"\n'
                '    Text { text: "🚀" }\n'
                '    MouseArea {\n'
                '        onClicked: {\n'
                '            console.log(1)\n'
                '        }\n'
                '    }\n'
                '}\n'
            )
        })
        tags = {line.split("[", 1)[1].split("]", 1)[0] for line in v}
        self.assertEqual(tags, {"no-qtquick-shapes", "theme-tokens-only", "no-emoji-ui", "qml-a11y"})

    def test_allows_theme_colors_and_accessible_control(self) -> None:
        v = self._run_on_tree({
            "resources/qml/Theme.qml": 'pragma Singleton\nimport QtQuick\nQtObject { readonly property color bg: "#FFFFFF" }\n',
            "resources/qml/panels/Good.qml": (
                'import QtQuick\n'
                'import Castor 1.0\n'
                'import "../ui"\n'
                'Rectangle {\n'
                '    objectName: "btn_ok"\n'
                '    Accessible.role: Accessible.Button\n'
                '    Accessible.name: "OK"\n'
                '    color: Theme.bg\n'
                '    CastorIconButton {\n'
                '        objectName: "btn_plus"\n'
                '        accessibleName: "Add"\n'
                '        onClicked: console.log(1)\n'
                '    }\n'
                '    MouseArea {\n'
                '        onClicked: {\n'
                '            console.log(1)\n'
                '        }\n'
                '    }\n'
                '}\n'
            ),
        })
        self.assertEqual(v, [])

    def test_catches_unlabeled_castor_ui_control(self) -> None:
        v = self._run_on_tree({
            "resources/qml/panels/BadUi.qml": (
                'import QtQuick\n'
                'import "../ui"\n'
                'CastorIconButton {\n'
                '    iconName: "plus"\n'
                '    onClicked: console.log(1)\n'
                '}\n'
            ),
        })
        self.assertTrue(any("[qml-a11y]" in x and "accessibleName" in x for x in v), v)

    def test_catches_bilingual_tombstones_and_dir_tree(self) -> None:
        v = self._run_on_tree({
            "README.md": (
                "# Castor\n\n"
                "## 当前已落地（v0.1 奠基版）\n"
                "已移除旧版 mock 数据。\n\n"
                "## 目录结构\n"
                "```\n"
                "├── src/\n"
                "└── resources/\n"
                "```\n"
            ),
            "src/app.cpp": (
                "// Replaced the old SplitView; previously used to crash here (zero mock data)\n"
                "void run() {}\n"
            ),
            "resources/qml/panels/Good.qml": (
                "import QtQuick\n"
                '// Migrated from legacy UI; zero "休眠"\n'
                "Item {}\n"
            ),
        })
        self.assertTrue(any("README.md:3 [no-tombstones]" in x for x in v), v)
        self.assertTrue(any("README.md:4 [no-tombstones]" in x for x in v), v)
        self.assertTrue(any("README.md:6 [no-dir-tree]" in x for x in v), v)
        self.assertTrue(any("README.md:8 [no-dir-tree]" in x for x in v), v)
        self.assertTrue(any("src/app.cpp:1 [no-tombstones]" in x for x in v), v)
        self.assertTrue(any("resources/qml/panels/Good.qml:2 [no-tombstones]" in x for x in v), v)

    def test_allows_timeless_docs_and_engineering_comments(self) -> None:
        v = self._run_on_tree({
            "README.md": (
                "# Castor\n\n"
                "Native Windows AI coding agent workbench and GPU terminal.\n\n"
                "## Build & Run\n\n"
                "```powershell\n"
                "xmake build -j 4\n"
                "```\n"
            ),
            "src/terminal/conpty.cpp": (
                "// Launch suspended so Job Object binds before any child process spawns.\n"
                "void start() {}\n"
            ),
            "resources/qml/panels/Clean.qml": (
                "import QtQuick\n"
                "// Colored monogram badge palette for local project rows.\n"
                "Item {}\n"
            ),
        })
        self.assertEqual(v, [])

    def test_catches_internal_jargon_and_opaque_references(self) -> None:
        v = self._run_on_tree({
            "src/agents/driver.cpp": (
                "// Reject shell metacharacters (Orca security guard)\n"
                "// Launch structured JSON-RPC app-server (Orca pattern)\n"
                "// Orca stopped-tombstone guard for trailing deltas\n"
                "// Coalesce deltas up to 64KB per Orca merging rules\n"
                "void dispatch() {}\n"
            ),
            "resources/qml/panels/Sidebar.qml": (
                "import QtQuick\n"
                "// Orca-style monogram badge\n"
                "Item {}\n"
            ),
            "tests/helper.py": (
                '"""Helper script (poteto-mode Level 3 cage)."""\n'
                "# Run via pstack workflow harness\n"
                "x = 1\n"
            ),
            "docs/notes.md": (
                "# Architecture\n"
                "Built with poteto-mode and pstack checks.\n"
            ),
        })
        self.assertTrue(any("src/agents/driver.cpp:1 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("src/agents/driver.cpp:2 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("src/agents/driver.cpp:3 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("src/agents/driver.cpp:4 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("resources/qml/panels/Sidebar.qml:2 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("tests/helper.py:1 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("tests/helper.py:2 [no-internal-jargon]" in x for x in v), v)
        self.assertTrue(any("docs/notes.md:2 [no-internal-jargon]" in x for x in v), v)

    def test_catches_ambiguous_glossary_terms(self) -> None:
        v = self._run_on_tree({
            "resources/qml/panels/BadTerms.qml": (
                'import QtQuick\n'
                'Item {\n'
                '    objectName: "RightSplit"\n'
                '    property string roleName: "StatusBar"\n'
                '}\n'
            ),
            "src/ui/bad_terms.cpp": (
                "// InspectorDrawer hosts the ActivityRail.\n"
                "void layout() {}\n"
            ),
            "README.md": (
                "# Castor\n"
                "支持递归分屏网格与生命周期钩子。\n"
            ),
        })
        self.assertTrue(any("BadTerms.qml:3 [canonical-terms]" in x and "'SecondarySidebar'" in x for x in v), v)
        self.assertTrue(any("BadTerms.qml:4 [canonical-terms]" in x and "'SidebarFooter'" in x for x in v), v)
        self.assertTrue(any("bad_terms.cpp:1 [canonical-terms]" in x and "'SecondarySidebar'" in x for x in v), v)
        self.assertTrue(any("bad_terms.cpp:1 [canonical-terms]" in x and "'ActivityBar'" in x for x in v), v)
        self.assertTrue(any("README.md:2 [canonical-terms]" in x and "'SplitView'" in x for x in v), v)
        self.assertTrue(any("README.md:2 [canonical-terms]" in x and "'Hook'" in x for x in v), v)

    def test_catches_qt_include_in_zero_qt_modules(self) -> None:
        v = self._run_on_tree({
            "src/cli/main.cpp": '#include <QString>\nint main() { return 0; }\n',
            "src/core/storage/runtime_store.h": '#include <QtCore/QByteArray>\nstruct Store {};\n',
            "src/runtime/foo.h": '#include <QObject>\nstruct Foo {};\n',
            "src/runtime/drivers/bar.cpp": '#include <QProcess>\nvoid run() {}\n',
        })
        self.assertTrue(any("src/cli/main.cpp:1 [no-qt-in-core]" in x for x in v), v)
        self.assertTrue(any("src/core/storage/runtime_store.h:1 [no-qt-in-core]" in x for x in v), v)
        self.assertTrue(any("src/runtime/foo.h:1 [no-qt-in-core]" in x for x in v), v)
        self.assertTrue(any("src/runtime/drivers/bar.cpp:1 [no-qt-in-core]" in x for x in v), v)

    def test_allows_pure_cpp_in_zero_qt_modules_and_qt_in_ui_bridge(self) -> None:
        v = self._run_on_tree({
            "src/cli/main.cpp": '#include <string>\n#include <vector>\nint main() { return 0; }\n',
            "src/core/storage/async_writer.cpp": '#include <fstream>\nvoid flush_log() {}\n',
            "src/app/bridge/ui_adapter.cpp": '#include <QString>\nvoid adapt() {}\n',
        })
        self.assertEqual(v, [])

    def test_catches_duplicate_win32_utf8_helpers(self) -> None:
        v = self._run_on_tree({
            "src/runtime/main.cpp": (
                "int f() { return MultiByteToWideChar(CP_UTF8, 0, \"a\", 1, nullptr, 0); }\n"
            ),
            "src/core/storage/runtime_store.cpp": (
                "int g() { return WideCharToMultiByte(CP_UTF8, 0, L\"a\", 1, nullptr, 0, nullptr, nullptr); }\n"
            ),
            "src/platform/win_utf8.h": (
                "inline int ok() { return MultiByteToWideChar(CP_UTF8, 0, \"a\", 1, nullptr, 0); }\n"
            ),
        })
        self.assertTrue(
            any("src/runtime/main.cpp:1 [single-win-utf8]" in x and "platform/win_utf8.h" in x for x in v),
            v,
        )
        self.assertTrue(
            any("src/core/storage/runtime_store.cpp:1 [single-win-utf8]" in x for x in v),
            v,
        )
        self.assertFalse(any(x.startswith("src/platform/win_utf8.h:") for x in v), v)

    def test_catches_oversized_entrypoint_and_allows_slim_entrypoint(self) -> None:
        v_bad = self._run_on_tree({
            "src/runtime/main.cpp": "int x = 0;\n" * 240,
        })
        self.assertTrue(any("src/runtime/main.cpp:240 [slim-entrypoint]" in x for x in v_bad), v_bad)

        v_ok = self._run_on_tree({
            "src/runtime/main.cpp": "int x = 0;\n" * 180,
        })
        self.assertEqual(v_ok, [])

    def test_catches_file_size_budget_and_ratchet_growth(self) -> None:
        v_new = self._run_on_tree({
            "src/core/huge_module.cpp": "int x = 0;\n" * 810,
        })
        self.assertTrue(any("src/core/huge_module.cpp:810 [file-size-budget]" in x for x in v_new), v_new)

        ratchet_rel, ratchet_cap = next(iter(lint_repo.FILE_SIZE_RATCHET.items()))
        # Use a C++ ratcheted file so QML-specific checks stay orthogonal.
        for rel, cap in lint_repo.FILE_SIZE_RATCHET.items():
            if rel.endswith(".cpp"):
                ratchet_rel, ratchet_cap = rel, cap
                break

        v_grow = self._run_on_tree({
            ratchet_rel: "int x = 0;\n" * (ratchet_cap + 1),
        })
        self.assertTrue(
            any(f"{ratchet_rel}:{ratchet_cap + 1} [file-size-budget]" in x and "ratchet cap" in x for x in v_grow),
            v_grow,
        )

        v_at_cap = self._run_on_tree({
            ratchet_rel: "int x = 0;\n" * ratchet_cap,
        })
        self.assertEqual(v_at_cap, [])

    def test_catches_handrolled_cli_argv_indexing(self) -> None:
        v = self._run_on_tree({
            "src/cli/main.cpp": (
                "int main(int argc, char *argv[]) {\n"
                "    for (int i = 1; i < argc; ++i) {\n"
                "        const char *arg = argv[i];\n"
                "        (void)arg;\n"
                "    }\n"
                "    return 0;\n"
                "}\n"
            ),
            "src/app/main.cpp": (
                "int main(int argc, char *argv[]) {\n"
                "    const char *first = argc > 1 ? argv[1] : nullptr;\n"
                "    (void)first;\n"
                "    return 0;\n"
                "}\n"
            ),
        })
        self.assertTrue(any("src/cli/main.cpp:3 [no-handrolled-cli]" in x and "CLI::App" in x for x in v), v)
        self.assertTrue(any("src/app/main.cpp:2 [no-handrolled-cli]" in x and "CLI::App" in x for x in v), v)
        self.assertFalse(any(":1 [no-handrolled-cli]" in x for x in v), v)

    def test_catches_raw_fprintf_in_runtime(self) -> None:
        v = self._run_on_tree({
            "src/runtime/ipc_server.cpp": (
                "#include <cstdio>\n"
                'void logErr() { std::fprintf(stderr, "boom\\n"); }\n'
            ),
            "src/runtime/clean_log.cpp": (
                "#include <spdlog/spdlog.h>\n"
                'void logOk() { spdlog::error("boom"); }\n'
            ),
        })
        self.assertTrue(
            any("src/runtime/ipc_server.cpp:2 [no-raw-fprintf-in-runtime]" in x and "spdlog" in x for x in v),
            v,
        )
        self.assertFalse(any(x.startswith("src/runtime/clean_log.cpp:") for x in v), v)

    def test_catches_platform_impl_import_outside_platform(self) -> None:
        v = self._run_on_tree({
            "src/app/main.cpp": '#include "platform/desktop/win_acrylic.h"\nint main() { return 0; }\n',
            "src/testing/debug_server.cpp": '#include "../platform/desktop/win_window_host.h"\nvoid f() {}\n',
            "src/platform/desktop/window_host.h": '#include "platform/desktop/win_backdrop.h"\nstruct H {};\n',
            "src/runtime/worker.cpp": '#include "platform/win_utf8.h"\nvoid w() {}\n',
            "src/app/clean.cpp": '#include "platform/desktop/window_host.h"\nvoid c() {}\n',
            "src/runtime/clean_paths.cpp": '#include "platform/fs/platform_paths.h"\nvoid p() {}\n',
        })
        self.assertTrue(any("src/app/main.cpp:1 [no-platform-impl-import]" in x for x in v), v)
        self.assertTrue(any("src/testing/debug_server.cpp:1 [no-platform-impl-import]" in x for x in v), v)
        self.assertTrue(any("src/platform/desktop/window_host.h:1 [no-platform-impl-import]" in x for x in v), v)
        self.assertTrue(any("src/runtime/worker.cpp:1 [no-platform-impl-import]" in x for x in v), v)
        self.assertFalse(any(x.startswith("src/app/clean.cpp:") for x in v), v)
        self.assertFalse(any(x.startswith("src/runtime/clean_paths.cpp:") for x in v), v)

        # Ensure historical ratchet dictionaries remain removed (zero tolerance repo-wide).
        self.assertFalse(hasattr(lint_repo, "PLATFORM_IMPL_IMPORT_RATCHET"))
        self.assertFalse(hasattr(lint_repo, "PLATFORM_IMPL_IMPORT_ALLOWLIST"))

    def test_catches_os_headers_outside_platform_and_in_neutral_headers(self) -> None:
        v = self._run_on_tree({
            "src/app/main.cpp": "#include <windows.h>\n#include <dwmapi.h>\nint main() { return 0; }\n",
            "src/platform/desktop/window_host.h": "#include <windows.h>\nstruct Host {};\n",
            "src/platform/desktop/win_window_host.cpp": "#include <windows.h>\n#include <dwmapi.h>\nvoid ok() {}\n",
            "src/runtime/orchestration/child_worker_registry.h": "#include <windows.h>\nstruct W {};\n",
        })
        self.assertTrue(any("src/app/main.cpp:1 [no-os-headers-outside-platform]" in x for x in v), v)
        self.assertTrue(any("src/app/main.cpp:2 [no-os-headers-outside-platform]" in x for x in v), v)
        self.assertTrue(
            any("src/platform/desktop/window_host.h:1 [no-os-headers-outside-platform]" in x for x in v),
            v,
        )
        self.assertTrue(
            any("src/runtime/orchestration/child_worker_registry.h:1 [no-os-headers-outside-platform]" in x for x in v),
            v,
        )
        self.assertFalse(any(x.startswith("src/platform/desktop/win_window_host.cpp:") for x in v), v)
        self.assertFalse(hasattr(lint_repo, "OS_HEADER_RATCHET"))

    def test_catches_os_ifdef_outside_platform_and_in_neutral_headers(self) -> None:
        v = self._run_on_tree({
            "src/app/main.cpp": "#ifdef Q_OS_WIN\nint x = 1;\n#endif\nint main() { return 0; }\n",
            "src/platform/desktop/system_tray.h": "#if defined(_WIN32)\nstruct S {};\n#endif\n",
            "src/platform/desktop/win_system_tray.cpp": "#ifdef _WIN32\nvoid ok() {}\n#endif\n",
            "src/core/storage/runtime_store.cpp": "#ifdef _WIN32\nint y = 0;\n#endif\n",
        })
        self.assertTrue(any("src/app/main.cpp:1 [no-os-ifdef-outside-platform]" in x for x in v), v)
        self.assertTrue(
            any("src/platform/desktop/system_tray.h:1 [no-os-ifdef-outside-platform]" in x for x in v),
            v,
        )
        self.assertTrue(
            any("src/core/storage/runtime_store.cpp:1 [no-os-ifdef-outside-platform]" in x for x in v),
            v,
        )
        self.assertFalse(any(x.startswith("src/platform/desktop/win_system_tray.cpp:") for x in v), v)
        self.assertFalse(hasattr(lint_repo, "OS_IFDEF_RATCHET"))

    def test_catches_buf_lint_and_cached_codegen_drift(self) -> None:
        bad_proto = (
            'syntax = "proto3";\n'
            "package badPkg;\n"
            "message bad_msg { string BadField = 1; }\n"
        )
        v_lint = self._run_on_tree({
            "buf.yaml": "version: v2\nmodules:\n  - path: contracts\nlint:\n  use:\n    - STANDARD\n",
            "contracts/bad.proto": bad_proto,
        })
        self.assertTrue(any("[buf-lint]" in x for x in v_lint), v_lint)

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "buf.yaml").write_text(
                "version: v2\nmodules:\n  - path: contracts\nlint:\n  use:\n    - STANDARD\n",
                encoding="utf-8",
            )
            (root / "buf.gen.yaml").write_text("version: v2\nplugins: []\n", encoding="utf-8")
            proto_dir = root / "contracts" / "castor" / "v1"
            proto_dir.mkdir(parents=True)
            (proto_dir / "ping.proto").write_text(
                'syntax = "proto3";\npackage castor.v1;\nmessage PingRequest {\n  string ping_id = 1;\n}\n',
                encoding="utf-8",
            )
            gen_file = root / "gen" / "cpp" / "ping.pb.h"
            gen_file.parent.mkdir(parents=True)
            gen_file.write_text("// generated\n", encoding="utf-8")

            digest = lint_repo._contracts_input_digest(root)
            expected = lint_repo._normalized_hash_map(root / "gen")
            manifest = root / "build" / "deps" / "buf" / "codegen_manifest.json"
            manifest.parent.mkdir(parents=True)
            manifest.write_text(
                f'{{"input_digest": "{digest}", "files": {{"cpp/ping.pb.h": "{expected["cpp/ping.pb.h"]}"}}}}\n',
                encoding="utf-8",
            )
            self.assertEqual(lint_repo.lint_repo(root), [])

            # Manual edit in gen/ must immediately fail [buf-codegen-drift].
            gen_file.write_text("// manually edited!\n", encoding="utf-8")
            v_drift = lint_repo.lint_repo(root)
            self.assertTrue(any("gen/cpp/ping.pb.h:1 [buf-codegen-drift]" in x for x in v_drift), v_drift)

    def test_catches_qml_font_motion_scrollbar_scrim_and_theme_drift(self) -> None:
        v = self._run_on_tree({
            "resources/qml/panels/Drift.qml": (
                "import QtQuick\n"
                "import QtQuick.Controls\n"
                "import Castor 1.0\n"
                "Rectangle {\n"
                '    property string monoFont: "Cascadia Mono"\n'
                "    color: Theme.modalScrim\n"
                "    Behavior on opacity { NumberAnimation { duration: 150; easing.bezierCurve: [0.1, 0.2, 0.3, 1, 1, 1] } }\n"
                "    Flickable { ScrollBar.vertical: ScrollBar { width: 6 } }\n"
                "    Popup { ToolTip { text: 'raw' } Menu {} }\n"
                "}\n"
            ),
            "resources/qml/ui/CastorClean.qml": (
                "import QtQuick\n"
                "import QtQuick.Controls\n"
                "import Castor 1.0\n"
                "ScrollBar {\n"
                "    Behavior on opacity { NumberAnimation { duration: Theme.motionFastMs } }\n"
                "}\n"
            ),
        })
        self.assertTrue(any("Drift.qml:5 [qml-no-hardcoded-font]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:6 [qml-no-raw-popup-backdrop]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:7 [qml-no-magic-motion]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:7 [qml-no-magic-easing]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:8 [qml-no-raw-scrollbar]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:9 [qml-no-raw-popup]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:9 [qml-no-raw-tooltip]" in x for x in v), v)
        self.assertTrue(any("Drift.qml:9 [qml-no-raw-menu]" in x for x in v), v)
        self.assertFalse(any("CastorClean.qml" in x for x in v), v)

        css_src = (lint_repo.REPO_ROOT / "resources" / "themes" / "vercel.css").read_text(encoding="utf-8")
        v_theme = self._run_on_tree({
            "resources/themes/vercel.css": css_src,
            "resources/themes/vercel.json": "{}\n",
            "resources/qml/ThemePalette.js": "// stale\n",
        })
        self.assertTrue(any("resources/themes/vercel.json:1 [theme-codegen-drift]" in x for x in v_theme), v_theme)
        self.assertTrue(any("resources/qml/ThemePalette.js:1 [theme-codegen-drift]" in x for x in v_theme), v_theme)

    def test_qmllint_catches_layout_positioning_ub(self) -> None:
        ini = (lint_repo.REPO_ROOT / ".qmllint.ini").read_text(encoding="utf-8")
        v = self._run_on_tree({
            ".qmllint.ini": ini,
            "resources/qml/panels/BadLayout.qml": (
                "import QtQuick\n"
                "import QtQuick.Layouts\n"
                "RowLayout {\n"
                "    Rectangle { width: 20; height: 20 }\n"
                "}\n"
            ),
        })
        qmllint_bin, _ = lint_repo._resolve_qmllint(lint_repo.REPO_ROOT)
        if qmllint_bin is not None:
            self.assertTrue(any("[qmllint]" in x and "layout-positioning" in x for x in v), v)

    def test_catches_dependency_license_violations(self) -> None:
        base_policy = (
            '"policy": {'
            '"allowed_static_or_dynamic": ["MIT", "BSD-3-Clause", "GPL-2.0-with-GCC-exception"],'
            '"allowed_dynamic_only": ["LGPL-3.0-only", "MPL-2.0"],'
            '"banned": ["GPL-2.0", "GPL-3.0", "AGPL-3.0"]'
            "}"
        )

        # 1. Valid permissive static + GCC-exception static + dynamic MPL/LGPL must pass.
        valid_manifest = (
            "{"
            + base_policy
            + ',"dependencies": ['
            + '{"name": "md4c", "spdx": "MIT", "linking": "static"},'
            + '{"name": "castor_libgit2", "spdx": "GPL-2.0-with-GCC-exception", "linking": "static"},'
            + '{"name": "lok", "spdx": "MPL-2.0", "linking": "dynamic"}'
            + "]}"
        )
        valid_xmake = (
            'package("castor_libgit2")\n'
            '    set_license("GPL-2.0-with-GCC-exception")\n'
            "package_end()\n"
            'add_requires("xmake::md4c", {alias = "md4c"})\n'
            'add_requires("castor_libgit2 1.9.1")\n'
            'add_requires("xmake::lok", {configs = {shared = true}})\n'
        )
        self.assertEqual(
            self._run_on_tree({"schema/dependency-licenses.json": valid_manifest, "xmake.lua": valid_xmake}),
            [],
        )

        # 2. Strong copyleft (AGPL/GPL) in xmake.lua must fail immediately.
        v_agpl = self._run_on_tree({
            "schema/dependency-licenses.json": valid_manifest,
            "xmake.lua": 'package("onlyoffice")\n    set_license("AGPL-3.0")\npackage_end()\n',
        })
        self.assertTrue(any("xmake.lua:2 [dependency-license]" in x and "AGPL-3.0" in x for x in v_agpl), v_agpl)

        # 3. Unregistered add_requires() package must fail.
        v_unreg = self._run_on_tree({
            "schema/dependency-licenses.json": valid_manifest,
            "xmake.lua": 'add_requires("xmake::onlyoffice 8.0")\n',
        })
        self.assertTrue(any("xmake.lua:1 [dependency-license]" in x and "onlyoffice" in x for x in v_unreg), v_unreg)

        # 4. Weak-copyleft (LGPL/MPL) declared static in registry or xmake.lua must fail.
        static_mpl_manifest = (
            "{"
            + base_policy
            + ',"dependencies": [{"name": "lok", "spdx": "MPL-2.0", "linking": "static"}]}'
        )
        v_static_mpl = self._run_on_tree({"schema/dependency-licenses.json": static_mpl_manifest})
        self.assertTrue(
            any("schema/dependency-licenses.json:1 [dependency-license]" in x and "linking='dynamic'" in x for x in v_static_mpl),
            v_static_mpl,
        )

        v_static_req = self._run_on_tree({
            "schema/dependency-licenses.json": valid_manifest,
            "xmake.lua": 'add_requires("xmake::lok", {configs = {shared = false}})\n',
        })
        self.assertTrue(any("xmake.lua:1 [dependency-license]" in x and "shared = false" in x for x in v_static_req), v_static_req)

        # 5. Tampering with policy to allow AGPL/GPL must still fail.
        tampered_manifest = (
            '{"policy": {"allowed_static_or_dynamic": ["MIT", "AGPL-3.0", "GPL-3.0"],'
            '"allowed_dynamic_only": [], "banned": []}, "dependencies": []}'
        )
        v_tamper = self._run_on_tree({"schema/dependency-licenses.json": tampered_manifest})
        self.assertTrue(any("AGPL-3.0" in x and "[dependency-license]" in x for x in v_tamper), v_tamper)
        self.assertTrue(any("GPL-3.0" in x and "[dependency-license]" in x for x in v_tamper), v_tamper)

        # 6. Custom package missing set_license or mismatched with registry must fail.
        v_missing_lic = self._run_on_tree({
            "schema/dependency-licenses.json": valid_manifest,
            "xmake.lua": 'package("castor_libgit2")\npackage_end()\n',
        })
        self.assertTrue(any("xmake.lua:1 [dependency-license]" in x and "set_license" in x for x in v_missing_lic), v_missing_lic)

        v_mismatch = self._run_on_tree({
            "schema/dependency-licenses.json": valid_manifest,
            "xmake.lua": 'package("castor_libgit2")\n    set_license("MIT")\npackage_end()\n',
        })
        self.assertTrue(any("xmake.lua:2 [dependency-license]" in x and "GPL-2.0-with-GCC-exception" in x for x in v_mismatch), v_mismatch)

    def test_catches_architecture_drift_violations(self) -> None:
        valid_c4 = (
            "model {\n"
            "  app = desktop 'Desktop' {\n"
            "    #implemented\n"
            "    metadata {\n"
            "      target 'castor'\n"
            "      entry 'src/app/main.cpp'\n"
            "    }\n"
            "    term = module 'Terminal' {\n"
            "      #implemented\n"
            "      metadata {\n"
            "        files 'src/app/terminal/term.h'\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "  future = planned_system 'Future' {\n"
            "    #planned\n"
            "  }\n"
            "}\n"
        )
        valid_xmake = (
            'target("castor")\n'
            '    set_kind("binary")\n'
            "target_end()\n"
            'target("castor_tests")\n'
            '    set_kind("binary")\n'
            "    set_default(false)\n"
            "target_end()\n"
        )
        base_tree = {
            "docs/architecture/castor.c4": valid_c4,
            "xmake.lua": valid_xmake,
            "src/app/main.cpp": "int main() { return 0; }\n",
            "src/app/terminal/term.h": "struct Term {};\n",
        }
        self.assertEqual(self._run_on_tree(base_tree), [])

        # 1. Stale file path in .c4 metadata must fail.
        stale_tree = dict(base_tree)
        del stale_tree["src/app/terminal/term.h"]
        v_stale = self._run_on_tree(stale_tree)
        self.assertTrue(
            any("docs/architecture/castor.c4:" in x and "[architecture-drift]" in x and "term.h" in x for x in v_stale),
            v_stale,
        )

        # 2. Unanchored #implemented code element must fail.
        fake_c4 = valid_c4.replace("        files 'src/app/terminal/term.h'\n", "")
        v_unanchored = self._run_on_tree({**base_tree, "docs/architecture/castor.c4": fake_c4})
        self.assertTrue(
            any("[architecture-drift]" in x and "Implemented element 'term'" in x for x in v_unanchored),
            v_unanchored,
        )

        # 3. New production binary target in xmake.lua missing from .c4 must fail.
        extra_xmake = valid_xmake + 'target("castor-browser-worker")\n    set_kind("binary")\ntarget_end()\n'
        v_target = self._run_on_tree({**base_tree, "xmake.lua": extra_xmake})
        self.assertTrue(
            any("xmake.lua:1 [architecture-drift]" in x and "castor-browser-worker" in x for x in v_target),
            v_target,
        )

        # 4. New source subsystem directory missing from .c4 must fail.
        v_sub = self._run_on_tree({**base_tree, "src/platform/browser/cef_host.h": "struct CefHost {};\n"})
        self.assertTrue(
            any("src/platform/browser:1 [architecture-drift]" in x for x in v_sub),
            v_sub,
        )

    def test_catches_qml_ui_fluff(self) -> None:
        v = self._run_on_tree({
            "resources/qml/panels/Fluffy.qml": (
                'import QtQuick\n'
                'Item {\n'
                '    Text { text: "已有 2 个本地 Worktree，聚焦或输入前缀下拉选择" }\n'
                '    Text { text: "↑↓ 选择 Tab 补全 Enter 确认 Esc 收起" }\n'
                '    Text { text: "向 Agent 下达任务… Enter 发送 · Shift+Enter 换行" }\n'
                '    Text { text: "Press Enter to submit" }\n'
                '}\n'
            ),
        })
        self.assertTrue(any("Fluffy.qml:3 [no-ui-fluff]" in x for x in v), v)
        self.assertTrue(any("Fluffy.qml:4 [no-ui-fluff]" in x for x in v), v)
        self.assertTrue(any("Fluffy.qml:5 [no-ui-fluff]" in x for x in v), v)
        self.assertTrue(any("Fluffy.qml:6 [no-ui-fluff]" in x for x in v), v)

    def test_catches_idle_gpu_burn_and_allows_gated_effects(self) -> None:
        v = self._run_on_tree({
            "resources/qml/ui/BadGpu.qml": (
                "import QtQuick\n"
                "import QtQuick.Effects\n"
                "Item {\n"
                "    NumberAnimation {\n"
                "        target: parent\n"
                '        property: "opacity"\n'
                "        loops: Animation.Infinite\n"
                "        running: true\n"
                "    }\n"
                "    MultiEffect {\n"
                "        source: parent\n"
                "        shadowEnabled: true\n"
                "    }\n"
                "    ShaderEffect {\n"
                "        anchors.fill: parent\n"
                "    }\n"
                "}\n"
            ),
            "resources/qml/ui/GoodGpu.qml": (
                "import QtQuick\n"
                "import QtQuick.Effects\n"
                "Item {\n"
                "    property bool active: false\n"
                "    NumberAnimation {\n"
                "        target: parent\n"
                '        property: "opacity"\n'
                "        loops: Animation.Infinite\n"
                "        running: parent.visible && parent.active\n"
                "    }\n"
                "    MultiEffect {\n"
                "        source: parent\n"
                "        visible: parent.visible && parent.active\n"
                "        shadowEnabled: visible\n"
                "    }\n"
                "    ShaderEffect {\n"
                "        anchors.fill: parent\n"
                "        visible: parent.active\n"
                "    }\n"
                "}\n"
            ),
        })
        self.assertEqual(len([x for x in v if "BadGpu.qml" in x and "[qml-no-idle-gpu-burn]" in x]), 3, v)
        self.assertFalse(any("GoodGpu.qml" in x for x in v), v)

    def test_catches_timer_animation_and_allows_oneshot_or_slow_timer(self) -> None:
        v = self._run_on_tree({
            "resources/qml/panels/BadTimer.qml": (
                "import QtQuick\n"
                "Item {\n"
                "    Timer {\n"
                "        interval: 16\n"
                "        repeat: true\n"
                "    }\n"
                "    Timer { interval: 33; repeat: true }\n"
                "    Timer {\n"
                "        interval: 16\n"
                "        repeat: false\n"
                "    }\n"
                "    Timer {\n"
                "        interval: 1000\n"
                "        repeat: true\n"
                "    }\n"
                "}\n"
            ),
        })
        hits = [x for x in v if "[qml-no-timer-animation]" in x]
        self.assertEqual(len(hits), 2, v)
        self.assertTrue(any("BadTimer.qml:3" in x for x in hits), hits)
        self.assertTrue(any("BadTimer.qml:7" in x for x in hits), hits)

    def test_catches_unregistered_or_missing_shader_qsb(self) -> None:
        v = self._run_on_tree({
            "xmake.lua": 'local shaders = {"ok_fx.frag"}\n',
            "resources/shaders/ok_fx.frag": "#version 440\nvoid main() {}\n",
            "resources/shaders/unreg_fx.frag": "#version 440\nvoid main() {}\n",
            "resources/qml/ui/Fx.qml": (
                "import QtQuick\n"
                "Item {\n"
                "    property bool on: false\n"
                "    ShaderEffect {\n"
                "        visible: parent.on\n"
                '        fragmentShader: "qrc:/shaders/ok_fx.frag.qsb"\n'
                "    }\n"
                "    ShaderEffect {\n"
                "        visible: parent.on\n"
                '        fragmentShader: "qrc:/shaders/unreg_fx.frag.qsb"\n'
                "    }\n"
                "    ShaderEffect {\n"
                "        visible: parent.on\n"
                '        fragmentShader: "qrc:/shaders/missing_fx.vert.qsb"\n'
                "    }\n"
                "}\n"
            ),
        })
        self.assertTrue(any("unreg_fx.frag" in x and "not registered" in x for x in v), v)
        self.assertTrue(any("missing_fx.vert" in x and "no source file" in x for x in v), v)
        self.assertFalse(any("ok_fx.frag" in x for x in v), v)

    def test_catches_skill_ref_drift_and_skips_globs_and_placeholders(self) -> None:
        v = self._run_on_tree({
            "AGENTS.md": "# Guardrails\n",
            "resources/qml/Theme.qml": "pragma Singleton\nimport QtQuick\nQtObject {}\n",
            ".agents/skills/sample/SKILL.md": (
                "---\nname: sample\ndescription: test\n---\n"
                "Valid: `AGENTS.md`, `resources/qml/Theme.qml`, `resources/qml/*.qml`, `src/<mod>/main.cpp`.\n"
                "Broken: `resources/qml/DoesNotExist.qml` and `src/missing/file.cpp`.\n"
            ),
        })
        hits = [x for x in v if "[skill-ref-drift]" in x]
        self.assertEqual(len(hits), 2, v)
        self.assertTrue(any("DoesNotExist.qml" in x for x in hits), hits)
        self.assertTrue(any("src/missing/file.cpp" in x for x in hits), hits)

    def test_catches_nlohmann_json_and_unisolated_glaze_includes(self) -> None:
        v = self._run_on_tree({
            "xmake.lua": 'add_requires("xmake::nlohmann_json")\n',
            "src/runtime/bad.cpp": '#include <nlohmann/json.hpp>\n#include <glaze/glaze.hpp>\nvoid f() {}\n',
            "src/core/json/bad.h": '#include <glaze/glaze.hpp>\nstruct Bad {};\n',
            "src/core/json/good.cpp": '#include <glaze/glaze.hpp>\nvoid ok() {}\n',
            "src/runtime/drivers/codex_protocol.cpp": '#include <glaze/glaze.hpp>\nvoid ok2() {}\n',
            "tests/cpp/bad_test.cpp": '#include <nlohmann/json.hpp>\n#include <glaze/glaze.hpp>\nvoid t() {}\n',
        })
        self.assertTrue(any("xmake.lua:1 [no-nlohmann-json]" in x for x in v), v)
        self.assertTrue(any("src/runtime/bad.cpp:1 [no-nlohmann-json]" in x for x in v), v)
        self.assertTrue(any("src/runtime/bad.cpp:2 [glaze-isolated]" in x for x in v), v)
        self.assertTrue(any("src/core/json/bad.h:1 [glaze-isolated]" in x for x in v), v)
        self.assertTrue(any("tests/cpp/bad_test.cpp:1 [no-nlohmann-json]" in x for x in v), v)
        self.assertTrue(any("tests/cpp/bad_test.cpp:2 [glaze-isolated]" in x for x in v), v)
        self.assertFalse(any("src/core/json/good.cpp" in x for x in v), v)
        self.assertFalse(any("src/runtime/drivers/codex_protocol.cpp" in x for x in v), v)

    def test_catches_qml_m3_layering_and_foundation_regressions(self) -> None:
        bad = self._run_on_tree({
            ".qmllint.ini": "[General]\n",
            "resources/qml/Theme.qml": "pragma Singleton\nimport QtQuick\nQtObject {}\n",
            "resources/qml/components/VectorIcon.qml": "import QtQuick\nItem {}\n",
            "resources/qml/ui/CastorPopup.qml": "import QtQuick\nItem { MultiEffect { visible: parent.visible } }\n",
            "resources/qml/ui/CastorSurface.qml": "import QtQuick\nItem { MultiEffect { visible: parent.visible } }\n",
            "src/platform/desktop/win_platform_ui.cpp": 'const char *f = "Microsoft YaHei UI";\n',
            "resources/qml/panels/Main.qml": "import QtQuick\nimport Qcm.Material as MD\nItem {}\n",
        })
        self.assertTrue(any("Main.qml:2 [qml-m3-layering]" in x for x in bad), bad)
        self.assertTrue(any("Theme.qml:1 [qml-m3-foundation]" in x for x in bad), bad)
        self.assertTrue(any("VectorIcon.qml:1 [qml-m3-foundation]" in x for x in bad), bad)
        self.assertTrue(any("CastorPopup.qml:1 [qml-m3-foundation]" in x for x in bad), bad)
        self.assertTrue(any("CastorSurface.qml:1 [qml-m3-foundation]" in x for x in bad), bad)
        self.assertTrue(any("win_platform_ui.cpp:1 [qml-m3-foundation]" in x for x in bad), bad)

        good = self._run_on_tree({
            ".qmllint.ini": "[General]\n",
            "resources/qml/Theme.qml": (
                "pragma Singleton\nimport QtQuick\nimport Qcm.Material as MD\n"
                "QtObject { readonly property var mdColor: MD.Token.color }\n"
            ),
            "resources/qml/components/VectorIcon.qml": (
                "import QtQuick\nimport Qcm.Material as MD\nItem { MD.Icon {} }\n"
            ),
            "resources/qml/ui/CastorPopup.qml": (
                "import QtQuick\nimport Qcm.Material as MD\nItem { MD.ElevationRectangle {} }\n"
            ),
            "resources/qml/ui/CastorSurface.qml": (
                "import QtQuick\nimport Qcm.Material as MD\nItem { MD.ElevationRectangle {} }\n"
            ),
            "src/platform/desktop/win_platform_ui.cpp": (
                'const char *a = "Segoe UI Variable Text"; const char *b = "Microsoft YaHei UI";\n'
            ),
            "resources/qml/panels/AgentChatPane.qml": "import QtQuick\nItem {}\n",
        })
        m3_hits = [x for x in good if "[qml-m3-" in x]
        self.assertEqual(m3_hits, [], good)

    def test_catches_cpp_hardcoded_ui_colors_and_css_metrics(self) -> None:
        # Reproduce real past mistakes from markdown_renderer.cpp / markdown_display_units.cpp.
        bad = self._run_on_tree({
            "src/core/text/markdown_renderer.cpp": (
                'const char *h = "#E4E2E3";\n'
                'const char *p = "<p style=\\"margin:6px 0 0 %1px;line-height:172%;\\">";\n'
                'const char *s = "<span style=\\"font-size:10px;\\">&nbsp;</span>";\n'
            ),
            "src/core/text/markdown_display_units.cpp": (
                'const char *b = "rgba(255,255,255,0.075)";\n'
            ),
        })
        self.assertTrue(any("markdown_renderer.cpp:1 [cpp-no-hardcoded-ui-colors]" in x for x in bad), bad)
        self.assertTrue(any("markdown_renderer.cpp:2 [cpp-no-hardcoded-css-metrics]" in x for x in bad), bad)
        self.assertTrue(any("markdown_renderer.cpp:3 [cpp-no-hardcoded-css-metrics]" in x for x in bad), bad)
        self.assertTrue(any("markdown_display_units.cpp:1 [cpp-no-hardcoded-ui-colors]" in x for x in bad), bad)

        good = self._run_on_tree({
            "src/core/text/markdown_renderer.cpp": (
                'const char *p = "<p style=\\"margin:%1px 0 0 %2px;line-height:%3%;color:%4;\\">";\n'
                'const char *z = "<p style=\\"margin:0;color:transparent;\\">";\n'
            ),
        })
        hits = [x for x in good if "[cpp-no-hardcoded-" in x]
        self.assertEqual(hits, [], good)

    def test_catches_invalid_or_unbundled_markdown_style_config(self) -> None:
        schema_text = (lint_repo.REPO_ROOT / "schema" / "markdown-style.schema.json").read_text(encoding="utf-8")
        valid_cfg = (lint_repo.REPO_ROOT / "resources" / "themes" / "markdown-style.json").read_text(encoding="utf-8")
        bad = self._run_on_tree({
            "schema/markdown-style.schema.json": schema_text,
            "resources/themes/markdown-style.json": '{"version": 1, "preset": "huge"}\n',
            "resources/resources.qrc": "<RCC><qresource prefix=\"/\"><file>qml/Main.qml</file></qresource></RCC>\n",
        })
        self.assertTrue(any("markdown-style.json:1 [markdown-style-config]" in x for x in bad), bad)
        self.assertTrue(any("resources.qrc:1 [markdown-style-config]" in x for x in bad), bad)

        good = self._run_on_tree({
            "schema/markdown-style.schema.json": schema_text,
            "resources/themes/markdown-style.json": valid_cfg,
            "resources/resources.qrc": (
                "<RCC><qresource prefix=\"/\"><file>themes/markdown-style.json</file></qresource></RCC>\n"
            ),
        })
        cfg_hits = [x for x in good if "[markdown-style-config]" in x]
        self.assertEqual(cfg_hits, [], good)

    def test_catches_static_pane_divider_without_sash_or_reason(self) -> None:
        bad = self._run_on_tree({
            "resources/qml/panels/DemoPane.qml": (
                "import QtQuick\nimport QtQuick.Layouts\nimport \"../ui\"\n"
                "ColumnLayout {\n"
                "    CastorDivider { Layout.fillWidth: true; soft: true }\n"
                "    RowLayout {\n"
                "        CastorDivider { vertical: true; Layout.fillHeight: true }\n"
                "    }\n"
                "    Rectangle {\n"
                "        CastorDivider { anchors { left: parent.left; right: parent.right; top: parent.top } }\n"
                "    }\n"
                "}\n"
            ),
        })
        self.assertTrue(any("DemoPane.qml:5 [qml-static-pane-divider]" in x for x in bad), bad)
        self.assertTrue(any("DemoPane.qml:7 [qml-static-pane-divider]" in x for x in bad), bad)
        self.assertTrue(any("DemoPane.qml:10 [qml-static-pane-divider]" in x for x in bad), bad)

        good = self._run_on_tree({
            "resources/qml/panels/DemoPane.qml": (
                "import QtQuick\nimport QtQuick.Layouts\nimport \"../ui\"\n"
                "ColumnLayout {\n"
                "    Rectangle {\n"
                "        CastorDivider { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } }\n"
                "    }\n"
                "    CastorSplitSash { Layout.fillWidth: true }\n"
                "    // static-divider: fixed 4-item settings nav rail\n"
                "    CastorDivider { vertical: true; Layout.fillHeight: true }\n"
                "}\n"
            ),
        })
        hits = [x for x in good if "[qml-static-pane-divider]" in x]
        self.assertEqual(hits, [], good)


if __name__ == "__main__":
    unittest.main()
