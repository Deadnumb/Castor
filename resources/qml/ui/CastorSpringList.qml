import QtQuick
import QtQuick.Controls
import Castor 1.0

// Damped ListView with smooth add/remove/displaced transitions, built-in
// CastorScrollBar, and crisp flick/bounds defaults.
ListView {
    id: root

    property bool motionEnabled: true
    property real enterScale: 0.97

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    maximumFlickVelocity: 2400
    flickDeceleration: 3200
    cacheBuffer: 240

    ScrollBar.vertical: CastorScrollBar {}

    add: Transition {
        enabled: root.motionEnabled && Theme.motionScale > 0
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Math.round(Theme.motionNormalMs * Theme.motionScale)
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: root.enterScale
                to: 1.0
                duration: Math.round(Theme.motionNormalMs * Theme.motionScale)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeOutExpoCurve
            }
        }
    }

    remove: Transition {
        enabled: root.motionEnabled && Theme.motionScale > 0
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
                to: root.enterScale
                duration: Math.round(Theme.motionInstantMs * Theme.motionScale)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSnappyCloseCurve
            }
        }
    }

    displaced: Transition {
        enabled: root.motionEnabled && Theme.motionScale > 0
        SpringAnimation {
            properties: "x,y"
            spring: Theme.springGentle
            damping: Theme.springDampingGentle
            epsilon: 0.25
        }
    }
}
