import QtQuick
import Qcm.Material as MD
import Castor 1.0
import "../components"

// Standard accessible icon button backed by Qcm.Material Skia ripple, state layers, and keycap tooltip.
Rectangle {
    id: root
    property string iconName: ""
    property string accessibleName: ""
    property string tooltipText: ""
    property string tooltipShortcut: ""
    property int iconSize: Math.round(14 * Theme.uiScale)
    property real strokeWidth: 1.6
    property real iconRotation: 0.0
    property bool iconFill: false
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
    scale: (radius > 0 && io.pressed) ? 0.94 : 1.0
    color: {
        if (danger && hoverHandler.hovered) return Theme.dangerHoverBg
        if (active) return darkSurface ? Theme.termActiveBg : Theme.m3SecondaryContainer
        return "transparent"
    }

    Behavior on scale {
        enabled: Theme.motionScale > 0
        NumberAnimation {
            duration: Theme.motionFastMs
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.easeSpringPopCurve
        }
    }

    Accessible.role: Accessible.Button
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.objectName

    MD.InteractionObserver {
        id: io
        source: clickTarget.interactionSource
    }

    MD.Ripple {
        anchors.fill: parent
        radius: root.radius
        interactionSource: clickTarget.interactionSource
        color: root.danger
               ? Theme.dangerHoverFg
               : (root.darkSurface ? Theme.termIconActive : Theme.textPrimary)
        animationsEnabled: !castorVerifyOffscreen && Theme.motionScale > 0
    }

    VectorIcon {
        anchors.centerIn: parent
        width: root.iconSize
        height: root.iconSize
        name: root.iconName
        strokeWidth: root.strokeWidth
        fill: root.iconFill
        rotation: root.iconRotation
        color: {
            if (root.preserveIconColor) return Theme.textPrimary
            if (root.danger && hoverHandler.hovered) return Theme.dangerHoverFg
            if (root.active) return root.darkSurface ? Theme.termIconActive : Theme.m3OnSecondaryContainer
            if (hoverHandler.hovered) return root.darkSurface ? Theme.termIconActive : Theme.textPrimary
            return root.darkSurface ? Theme.termTextMuted : Theme.textSecondary
        }
    }

    CastorTooltip {
        visible: !root.suppressTooltip && !root._dismissedByClick && root.tooltipText.length > 0 && hoverHandler.hovered && !io.pressed
        text: root.tooltipText
        shortcut: root.tooltipShortcut
    }

    HoverHandler {
        id: hoverHandler
        cursorShape: Qt.PointingHandCursor
        onHoveredChanged: if (!hovered) root._dismissedByClick = false
    }

    MD.Clickable {
        id: clickTarget
        anchors.fill: parent
        onClicked: {
            root._dismissedByClick = true
            root.clicked()
        }
    }
}
