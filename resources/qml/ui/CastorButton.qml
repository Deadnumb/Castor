import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Route C standard restrained button (surface | ghost | accent)
Rectangle {
    id: root
    property string text: ""
    property string iconName: ""
    property string accessibleName: text
    property string variant: "surface" // "surface" | "ghost" | "accent"
    property bool active: false
    signal clicked()

    Accessible.role: Accessible.Button
    Accessible.name: accessibleName

    implicitHeight: 26
    implicitWidth: row.implicitWidth + 16
    radius: Theme.radiusControl
    border.width: variant === "surface" ? 1 : 0
    border.color: Theme.btnBorder
    color: {
        if (variant === "accent") return Theme.accent
        if (active) return Theme.sidebarActiveBg
        if (ma.containsMouse) return Theme.btnHover
        return variant === "surface" ? Theme.btnBg : "transparent"
    }

    Behavior on color { ColorAnimation { duration: 90 } }

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: 5

        VectorIcon {
            visible: root.iconName.length > 0
            width: 12
            height: 12
            name: root.iconName
            color: root.variant === "accent" ? Theme.accentForeground : Theme.textPrimary
        }

        Text {
            visible: root.text.length > 0
            text: root.text
            font.pixelSize: 12
            font.weight: Font.Medium
            color: root.variant === "accent" ? Theme.accentForeground : Theme.textPrimary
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
