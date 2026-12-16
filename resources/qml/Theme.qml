pragma Singleton
import QtQuick

// Pure numeric design tokens for Castor's 3 skins:
//   "light" — Light Acrylic (translucent sidebar + clean bright canvas)
//   "dark"  — Dark Acrylic (low-saturation graphite workbench)
//   "pure"  — Pure Acrylic ("Linux 嘉豪": full-window glass + 1px hairlines)
QtObject {
    property string skin: "light"
    readonly property bool dark: skin !== "light"
    readonly property bool pure: skin === "pure"

    // Geometry tokens (4px strict desktop grid)
    readonly property int topBarHeight: 38
    readonly property int paneHeaderHeight: pure ? 24 : 29
    readonly property int radiusControl: 4
    readonly property int radiusCard: 6

    // Left Sidebar (frosted Win11 Acrylic)
    readonly property color sidebarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.44)
        : (dark ? Qt.rgba(0.08, 0.09, 0.115, 0.74) : Qt.rgba(0.95, 0.96, 0.97, 0.74))
    readonly property color sidebarHover: dark ? Qt.rgba(1, 1, 1, 0.07) : Qt.rgba(0.06, 0.09, 0.16, 0.055)
    readonly property color sidebarActiveBg: pure
        ? Qt.rgba(0.38, 0.65, 0.98, 0.16)
        : (dark ? Qt.rgba(0.23, 0.51, 0.96, 0.16) : Qt.rgba(0.15, 0.39, 0.92, 0.10))
    readonly property color sidebarActiveBorder: pure
        ? Qt.rgba(1, 1, 1, 0.12)
        : (dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0.06, 0.09, 0.16, 0.08))

    // Top Tab Strip & Main Workspace Canvas
    readonly property color topBarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.36)
        : (dark ? Qt.rgba(0.09, 0.10, 0.13, 0.82) : Qt.rgba(0.965, 0.969, 0.976, 0.82))
    readonly property color centerBg: pure
        ? Qt.rgba(0.043, 0.059, 0.094, 0.48)
        : (dark ? Qt.rgba(0.098, 0.11, 0.137, 0.91) : Qt.rgba(0.99, 0.992, 0.996, 0.94))
    readonly property color paneHeaderBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.22)
        : (dark ? Qt.rgba(0.086, 0.098, 0.122, 0.92) : Qt.rgba(0.973, 0.976, 0.984, 0.92))
    readonly property color centerSubtleBg: pure
        ? Qt.rgba(1, 1, 1, 0.05)
        : (dark ? Qt.rgba(1, 1, 1, 0.045) : Qt.rgba(0.06, 0.09, 0.16, 0.04))

    // Terminal Surface (dark smoked glass in all modes; ultra-clear glass in Pure Acrylic)
    readonly property color terminalTopBarBg: paneHeaderBg
    readonly property color terminalTabBarBg: pure
        ? Qt.rgba(0.04, 0.055, 0.086, 0.18)
        : (dark ? Qt.rgba(0.067, 0.075, 0.098, 0.90) : Qt.rgba(0.078, 0.086, 0.11, 0.92))
    readonly property color terminalSurfaceBg: pure
        ? Qt.rgba(0.03, 0.047, 0.075, 0.42)
        : (dark ? Qt.rgba(0.05, 0.059, 0.078, 0.85) : Qt.rgba(0.062, 0.07, 0.09, 0.88))
    readonly property color terminalTabActiveBg: Qt.rgba(1, 1, 1, 0.10)
    readonly property color terminalTabBorder: Qt.rgba(1, 1, 1, 0.10)

    // 1px Hairline Borders & Dividers
    readonly property color border: pure
        ? Qt.rgba(1, 1, 1, 0.14)
        : (dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0.06, 0.09, 0.16, 0.09))
    readonly property color splitterHairline: pure
        ? Qt.rgba(0.18, 0.22, 0.30, 0.65)
        : (dark ? "#242934" : "#DFE3EA")
    readonly property color borderStrong: pure
        ? Qt.rgba(1, 1, 1, 0.19)
        : (dark ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0.06, 0.09, 0.16, 0.15))
    readonly property color windowBorder: pure
        ? Qt.rgba(1, 1, 1, 0.22)
        : (dark ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0, 0, 0, 0.14))

    // Typography
    readonly property color textPrimary: pure ? "#F3F6FB" : (dark ? "#ECEFF4" : "#14171F")
    readonly property color textSecondary: pure ? "#AEB9CC" : (dark ? "#9AA3B2" : "#4B5563")
    readonly property color textMuted: pure ? "#7B89A1" : (dark ? "#636D7E" : "#687280")

    // Interactive Controls & Code Blocks
    readonly property color btnBg: pure
        ? Qt.rgba(1, 1, 1, 0.06)
        : (dark ? Qt.rgba(1, 1, 1, 0.05) : "#FFFFFF")
    readonly property color btnHover: dark ? Qt.rgba(1, 1, 1, 0.08) : Qt.rgba(0.06, 0.09, 0.16, 0.06)
    readonly property color btnBorder: borderStrong
    readonly property color inputBg: pure
        ? Qt.rgba(0.03, 0.047, 0.075, 0.50)
        : (dark ? Qt.rgba(0.07, 0.082, 0.106, 0.90) : Qt.rgba(1, 1, 1, 0.96))
    readonly property color userBubbleBg: pure
        ? Qt.rgba(1, 1, 1, 0.065)
        : (dark ? Qt.rgba(1, 1, 1, 0.055) : Qt.rgba(0.945, 0.957, 0.973, 0.92))
    readonly property color codeCardBg: pure
        ? Qt.rgba(0, 0, 0, 0.28)
        : (dark ? Qt.rgba(1, 1, 1, 0.045) : Qt.rgba(0.06, 0.09, 0.16, 0.04))
    readonly property color codeText: pure ? "#E2E8F0" : (dark ? "#D1D5DB" : "#1E3A5F")
    readonly property color accent: pure ? "#60A5FA" : (dark ? "#3B82F6" : "#2563EB")
    readonly property color accentForeground: "#FFFFFF"
    readonly property color accentSelection: Qt.rgba(0.23, 0.51, 0.96, 0.24)
    readonly property color brandBg: dark ? "#F3F4F6" : "#181B22"
    readonly property color brandFg: dark ? "#111827" : "#FFFFFF"
    readonly property color statusGreen: "#22C55E"
    readonly property color statusBlue: "#60A5FA"
    readonly property color statusIdle: "#7B89A1"
    readonly property color dangerHoverBg: "#DC2626"
    readonly property color dangerHoverFg: "#FFFFFF"
    readonly property color popoverBg: pure
        ? Qt.rgba(0.05, 0.07, 0.11, 0.92)
        : (dark ? Qt.rgba(0.10, 0.115, 0.145, 0.96) : Qt.rgba(0.99, 0.992, 0.996, 0.98))

    // Terminal chrome text & divider tokens
    readonly property color termIconActive: "#FFFFFF"
    readonly property color termTextActive: "#F1F5F9"
    readonly property color termTextSubtle: "#CBD5E1"
    readonly property color termTextMuted: "#8A99B2"
    readonly property color termIconAdd: "#CBD5E1"
    readonly property color termHoverBg: Qt.rgba(1, 1, 1, 0.08)
    readonly property color termHoverSoftBg: Qt.rgba(1, 1, 1, 0.05)
    readonly property color termActiveBg: Qt.rgba(1, 1, 1, 0.14)
    readonly property color termAddHoverBg: Qt.rgba(1, 1, 1, 0.10)
    readonly property color termDivider: pure ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(1, 1, 1, 0.08)
    readonly property color termSplitterBg: Qt.rgba(1, 1, 1, 0.09)
    readonly property color termSplitterHover: Qt.rgba(1, 1, 1, 0.24)
    readonly property color termSplitterPressed: "#60A5FA"
}
