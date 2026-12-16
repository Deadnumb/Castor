import QtQuick
import Castor 1.0
import "../components"

// Route C standard monochrome icon button with built-in accessibility & crisp 90ms transition
Rectangle {
    id: root
    property string iconName: ""
    property string accessibleName: ""
    property int iconSize: 13
    property real strokeWidth: 1.65
    property bool active: false
    property bool darkSurface: false
    property bool danger: false
    signal clicked()

    Accessible.role: Accessible.Button
    Accessible.name: accessibleName

    implicitWidth: 24
    implicitHeight: 24
    width: implicitWidth
    height: implicitHeight
    radius: Theme.radiusControl
    color: {
        if (danger && ma.containsMouse) return Theme.dangerHoverBg
        if (active) return darkSurface ? Theme.termActiveBg : Theme.sidebarActiveBg
        if (ma.containsMouse) return darkSurface ? Theme.termHoverBg : Theme.btnHover
        return "transparent"
    }

    Behavior on color { ColorAnimation { duration: 90 } }

    VectorIcon {
        anchors.centerIn: parent
        width: root.iconSize
        height: root.iconSize
        name: root.iconName
        strokeWidth: root.strokeWidth
        color: {
            if (root.danger && ma.containsMouse) return Theme.dangerHoverFg
            if (root.active) return root.darkSurface ? Theme.termIconActive : Theme.textPrimary
            if (ma.containsMouse) return root.darkSurface ? Theme.termTextActive : Theme.textPrimary
            return root.darkSurface ? Theme.termTextMuted : Theme.textSecondary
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
