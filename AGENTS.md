# AGENTS.md — Castor Engineering & Verification Rules

Read this before modifying code in **Castor**.

## 1. Architecture & Non-Negotiables
- **Stack**: Native **Qt 6 Quick (QML + C++20)** dynamically linked under **LGPLv3**, built strictly with **xmake** (`xmake.lua`).
- **Hard Bans**:
  - Zero `CMakeLists.txt` (xmake only).
  - Zero WebView / Electron / xterm.js.
  - Zero GPL-only Qt modules (stick to LGPLv3 modules: `QtCore`, `QtGui`, `QtNetwork`, `QtQml`, `QtQuick`, `QtQuickControls2`, `QtQuickLayouts`, `QtTest`).
  - Zero fake memory tricks (`EmptyWorkingSet`, `SetProcessWorkingSetSize(-1, -1)`).
  - Zero hardcoded personal paths (resolve via `QDir::currentPath()`, env vars, or xmake config).
- **Layering (`src/`)**:
  - `src/platform/` — OS-native window chrome, Win11 DWM Acrylic, real OS memory counters.
  - `src/terminal/` — ConPTY + Job Object process-tree cleanup, VT500/TrueColor/AltScreen/2026 parser, 2-Draw-Call GPU Scene Graph terminal.
  - `src/agents/` — Agent protocols (`codex app-server`, `claude stream-json`, ACP) & idle lifecycle.
  - `src/ui/` — Qt/QML native bridges (`CastorIconProvider`, future file tree & diff models).
  - `src/testing/` — Embedded zero-overhead `Qt6Test` debug bridge (only active when `--debug-port` is passed).
  - `resources/` — `resources.qrc`, `qml/components/`, `qml/panels/`, `shaders/`.

## 2. Visual Gate
Align all UI changes with `docs/DESIGN-SYSTEM.md` and `docs/assets/reference-ui.jpg`:
- **No "贴心小字"**: zero verbose helper captions, onboarding prose, or redundant subtitles.
- **No Emoji UI icons**: use monochrome `VectorIcon` paths only.
- **Both Light & Dark modes**: every surface and rich-text element (including Markdown HTML) must maintain crisp contrast in both Light and Dark Acrylic themes.
- **Accessible handles**: every new interactive QML control must declare both `objectName` (for Qt6Test bridge) and `Accessible.role` / `Accessible.name` (for FlaUI.UIA3 black-box verification).

## 3. Mandatory Verification Gate (`/verify`)
Never declare a feature or bug fix done on "it compiles" alone. Follow `.agents/skills/verify/SKILL.md`:
1. Drive a **sandboxed instance** via `python tests/castor_ctl.py launch --run-id <id>` (defaults to `--offscreen` so the user's desktop is never interrupted; use `--foreground` only for OS-coupled DWM Acrylic / IME / Aero Snap / FlaUI foreground verification).
2. Capture **both screenshot PNGs and an H.264 `demo.mp4` video** (`record-start` / `record-stop`) demonstrating the change, inspect screenshots directly, and run `flaui-inspect` / `flaui-assert` for black-box OS UIA cross-verification.
3. Always run `python tests/castor_ctl.py teardown --run-id <id>` and confirm evidence survives under `build/verify/runs/<id>/`.
4. Work in small, verifiable PR slices; whenever a new bug slips through, add a check to `.agents/skills/verify/features/` so it cannot regress.
