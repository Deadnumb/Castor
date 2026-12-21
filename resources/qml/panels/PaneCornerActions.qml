import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Floating top-right split and zoom controls mounted inside each TabGroupView contentSlot.
// Deliberately omits paneId so Main.qml's parkSlotChildren() never parks this overlay.
Rectangle {
    id: root
    property string groupId: ""
    property bool parentHovered: false
    property bool isTerminalPane: false
    property bool isChatPane: false

    readonly property int pad: Math.round(2 * Theme.uiScale)
    readonly property bool isZoomedHere: layoutStore.isGroupZoomed && layoutStore.zoomedGroupId === root.groupId
    readonly property bool useDarkChrome: root.isTerminalPane && Theme.terminalDark

    objectName: "pane_corner_actions_" + root.groupId
    implicitWidth: actionRow.implicitWidth + pad * 2
    implicitHeight: Math.round(28 * Theme.uiScale)
    radius: Theme.radiusControl
    color: cornerHover.hovered ? (root.useDarkChrome ? Theme.terminalTabActiveBg : Theme.btnBg) : "transparent"
    border.width: cornerHover.hovered ? 1 : 0
    border.color: root.useDarkChrome ? Theme.terminalTabBorder : Theme.border

    opacity: {
        if (cornerHover.hovered || root.isZoomedHere) return 1.0
        if (root.isTerminalPane) return root.parentHovered ? 0.55 : 0.22
        return root.parentHovered ? 0.72 : 0.36
    }

    Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

    HoverHandler {
        id: cornerHover
    }

    RowLayout {
        id: actionRow
        anchors.centerIn: parent
        spacing: Math.round(2 * Theme.uiScale)

        CastorIconButton {
            objectName: "btn_split_h_" + root.groupId
            accessibleName: "Split Right"
            tooltipText: "向右分屏"
            iconName: "splitV"
            iconSize: Math.round(13 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            darkSurface: root.useDarkChrome
            onClicked: Qt.callLater(function() { layoutStore.splitGroupNewTab(root.groupId, "horizontal", "terminal", agentBridge.workspacePath) })
        }

        CastorIconButton {
            objectName: "btn_split_v_" + root.groupId
            accessibleName: "Split Down"
            tooltipText: "向下分屏"
            iconName: "splitH"
            iconSize: Math.round(13 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            darkSurface: root.useDarkChrome
            onClicked: Qt.callLater(function() { layoutStore.splitGroupNewTab(root.groupId, "vertical", "terminal", agentBridge.workspacePath) })
        }

        CastorIconButton {
            objectName: "btn_zoom_group_" + root.groupId
            accessibleName: layoutStore.isGroupZoomed ? "Restore Pane" : "Maximize Pane"
            tooltipText: layoutStore.isGroupZoomed ? "退出放大" : "放大窗格"
            tooltipShortcut: "Ctrl+Shift+M"
            iconName: layoutStore.isGroupZoomed ? "restore" : "maximize"
            iconSize: Math.round(13 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            darkSurface: root.useDarkChrome
            visible: layoutStore.groupCount > 1 || layoutStore.isGroupZoomed
            active: root.isZoomedHere
            onClicked: layoutStore.toggleZoomGroup(root.groupId)
        }
    }
}
