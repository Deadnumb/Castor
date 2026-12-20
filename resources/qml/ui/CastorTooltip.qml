import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0

// Standard dark floating tooltip with optional keycap shortcut badges (e.g. "Ctrl+B").
ToolTip {
    id: tip
    property string shortcut: ""
    readonly property var shortcutParts: {
        if (!shortcut || shortcut.length === 0) return []
        return shortcut.split("+").map(function(s) { return s.trim() }).filter(function(s) { return s.length > 0 })
    }

    delay: Theme.motionTooltipDelayMs
    timeout: 5000
    padding: 0
    leftPadding: Math.round(9 * Theme.uiScale)
    rightPadding: Math.round(9 * Theme.uiScale)
    topPadding: Math.round(5 * Theme.uiScale)
    bottomPadding: Math.round(5 * Theme.uiScale)

    enter: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Theme.motionFastMs
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: 0.92
                to: 1.0
                duration: Theme.motionSpringPopMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSpringPopCurve
            }
        }
    }

    exit: Transition {
        NumberAnimation {
            property: "opacity"
            from: 1.0
            to: 0.0
            duration: Theme.motionInstantMs
            easing.type: Easing.OutCubic
        }
    }

    background: Rectangle {
        radius: Theme.radiusControl
        color: Theme.tooltipBg
        border.width: 1
        border.color: Theme.tooltipKeyBorder
    }

    contentItem: RowLayout {
        spacing: Math.round(6 * Theme.uiScale)

        Text {
            text: tip.text
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontXs
            font.weight: Font.Medium
            color: Theme.tooltipFg
            renderType: Text.NativeRendering
        }

        RowLayout {
            visible: tip.shortcutParts.length > 0
            spacing: Math.round(3 * Theme.uiScale)

            Repeater {
                model: tip.shortcutParts
                delegate: RowLayout {
                    id: keyWrap
                    required property string modelData
                    required property int index
                    spacing: Math.round(3 * Theme.uiScale)

                    Text {
                        visible: keyWrap.index > 0
                        text: "+"
                        font.family: Theme.monoFont
                        font.pixelSize: Math.max(9, Theme.fontXs - 1)
                        color: Theme.tooltipKeyFg
                        renderType: Text.NativeRendering
                    }

                    Rectangle {
                        readonly property int capH: Math.round(17 * Theme.uiScale)
                        Layout.preferredHeight: capH
                        Layout.preferredWidth: Math.max(capH, capTxt.implicitWidth + Math.round(8 * Theme.uiScale))
                        radius: Theme.radiusSm
                        color: Theme.tooltipKeyBg
                        border.width: 1
                        border.color: Theme.tooltipKeyBorder

                        Text {
                            id: capTxt
                            anchors.centerIn: parent
                            text: keyWrap.modelData
                            font.family: Theme.monoFont
                            font.pixelSize: Math.max(9, Theme.fontXs - 1)
                            font.weight: Font.Medium
                            color: Theme.tooltipKeyFg
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }
    }
}
