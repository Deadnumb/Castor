import QtQuick
import Castor 1.0

// Clipped expand/collapse container animating normalized progress for both height
// and opacity, keeping content hidden and non-interactive while collapsed.
Item {
    id: root

    property bool expanded: false
    property int expandDurationMs: Theme.motionNormalMs
    property int collapseDurationMs: Theme.motionFastMs
    default property alias contentData: body.data

    property real _progress: expanded ? 1.0 : 0.0
    readonly property real contentHeight: Math.max(body.implicitHeight, body.childrenRect.height)

    clip: true
    implicitHeight: Math.round(contentHeight * _progress)
    height: implicitHeight
    visible: expanded || _progress > 0.001
    enabled: expanded

    Behavior on _progress {
        enabled: Theme.motionScale > 0
        NumberAnimation {
            duration: Math.round((root.expanded ? root.expandDurationMs : root.collapseDurationMs) * Theme.motionScale)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: root.expanded ? Theme.easeOutExpoCurve : Theme.easeSnappyCloseCurve
        }
    }

    Item {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        implicitHeight: childrenRect.height
        opacity: root._progress
        visible: root.visible
    }
}
