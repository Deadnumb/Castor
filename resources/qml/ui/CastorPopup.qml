import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import Castor 1.0

// Standard elevated modal/popover container backed by Qt Quick Popup and MultiEffect shadow.
// Shadow effect stays inactive while closed to preserve zero idle VRAM overhead.
Popup {
    id: popup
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
                from: 0.96
                to: 1.0
                duration: Theme.motionFastMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeOutExpoCurve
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
                to: 0.97
                duration: Theme.motionInstantMs
                easing.type: Easing.OutCubic
            }
        }
    }

    background: Item {
        Rectangle {
            id: surfaceRect
            anchors.fill: parent
            radius: Theme.radiusCard
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.borderStrong
        }

        MultiEffect {
            anchors.fill: surfaceRect
            source: surfaceRect
            visible: popup.opened
            shadowEnabled: popup.opened
            shadowColor: Theme.shadowColor
            shadowBlur: Theme.shadowBlur
            shadowVerticalOffset: Theme.shadowOffsetY
            shadowHorizontalOffset: 0
            autoPaddingEnabled: true
        }
    }
}
