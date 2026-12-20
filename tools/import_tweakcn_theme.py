#!/usr/bin/env python3
"""Compile a tweakcn / shadcn CSS theme file into Castor design-token artifacts.

Converts CSS `:root` and `.dark` OKLCH / hex / RGB / HSL color tokens, rem radii,
font stacks, and shadow metrics into:
  1. A structured JSON theme file (`resources/themes/<name>.json`).
  2. A QML pragma-library palette module (`resources/qml/ThemePalette.js`).

Use `--check` in CI or `tests/lint_repo.py` to enforce zero drift between the
authoritative CSS source and generated outputs.
"""

from __future__ import annotations

import argparse
import colorsys
import json
import math
import re
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_INPUT = REPO_ROOT / "resources" / "themes" / "vercel.css"
DEFAULT_JSON_OUT = REPO_ROOT / "resources" / "themes" / "vercel.json"
DEFAULT_QML_OUT = REPO_ROOT / "resources" / "qml" / "ThemePalette.js"

COLOR_TOKENS: tuple[str, ...] = (
    "background",
    "foreground",
    "card",
    "card-foreground",
    "popover",
    "popover-foreground",
    "primary",
    "primary-foreground",
    "secondary",
    "secondary-foreground",
    "muted",
    "muted-foreground",
    "accent",
    "accent-foreground",
    "destructive",
    "destructive-foreground",
    "border",
    "input",
    "ring",
    "sidebar",
    "sidebar-foreground",
    "sidebar-primary",
    "sidebar-primary-foreground",
    "sidebar-accent",
    "sidebar-accent-foreground",
    "sidebar-border",
    "sidebar-ring",
    "shadow-color",
)

BLOCK_RE = re.compile(r"(?P<selector>:root|\.dark)\s*\{(?P<body>[^}]*)\}", re.DOTALL)
VAR_RE = re.compile(r"--(?P<name>[a-zA-Z0-9-]+)\s*:\s*(?P<value>[^;]+);")
OKLCH_RE = re.compile(
    r"^oklch\(\s*([+-]?\d*\.?\d+%?)\s+([+-]?\d*\.?\d+)\s+([+-]?\d*\.?\d+)(?:deg)?(?:\s*/\s*([+-]?\d*\.?\d+%?))?\s*\)$",
    re.IGNORECASE,
)
HEX_RE = re.compile(r"^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$")
HSL_RE = re.compile(
    r"^hsla?\(\s*([+-]?\d*\.?\d+)(?:deg)?[\s,]+([+-]?\d*\.?\d+)%[\s,]+([+-]?\d*\.?\d+)%(?:[\s,/]+([+-]?\d*\.?\d+%?))?\s*\)$",
    re.IGNORECASE,
)
RGB_RE = re.compile(
    r"^rgba?\(\s*([+-]?\d*\.?\d+)[\s,]+([+-]?\d*\.?\d+)[\s,]+([+-]?\d*\.?\d+)(?:[\s,/]+([+-]?\d*\.?\d+%?))?\s*\)$",
    re.IGNORECASE,
)


def _linear_to_srgb(channel: float) -> float:
    clamped = max(0.0, min(1.0, channel))
    if clamped <= 0.0031308:
        return 12.92 * clamped
    return 1.055 * (clamped ** (1.0 / 2.4)) - 0.055


def _channel_to_u8(val: float) -> int:
    return max(0, min(255, int(round(val * 255.0))))


def oklch_to_hex(lightness: float, chroma: float, hue_deg: float) -> str:
    """Convert CSS OKLCH coordinates into gamma-encoded sRGB `#RRGGBB` using Bjorn Ottosson's OKLab matrices."""
    h_rad = math.radians(hue_deg)
    a = chroma * math.cos(h_rad)
    b = chroma * math.sin(h_rad)

    l_ = lightness + 0.3963377774 * a + 0.2158037573 * b
    m_ = lightness - 0.1055613458 * a - 0.0638541728 * b
    s_ = lightness - 0.0894841775 * a - 1.2914855480 * b

    l = l_ * l_ * l_
    m = m_ * m_ * m_
    s = s_ * s_ * s_

    r_lin = +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s
    g_lin = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s
    b_lin = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s

    r = _channel_to_u8(_linear_to_srgb(r_lin))
    g = _channel_to_u8(_linear_to_srgb(g_lin))
    b_u8 = _channel_to_u8(_linear_to_srgb(b_lin))
    return f"#{r:02X}{g:02X}{b_u8:02X}"


