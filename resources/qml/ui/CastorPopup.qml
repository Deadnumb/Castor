import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import Castor 1.0

// Standard elevated modal/popover container backed by Qt Quick Popup and MultiEffect shadow.
// Uses spring overshoot pop-in physics and keeps shadow inactive while closed (zero idle VRAM).
Popup {
    id: popup
    parent: Overlay.overlay
    modal: false
    focus: true
    padding: Theme.spaceMd
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    Overlay.modal: Rectangle {
        color: Theme.modalScrim
    }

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
                from: 0.94
                to: 1.0
                duration: Theme.motionSpringPopMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSpringPopCurve
            }
        }
    }

    exit: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 1.0
                to: 0.0
                duration: Theme.motionInstantMs
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: 1.0
                to: 0.96
                duration: Theme.motionInstantMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSnappyCloseCurve
            }
        }
    }

    background: Item {
        Rectangle {
            id: surfaceRect
            anchors.fill: parent
            radius: Theme.radiusComposer
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.border
        }

        MultiEffect {
            anchors.fill: surfaceRect
            source: surfaceRect
            visible: popup.opened
            shadowEnabled: popup.opened
            shadowColor: Theme.shadowColor
            shadowBlur: 0.65
            shadowVerticalOffset: Math.max(4, Theme.shadowOffsetY * 2)
            shadowHorizontalOffset: 0
            autoPaddingEnabled: true
        }
    }
}
