---
name: castor-motion
description: Read this skill whenever creating, editing, or reviewing any .qml UI file or GLSL shader under resources/shaders/ in Castor. Encodes Castor's 4-layer UI architecture, 120 FPS Qt 6 Quick motion physics, GPU-only rendering rules, RHI GLSL 440 shader contracts, and surface restraint principles.
---

# Castor Motion Engineering Craft

Motion in Castor is physical feedback, not decoration. Every transition earns its frame budget by clarifying spatial origin, preserving continuity across state changes, and staying silent when idle.

## Live Source of Truth

Do not memorize or copy token values into docs or panels. Read the live definitions directly before writing UI or shader code:

- Design tokens, colors, radii, durations, cubic-bezier curves, spring pairs, and `motionScale`: `resources/qml/Theme.qml`
- Config-driven Markdown typography, spacing presets, and prose/syntax palettes: `resources/themes/markdown-style.json` (validated by `schema/markdown-style.schema.json`, served via `MarkdownStyleRegistry` and `markdownStyle`)
- Shared controls, containers, and motion primitives: `resources/qml/ui/`
- RHI GLSL 440 shaders and compilation list: `resources/shaders/` and `xmake.lua`
- Mechanical guardrails and doc rules: `AGENTS.md` and `tests/lint_repo.py`

## 4-Layer UI Architecture & Slot Composition

Keep UI code strictly layered so visual craft scales without duplicating animation plumbing:

1. **Tokens (`resources/qml/Theme.qml`)**: Single source for live Material 3 HCT colors (`Qcm.Material` `MD.Token.color`, `PaletteNeutral`, seed `#4E5B6E`), typography stacks (`Segoe UI Variable Text` + `Microsoft YaHei UI`), spacing, radii, z-layers, durations, easing curves, spring constants, and global `motionScale`.
2. **UI & Motion Primitives (`resources/qml/ui/`, `resources/qml/components/VectorIcon.qml`)**: Reusable controls wrapping `Qcm.Material` (`MD.Ripple` Skia state layers, `MD.Clickable`, `MD.ElevationRectangle` analytic 9-patch GPU shadows, `MD.Icon` Material Symbols Rounded) plus motion containers (`CastorSurface`, `CastorPresence`, `CastorFloatingHighlight`, `CastorSpringList`, `CastorExpandable`, `CastorSplitSash`, `CastorPopup`, `CastorSegmentedControl`, `CastorButton`, `CastorIconButton`, `CastorScrollBar`).
3. **RHI Shaders (`resources/shaders/`)**: Compiled via Qt `qsb` to cross-backend `.qsb` bytecode (GLSL, HLSL, MSL) for crisp SDF geometry and zero-jank GPU effects where QML rectangles fall short.
4. **Feature Panels via Slots (`resources/qml/panels/`, `resources/qml/components/`)**: Compose primitives using `default property alias contentData` slots. Panels never `import Qcm.Material` directly (`[qml-m3-layering]`); standard M3 chrome and motion live inside `Theme.qml`, `VectorIcon.qml`, and `resources/qml/ui/`.

## Material 3 Desktop Composition (Google AI Studio Standard)

1. **Full-bleed flat panes separated by 1px hairlines**: Sidebars, tab groups, chat, terminal, and inspectors sit flush to window edges with `CastorDivider` (`Theme.border` / `Theme.borderSoft`) — never wrap top-level panes in outer cards, gaps, or drop shadows.
2. **Tonal surface hierarchy**: In dark mode, sidebars sit deeper than the reading canvas (`Theme.sidebarBg` `#0E0E0F` < `Theme.centerBg` `#131314`). In light mode, sidebars sit gently tinted beside a pure white canvas (`Theme.sidebarBg` `#F5F3F4` vs `Theme.centerBg` `#FFFFFF`). Active selections use `Theme.m3SecondaryContainer` / `Theme.m3OnSecondaryContainer`.
3. **Elevation belongs exclusively to floating overlays**: Popovers, dropdowns, and dialogs use `CastorPopup` / `CastorSurface` (`MD.ElevationRectangle` analytic GPU shadow, zero offscreen FBO VRAM). Static containers rely on tonal contrast and 1px hairlines.
4. **Unified Material Symbols iconography**: Standard UI glyphs route through `VectorIcon` (`MD.Icon`, `Text.CurveRendering`) with `fill: true` for active navigation states; `image://castor-icon/` serves only brand and vendor marks.
5. **Config-driven editorial Markdown**: Prose colors, syntax palettes, line-height, paragraph/list gaps, and inline-code pill metrics live in `resources/themes/markdown-style.json` (default `compact`: tight intra-paragraph wrap vs clear inter-paragraph breaks, overridable via `<dataDir>/markdown-style.json` with live hot-reload) — never hardcode hex colors or inline CSS spacing in C++ (`[cpp-no-hardcoded-ui-colors]`, `[cpp-no-hardcoded-css-metrics]`, `[markdown-style-config]`).

