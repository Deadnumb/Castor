# AGENTS.md — Repository Guardrails

Mechanical rules are enforced by `xmake lint` (`tests/lint_repo.py`) and unit tests (`tests/test_*.py`). Keep this file concise: when a recurring mistake can be checked mechanically, encode a rule instead of adding prose.

## Enforced Checks


| Rule                                                                                                                                                                                               | Enforcer                                                                                                         |
| :-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | :---------------------------------------------------------------------------------------------------------------- |
| Build with `xmake` only (no `CMakeLists.txt`); LGPLv3 Qt 6 modules only                                                                                                                            | `xmake lint` (`[no-cmake]`, `[no-gpl-qt]`)                                                                       |
| Every third-party dependency registered in `schema/dependency-licenses.json` (no GPL/AGPL/SSPL/proprietary; LGPL/MPL dynamic-only)                                                                 | `xmake lint` (`[dependency-license]`)                                                                            |
| No Qt headers in core, platform, runtime, or CLI modules                                                                                                                                           | `xmake lint` (`[no-qt-in-core]`)                                                                                 |
| Single JSON library (`glaze` isolated strictly inside `castor_json` `.cpp` files; no `nlohmann_json`)                                                                                              | `xmake lint` (`[no-nlohmann-json]`, `[glaze-isolated]`)                                                          |
| Single Win32 UTF-8 conversion boundary (`src/platform/win_utf8.h`)                                                                                                                                 | `xmake lint` (`[single-win-utf8]`)                                                                               |
| OS headers, `#ifdef` OS guards, and `win_*`/`posix_*`/`conpty_*` imports stay strictly inside OS-specific files under `src/platform/` (zero tolerance outside `src/platform/` and in neutral `src/platform/` headers) | `xmake lint` (`[no-platform-impl-import]`, `[no-os-headers-outside-platform]`, `[no-os-ifdef-outside-platform]`) |
| Entrypoints `src/*/main.cpp` stay &lt;= 220 lines and use `CLI::App` (no `argv[i]` loops)                                                                                                          | `xmake lint` (`[slim-entrypoint]`, `[no-handrolled-cli]`)                                                        |
| Source and QML files stay &lt;= 800 lines (capped ratchet for oversized files)                                                                                                                     | `xmake lint` (`[file-size-budget]`)                                                                              |
| Runtime modules under `src/runtime/` log via `spdlog` (no raw `printf`/`fprintf`/`puts`)                                                                                                           | `xmake lint` (`[no-raw-fprintf-in-runtime]`)                                                                     |
| No WebView / Electron / `xterm.js`, no `EmptyWorkingSet`, no hardcoded personal paths                                                                                                              | `xmake lint` (`[banned-api]`)                                                                                    |
| No `QtQuick.Shapes`, no Emoji UI icons, no unsolicited UI helper/tutorial captions or shortcut hint bars                                                                                                                                      | `xmake lint` (`[no-qtquick-shapes]`, `[no-emoji-ui]`, `[no-ui-fluff]`)                                                                                |
| All QML colors, font families, animation durations, and easing curves come from `resources/qml/Theme.qml` (compiled from `resources/themes/vercel.css`)                                              | `xmake lint` (`[theme-tokens-only]`, `[theme-codegen-drift]`, `[qml-no-hardcoded-font]`, `[qml-no-magic-motion]`, `[qml-no-magic-easing]`) |
| C++ renderers under `src/` never hardcode aesthetic hex/`rgba()` colors or inline CSS spacing/typography metrics; Markdown & syntax styles live in `resources/themes/markdown-style.json` (`schema/markdown-style.schema.json`, bundled in `resources/resources.qrc`) and resolve through `MarkdownStyleRegistry` | `xmake lint` (`[cpp-no-hardcoded-ui-colors]`, `[cpp-no-hardcoded-css-metrics]`, `[markdown-style-config]`) |
| Panels reuse `resources/qml/ui/` primitives (`CastorPopup`, `CastorContextMenu`, `CastorTooltip`, `CastorScrollBar`, `CastorTextField`, `CastorSegmentedControl`, `CastorSurface`, `CastorPresence`, `CastorFloatingHighlight`, `CastorSpringList`, `CastorExpandable`, `CastorSplitSash`) and pass Qt 6 `qmllint` (`.qmllint.ini`); `Qcm.Material` stays isolated inside `Theme.qml`, `VectorIcon.qml`, and `resources/qml/ui/` | `xmake lint` (`[qml-no-raw-scrollbar]`, `[qml-no-raw-popup]`, `[qml-no-raw-tooltip]`, `[qml-no-raw-menu]`, `[qml-no-raw-popup-backdrop]`, `[qml-m3-layering]`, `[qml-m3-foundation]`, `[qmllint]`) |
| Pane-splitting dividers in `resources/qml/panels/` must be interactively draggable via `CastorSplitSash` (unless resizing is genuinely unreasonable and explicitly justified with `// static-divider: <reason>`) | `xmake lint` (`[qml-static-pane-divider]`) |
| Every `.qml` file under `resources/qml/panels/` is listed in `APPROVED_QML_PANELS` (`tests/lint_repo.py`); a new panel or modal requires explicit operator UI approval first | `xmake lint` (`[qml-panel-manifest]`)                                                            |
| Dynamic gating on `Animation.Infinite`, `ShaderEffect`, and `MultiEffect`; no `Timer` animation loops; registered `.qsb` shaders; valid skill file path references | `xmake lint` (`[qml-no-idle-gpu-burn]`, `[qml-no-timer-animation]`, `[qml-shader-registered]`, `[skill-ref-drift]`) |
| Interactive QML controls expose `objectName` and `Accessible.name` (or use `resources/qml/ui/`)                                                                                                    | `xmake lint` (`[qml-a11y]`)                                                                                      |
| No tombstone comments or stage/changelog narration in comments or docs (ZH+EN)                                                                                                                     | `xmake lint` (`[no-tombstones]`)                                                                                 |
| No internal workflow jargon or opaque shorthand in comments or docs                                                                                                                                | `xmake lint` (`[no-internal-jargon]`)                                                                            |
| No hand-maintained directory trees in docs                                                                                                                                                         | `xmake lint` (`[no-dir-tree]`)                                                                                   |
| Canonical short domain terms only (`schema/glossary.json`, no ambiguous aliases)                                                                                                                   | `xmake lint` (`[canonical-terms]`)                                                                               |
| Control-plane `.proto` contracts pass `buf lint`, `buf breaking`, and `gen/` codegen parity                                                                                                        | `xmake lint` (`[buf-lint]`, `[buf-breaking]`, `[buf-codegen-drift]`)                                             |
| Architecture diagrams in `docs/architecture/*.c4` stay anchored to live source files, `src/` subsystems, and `xmake.lua` production targets                                                         | `xmake lint` (`[architecture-drift]`)                                                                            |
| Persisted JSON and JSON-RPC contracts conform to `schema/*.schema.json`                                                                                                                            | `python -m unittest discover -s tests -p "test_schemas.py"`                                                      |