def parse_css_color(raw: str) -> str:
    """Parse OKLCH, hex, HSL, or RGB CSS color strings into uppercase `#RRGGBB`."""
    value = raw.strip()

    m_hex = HEX_RE.match(value)
    if m_hex:
        digits = m_hex.group(1)
        if len(digits) == 3:
            digits = "".join(ch * 2 for ch in digits)
        return "#" + digits[:6].upper()

    m_oklch = OKLCH_RE.match(value)
    if m_oklch:
        l_raw = m_oklch.group(1)
        lightness = float(l_raw[:-1]) / 100.0 if l_raw.endswith("%") else float(l_raw)
        chroma = float(m_oklch.group(2))
        hue = float(m_oklch.group(3))
        return oklch_to_hex(lightness, chroma, hue)

    m_hsl = HSL_RE.match(value)
    if m_hsl:
        h = (float(m_hsl.group(1)) % 360.0) / 360.0
        s = max(0.0, min(1.0, float(m_hsl.group(2)) / 100.0))
        l = max(0.0, min(1.0, float(m_hsl.group(3)) / 100.0))
        r, g, b = colorsys.hls_to_rgb(h, l, s)
        return f"#{_channel_to_u8(r):02X}{_channel_to_u8(g):02X}{_channel_to_u8(b):02X}"

    m_rgb = RGB_RE.match(value)
    if m_rgb:
        r = max(0, min(255, int(round(float(m_rgb.group(1))))))
        g = max(0, min(255, int(round(float(m_rgb.group(2))))))
        b = max(0, min(255, int(round(float(m_rgb.group(3))))))
        return f"#{r:02X}{g:02X}{b:02X}"

    raise ValueError(f"Unsupported CSS color format: {raw!r}")


def parse_css_length_px(raw: str, default_px: int = 8) -> int:
    value = raw.strip().lower()
    if value.endswith("rem"):
        return int(round(float(value[:-3]) * 16.0))
    if value.endswith("px"):
        return int(round(float(value[:-2])))
    try:
        return int(round(float(value)))
    except ValueError:
        return default_px


def parse_primary_font(raw: str, fallback: str) -> str:
    first = raw.split(",", 1)[0].strip().strip("\"'")
    return first if first else fallback


def to_camel_case(token: str) -> str:
    parts = token.split("-")
    return parts[0] + "".join(p.capitalize() for p in parts[1:])


