pragma Singleton
import QtQuick

QtObject {
    property bool dark: false

    // Left Sidebar: Genuine translucent Win11 frosted Acrylic tint
    readonly property color sidebarBg: dark ? Qt.rgba(0.09, 0.10, 0.13, 0.72) : Qt.rgba(0.95, 0.96, 0.97, 0.68)
    readonly property color sidebarHover: dark ? Qt.rgba(1, 1, 1, 0.08) : Qt.rgba(0, 0, 0, 0.045)
    readonly property color sidebarActiveBg: dark ? Qt.rgba(1, 1, 1, 0.12) : Qt.rgba(1, 1, 1, 0.76)
    readonly property color sidebarActiveBorder: dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0, 0, 0, 0.07)

    // Center Workspace: Clean opaque solid white (or deep crisp slate in dark mode)
    readonly property color centerBg: dark ? "#16181E" : "#FFFFFF"
    readonly property color centerSubtleBg: dark ? "#1D2028" : "#F6F7F9"
    readonly property color topBarBg: dark ? "#16181E" : "#FFFFFF"

    // Right Terminal Top Header & Dark Frosted Acrylic Terminal Surface
    readonly property color terminalTopBarBg: dark ? Qt.rgba(0.11, 0.12, 0.15, 0.92) : Qt.rgba(0.97, 0.975, 0.985, 0.90)
    readonly property color terminalTabBarBg: dark ? Qt.rgba(0.07, 0.08, 0.10, 0.90) : Qt.rgba(0.075, 0.085, 0.11, 0.92)
    readonly property color terminalSurfaceBg: dark ? Qt.rgba(0.045, 0.052, 0.07, 0.84) : Qt.rgba(0.05, 0.06, 0.08, 0.86)
    readonly property color terminalTabActiveBg: Qt.rgba(1, 1, 1, 0.10)
    readonly property color terminalTabBorder: Qt.rgba(1, 1, 1, 0.10)

    // Borders & Dividers
    readonly property color border: dark ? Qt.rgba(1, 1, 1, 0.09) : "#E5E7EB"
    readonly property color borderStrong: dark ? Qt.rgba(1, 1, 1, 0.14) : "#D7DCE3"
    readonly property color windowBorder: dark ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(0, 0, 0, 0.12)

    // Typography
    readonly property color textPrimary: dark ? "#F3F4F6" : "#111827"
    readonly property color textSecondary: dark ? "#9CA3AF" : "#4B5563"
    readonly property color textMuted: dark ? "#6B7280" : "#6B7280"

    // Interactive Controls
    readonly property color btnBg: dark ? "#1F232C" : "#FFFFFF"
    readonly property color btnHover: dark ? "#282D38" : "#F3F4F6"
    readonly property color btnBorder: dark ? Qt.rgba(1, 1, 1, 0.12) : "#E1E4EA"
    readonly property color inputBg: dark ? "#1C1F27" : "#FFFFFF"
    readonly property color userBubbleBg: dark ? "#222630" : "#F4F5F7"
    readonly property color codeCardBg: dark ? "#14171D" : "#FAFBFC"
    readonly property color accent: "#2563EB"
    readonly property color statusGreen: "#22C55E"
}
