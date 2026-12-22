import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Standard accessible Castor button with spring press physics and optional keycap tooltip.
// Hover fill snaps instantly (no color animation) so rapid pointer sweeps leave no lingering trail.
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
    scale: ma.pressed ? 0.96 : 1.0
    color: {
        if (variant === "accent") return ma.containsMouse ? Theme.accentHover : Theme.accent
        if (variant === "ghost") return (ma.containsMouse || active) ? Theme.btnHover : "transparent"
        return ma.containsMouse ? Theme.btnHover : Theme.btnBg
    }
    border.width: variant === "surface" ? 1 : 0
    border.color: Theme.btnBorder

    Behavior on scale {
        NumberAnimation {
            duration: Theme.motionFastMs
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.easeSpringPopCurve
        }
    }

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

    CastorTooltip {
        visible: !root._dismissedByClick && root.tooltipText.length > 0 && ma.containsMouse && !ma.pressed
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
