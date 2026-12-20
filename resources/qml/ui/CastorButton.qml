import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Standard accessible Castor button (scaled cleanly with Theme.uiScale)
Rectangle {
    id: root
    property string text: ""
    property string iconName: ""
    property string accessibleName: text
    property string variant: "surface" // "surface" | "ghost" | "accent"
    property bool active: false
    signal clicked()

    implicitHeight: Math.round(28 * Theme.uiScale)
    implicitWidth: row.implicitWidth + Math.round(18 * Theme.uiScale)
    radius: Theme.radiusControl
    scale: ma.pressed ? 0.97 : 1.0
    color: {
        if (variant === "accent") return ma.containsMouse ? Theme.accentHover : Theme.accent
        if (variant === "ghost") return (ma.containsMouse || active) ? Theme.btnHover : "transparent"
        return ma.containsMouse ? Theme.btnHover : Theme.btnBg
    }
    border.width: variant === "surface" ? 1 : 0
    border.color: Theme.btnBorder

    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
    Behavior on scale { NumberAnimation { duration: Theme.motionInstantMs; easing.type: Easing.OutCubic } }

    Accessible.role: Accessible.Button
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.objectName

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: Math.round(6 * Theme.uiScale)

        VectorIcon {
            visible: root.iconName.length > 0
            Layout.preferredWidth: Math.round(13 * Theme.uiScale)
            Layout.preferredHeight: Math.round(13 * Theme.uiScale)
            name: root.iconName
            color: root.variant === "accent" ? Theme.accentForeground : Theme.textSecondary
        }

        Text {
            visible: root.text.length > 0
            text: root.text
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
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
