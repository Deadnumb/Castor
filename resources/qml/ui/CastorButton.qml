import QtQuick
import QtQuick.Layouts
import Qcm.Material as MD
import Castor 1.0
import "../components"

// Standard accessible Castor button backed by Qcm.Material Skia ripple and state layers.
Rectangle {
    id: root
    property string text: ""
    property string iconName: ""
    property string accessibleName: text
    property string tooltipText: ""
    property string tooltipShortcut: ""
    property string variant: "surface" // "surface" | "ghost" | "accent"
    property bool active: false
    property bool _dismissedByClick: false
    signal clicked()

    implicitHeight: Math.round(30 * Theme.uiScale)
    implicitWidth: row.implicitWidth + Math.round(20 * Theme.uiScale)
    radius: Theme.radiusControl
    scale: io.pressed ? 0.97 : 1.0
    color: {
        if (variant === "accent") return Theme.accent
        if (variant === "ghost") return active ? Theme.m3SecondaryContainer : "transparent"
        return Theme.btnBg
    }
    border.width: variant === "surface" ? 1 : 0
    border.color: Theme.btnBorder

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
        color: root.variant === "accent" ? Theme.accentForeground : Theme.textPrimary
        animationsEnabled: !castorVerifyOffscreen && Theme.motionScale > 0
    }

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: Math.round(6 * Theme.uiScale)

        VectorIcon {
            visible: root.iconName.length > 0
            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
            name: root.iconName
            color: root.variant === "accent"
                   ? Theme.accentForeground
                   : (root.active ? Theme.m3OnSecondaryContainer : Theme.textSecondary)
        }

        Text {
            visible: root.text.length > 0
            text: root.text
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
            font.weight: Font.Medium
            color: root.variant === "accent"
                   ? Theme.accentForeground
                   : (root.active ? Theme.m3OnSecondaryContainer : Theme.textPrimary)
            renderType: Text.NativeRendering
        }
    }

    CastorTooltip {
        visible: !root._dismissedByClick && root.tooltipText.length > 0 && hoverHandler.hovered && !io.pressed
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
