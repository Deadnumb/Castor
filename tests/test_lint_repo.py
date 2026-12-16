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


if __name__ == "__main__":
    unittest.main()