## Approved Libraries (Reuse First)

Check this table and `xmake.lua` before writing >80 lines of non-domain infrastructure.


| Concern                            | Approved Library                                                         |
| :---------------------------------- | :------------------------------------------------------------------------ |
| CLI parsing                        | `CLI11` (`<CLI/CLI.hpp>`)                                                |
| Logging & formatting               | `spdlog` / `fmt` (`<spdlog/spdlog.h>`, `<spdlog/fmt/fmt.h>`)             |
| Async & coroutines                 | `Asio` (standalone, `<asio.hpp>`)                                        |
| Control-plane contracts & RPC wire | `Buf` + `protobuf-cpp` (`libprotobuf-lite`, `<google/protobuf/arena.h>`) |
| Typed & dynamic JSON / NDJSON      | `glaze` (`src/core/json/`, isolated to `castor_json`)                    |
| Git operations                     | `libgit2` (`<git2.h>`)                                                   |
| Syntax highlighting                | `tree-sitter` (`<tree_sitter/api.h>`)                                    |
| Markdown parsing                   | `md4c` (`<md4c.h>`)                                                      |
| Terminal VT emulation              | `libghostty-vt`                                                          |
| Desktop UI                         | Qt 6 Quick (LGPLv3 modules only) + `Qcm.Material` (`hypengw/QmlMaterial`, MIT + Apache-2.0) |

