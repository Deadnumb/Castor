import QtQuick
import Castor 1.0

// Collapsed-only top-left expand trigger matching Google AI Studio's full-collapse rail.
// Hidden completely while the left sidebar is open so the sidebar owns the full brand header.
Item {
    id: chrome
    property bool collapsed: false
    property bool showTrailingDivider: false
    signal toggleRequested()

    readonly property int btnSize: Math.round(28 * Theme.uiScale)
    readonly property int dividerWidth: chrome.showTrailingDivider ? Math.round(9 * Theme.uiScale) : 0

    height: Theme.topBarHeight
    implicitWidth: chrome.collapsed ? (btnSize + dividerWidth) : 0
    width: implicitWidth
    visible: chrome.collapsed || expandPresence.visible

    CastorPresence {
        id: expandPresence
        anchors.verticalCenter: parent.verticalCenter
        anchors.left: parent.left
        width: chrome.btnSize + chrome.dividerWidth
        height: chrome.btnSize
        shown: chrome.collapsed
        origin: Item.Left
        enterScale: 0.90
        enterOffsetY: 0
        enterDurationMs: Theme.motionFastMs
        exitDurationMs: Theme.motionInstantMs

        Row {
            anchors.fill: parent
            spacing: Math.round(4 * Theme.uiScale)

            CastorIconButton {
                objectName: "btn_expand_sidebar"
                accessibleName: "Expand Sidebar"
                tooltipText: "展开侧栏"
                tooltipShortcut: "Ctrl+B"
                iconName: "menu"
                iconSize: Math.round(17 * Theme.uiScale)
                implicitWidth: chrome.btnSize
                implicitHeight: chrome.btnSize
                anchors.verticalCenter: parent.verticalCenter
                onClicked: chrome.toggleRequested()
            }

            CastorDivider {
                vertical: true
                soft: true
                visible: chrome.showTrailingDivider
                height: Math.round(16 * Theme.uiScale)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
}
