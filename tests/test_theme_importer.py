#!/usr/bin/env python3
"""Unit tests for the tweakcn CSS -> Castor design-token compiler."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
IMPORTER_PATH = REPO_ROOT / "tools" / "import_tweakcn_theme.py"


def _load_importer():
    spec = importlib.util.spec_from_file_location("castor_import_tweakcn_theme", IMPORTER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


importer = _load_importer()


class TestThemeImporter(unittest.TestCase):
    def test_oklch_achromatic_and_chromatic_conversions(self) -> None:
        self.assertEqual(importer.oklch_to_hex(0.0, 0.0, 0.0), "#000000")
        self.assertEqual(importer.oklch_to_hex(1.0, 0.0, 0.0), "#FFFFFF")
        self.assertEqual(importer.oklch_to_hex(0.9911, 0.0, 0.0), "#FCFCFC")
        self.assertEqual(importer.oklch_to_hex(0.9401, 0.0, 0.0), "#EBEBEB")
        self.assertEqual(importer.oklch_to_hex(0.4386, 0.0, 0.0), "#525252")
        # Dark card hue in the Vercel preset: slight neutral charcoal tint
        card_dark = importer.oklch_to_hex(0.2163, 0.0025, 145.4898)
        self.assertRegex(card_dark, r"^#[0-9A-F]{6}$")
        self.assertEqual(card_dark, "#191A19")

    def test_parse_css_color_formats(self) -> None:
        self.assertEqual(importer.parse_css_color("#1a1a1a"), "#1A1A1A")
        self.assertEqual(importer.parse_css_color("#fff"), "#FFFFFF")
        self.assertEqual(importer.parse_css_color("rgb(16, 185, 129)"), "#10B981")
        self.assertEqual(importer.parse_css_color("hsl(0 0% 0%)"), "#000000")
        self.assertEqual(importer.parse_css_color("oklch(0.9702 0 0)"), "#F5F5F5")

    def test_vercel_theme_compiles_and_matches_checked_in_outputs(self) -> None:
        css_path = REPO_ROOT / "resources" / "themes" / "vercel.css"
        theme = importer.parse_theme_css(css_path.read_text(encoding="utf-8"), name="vercel")
        self.assertEqual(theme["light"]["background"], "#FFFFFF")
        self.assertEqual(theme["light"]["foreground"], "#1B1B1D")
        self.assertEqual(theme["light"]["sidebar"], "#F5F3F4")
        self.assertEqual(theme["light"]["border"], "#DFDEE0")
        self.assertEqual(theme["dark"]["background"], "#131314")
        self.assertEqual(theme["dark"]["foreground"], "#E4E2E3")
        self.assertEqual(theme["dark"]["sidebar"], "#0E0E0F")
        self.assertEqual(theme["dark"]["border"], "#28282A")
        self.assertEqual(theme["metrics"]["radiusLg"], 8)
        self.assertEqual(theme["metrics"]["fontSans"], "Geist")
        self.assertEqual(theme["metrics"]["fontMono"], "Geist Mono")

        rc = importer.main(["--check"])
        self.assertEqual(rc, 0)

    def test_check_mode_detects_drift(self) -> None:
        css_path = REPO_ROOT / "resources" / "themes" / "vercel.css"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            json_out = root / "vercel.json"
            qml_out = root / "ThemePalette.js"
            self.assertEqual(
                importer.main(
                    ["--input", str(css_path), "--json-out", str(json_out), "--qml-out", str(qml_out)]
                ),
                0,
            )
            self.assertEqual(
                importer.main(
                    ["--check", "--input", str(css_path), "--json-out", str(json_out), "--qml-out", str(qml_out)]
                ),
                0,
            )
            qml_out.write_text("// tampered\n", encoding="utf-8")
            self.assertEqual(
                importer.main(
                    ["--check", "--input", str(css_path), "--json-out", str(json_out), "--qml-out", str(qml_out)]
                ),
                1,
            )


if __name__ == "__main__":
    unittest.main()
