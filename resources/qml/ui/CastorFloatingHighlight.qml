import QtQuick
import Castor 1.0

// Shared sliding highlight pill tracking targetItem inside coordinateSpace with
// interruptible SpringAnimation physics and opacity fade when targetItem is null.
Rectangle {
    id: root

    property Item targetItem: null
    property Item coordinateSpace: parent
    property real insetX: 0
    property real insetY: 0
    property real spring: Theme.springSnappy
    property real damping: Theme.springDampingSnappy

    property bool _positioned: false
    property real _targetX: 0
    property real _targetY: 0
    property real _targetW: 0
    property real _targetH: 0

    radius: Theme.radiusControl
    color: Theme.sidebarActiveBg
    border.width: 1
    border.color: Theme.sidebarActiveBorder

    x: _targetX
    y: _targetY
    width: _targetW
    height: _targetH
    opacity: (targetItem !== null && _positioned) ? 1.0 : 0.0
    visible: opacity > 0.001

    function syncTarget() {
        if (!targetItem || !coordinateSpace) {
            _positioned = false
            return
        }
        const pt = targetItem.mapToItem(coordinateSpace, insetX, insetY)
        const nextW = Math.max(0, targetItem.width - insetX * 2)
        const nextH = Math.max(0, targetItem.height - insetY * 2)
        if (!_positioned) {
            _targetX = pt.x
            _targetY = pt.y
            _targetW = nextW
            _targetH = nextH
            _positioned = true
            return
        }
        _targetX = pt.x
        _targetY = pt.y
        _targetW = nextW
        _targetH = nextH
    }

    onTargetItemChanged: syncTarget()
    onCoordinateSpaceChanged: syncTarget()
    onInsetXChanged: syncTarget()
    onInsetYChanged: syncTarget()
    Component.onCompleted: syncTarget()

    Connections {
        target: root.targetItem
        enabled: root.targetItem !== null
        function onXChanged() { root.syncTarget() }
        function onYChanged() { root.syncTarget() }
        function onWidthChanged() { root.syncTarget() }
        function onHeightChanged() { root.syncTarget() }
    }

    Connections {
        target: root.coordinateSpace
        enabled: root.coordinateSpace !== null && root.targetItem !== null
        function onWidthChanged() { root.syncTarget() }
        function onHeightChanged() { root.syncTarget() }
    }

    Behavior on x {
        enabled: root._positioned && Theme.motionScale > 0
        SpringAnimation {
            spring: root.spring
            damping: root.damping
            epsilon: 0.25
        }
    }

    Behavior on y {
        enabled: root._positioned && Theme.motionScale > 0
        SpringAnimation {
            spring: root.spring
            damping: root.damping
            epsilon: 0.25
        }
    }

    Behavior on width {
        enabled: root._positioned && Theme.motionScale > 0
        SpringAnimation {
            spring: root.spring
            damping: root.damping
            epsilon: 0.25
        }
    }

    Behavior on height {
        enabled: root._positioned && Theme.motionScale > 0
        SpringAnimation {
            spring: root.spring
            damping: root.damping
            epsilon: 0.25
        }
    }

    Behavior on opacity {
        enabled: Theme.motionScale > 0
        NumberAnimation {
            duration: Math.round((root.targetItem !== null ? Theme.motionFastMs : Theme.motionInstantMs) * Theme.motionScale)
            easing.type: Easing.OutCubic
        }
    }
}
