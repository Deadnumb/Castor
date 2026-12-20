import QtQuick
import Castor 1.0

// Anti-aliased GPU SDF ring-resize spinner (complete neutral track + dual-phase arc).
// Renders at full display refresh via RHI ShaderEffect with zero idle frames when hidden.
Item {
    id: root
    property bool running: true
    property color trackColor: Theme.spinnerTrack
    property color arcColor: Theme.spinnerArc
    property real strokeThickness: 0.13

    implicitWidth: Math.round(13 * Theme.uiScale)
    implicitHeight: Math.round(13 * Theme.uiScale)

    readonly property bool activeLoop: visible && running

    ShaderEffect {
        id: spinnerEffect
        anchors.fill: parent
        visible: root.visible

        property color uTrackColor: root.trackColor
        property color uArcColor: root.arcColor
        property real uRotation: 0.0
        property real uDashPhase: 0.0
        property real uThickness: root.strokeThickness

        fragmentShader: "qrc:/shaders/ring_spinner.frag.qsb"
    }

    NumberAnimation {
        target: spinnerEffect
        property: "uRotation"
        from: 0.0
        to: 1.0
        duration: Theme.motionSpinnerRotateMs
        loops: Animation.Infinite
        running: root.activeLoop
    }

    NumberAnimation {
        target: spinnerEffect
        property: "uDashPhase"
        from: 0.0
        to: 1.0
        duration: Theme.motionSpinnerDashMs
        loops: Animation.Infinite
        running: root.activeLoop
    }
}