## UI Kit Primitives (`resources/qml/ui/`, Reuse First)

All panels and dialogs must compose these shared controls instead of hand-rolling raw Qt Quick primitives:

| Need | Primitive | Contract |
| :--- | :--- | :--- |
| Icon action with keycap tooltip | `CastorIconButton` | `MD.Ripple` Skia state layer + spring press + built-in `tooltipText` / `tooltipShortcut` |
| Labeled button (`surface`/`ghost`/`accent`) | `CastorButton` | `MD.Ripple` Skia state layer + `Theme.accent` M3 neutral-slate primary |
| Modal dialog / anchored dropdown | `CastorPopup` | Spring pop-in + `MD.ElevationRectangle` analytic 9-patch GPU shadow (zero offscreen FBO) |
| Right-click context menu | `CastorContextMenu` | Single shared window instance via `contextMenuHost.openContextMenu()`; viewport-clamped, zero per-row popups |
| Keycap shortcut tooltip | `CastorTooltip` | Dark pill + auto-split `[Ctrl] + [Key]` keycaps |
| Single-line search / text input | `CastorTextField` | Leading icon/prefix + clear button + focus border |
| Sliding pill mode switcher | `CastorSegmentedControl` | Spring-animated elevated thumb (`Chat` / `Terminal`, etc.) |
| Overlay scrollbar & 1px hairline | `CastorScrollBar`, `CastorDivider` | 5px auto-fade scrollbar; crisp `Theme.border` / `soft` hairline for fixed headers/menus |
| Interactive pane split divider | `CastorSplitSash` | 1px hairline with 9px hit-target, hover/press accent bar, and scene-space `dragDelta` for resizing sibling panes |
| Layered surface & top specular hairline | `CastorSurface` | `"flat"` / `"card"` / `"elevated"` container with dark/pure 1px top highlight and `MD.ElevationRectangle` analytic shadow |
| Animated enter/exit presence | `CastorPresence` | GPU-composited `opacity` + `scale` + `Translate.y` wrapper with asymmetric timing; hides when faded out |
| Shared sliding highlight pill | `CastorFloatingHighlight` | Tracks `targetItem` in `coordinateSpace` via interruptible `SpringAnimation` |
| Damped animated list | `CastorSpringList` | `ListView` with `add`/`remove`/`displaced` spring transitions and built-in `CastorScrollBar` |
| Smooth clipped expand/collapse | `CastorExpandable` | Normalized progress animating `implicitHeight` and `opacity`; hidden when collapsed |
| GPU motion & status primitives | `CastorRingSpinner`, `CastorThinkingShimmer`, `ThemeRevealOverlay` | RHI GLSL 440 shaders (`resources/shaders/*.frag`), zero `QtQuick.Shapes` |


## Engineering Principles

1. **Reuse before hand-rolling**: inspect Qt 6 built-ins, existing `resources/qml/ui/` controls, and established packages before writing custom infrastructure.
2. **UI restraint**: zero helper fluff, onboarding captions, or decorative pills. Every visual element must serve a concrete purpose.
3. **UI design freeze**: never invent new modals, cards, options, panels, or custom motion without explicit operator approval. Direct implementation is allowed only when reusing `resources/qml/ui/` primitives or copying an operator-specified reference.
4. **Clear code comments**: use concise English comments describing module contracts and non-obvious invariants. Leave change rationale in Git commit messages.
5. **Automated UI verification**: project-specific UI test recipes live in `.agents/skills/verify/SKILL.md` for agents running local verification.
6. **Motion & shader craft**: read `.agents/skills/castor-motion/SKILL.md` before creating, editing, or reviewing any `.qml` or `resources/shaders/*` file.