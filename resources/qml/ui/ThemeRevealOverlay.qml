import QtQuick
import Castor 1.0

// Click-origin circular ripple reveal for Dark <-> Light skin transitions.
// Captures a single frozen snapshot before toggling skin and releases it on finish (0 idle VRAM).
Item {
    id: root
    property Item captureTarget: null
    property bool busy: false
    property real originX: 0.5
    property real originY: 0.5
    property real revealProgress: 0.0
    property real maxRadiusPx: 1.0

    visible: busy
    enabled: false

    function startReveal(px, py, applySkinCallback) {
        if (!captureTarget || busy || width <= 4 || height <= 4) {
            if (applySkinCallback) applySkinCallback()
            return
        }
        const cx = Math.max(0, Math.min(width, px))
        const cy = Math.max(0, Math.min(height, py))
        originX = cx / width
        originY = cy / height
        const dx = Math.max(cx, width - cx)
        const dy = Math.max(cy, height - cy)
        maxRadiusPx = Math.sqrt(dx * dx + dy * dy) + 24.0

        const ok = captureTarget.grabToImage(function(result) {
            snapshotImg.source = result.url
            if (applySkinCallback) applySkinCallback()
            revealProgress = 0.0
            busy = true
            revealAnim.restart()
        })
        if (!ok && applySkinCallback) {
            applySkinCallback()
        }
    }

    Image {
        id: snapshotImg
        anchors.fill: parent
        visible: false
        cache: false
        smooth: true
    }

    ShaderEffect {
        id: revealEffect
        anchors.fill: parent
        visible: root.busy && snapshotImg.status === Image.Ready

        property var uPrevSnapshot: snapshotImg
        property vector2d uOrigin: Qt.vector2d(root.originX, root.originY)
        property vector2d uResolution: Qt.vector2d(Math.max(1, root.width), Math.max(1, root.height))
        property real uProgress: root.revealProgress
        property real uMaxRadius: root.maxRadiusPx

        fragmentShader: "qrc:/shaders/theme_reveal.frag.qsb"
    }

    NumberAnimation {
        id: revealAnim
        target: root
        property: "revealProgress"
        from: 0.0
        to: 1.0
        duration: Theme.motionThemeRevealMs
        easing.type: Easing.OutCubic
        onFinished: {
            root.busy = false
            snapshotImg.source = ""
        }
    }
}
