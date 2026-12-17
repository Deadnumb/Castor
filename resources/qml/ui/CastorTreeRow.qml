import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Standard accessible tree row (scaled with Theme.uiScale; zero noisy idle badges)
Rectangle {
    id: root
    property string label: ""
    property string meta: ""
    property string iconName: ""
    property string dotKind: "" // "" | "live"
    property int leftIndent: 8
    property bool active: false
    property string accessibleName: label
    signal clicked()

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
            color: root.active ? Theme.textPrimary : Theme.textSecondary
        }

        Rectangle {
            visible: root.dotKind === "live"
            width: Math.round(6 * Theme.uiScale)
            height: Math.round(6 * Theme.uiScale)
            radius: width / 2
            color: Theme.statusGreen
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
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
