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

    property bool _countedModal: false
    property bool _scrimActive: false

    function _syncModalBlurCount() {
        const shouldCount = Boolean(modal && visible)
        if (shouldCount && !_countedModal) {
            _countedModal = true
            Theme.modalOpenCount = Theme.modalOpenCount + 1
        } else if (!shouldCount && _countedModal) {
            _countedModal = false
            Theme.modalOpenCount = Math.max(0, Theme.modalOpenCount - 1)
        }
    }

    onAboutToShow: {
        _scrimActive = true
        _syncModalBlurCount()
    }
    onAboutToHide: {
        _scrimActive = false
    }
    onVisibleChanged: {
        if (!visible) _scrimActive = false
        _syncModalBlurCount()
    }
    onModalChanged: _syncModalBlurCount()
    Component.onCompleted: {
        _scrimActive = Boolean(visible)
        _syncModalBlurCount()
    }
    Component.onDestruction: {
        if (_countedModal) {
            _countedModal = false
            Theme.modalOpenCount = Math.max(0, Theme.modalOpenCount - 1)
        }
    }

    Overlay.modal: Rectangle {
        id: modalScrimRect
        color: Theme.modalScrim
        opacity: 0.0

        Behavior on opacity {
            NumberAnimation {
                duration: Theme.motionNormalMs
                easing.type: Easing.OutCubic
            }
        }

        Component.onCompleted: {
            modalScrimRect.opacity = Qt.binding(function() {
                return popup._scrimActive ? 1.0 : 0.0
            })
        }
    }

    enter: Transition {
        enabled: !castorVerifyOffscreen
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Math.round(Theme.motionFastMs * Theme.motionScale)
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: 0.94
                to: 1.0
                duration: Math.round(Theme.motionSpringPopMs * Theme.motionScale)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSpringPopCurve
            }
        }
    }

    exit: Transition {
        enabled: !castorVerifyOffscreen
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 1.0
                to: 0.0
                duration: Math.round(Theme.motionInstantMs * Theme.motionScale)
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: 1.0
                to: 0.96
                duration: Math.round(Theme.motionInstantMs * Theme.motionScale)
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
            border.color: Theme.borderStrong
        }

        MultiEffect {
            anchors.fill: surfaceRect
            source: surfaceRect
            visible: popup.opened && !castorVerifyOffscreen
            shadowEnabled: visible
            shadowColor: Theme.shadowColor
            shadowBlur: 0.65
            shadowVerticalOffset: Math.max(4, Theme.shadowOffsetY * 2)
            shadowHorizontalOffset: 0
            autoPaddingEnabled: true
        }
    }
}
