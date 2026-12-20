import QtQuick
import Castor 1.0
import "../components"

// Standard accessible icon button (scaled cleanly with Theme.uiScale)
Rectangle {
    id: root
    property string iconName: ""
    property string accessibleName: ""
    property int iconSize: Math.round(14 * Theme.uiScale)
    property real strokeWidth: 1.6
    property bool active: false
    property bool darkSurface: false
    property bool danger: false
    signal clicked()

    implicitWidth: Math.round(28 * Theme.uiScale)
    implicitHeight: Math.round(28 * Theme.uiScale)
    radius: Theme.radiusControl
    scale: (ma.pressed && radius > 0) ? 0.96 : 1.0
    color: {
        if (danger && ma.containsMouse) return Theme.dangerHoverBg
        if (active) return darkSurface ? Theme.termActiveBg : Theme.sidebarActiveBg
        if (ma.containsMouse) return darkSurface ? Theme.termHoverBg : Theme.btnHover
        return "transparent"
    }

    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
    Behavior on scale { NumberAnimation { duration: Theme.motionInstantMs; easing.type: Easing.OutCubic } }

    Accessible.role: Accessible.Button
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.objectName

    VectorIcon {
        anchors.centerIn: parent
        width: root.iconSize
        height: root.iconSize
        name: root.iconName
        strokeWidth: root.strokeWidth
        color: {
            if (root.danger && ma.containsMouse) return Theme.dangerHoverFg
            if (root.active) return root.darkSurface ? Theme.termIconActive : Theme.textPrimary
            if (ma.containsMouse) return root.darkSurface ? Theme.termIconActive : Theme.textPrimary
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
