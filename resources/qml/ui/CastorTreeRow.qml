import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Standard sidebar session / project tree item
Rectangle {
    id: root
    property string label: ""
    property string meta: ""
    property string iconName: ""
    property string dotKind: "" // "live" | "idle" | ""
    property bool active: false
    property int leftIndent: 10
    signal clicked()

    Accessible.role: Accessible.ListItem
    Accessible.name: label

    implicitHeight: 28
    radius: Theme.radiusControl
    color: active ? Theme.sidebarActiveBg
                  : (ma.containsMouse ? Theme.sidebarHover : "transparent")

    Behavior on color { ColorAnimation { duration: 85 } }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: root.leftIndent
        anchors.rightMargin: 8
        spacing: 7

        Rectangle {
            visible: root.dotKind.length > 0
            width: 6
            height: 6
            radius: 3
            color: root.dotKind === "live" ? Theme.statusGreen : Theme.statusIdle
            opacity: root.dotKind === "live" ? 1.0 : 0.55
        }

        VectorIcon {
            visible: root.iconName.length > 0 && root.dotKind.length === 0
            width: 13
            height: 13
            name: root.iconName
            color: root.active ? Theme.textPrimary : Theme.textSecondary
        }

        Text {
            Layout.fillWidth: true
            text: root.label
            elide: Text.ElideRight
            font.pixelSize: 12
            font.weight: root.active ? Font.Medium : Font.Normal
            color: root.active ? Theme.textPrimary : Theme.textSecondary
            renderType: Text.NativeRendering
        }

        Text {
            visible: root.meta.length > 0
            text: root.meta
            font.family: terminalPrefs.fontFamily
            font.pixelSize: 10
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
