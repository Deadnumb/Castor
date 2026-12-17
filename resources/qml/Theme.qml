pragma Singleton
import QtQuick

// Pure numeric design tokens for Castor's 3 skins + global uiScale:
//   "light" — Modern Light (crisp porcelain canvas, soft gray active tabs, dark-default terminal)
//   "dark"  — Modern Dark (calm midnight graphite)
//   "pure"  — Pure Acrylic (full-window translucent glass with 1px hairlines)
QtObject {
    property string skin: "light"
    property string terminalTheme: "dark" // "dark" | "follow"
    property real uiScale: 1.0
    readonly property bool dark: skin !== "light"
    readonly property bool pure: skin === "pure"
    readonly property bool terminalDark: terminalTheme !== "follow" || dark

    // Clean CJK + Latin desktop font family
    readonly property string uiFont: "Microsoft YaHei UI"

    // Scaled typography (crisp, comfortably legible baseline)
    readonly property int fontXs: Math.max(10, Math.round(12 * uiScale))
    readonly property int fontSm: Math.max(11, Math.round(13 * uiScale))
    readonly property int fontMd: Math.max(12, Math.round(14 * uiScale))
    readonly property int fontLg: Math.max(14, Math.round(16 * uiScale))
    readonly property int fontH1: Math.max(18, Math.round(22 * uiScale))
    readonly property int fontH2: Math.max(15, Math.round(17 * uiScale))
    readonly property int fontH3: Math.max(13, Math.round(15 * uiScale))
    readonly property int fontH4: Math.max(12, Math.round(14 * uiScale))
    readonly property int fontCode: Math.max(11, Math.round(13 * uiScale))

    // Scaled geometry tokens
    readonly property int topBarHeight: Math.round(40 * uiScale)
    readonly property int tabBarHeight: topBarHeight
    readonly property int activityBarHeight: Math.round(34 * uiScale)
    readonly property int paneHeaderHeight: Math.round((pure ? 28 : 30) * uiScale)
    readonly property int rowHeight: Math.round(30 * uiScale)
    readonly property int sidebarWidth: Math.round(252 * uiScale)
    readonly property int rightSidebarWidth: Math.round(272 * uiScale)
    readonly property int radiusControl: 6
    readonly property int radiusTab: 7
    readonly property int radiusCard: 9
    readonly property int radiusComposer: 12

    // Deterministic 8-color project monogram badge palette
    readonly property var badgeColors: [
        "#2563EB", "#7C3AED", "#16A34A", "#D97706",
        "#DB2777", "#0891B2", "#4F46E5", "#DC2626"
    ]
    function projectBadgeColor(idx) {
        return badgeColors[Math.abs(Math.round(idx || 0)) % badgeColors.length]
    }

    // Left & Right Sidebars (crisp Modern Light / Dark / Acrylic)
    readonly property color sidebarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.42)
        : (dark ? Qt.rgba(0.075, 0.086, 0.11, 0.90) : "#F6F7F9")
    readonly property color rightSidebarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.38)
        : (dark ? Qt.rgba(0.082, 0.094, 0.12, 0.92) : "#F7F8FA")
    readonly property color sidebarHover: dark ? Qt.rgba(1, 1, 1, 0.07) : "#ECEDF1"
    readonly property color sidebarActiveBg: pure
        ? Qt.rgba(0.38, 0.65, 0.98, 0.18)
        : (dark ? Qt.rgba(1, 1, 1, 0.11) : "#E6E8EE")
    readonly property color sidebarActiveBorder: pure
        ? Qt.rgba(1, 1, 1, 0.12)
        : (dark ? Qt.rgba(1, 1, 1, 0.08) : "transparent")

    // Chrome & Workbench Canvas
    readonly property color topBarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.34)
        : (dark ? Qt.rgba(0.082, 0.094, 0.122, 0.94) : "#FAFAFB")
    readonly property color centerBg: pure
        ? Qt.rgba(0.043, 0.059, 0.094, 0.46)
        : (dark ? "#12141A" : "#FFFFFF")
    readonly property color paneHeaderBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.24)
        : (dark ? Qt.rgba(0.084, 0.096, 0.12, 0.94) : "#FAFAFB")
    readonly property color tabActiveBg: pure
        ? Qt.rgba(1, 1, 1, 0.14)
        : (dark ? "#222633" : "#E8EAEE")
    readonly property color centerSubtleBg: pure
        ? Qt.rgba(1, 1, 1, 0.05)
        : (dark ? "#171B24" : "#F6F7F9")

    // Terminal Surface (defaults to crisp dark obsidian even on Modern Light)
    readonly property color terminalTopBarBg: paneHeaderBg
    readonly property color terminalTabBarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.20)
        : (terminalDark ? "#13151A" : "#FAFAFB")
    readonly property color terminalSurfaceBg: pure
        ? Qt.rgba(0.03, 0.047, 0.075, 0.42)
        : (terminalDark ? "#13151A" : "#FAFAFC")
    readonly property color terminalTabActiveBg: Qt.rgba(1, 1, 1, 0.10)
    readonly property color terminalTabBorder: Qt.rgba(1, 1, 1, 0.10)

    // 1px Hairline Borders & Dividers
    readonly property color border: pure
        ? Qt.rgba(1, 1, 1, 0.12)
        : (dark ? "#252A36" : "#E8EAEE")
    readonly property color borderSoft: pure
        ? Qt.rgba(1, 1, 1, 0.08)
        : (dark ? "#1F2430" : "#ECEEF2")
    readonly property color splitterHairline: pure
        ? Qt.rgba(0.18, 0.22, 0.30, 0.65)
        : (dark ? "#252A36" : "#E6E8EE")
    readonly property color borderStrong: pure
        ? Qt.rgba(1, 1, 1, 0.18)
        : (dark ? "#323846" : "#D6DAE3")

    // Drag-to-split drop-zone preview overlay
    readonly property color dropOverlayFill: Qt.rgba(0.145, 0.388, 0.922, 0.18)
    readonly property color dropOverlayBorder: Qt.rgba(0.231, 0.510, 0.965, 0.88)

    // Typography Colors
    readonly property color textPrimary: pure ? "#F3F6FB" : (dark ? "#E6EAF2" : "#16181D")
    readonly property color textSecondary: pure ? "#B4C0D4" : (dark ? "#A6B0C2" : "#4E5360")
    readonly property color textMuted: pure ? "#8392AA" : (dark ? "#768094" : "#8C92A0")

    // Interactive Controls, Markdown Cards, Tables, Diffs & Callouts
    readonly property color btnBg: pure
        ? Qt.rgba(1, 1, 1, 0.06)
        : (dark ? "#1B1F2A" : "#FFFFFF")
    readonly property color btnHover: dark ? Qt.rgba(1, 1, 1, 0.08) : "#ECEDF1"
    readonly property color btnBorder: borderStrong
    readonly property color inputBg: pure
        ? Qt.rgba(0.03, 0.047, 0.075, 0.52)
        : (dark ? "#161922" : "#FFFFFF")
    readonly property color userBubbleBg: pure
        ? Qt.rgba(1, 1, 1, 0.065)
        : (dark ? "#1B1F29" : "#F3F4F6")
    readonly property color codeCardBg: pure
        ? Qt.rgba(0.02, 0.03, 0.05, 0.42)
        : (dark ? "#0E1016" : "#F6F7F9")
    readonly property color codeHeaderBg: pure
        ? Qt.rgba(1, 1, 1, 0.04)
        : (dark ? "#151821" : "#F1F3F6")
    readonly property color codeText: pure ? "#E2E8F0" : (dark ? "#E2E8F0" : "#1F2328")

    // Markdown Table, Diff & Semantic Callout Tokens
    readonly property color tableHeaderBg: pure
        ? Qt.rgba(1, 1, 1, 0.06)
        : (dark ? "#171B24" : "#F6F8FA")
    readonly property color tableRowBg: pure
        ? Qt.rgba(0, 0, 0, 0.16)
        : (dark ? "#12151C" : "#FFFFFF")
    readonly property color tableRowAltBg: pure
        ? Qt.rgba(1, 1, 1, 0.025)
        : (dark ? "#151822" : "#FAFBFD")
    readonly property color diffAddBg: dark ? "#12291D" : "#ECFDF3"
    readonly property color diffAddFg: dark ? "#4ADE80" : "#166534"
    readonly property color diffDelBg: dark ? "#2E151A" : "#FEF2F2"
    readonly property color diffDelFg: dark ? "#FB7185" : "#991B1B"
    readonly property color diffHunkBg: dark ? "#162133" : "#EFF6FF"
    readonly property color diffHunkFg: dark ? "#93C5FD" : "#1D4ED8"
    readonly property color calloutBg: pure
        ? Qt.rgba(1, 1, 1, 0.05)
        : (dark ? "#171B24" : "#F6F8FA")
    readonly property color calloutNoteAccent: dark ? "#60A5FA" : "#2563EB"
    readonly property color calloutTipAccent: dark ? "#4ADE80" : "#16A34A"
    readonly property color calloutImportantAccent: dark ? "#A78BFA" : "#7C3AED"
    readonly property color calloutWarningAccent: dark ? "#FBBF24" : "#D97706"
    readonly property color calloutDangerAccent: dark ? "#F87171" : "#DC2626"

    // Brand Accent & 5-State Session Indicators
    readonly property color accent: pure ? "#60A5FA" : (dark ? "#3B82F6" : "#2563EB")
    readonly property color accentSoft: dark ? Qt.rgba(0.23, 0.51, 0.96, 0.18) : "#EFF4FF"
    readonly property color accentForeground: "#FFFFFF"
    readonly property color accentSelection: Qt.rgba(0.145, 0.388, 0.922, 0.22)
    readonly property color statusGreen: "#16A34A"
    readonly property color statusAmber: "#D97706"
    readonly property color statusFailed: dark ? "#E4E4E7" : "#18181B"
    readonly property color statusBlue: "#60A5FA"
    readonly property color statusIdle: "#7B89A1"
    readonly property color dangerHoverBg: "#DC2626"
    readonly property color dangerHoverFg: "#FFFFFF"
    readonly property color popoverBg: pure
        ? Qt.rgba(0.05, 0.07, 0.11, 0.94)
        : (dark ? "#171A23" : "#FFFFFF")

    // Vendor Brand Icon Tints
    readonly property color vendorOpenAI: dark ? "#E6EAF2" : "#18181B"
    readonly property color vendorClaude: "#D97757"
    readonly property color vendorGemini: "#4285F4"

    // Git Commit Graph Lane Palette
    readonly property color gitLaneMain: "#2563EB"
    readonly property color gitLaneBranch: "#10B981"
    readonly property color gitLaneAlt: "#6366F1"
    readonly property color gitRailLine: dark ? "#334155" : "#CBD5E1"

    // Terminal chrome text & divider tokens
    readonly property color termIconActive: "#FFFFFF"
    readonly property color termTextActive: "#F1F5F9"
    readonly property color termTextSubtle: "#CBD5E1"
    readonly property color termTextMuted: "#8A99B2"
    readonly property color termHoverBg: Qt.rgba(1, 1, 1, 0.08)
    readonly property color termHoverSoftBg: Qt.rgba(1, 1, 1, 0.05)
    readonly property color termActiveBg: Qt.rgba(1, 1, 1, 0.14)
    readonly property color termDivider: pure ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(1, 1, 1, 0.08)
}
