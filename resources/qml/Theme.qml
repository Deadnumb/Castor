pragma Singleton
import QtQuick
import "ThemePalette.js" as Palette

// Single-source design tokens for Castor's 3 skins + global/category scaling:
//   "light" — Vercel Light (compiled from resources/themes/vercel.css)
//   "dark"  — Vercel Dark  (compiled from resources/themes/vercel.css)
//   "pure"  — Pure Acrylic (full-window translucent glass with 1px hairlines)
QtObject {
    property string skin: "dark"
    property string terminalTheme: "dark" // "dark" | "follow"
    property real uiScale: 1.0
    property real terminalScale: 1.0
    property real chatScale: 1.0
    property real markdownScale: 1.0
    property real codeScale: 1.0
    property real sidebarScale: 1.0
    property bool windowActive: true
    property int modalOpenCount: 0

    function effectiveScale(categoryScale) {
        const scoped = (categoryScale !== undefined && categoryScale > 0) ? categoryScale : 1.0
        return uiScale * scoped
    }

    readonly property bool dark: skin !== "light"
    readonly property bool pure: skin === "pure"
    readonly property bool pureInactive: pure && !windowActive
    readonly property real pureDimDelta: pureInactive ? 0.10 : 0.0
    readonly property bool terminalDark: terminalTheme !== "follow" || dark
    readonly property var activePalette: dark ? Palette.DARK : Palette.LIGHT

    // Default sans-serif UI and monospace stacks (decoupled from terminalPrefs.fontFamily).
    readonly property var defaultUiFontFamilies: ["Microsoft YaHei UI", "Segoe UI Variable Text", "Segoe UI", "Noto Sans SC"]
    readonly property var defaultMonoFontFamilies: ["Cascadia Mono", "JetBrains Mono", "Consolas"]
    // Typography families (populated at startup; terminal font stays isolated to TerminalPane).
    property string uiFont: "Segoe UI"
    property string monoFont: "Cascadia Mono"
    property string codeFont: "Cascadia Mono"
    // Full fallback stacks so QML Text/TextEdit preserves crisp CJK + Latin glyphs on Windows.
    readonly property var uiFontFamilies: [uiFont, "Microsoft YaHei UI", "Noto Sans SC", "Segoe UI"]
    readonly property var monoFontFamilies: [monoFont, "Cascadia Mono", "Consolas", "Microsoft YaHei UI"]

    // Scaled typography tokens
    readonly property int fontXs: Math.max(10, Math.round(12 * uiScale))
    readonly property int fontSm: Math.max(11, Math.round(13 * uiScale))
    readonly property int fontMd: Math.max(12, Math.round(14 * uiScale))
    readonly property int fontLg: Math.max(14, Math.round(16 * uiScale))
    readonly property int fontH1: Math.max(18, Math.round(21 * uiScale))
    readonly property int fontH2: Math.max(15, Math.round(17 * uiScale))
    readonly property int fontH3: Math.max(13, Math.round(15 * uiScale))
    readonly property int fontH4: Math.max(12, Math.round(14 * uiScale))
    readonly property int chatFontH1: Math.max(16, Math.round(18 * uiScale))
    readonly property int chatFontH2: Math.max(14, Math.round(16 * uiScale))
    readonly property int chatFontH3: Math.max(13, Math.round(15 * uiScale))
    readonly property int chatFontH4: Math.max(12, Math.round(14 * uiScale))
    readonly property int fontCode: Math.max(11, Math.round(12.5 * uiScale))
    readonly property int codeFontSize: Math.max(9, Math.round(13 * effectiveScale(codeScale)))
    readonly property int chatFontSize: Math.max(10, Math.round(14 * effectiveScale(chatScale)))
    readonly property int markdownFontSize: Math.max(10, Math.round(14 * effectiveScale(markdownScale)))
    readonly property int terminalFontSize: Math.max(9, Math.round(14 * effectiveScale(terminalScale)))

    // Spacing scale
    readonly property int spaceXs: Math.round(4 * uiScale)
    readonly property int spaceSm: Math.round(8 * uiScale)
    readonly property int spaceMd: Math.round(12 * uiScale)
    readonly property int spaceLg: Math.round(16 * uiScale)
    readonly property int spaceXl: Math.round(24 * uiScale)

    // Scaled layout geometry tokens
    readonly property int topBarHeight: Math.round(44 * uiScale)
    readonly property int tabBarHeight: topBarHeight
    readonly property int activityBarHeight: Math.round(36 * uiScale)
    readonly property int paneHeaderHeight: Math.round((pure ? 28 : 30) * uiScale)
    readonly property int rowHeight: Math.round(30 * uiScale)
    readonly property int sidebarWidth: Math.round(252 * uiScale)
    readonly property int rightSidebarWidth: Math.round(284 * uiScale)

    // Corner radii derived from compiled theme metrics (square-edged in pure acrylic terminal mode)
    readonly property int radiusSm: pure ? 0 : Palette.METRICS.radiusSm
    readonly property int radiusControl: pure ? 2 : Palette.METRICS.radiusMd
    readonly property int radiusTab: pure ? 0 : Palette.METRICS.radiusMd
    readonly property int radiusCard: pure ? 2 : Palette.METRICS.radiusLg
    readonly property int radiusComposer: pure ? 8 : 14

    // Window stacking z-layers
    readonly property int zPanes: 5
    readonly property int zSplitters: 12
    readonly property int zSashes: 30
    readonly property int zPinnedChrome: 40
    readonly property int zDragPreview: 150
    readonly property int zDragPill: 200
    readonly property int zThemeReveal: 900

    // Motion scale, durations, cubic-bezier curves, and spring physics (single source for all QML animations)
    property real motionScale: 1.0
    readonly property int motionInstantMs: 110
    readonly property int motionFastMs: 150
    readonly property int motionNormalMs: 220
    readonly property int motionSpringPopMs: 240
    readonly property int motionModelPopOpenMs: 280
    readonly property int motionModelPopCloseMs: 140
    readonly property int motionModalBlurMs: 220
    readonly property int motionSegmentedMs: 220
    readonly property int motionTooltipDelayMs: 320
    readonly property int motionSidebarOpenMs: 380
    readonly property int motionSidebarCloseMs: 300
    readonly property int motionThemeRevealMs: 320
    readonly property int motionWheelSmoothMs: 140
    readonly property int motionSpinnerRotateMs: 2000
    readonly property int motionSpinnerDashMs: 1500
    readonly property int motionShimmerMs: 1800
    readonly property var easeOutExpoCurve: [0.16, 1.0, 0.3, 1.0, 1.0, 1.0]
    readonly property var easeSnappyCloseCurve: [0.32, 0.72, 0.0, 1.0, 1.0, 1.0]
    readonly property var easeStandardCurve: [0.2, 0.0, 0.0, 1.0, 1.0, 1.0]
    readonly property var easeSpringPopCurve: [0.34, 1.38, 0.64, 1.0, 1.0, 1.0]
    readonly property var easeModelPopUpCurve: [0.22, 1.28, 0.36, 1.0, 1.0, 1.0]
    readonly property var easeEmphasizedCurve: [0.05, 0.7, 0.1, 1.0, 1.0, 1.0]
    // Qt Quick SpringAnimation tuning pairs (damping in [0.0, 1.0])
    readonly property real springSnappy: 4.8
    readonly property real springDampingSnappy: 0.42
    readonly property real springBouncy: 4.2
    readonly property real springDampingBouncy: 0.26
    readonly property real springGentle: 2.8
    readonly property real springDampingGentle: 0.38
    // M3 Expressive spatial spring tuning pairs
    readonly property real springSpatialDefault: 3.4
    readonly property real springDampingSpatialDefault: 0.42
    readonly property real springSpatialFast: 5.2
    readonly property real springDampingSpatialFast: 0.46

    // Elevation shadow metrics and dark-surface top specular highlight
    readonly property color shadowColor: pure
        ? Qt.rgba(0.0, 0.0, 0.0, 0.42)
        : (dark ? Qt.rgba(0.0, 0.0, 0.0, 0.50) : Qt.rgba(0.10, 0.10, 0.10, Palette.METRICS.shadowOpacity))
    readonly property real shadowBlur: 0.45
    readonly property int shadowOffsetY: Math.max(2, Palette.METRICS.shadowY * 3)
    readonly property color surfaceTopHighlight: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.06 : 0.11)
        : (dark ? Qt.rgba(1, 1, 1, 0.07) : "transparent")

    // Monochrome project monogram tokens
    readonly property color projectBadgeBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.08 : 0.13)
        : activePalette.secondary
    readonly property color projectBadgeFg: pure ? "#F5F5F5" : activePalette.secondaryForeground
    readonly property var badgeColors: [projectBadgeBg]
    function projectBadgeColor(idx) {
        return projectBadgeBg
    }

    // Unified single-pass glass canvas & wallpaper scrim tokens for Pure Acrylic mode.
    function pureGlassBgFor(opacity) {
        const val = (opacity === undefined || isNaN(Number(opacity))) ? 0.68 : Number(opacity)
        const alpha = Math.max(0.08, Math.min(0.95, val + pureDimDelta))
        return Qt.rgba(0.038, 0.045, 0.062, alpha)
    }
    readonly property color pureGlassBg: pureGlassBgFor(0.68)
    function wallpaperScrimFor(opacity) {
        const clamped = Math.max(0.0, Math.min(1.0, Number(opacity || 0)))
        return Qt.rgba(0.025, 0.032, 0.048, Math.min(0.68, 0.28 + clamped * 0.36))
    }

    // Left & Right Sidebars (transparent in pure mode to avoid stacked alpha across regions)
    readonly property color sidebarBg: pure ? "transparent" : activePalette.sidebar
    readonly property color rightSidebarBg: pure ? "transparent" : activePalette.sidebar
    readonly property color sidebarHover: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.05 : 0.08)
        : (dark ? Qt.rgba(1, 1, 1, 0.07) : Qt.rgba(0, 0, 0, 0.045))
    readonly property color sidebarActiveBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.08 : 0.12)
        : activePalette.sidebarAccent
    readonly property color sidebarActiveBorder: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.08 : 0.12)
        : "transparent"

    // Chrome & Workbench Canvas
    readonly property color topBarBg: pure ? "transparent" : activePalette.background
    readonly property color centerBg: pure ? "transparent" : activePalette.background
    readonly property color paneHeaderBg: pure ? "transparent" : activePalette.background
    readonly property color tabActiveBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.07 : 0.10)
        : (dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(0, 0, 0, 0.055))
    readonly property color tabDivider: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.06 : 0.09)
        : (dark ? Qt.rgba(1, 1, 1, 0.08) : Qt.rgba(0, 0, 0, 0.08))
    readonly property color centerSubtleBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.035 : 0.055)
        : activePalette.muted

    // Terminal Surface (keep dark RGB with alpha 0 in pure mode for crisp glyph blending)
    readonly property color terminalTopBarBg: paneHeaderBg
    readonly property color terminalTabBarBg: pure
        ? "transparent"
        : (terminalDark ? "#0B0D10" : activePalette.background)
    readonly property color terminalSurfaceBg: pure
        ? Qt.rgba(0.038, 0.045, 0.062, 0.0)
        : (terminalDark ? "#0B0D10" : activePalette.background)
    readonly property color terminalTabActiveBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.07 : 0.10)
        : Qt.rgba(1, 1, 1, 0.10)
    readonly property color terminalTabBorder: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.07 : 0.11)
        : Qt.rgba(1, 1, 1, 0.10)

    // 1px Hairline Borders & Dividers (muted cool slate hairlines in pure mode, no white glow)
    readonly property color border: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.08 : 0.11)
        : activePalette.border
    readonly property color borderSoft: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.05 : 0.075)
        : (dark ? Qt.rgba(1, 1, 1, 0.08) : activePalette.sidebarBorder)
    readonly property color splitterHairline: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.09 : 0.13)
        : activePalette.border
    readonly property color borderStrong: pure
        ? Qt.rgba(0.82, 0.86, 0.94, pureInactive ? 0.13 : 0.19)
        : (dark ? "#3F3F46" : "#D4D4D8")

    // Drag-to-split drop-zone preview overlay (monochrome neutral)
    readonly property color dropOverlayFill: dark
        ? Qt.rgba(1, 1, 1, 0.10)
        : Qt.rgba(0, 0, 0, 0.06)
    readonly property color dropOverlayBorder: dark
        ? Qt.rgba(1, 1, 1, 0.55)
        : Qt.rgba(0, 0, 0, 0.45)

    // Typography Colors
    readonly property color textPrimary: pure ? "#F8FAFC" : activePalette.foreground
    readonly property color textBody: pure ? "#E2E8F0" : (dark ? "#D6DAE2" : "#2E333C")
    readonly property color textSecondary: pure ? "#CBD5E1" : activePalette.mutedForeground
    readonly property color textMuted: pure
        ? "#94A3B8"
        : (dark ? "#7C8494" : "#7A818E")
    readonly property color textReasoning: pure
        ? Qt.rgba(0.95, 0.96, 0.98, 0.56)
        : (dark ? Qt.rgba(1, 1, 1, 0.48) : Qt.rgba(0, 0, 0, 0.44))

    // Interactive Controls, Markdown Cards, Tables, Diffs & Callouts
    readonly property color btnBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.05 : 0.08)
        : activePalette.card
    readonly property color btnHover: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.08 : 0.12)
        : activePalette.accent
    readonly property color btnBorder: border
    readonly property color inputBg: pure
        ? Qt.rgba(0.02, 0.026, 0.038, 0.36 + pureDimDelta * 0.25)
        : activePalette.card
    readonly property color userBubbleBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.06 : 0.09)
        : (dark ? "#1E2027" : "#F1F3F6")
    readonly property color userBubbleBorder: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.08 : 0.12)
        : (dark ? Qt.rgba(1, 1, 1, 0.08) : "#E2E5EB")
    readonly property color composerBg: pure
        ? Qt.rgba(0.02, 0.026, 0.038, 0.42 + pureDimDelta * 0.25)
        : (dark ? "#16181D" : "#FFFFFF")
    readonly property color composerBorder: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.10 : 0.15)
        : (dark ? Qt.rgba(1, 1, 1, 0.12) : "#D5DAE2")
    readonly property color composerFocusBorder: pure
        ? Qt.rgba(0.82, 0.86, 0.94, 0.28)
        : (dark ? Qt.rgba(174 / 255, 203 / 255, 250 / 255, 0.55) : Qt.rgba(26 / 255, 86 / 255, 219 / 255, 0.55))
    readonly property color codeCardBg: pure
        ? Qt.rgba(0.015, 0.022, 0.034, 0.38 + pureDimDelta * 0.25)
        : (dark ? "#14161B" : "#F5F6F9")
    readonly property color codeHeaderBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.045 : 0.07)
        : (dark ? "#1A1D24" : "#ECEFF4")
    readonly property color inlineCodeBg: pure
        ? Qt.rgba(1, 1, 1, 0.10)
        : (dark ? "#22252D" : "#EEF0F4")
    readonly property color codeText: pure ? "#F1F5F9" : (dark ? "#E4E7EE" : "#16181D")

    // Markdown Table, Diff & Semantic Callout Tokens
    readonly property color tableHeaderBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.06 : 0.10)
        : (dark ? "#1B1E25" : "#F3F4F6")
    readonly property color tableRowBg: "transparent"
    readonly property color tableRowAltBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.025 : 0.04)
        : (dark ? Qt.rgba(1, 1, 1, 0.02) : Qt.rgba(0, 0, 0, 0.015))
    readonly property color tableRowHoverBg: pure
        ? Qt.rgba(1, 1, 1, pureInactive ? 0.04 : 0.065)
        : (dark ? Qt.rgba(1, 1, 1, 0.04) : Qt.rgba(0, 0, 0, 0.028))
    readonly property color tableBorder: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.08 : 0.12)
        : (dark ? Qt.rgba(1, 1, 1, 0.09) : "#E5E7EB")
    readonly property color diffAddBg: pure
        ? Qt.rgba(0.07, 0.34, 0.19, 0.38)
        : (dark ? "#0D2818" : "#ECFDF3")
    readonly property color diffAddFg: pure ? "#6EE7B7" : (dark ? "#4ADE80" : "#166534")
    readonly property color diffDelBg: pure
        ? Qt.rgba(0.45, 0.11, 0.16, 0.40)
        : (dark ? "#2C1215" : "#FEF2F2")
    readonly property color diffDelFg: pure ? "#FDA4AF" : (dark ? "#FB7185" : "#991B1B")
    readonly property color diffHunkBg: pure
        ? Qt.rgba(1, 1, 1, 0.07)
        : (dark ? "#1A1A1A" : "#F0F0F0")
    readonly property color diffHunkFg: pure ? "#CBD5E1" : (dark ? "#A4A4A4" : "#525252")
    readonly property color calloutBg: pure
        ? Qt.rgba(0.02, 0.026, 0.038, 0.30 + pureDimDelta * 0.2)
        : activePalette.muted
    readonly property color calloutNoteAccent: dark ? "#A1A1AA" : "#52525B"
    readonly property color calloutTipAccent: dark ? "#4ADE80" : "#16A34A"
    readonly property color calloutImportantAccent: dark ? "#C4B5FD" : "#7C3AED"
    readonly property color calloutWarningAccent: dark ? "#FBBF24" : "#D97706"
    readonly property color calloutDangerAccent: dark ? "#F87171" : "#DC2626"

    // Primary Monochrome Accent, Material 3 Primary & Semantic Traffic-Light Status Tokens
    readonly property color m3Primary: pure ? "#AECBFA" : activePalette.primary
    readonly property color m3PrimarySoft: dark
        ? Qt.rgba(174 / 255, 203 / 255, 250 / 255, 0.14)
        : Qt.rgba(26 / 255, 86 / 255, 219 / 255, 0.10)
    readonly property color m3PrimaryFg: dark ? "#0E1013" : "#FFFFFF"
    readonly property color accent: pure ? "#FFFFFF" : (dark ? "#E4E7EE" : "#16181D")
    readonly property color accentHover: pure
        ? Qt.rgba(1, 1, 1, 0.88)
        : (dark ? "#D6DAE2" : "#2E333C")
    readonly property color accentSoft: dark ? Qt.rgba(1, 1, 1, 0.09) : activePalette.secondary
    readonly property color accentForeground: pure ? "#000000" : (dark ? "#0E1013" : "#FFFFFF")
    readonly property color linkColor: m3Primary
    readonly property color accentSelection: dark
        ? Qt.rgba(174 / 255, 203 / 255, 250 / 255, 0.28)
        : Qt.rgba(26 / 255, 86 / 255, 219 / 255, 0.20)
    readonly property color statusGreen: dark ? "#22C55E" : "#16A34A"
    readonly property color statusAmber: dark ? "#F59E0B" : "#D97706"
    readonly property color statusFailed: dark ? "#EF4444" : "#DC2626"
    readonly property color statusBlue: dark ? "#4493F8" : "#0969DA"
    readonly property color statusIdle: "transparent"
    readonly property color spinnerTrack: pure
        ? Qt.rgba(1, 1, 1, 0.18)
        : (dark ? Qt.rgba(1, 1, 1, 0.16) : Qt.rgba(0, 0, 0, 0.12))
    readonly property color spinnerArc: pure ? "#CBD5E1" : activePalette.mutedForeground

    // Reasoning-effort luminous gradient capsule slider tokens (sky -> indigo -> violet -> rose)
    readonly property color effortTrackBg: pure
        ? Qt.rgba(1, 1, 1, 0.10)
        : (dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(0, 0, 0, 0.07))
    readonly property color effortTrackBorder: pure
        ? Qt.rgba(1, 1, 1, 0.16)
        : (dark ? Qt.rgba(1, 1, 1, 0.12) : Qt.rgba(0, 0, 0, 0.09))
    readonly property color effortThumbBg: "#FFFFFF"
    readonly property color effortGrad0: dark ? "#38BDF8" : "#0EA5E9"
    readonly property color effortGrad1: dark ? "#818CF8" : "#6366F1"
    readonly property color effortGrad2: dark ? "#C084FC" : "#A855F7"
    readonly property color effortGrad3: dark ? "#FB7185" : "#EC4899"

    function effortColorAt(t) {
        const clamped = Math.max(0.0, Math.min(1.0, Number(t || 0)))
        let c0 = effortGrad0
        let c1 = effortGrad1
        let k = 0.0
        if (clamped < 0.35) {
            c0 = effortGrad0; c1 = effortGrad1; k = clamped / 0.35
        } else if (clamped < 0.70) {
            c0 = effortGrad1; c1 = effortGrad2; k = (clamped - 0.35) / 0.35
        } else {
            c0 = effortGrad2; c1 = effortGrad3; k = (clamped - 0.70) / 0.30
        }
        return Qt.rgba(
            c0.r + (c1.r - c0.r) * k,
            c0.g + (c1.g - c0.g) * k,
            c0.b + (c1.b - c0.b) * k,
            1.0
        )
    }

    function effortPillBgAt(t) {
        const c = effortColorAt(t)
        return Qt.rgba(c.r, c.g, c.b, dark ? 0.18 : 0.12)
    }

    function effortGlowAt(t) {
        const c = effortColorAt(t)
        return Qt.rgba(c.r, c.g, c.b, dark ? 0.65 : 0.45)
    }
    readonly property color scrollbarThumb: pure
        ? Qt.rgba(1, 1, 1, 0.22)
        : (dark ? Qt.rgba(1, 1, 1, 0.20) : Qt.rgba(0, 0, 0, 0.18))
    readonly property color scrollbarThumbHover: pure
        ? Qt.rgba(1, 1, 1, 0.36)
        : (dark ? Qt.rgba(1, 1, 1, 0.34) : Qt.rgba(0, 0, 0, 0.32))
    readonly property color dangerHoverBg: "#DC2626"
    readonly property color dangerHoverFg: "#FFFFFF"
    readonly property color popoverBg: pure
        ? Qt.rgba(0.04, 0.048, 0.068, 0.92)
        : activePalette.popover
    readonly property color modalScrim: dark
        ? Qt.rgba(0.0, 0.0, 0.0, 0.48)
        : Qt.rgba(0.0, 0.0, 0.0, 0.18)

    // Tooltip, keycap, and sliding segmented-control surface tokens
    readonly property color tooltipBg: dark ? "#262629" : "#141416"
    readonly property color tooltipFg: "#FFFFFF"
    readonly property color tooltipKeyBg: dark ? "#3A3A40" : "#2D2D32"
    readonly property color tooltipKeyBorder: dark ? "#52525B" : "#44444B"
    readonly property color tooltipKeyFg: "#E4E4E7"
    readonly property color segmentedBg: pure
        ? Qt.rgba(1, 1, 1, 0.06)
        : (dark ? "#1B1B1F" : "#F0F0F2")
    readonly property color segmentedThumbBg: pure
        ? Qt.rgba(1, 1, 1, 0.12)
        : (dark ? "#2E2E34" : "#FFFFFF")
    readonly property color segmentedThumbBorder: pure
        ? Qt.rgba(0.76, 0.81, 0.89, 0.12)
        : (dark ? "#3F3F46" : "#E4E4E7")
    readonly property color brandPowerShell: "#2563EB"
    readonly property color brandGit: "#F05032"

    // Authentic Vendor Brand Icon Colors (vivid brand identity on neutral Vercel chrome)
    readonly property color vendorOpenAI: dark ? "#F4F4F5" : "#18181B"
    readonly property color vendorClaude: "#D97757"
    readonly property color vendorAntigravity: "#3186FF"
    readonly property color vendorOpenCode: "#10B981"
    readonly property color vendorCursor: "#6366F1"

    function vendorMeta(agentType) {
        const v = String(agentType || "").toLowerCase()
        if (v === "claude" || v === "anthropic") {
            return { icon: "claude", color: vendorClaude, preserveColor: true }
        }
        if (v === "antigravity" || v === "agy" || v === "gemini" || v === "google") {
            return { icon: "antigravity", color: vendorAntigravity, preserveColor: true }
        }
        if (v === "opencode" || v === "zhipuai" || v === "glm") {
            return { icon: "opencode", color: vendorOpenCode, preserveColor: true }
        }
        if (v === "cursor") {
            return { icon: "cursor", color: vendorCursor, preserveColor: true }
        }
        return { icon: "openai", color: vendorOpenAI, preserveColor: false }
    }

    // Git Commit Graph Lane Palette
    readonly property color gitLane0: "#F97316"
    readonly property color gitLane1: "#38BDF8"
    readonly property color gitLane2: "#A78BFA"
    readonly property color gitLane3: "#34D399"
    readonly property color gitLaneMain: textPrimary
    readonly property color gitLaneBranch: statusGreen
    readonly property color gitLaneAlt: textSecondary
    readonly property color gitRailLine: borderStrong

    // Terminal chrome text & divider tokens
    readonly property color termIconActive: "#FFFFFF"
    readonly property color termTextActive: "#F5F5F5"
    readonly property color termTextSubtle: "#D4D4D8"
    readonly property color termTextMuted: "#A1A1AA"
    readonly property color termHoverBg: Qt.rgba(1, 1, 1, 0.08)
    readonly property color termHoverSoftBg: Qt.rgba(1, 1, 1, 0.05)
    readonly property color termActiveBg: Qt.rgba(1, 1, 1, 0.14)
    readonly property color termDivider: pure
        ? Qt.rgba(0.76, 0.81, 0.89, pureInactive ? 0.06 : 0.09)
        : Qt.rgba(1, 1, 1, 0.08)

    // CodeViewer syntax highlighting & editor gutter tokens across light / dark / pure skins
    readonly property color syntaxKeyword: pure ? "#C4B5FD" : (dark ? "#C084FC" : "#CF222E")
    readonly property color syntaxType: pure ? "#67E8F9" : (dark ? "#60A5FA" : "#0550AE")
    readonly property color syntaxString: pure ? "#86EFAC" : (dark ? "#4ADE80" : "#0A3069")
    readonly property color syntaxNumber: pure ? "#FCD34D" : (dark ? "#FB923C" : "#953800")
    readonly property color syntaxComment: pure ? "#94A3B8" : (dark ? "#6B7280" : "#6E7781")
    readonly property color syntaxFunction: pure ? "#93C5FD" : (dark ? "#38BDF8" : "#8250DF")
    readonly property color syntaxOperator: pure ? "#CBD5E1" : (dark ? "#A1A1AA" : "#24292F")
    readonly property color syntaxProperty: pure ? "#F9A8D4" : (dark ? "#F472B6" : "#116329")
    readonly property color gutterBg: pure
        ? "transparent"
        : (dark ? "#0A0A0A" : activePalette.muted)
    readonly property color gutterText: pure ? "#8FA1BC" : textMuted
    readonly property color lineHighlightBg: pure
        ? Qt.rgba(1, 1, 1, 0.09)
        : (dark ? Qt.rgba(1, 1, 1, 0.06) : Qt.rgba(0, 0, 0, 0.04))
}
