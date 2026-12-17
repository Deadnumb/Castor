import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Accessible tree row scaled with Theme.uiScale, supporting vendor icons and 5-state session indicators.
Rectangle {
    id: root
    property string label: ""
    property string meta: ""
    property string iconName: ""
    property color iconColor: active ? Theme.textPrimary : Theme.textSecondary
    property string dotKind: "" // "" | "live"
    property string statusKind: "" // "" | "idle" | "running" | "completed" | "waiting" | "failed"
    property int leftIndent: 8
    property bool active: false
    property string accessibleName: label
    signal clicked()

    readonly property string effectiveStatus: {
        if (statusKind.length > 0 && statusKind !== "idle") return statusKind
        if (dotKind === "live") return "completed"
        return ""
    }

    implicitHeight: Theme.rowHeight
    radius: Theme.radiusControl
    color: active ? Theme.sidebarActiveBg : (ma.containsMouse ? Theme.sidebarHover : "transparent")
    border.width: active ? 1 : 0
    border.color: Theme.sidebarActiveBorder

    Accessible.role: Accessible.ListItem
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.objectName

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(root.leftIndent * Theme.uiScale)
        anchors.rightMargin: Math.round(8 * Theme.uiScale)
        spacing: Math.round(7 * Theme.uiScale)

        VectorIcon {
            visible: root.iconName.length > 0
            width: Math.round(14 * Theme.uiScale)
            height: Math.round(14 * Theme.uiScale)
            name: root.iconName
            color: root.iconColor
        }

        Text {
            Layout.fillWidth: true
            text: root.label
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
            font.weight: root.active ? Font.Medium : Font.Normal
            color: root.active ? Theme.textPrimary : Theme.textSecondary
            elide: Text.ElideRight
            renderType: Text.NativeRendering
        }

        Text {
            visible: root.meta.length > 0
            text: root.meta
            font.family: terminalPrefs.fontFamily
            font.pixelSize: Theme.fontXs
            color: Theme.textMuted
            renderType: Text.NativeRendering
        }

        VectorIcon {
            id: runningSpinner
            visible: root.effectiveStatus === "running"
            width: Math.round(12 * Theme.uiScale)
            height: Math.round(12 * Theme.uiScale)
            name: "loader"
            color: Theme.accent
            strokeWidth: 1.8

            RotationAnimator on rotation {
                from: 0
                to: 360
                duration: 900
                loops: Animation.Infinite
                running: runningSpinner.visible
            }
        }

        Rectangle {
            visible: root.effectiveStatus === "completed"
                     || root.effectiveStatus === "waiting"
                     || root.effectiveStatus === "failed"
            width: Math.round(6 * Theme.uiScale)
            height: Math.round(6 * Theme.uiScale)
            radius: width / 2
            color: root.effectiveStatus === "completed"
                   ? Theme.statusGreen
                   : (root.effectiveStatus === "waiting" ? Theme.statusAmber : Theme.statusFailed)
        }
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
