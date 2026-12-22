import QtQuick
import Castor 1.0
import "../components"

// Standard accessible icon button with spring tactile feedback and built-in keycap Tooltip.
// Hover fill snaps instantly (no color animation) so rapid pointer sweeps leave no lingering trail.
Rectangle {
    id: root
    property string iconName: ""
    property string accessibleName: ""
    property string tooltipText: ""
    property string tooltipShortcut: ""
    property int iconSize: Math.round(14 * Theme.uiScale)
    property real strokeWidth: 1.6
    property real iconRotation: 0.0
    property bool active: false
    property bool darkSurface: false
    property bool danger: false
    property bool preserveIconColor: false
    property bool suppressTooltip: false
    property bool _dismissedByClick: false
    signal clicked()

    implicitWidth: Math.round(28 * Theme.uiScale)
    implicitHeight: Math.round(28 * Theme.uiScale)
    radius: Theme.radiusControl
    scale: (radius > 0) ? (ma.pressed ? 0.92 : (ma.containsMouse ? 1.03 : 1.0)) : 1.0
    color: {
        if (danger && ma.containsMouse) return Theme.dangerHoverBg
        if (active) return darkSurface ? Theme.termActiveBg : Theme.sidebarActiveBg
        if (ma.containsMouse) return darkSurface ? Theme.termHoverBg : Theme.btnHover
        return "transparent"
    }

    Behavior on scale {
        NumberAnimation {
            duration: Theme.motionFastMs
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.easeSpringPopCurve
        }
    }

    Accessible.role: Accessible.Button
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.objectName

    VectorIcon {
        anchors.centerIn: parent
        width: root.iconSize
        height: root.iconSize
        name: root.iconName
        strokeWidth: root.strokeWidth
        rotation: root.iconRotation
        color: {
            if (root.preserveIconColor) return Theme.textPrimary
            if (root.danger && ma.containsMouse) return Theme.dangerHoverFg
            if (root.active) return root.darkSurface ? Theme.termIconActive : Theme.textPrimary
            if (ma.containsMouse) return root.darkSurface ? Theme.termIconActive : Theme.textPrimary
            return root.darkSurface ? Theme.termTextMuted : Theme.textSecondary
        }
    }

    CastorTooltip {
        visible: !root.suppressTooltip && !root._dismissedByClick && root.tooltipText.length > 0 && ma.containsMouse && !ma.pressed
        text: root.tooltipText
        shortcut: root.tooltipShortcut
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onExited: root._dismissedByClick = false
        onClicked: {
            root._dismissedByClick = true
            root.clicked()
        }
    }
}