## Motion Physics & Choreography

- **Interruptible springs for spatial movement**: Prefer `SpringAnimation` over fixed-duration `NumberAnimation` when tracking user targets (selection highlights, drag indicators, sliding pills, displaced list items). Springs carry velocity through mid-flight retargeting instead of snapping or stalling.
- **Asymmetric enter vs exit timing**: Entrances invite attention (`Theme.motionNormalMs` with `Theme.easeOutExpoCurve` or `Theme.easeSpringPopCurve`). Exits clear the way fast (`Theme.motionInstantMs` with `Theme.easeSnappyCloseCurve`). Users feel snappy when dismissals finish in roughly half the time of arrivals.
- **Origin-aware transforms**: Scale and reveal from the element's semantic anchor (`Item.TopLeft`, `Item.Bottom`, click coordinates, or `Item.Center`). Keep subtle scale excursions (`0.94` to `1.0`) so chrome feels taut and machined rather than rubbery.
- **Shared floating highlight drift**: When selection moves across tabs, segments, or sidebar rows, animate one shared `CastorFloatingHighlight` pill between target items instead of cross-fading separate static backgrounds.
- **List displacement inertia**: Use `CastorSpringList` (or equivalent `displaced` `SpringAnimation` transitions) so siblings glide smoothly around inserted or removed rows.
- **Respect `Theme.motionScale`**: Multiply animated durations by `Theme.motionScale` and gate spring behaviors on `Theme.motionScale > 0` so reduced-motion settings or fast automated checks behave cleanly.
- **Decouple layout from visual transforms**: Animate `opacity`, `scale`, and `Translate.y` inside scene-graph transforms instead of hammering layout-bound `y`, `width`, or `anchors.margins` every frame.

## Good vs Bad QML Patterns

### Presence Wrapper vs Raw `visible` Toggle

```qml
// Bad: harsh frame pop, no exit continuity
Rectangle {
    visible: panel.hasAlert
    anchors.top: parent.top
}

// Good: GPU-composited enter/exit with zero idle paint cost once hidden
CastorPresence {
    shown: panel.hasAlert
    origin: Item.Top
    enterScale: 0.96
    enterOffsetY: 6
    CastorSurface {
        elevation: "card"
        anchors.fill: parent
    }
}
```

### Scene-Graph Animations vs `Timer` Loops

```qml
// Bad: jittery CPU polling that ignores display VSync (blocked by [qml-no-timer-animation])
Timer {
    interval: 16
    repeat: true
    running: root.animating
    onTriggered: indicator.x += 2
}

// Good: VSync-locked animation on the render thread
Behavior on x {
    SpringAnimation {
        spring: Theme.springSnappy
        damping: Theme.springDampingSnappy
        epsilon: 0.25
    }
}
```

For delta-driven continuous motion (such as discrete mouse-wheel smoothing), use `FrameAnimation` gated on a real active condition so it stops completely at rest.

### GPU-Only Properties vs Layout Thrashing

```qml
// Bad: mutates anchored geometry / forces parent Layout recalculation per frame
NumberAnimation {
    property: "anchors.topMargin"
    duration: Theme.motionFastMs
}

// Good: shifts GPU transform node with zero layout invalidation
transform: Translate {
    y: root.shown ? 0 : 6
    Behavior on y {
        NumberAnimation {
            duration: Math.round(Theme.motionFastMs * Theme.motionScale)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.easeOutExpoCurve
        }
    }
}
```

When an expandable section genuinely needs vertical space to push siblings (`CastorExpandable`), animate one normalized `0.0 -> 1.0` progress property feeding `implicitHeight` and `opacity`, clip to bounds, and hide content once collapsed.

### Gated GPU Effects vs Idle GPU Burn

Every `MultiEffect`, `ShaderEffect`, and `Animation.Infinite` must carry a dynamic gate (blocked by `[qml-no-idle-gpu-burn]`):

