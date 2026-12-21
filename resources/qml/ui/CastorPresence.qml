import QtQuick
import Castor 1.0

// GPU-composited enter/exit presence wrapper using opacity, scale, and Translate.y.
// Applies asymmetric enter/exit timing and hides completely once faded out so
// invisible content incurs zero paint or hit-test overhead.
Item {
    id: root

    property bool shown: false
    property int origin: Item.Center
    property real enterScale: 0.96
    property real enterOffsetY: 6
    property int enterDurationMs: Theme.motionNormalMs
    property int exitDurationMs: Theme.motionInstantMs
    default property alias contentData: motionLayer.data

    visible: root.shown || motionLayer.opacity > 0.001
    enabled: root.shown

    Item {
        id: motionLayer
        anchors.fill: parent
        transformOrigin: root.origin
        opacity: root.shown ? 1.0 : 0.0
        scale: root.shown ? 1.0 : root.enterScale

        transform: Translate {
            id: translateShift
            y: root.shown ? 0.0 : root.enterOffsetY

            Behavior on y {
                enabled: Theme.motionScale > 0
                NumberAnimation {
                    duration: Math.round((root.shown ? root.enterDurationMs : root.exitDurationMs) * Theme.motionScale)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: root.shown ? Theme.easeOutExpoCurve : Theme.easeSnappyCloseCurve
                }
            }
        }

        Behavior on opacity {
            enabled: Theme.motionScale > 0
            NumberAnimation {
                duration: Math.round((root.shown ? root.enterDurationMs : root.exitDurationMs) * Theme.motionScale)
                easing.type: Easing.OutCubic
            }
        }

        Behavior on scale {
            enabled: Theme.motionScale > 0
            NumberAnimation {
                duration: Math.round((root.shown ? root.enterDurationMs : root.exitDurationMs) * Theme.motionScale)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: root.shown ? Theme.easeSpringPopCurve : Theme.easeSnappyCloseCurve
            }
        }
    }
}
