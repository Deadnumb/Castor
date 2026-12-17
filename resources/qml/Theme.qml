pragma Singleton
import QtQuick

// Pure numeric design tokens for Castor's 3 skins + global uiScale:
//   "light" — Light Acrylic
//   "dark"  — Dark Acrylic (graphite)
//   "pure"  — Pure Acrylic (full-window translucent glass with 1px hairlines)
QtObject {
    property string skin: "dark"
    property real uiScale: 1.0
    readonly property bool dark: skin !== "light"
    readonly property bool pure: skin === "pure"

    // Clean CJK + Latin desktop font family
    readonly property string uiFont: "Microsoft YaHei UI"

    // Scaled typography (crisp, comfortably legible baseline)
    readonly property int fontXs: Math.max(10, Math.round(12 * uiScale))
    readonly property int fontSm: Math.max(11, Math.round(13 * uiScale))
    readonly property int fontMd: Math.max(12, Math.round(14 * uiScale))
    readonly property int fontLg: Math.max(14, Math.round(16 * uiScale))
    readonly property int fontH1: Math.max(18, Math.round(23 * uiScale))
    readonly property int fontH2: Math.max(15, Math.round(18 * uiScale))
    readonly property int fontH3: Math.max(13, Math.round(15 * uiScale))
    readonly property int fontCode: Math.max(11, Math.round(13 * uiScale))

    // Scaled geometry tokens
    readonly property int topBarHeight: Math.round(36 * uiScale)
    readonly property int tabBarHeight: Math.round(34 * uiScale)
    readonly property int paneHeaderHeight: Math.round((pure ? 28 : 31) * uiScale)
    readonly property int rowHeight: Math.round(30 * uiScale)
    readonly property int sidebarWidth: Math.round(238 * uiScale)
    readonly property int rightSidebarWidth: Math.round(248 * uiScale)
    readonly property int radiusControl: 4
    readonly property int radiusCard: 6

    // Deterministic 8-color project monogram badge palette
    readonly property var badgeColors: [
        "#3B82F6", "#8B5CF6", "#10B981", "#F59E0B",
        "#EC4899", "#06B6D4", "#6366F1", "#EF4444"
    ]
    function projectBadgeColor(idx) {
        return badgeColors[Math.abs(Math.round(idx || 0)) % badgeColors.length]
    }

    // Left & Right Sidebars (frosted Win11 Acrylic)
    readonly property color sidebarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.42)
        : (dark ? Qt.rgba(0.075, 0.086, 0.11, 0.76) : Qt.rgba(0.95, 0.96, 0.97, 0.76))
    readonly property color rightSidebarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.38)
        : (dark ? Qt.rgba(0.082, 0.094, 0.12, 0.84) : Qt.rgba(0.96, 0.966, 0.976, 0.86))
    readonly property color sidebarHover: dark ? Qt.rgba(1, 1, 1, 0.07) : Qt.rgba(0.06, 0.09, 0.16, 0.055)
    readonly property color sidebarActiveBg: pure
        ? Qt.rgba(0.38, 0.65, 0.98, 0.18)
        : (dark ? Qt.rgba(0.23, 0.51, 0.96, 0.16) : Qt.rgba(0.15, 0.39, 0.92, 0.10))
    readonly property color sidebarActiveBorder: pure
        ? Qt.rgba(1, 1, 1, 0.12)
        : (dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0.06, 0.09, 0.16, 0.08))

    // Chrome & Workbench Canvas
    readonly property color topBarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.34)
        : (dark ? Qt.rgba(0.082, 0.094, 0.122, 0.84) : Qt.rgba(0.962, 0.967, 0.975, 0.84))
    readonly property color centerBg: pure
        ? Qt.rgba(0.043, 0.059, 0.094, 0.46)
        : (dark ? Qt.rgba(0.096, 0.108, 0.135, 0.92) : Qt.rgba(0.99, 0.992, 0.996, 0.95))
    readonly property color paneHeaderBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.24)
        : (dark ? Qt.rgba(0.084, 0.096, 0.12, 0.92) : Qt.rgba(0.97, 0.975, 0.983, 0.93))
    readonly property color centerSubtleBg: pure
        ? Qt.rgba(1, 1, 1, 0.05)
        : (dark ? Qt.rgba(1, 1, 1, 0.045) : Qt.rgba(0.06, 0.09, 0.16, 0.04))

    // Terminal Surface
    readonly property color terminalTopBarBg: paneHeaderBg
    readonly property color terminalTabBarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.20)
        : (dark ? Qt.rgba(0.067, 0.075, 0.098, 0.90) : Qt.rgba(0.078, 0.086, 0.11, 0.92))
    readonly property color terminalSurfaceBg: pure
        ? Qt.rgba(0.03, 0.047, 0.075, 0.42)
        : (dark ? Qt.rgba(0.05, 0.059, 0.078, 0.86) : Qt.rgba(0.062, 0.07, 0.09, 0.88))
    readonly property color terminalTabActiveBg: Qt.rgba(1, 1, 1, 0.10)
    readonly property color terminalTabBorder: Qt.rgba(1, 1, 1, 0.10)

    // 1px Hairline Borders & Dividers
    readonly property color border: pure
        ? Qt.rgba(1, 1, 1, 0.12)
        : (dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(0.06, 0.09, 0.16, 0.09))
    readonly property color splitterHairline: pure
        ? Qt.rgba(0.18, 0.22, 0.30, 0.65)
        : (dark ? "#242934" : "#DFE3EA")
    readonly property color borderStrong: pure
        ? Qt.rgba(1, 1, 1, 0.18)
        : (dark ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0.06, 0.09, 0.16, 0.15))

    // Drag-to-split drop-zone preview overlay
    readonly property color dropOverlayFill: Qt.rgba(0.23, 0.51, 0.96, 0.22)
    readonly property color dropOverlayBorder: Qt.rgba(0.38, 0.65, 0.98, 0.88)

    // Typography Colors
    readonly property color textPrimary: pure ? "#F3F6FB" : (dark ? "#ECEFF4" : "#14171F")
    readonly property color textSecondary: pure ? "#B4C0D4" : (dark ? "#9EA8B8" : "#4B5563")
    readonly property color textMuted: pure ? "#8392AA" : (dark ? "#6D788A" : "#687280")

    // Interactive Controls & Code Blocks
    readonly property color btnBg: pure
        ? Qt.rgba(1, 1, 1, 0.06)
        : (dark ? Qt.rgba(1, 1, 1, 0.05) : "#FFFFFF")
    readonly property color btnHover: dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(0.06, 0.09, 0.16, 0.06)
    readonly property color btnBorder: borderStrong
    readonly property color inputBg: pure
        ? Qt.rgba(0.03, 0.047, 0.075, 0.52)
        : (dark ? Qt.rgba(0.07, 0.082, 0.106, 0.92) : Qt.rgba(1, 1, 1, 0.96))
    readonly property color userBubbleBg: pure
        ? Qt.rgba(1, 1, 1, 0.065)
        : (dark ? Qt.rgba(1, 1, 1, 0.055) : Qt.rgba(0.945, 0.957, 0.973, 0.92))
    readonly property color codeCardBg: pure
        ? Qt.rgba(0.02, 0.03, 0.05, 0.42)
        : (dark ? Qt.rgba(0.05, 0.06, 0.085, 0.72) : Qt.rgba(0.955, 0.965, 0.978, 0.96))
    readonly property color codeHeaderBg: pure
        ? Qt.rgba(1, 1, 1, 0.04)
        : (dark ? Qt.rgba(1, 1, 1, 0.04) : Qt.rgba(0.06, 0.09, 0.16, 0.04))
    readonly property color codeText: pure ? "#E2E8F0" : (dark ? "#D8E1EE" : "#1F2937")
    readonly property color accent: pure ? "#60A5FA" : (dark ? "#3B82F6" : "#2563EB")
    readonly property color accentForeground: "#FFFFFF"
    readonly property color accentSelection: Qt.rgba(0.23, 0.51, 0.96, 0.24)
    readonly property color statusGreen: "#22C55E"
    readonly property color statusBlue: "#60A5FA"
    readonly property color statusIdle: "#7B89A1"
    readonly property color dangerHoverBg: "#DC2626"
    readonly property color dangerHoverFg: "#FFFFFF"
    readonly property color popoverBg: pure
        ? Qt.rgba(0.05, 0.07, 0.11, 0.94)
        : (dark ? Qt.rgba(0.10, 0.115, 0.145, 0.97) : Qt.rgba(0.99, 0.992, 0.996, 0.98))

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