def parse_theme_css(css_text: str, name: str = "vercel") -> dict[str, Any]:
    raw_blocks: dict[str, dict[str, str]] = {":root": {}, ".dark": {}}
    for m in BLOCK_RE.finditer(css_text):
        sel = m.group("selector")
        body = m.group("body")
        for vm in VAR_RE.finditer(body):
            raw_blocks[sel][vm.group("name").strip()] = vm.group("value").strip()

    if not raw_blocks[":root"] or not raw_blocks[".dark"]:
        raise ValueError("Input CSS must contain both `:root { ... }` and `.dark { ... }` token blocks.")

    def extract_palette(vars_map: dict[str, str]) -> dict[str, str]:
        palette: dict[str, str] = {}
        for token in COLOR_TOKENS:
            if token not in vars_map:
                raise ValueError(f"Missing required CSS color variable `--{token}`.")
            palette[to_camel_case(token)] = parse_css_color(vars_map[token])
        return palette

    root_vars = raw_blocks[":root"]
    radius_px = parse_css_length_px(root_vars.get("radius", "0.5rem"), default_px=8)
    shadow_y = parse_css_length_px(root_vars.get("shadow-y", "1px"), default_px=1)
    shadow_blur = parse_css_length_px(root_vars.get("shadow-blur", "2px"), default_px=2)
    shadow_opacity = float(root_vars.get("shadow-opacity", "0.18"))

    return {
        "name": name,
        "source": "tweakcn-css",
        "metrics": {
            "radiusSm": max(2, radius_px - 4),
            "radiusMd": max(4, radius_px - 2),
            "radiusLg": radius_px,
            "radiusXl": radius_px + 4,
            "shadowY": shadow_y,
            "shadowBlur": shadow_blur,
            "shadowOpacity": round(shadow_opacity, 4),
            "fontSans": parse_primary_font(root_vars.get("font-sans", ""), "Geist"),
            "fontMono": parse_primary_font(root_vars.get("font-mono", ""), "Geist Mono"),
        },
        "light": extract_palette(raw_blocks[":root"]),
        "dark": extract_palette(raw_blocks[".dark"]),
    }


def render_theme_json(theme: dict[str, Any]) -> str:
    return json.dumps(theme, indent=2, sort_keys=False) + "\n"


def render_qml_palette_js(theme: dict[str, Any]) -> str:
    def dump_obj(mapping: dict[str, Any]) -> str:
        lines = ["{"]
        items = list(mapping.items())
        for i, (k, v) in enumerate(items):
            comma = "," if i + 1 < len(items) else ""
            lines.append(f"    {k}: {json.dumps(v)}{comma}")
        lines.append("}")
        return "\n".join(lines)

    return (
        "// Generated by tools/import_tweakcn_theme.py from resources/themes/vercel.css.\n"
        "// Do not edit by hand; update the CSS source and re-run the importer.\n"
        ".pragma library\n\n"
        f"var NAME = {json.dumps(theme['name'])};\n\n"
        f"var METRICS = {dump_obj(theme['metrics'])};\n\n"
        f"var LIGHT = {dump_obj(theme['light'])};\n\n"
        f"var DARK = {dump_obj(theme['dark'])};\n"
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Compile tweakcn CSS theme into Castor design tokens")
    parser.add_argument("--input", type=Path, default=DEFAULT_INPUT, help="Source tweakcn CSS path")
    parser.add_argument("--name", default="vercel", help="Theme preset identifier")
    parser.add_argument("--json-out", type=Path, default=DEFAULT_JSON_OUT, help="Structured JSON output path")
    parser.add_argument("--qml-out", type=Path, default=DEFAULT_QML_OUT, help="QML ThemePalette.js output path")
    parser.add_argument("--check", action="store_true", help="Verify generated outputs match CSS without writing")
    args = parser.parse_args(argv)

    css_text = args.input.read_text(encoding="utf-8")
    theme = parse_theme_css(css_text, name=args.name)
    expected_json = render_theme_json(theme)
    expected_js = render_qml_palette_js(theme)

    if args.check:
        errors: list[str] = []
        for out_path, expected in ((args.json_out, expected_json), (args.qml_out, expected_js)):
            if not out_path.is_file():
                errors.append(f"Missing generated file: {out_path}")
                continue
            actual = out_path.read_text(encoding="utf-8").replace("\r\n", "\n")
            if actual != expected:
                errors.append(f"Out-of-date generated file: {out_path}")
        if errors:
            for err in errors:
                print(f"FAIL {err}", file=sys.stderr)
            return 1
        print("PASS theme codegen parity.")
        return 0

    args.json_out.parent.mkdir(parents=True, exist_ok=True)
    args.qml_out.parent.mkdir(parents=True, exist_ok=True)
    args.json_out.write_text(expected_json, encoding="utf-8", newline="\n")
    args.qml_out.write_text(expected_js, encoding="utf-8", newline="\n")
    print(f"Generated {args.json_out} and {args.qml_out} from {args.input}.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
