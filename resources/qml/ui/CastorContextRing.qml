import QtQuick
import Castor 1.0

// Anti-aliased GPU SDF context window usage ring with hover tooltip readout.
Item {
    id: root
    property real progress: 0.0
    property int usedTokens: 0
    property int limitTokens: 200000
    property string accessibleName: "Context Usage"
    property real strokeThickness: 0.14

    readonly property real clampedProgress: Math.max(0.0, Math.min(1.0, progress))
    property real displayProgress: clampedProgress

    Behavior on displayProgress {
        NumberAnimation {
            duration: Theme.motionNormalMs
            easing.type: Easing.OutCubic
        }
    }

    readonly property color fillColor: {
        if (clampedProgress >= 0.85) return Theme.statusFailed
        if (clampedProgress >= 0.65) return Theme.statusAmber
        return Theme.accent
    }

    function formatTokens(count) {
        const safe = Math.max(0, Math.round(count))
        if (safe >= 1000000) {
            return (safe / 1000000).toFixed(1) + "M"
        }
        if (safe >= 1000) {
            return (safe / 1000).toFixed(safe >= 10000 ? 0 : 1) + "k"
        }
        return String(safe)
    }

    readonly property string usageSummary: {
        const pct = Math.round(clampedProgress * 100)
        return "上下文占用 " + pct + "% · " + formatTokens(usedTokens) + " / " + formatTokens(limitTokens)
    }

    implicitWidth: Math.round(24 * Theme.uiScale)
    implicitHeight: Math.round(24 * Theme.uiScale)

    Accessible.role: Accessible.ProgressBar
    Accessible.name: root.accessibleName

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: hoverHandler.hovered ? Theme.sidebarHover : "transparent"

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
    }

    ShaderEffect {
        id: ringEffect
        anchors.centerIn: parent
        width: Math.round(18 * Theme.uiScale)
        height: Math.round(18 * Theme.uiScale)
        visible: root.visible

        property color uTrackColor: Theme.spinnerTrack
        property color uFillColor: root.fillColor
        property real uProgress: root.displayProgress
        property real uThickness: root.strokeThickness

        fragmentShader: "qrc:/shaders/context_ring.frag.qsb"
    }

    HoverHandler {
        id: hoverHandler
    }

    CastorTooltip {
        visible: hoverHandler.hovered
        text: root.usageSummary
    }
}