```qml
// Bad: renders offscreen shadow/effect and ticks loop even when hidden
MultiEffect {
    source: card
    shadowEnabled: true
}
NumberAnimation {
    target: spinner
    property: "rotation"
    from: 0; to: 360
    duration: Theme.motionSpinnerRotateMs
    loops: Animation.Infinite
}

// Good: zero idle VRAM and zero wasted frame ticks
MultiEffect {
    anchors.fill: card
    source: card
    visible: root.visible && root.elevation === "elevated"
    shadowEnabled: visible
    shadowColor: Theme.shadowColor
    shadowBlur: Theme.shadowBlur
    shadowVerticalOffset: Theme.shadowOffsetY
    autoPaddingEnabled: true
}
NumberAnimation {
    target: spinner
    property: "uRotation"
    from: 0.0; to: 1.0
    duration: Theme.motionSpinnerRotateMs
    loops: Animation.Infinite
    running: root.visible && root.running
}
```

### Dark-Mode Top Specular Hairlines

Drop shadows melt into dark and acrylic backgrounds. Define depth with layered surface contrast plus a subtle 1px inner top specular edge (`Theme.surfaceTopHighlight`). Reuse `CastorSurface` with `elevation: "card"` or `"elevated"` so light, dark, and pure acrylic skins stay calibrated automatically.

### Zero Raw Colors, Fonts, Durations, or Beziers

Outside `resources/qml/Theme.qml`, never inline hex colors, `Qt.rgba(...)`, font strings, literal animation millisecond numbers, or inline `bezierCurve` arrays. Always pull tokens from `Theme.*`.

## RHI GLSL 440 Shader Contracts

When building a custom fragment or vertex shader under `resources/shaders/`:

1. **Header & std140 UBO layout**: Start with `#version 440`. Put `mat4 qt_Matrix;` and `float qt_Opacity;` first inside `layout(std140, binding = 0) uniform buf`, followed by custom `u*` uniforms matching QML property names and types exactly.
2. **Premultiplied alpha output**: Multiply final RGB and alpha by `qt_Opacity` (e.g. `fragColor = vec4(outRgb, outA) * qt_Opacity;`) so nested `opacity` animations blend cleanly without dark fringes.
3. **Resolution-independent anti-aliasing**: Use `fwidth(...)` with `smoothstep` for SDF edges so curves stay razor-sharp across 100%, 125%, 150%, and 200% DPI scaling.
4. **Zero `QtQuick.Shapes`**: Keep vector geometry in `VectorIcon` or SDF fragment shaders.
5. **Dual registration**: Every shader referenced via `qrc:/shaders/<name>.<stage>.qsb` MUST exist under `resources/shaders/`, appear in the `shaders` list in `xmake.lua` (`before_build` `qsb` compilation), and be bundled in `resources/resources.qrc` (`[qml-shader-registered]`).
6. **Graceful gating & release**: Gate `ShaderEffect.visible` on the active state (and `status !== ShaderEffect.Error` where fallback content exists). Release temporary `grabToImage` snapshots once a transition completes so idle VRAM drops back to zero.

## Restraint vs Expressive Motion

| Context | Motion Stance |
| :--- | :--- |
| Typing, cursor caret, terminal echo, keyboard shortcuts | **Instant (0 ms)**. Never add animation lag to direct text input or command execution. |
| Hover tint, focus border, button press press-in | **Ultra-fast micro-feedback** (`Theme.motionInstantMs` color, subtle spring press scale `0.96`). |
| Popovers, menus, dialogs, `CollapsibleSection` expand/collapse | **Crisp asymmetric choreography** (`CastorPopup`, `CastorPresence`, `CastorExpandable`). |
| Tab/segment/row selection changes, list insert/remove/reorder | **Continuous physical motion** (`CastorFloatingHighlight`, `CastorSegmentedControl`, `CastorSpringList`). |
| Theme skin switches, active thinking/running indicators | **Focused GPU shader craft** (`ThemeRevealOverlay`, `CastorRingSpinner`, `CastorThinkingShimmer`). |

## Verification Before Finishing

1. Run `python tests/lint_repo.py` and confirm zero violations across `qmllint`, token rules, `[qml-m3-layering]`, `[qml-m3-foundation]`, `[qml-static-pane-divider]`, `[qml-no-idle-gpu-burn]`, `[qml-no-timer-animation]`, `[qml-shader-registered]`, and `[skill-ref-drift]`.
2. Verify visual feel and GPU stillness using `.agents/skills/verify/SKILL.md` (capture PNG + MP4 proof for state transitions, inspect frames for clipping or dark-mode border contrast, and confirm zero idle animation loops when quiet).
