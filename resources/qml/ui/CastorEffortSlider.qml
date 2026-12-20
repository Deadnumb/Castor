import QtQuick
import QtQuick.Effects
import Castor 1.0

// Plump iPhone Control-Center inspired GPU gradient slider for discrete AI reasoning-effort tiers.
// Features a chunky 28px rounded groove, full-height 4-stop luminous gradient fill with liquid-glass
// top sheen, a wide pillowy tactile thumb with ambient glow, live dragging, and magnetic spring snap.
Item {
    id: slider
    property var efforts: []
    property int selectedIndex: 0
    property string accessibleName: "Reasoning Effort"

    signal effortSelected(int index, string effort)

    readonly property int stopCount: efforts ? efforts.length : 0
    readonly property int safeIdx: stopCount > 0 ? Math.max(0, Math.min(stopCount - 1, selectedIndex)) : 0
    readonly property real targetProgress: stopCount > 1 ? (safeIdx / (stopCount - 1)) : 0.0

    property bool dragging: false
    property real dragProgress: 0.0
    property real liveProgress: dragging ? dragProgress : targetProgress

    readonly property color activeColor: Theme.effortColorAt(liveProgress)
    readonly property color activeGlowColor: Theme.effortGlowAt(liveProgress)

    // Plump iPhone-proportioned geometry: 28px chunky groove + wide 34x22 pillowy thumb
    readonly property int trackHeightPx: Math.max(24, Math.round(28 * Theme.uiScale))
    readonly property int thumbWidthPx: Math.round(34 * Theme.uiScale)
    readonly property int thumbHeightPx: Math.max(18, trackHeightPx - Math.round(6 * Theme.uiScale))
    readonly property real trackInset: Math.round(3 * Theme.uiScale)
    readonly property real minThumbCenter: trackInset + thumbWidthPx * 0.5
    readonly property real maxThumbCenter: Math.max(minThumbCenter, width - trackInset - thumbWidthPx * 0.5)
    readonly property real travelW: Math.max(1, maxThumbCenter - minThumbCenter)
    readonly property real trackCenterY: Math.round(trackHeightPx * 0.5 + 2 * Theme.uiScale)

    implicitHeight: trackHeightPx + Math.round(24 * Theme.uiScale)

    Behavior on liveProgress {
        enabled: !slider.dragging
        NumberAnimation {
            duration: Theme.motionFastMs
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.easeSpringPopCurve
        }
    }

    function effortLabel(raw) {
        const s = String(raw || "").trim()
        if (s.length === 0) return ""
        const low = s.toLowerCase()
        if (low === "xhigh") return "XHigh"
        if (low === "none") return "None"
        return s.charAt(0).toUpperCase() + s.slice(1)
    }

    function stopCenterX(index) {
        if (stopCount <= 1) return width * 0.5
        return minThumbCenter + (index / (stopCount - 1)) * travelW
    }

    function commitFromX(mx) {
        if (stopCount <= 1) return
        const ratio = Math.max(0.0, Math.min(1.0, (mx - minThumbCenter) / travelW))
        dragProgress = ratio
        const nearest = Math.round(ratio * (stopCount - 1))
        if (nearest !== safeIdx) {
            effortSelected(nearest, String(efforts[nearest] || ""))
        }
    }

    // Soft ambient neon halo diffusing smoothly beneath the chunky gradient fill
    Rectangle {
        id: glowStrip
        x: slider.trackInset
        y: slider.trackCenterY - height * 0.5
        width: Math.max(
            slider.thumbWidthPx,
            Math.round((slider.minThumbCenter + slider.liveProgress * slider.travelW + slider.thumbWidthPx * 0.5) - slider.trackInset)
        )
        height: slider.trackHeightPx - Math.round(4 * Theme.uiScale)
        radius: height * 0.5
        visible: false
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: Theme.effortGrad0 }
            GradientStop { position: 0.40; color: Theme.effortGrad1 }
            GradientStop { position: 0.75; color: Theme.effortGrad2 }
            GradientStop { position: 1.0; color: slider.activeColor }
        }
    }

    MultiEffect {
        anchors.fill: glowStrip
        source: glowStrip
        visible: slider.visible && slider.stopCount > 1
        autoPaddingEnabled: true
        blurEnabled: visible
        blur: 0.68
        blurMax: 24
        opacity: (sliderMa.pressed || sliderMa.containsMouse) ? 0.52 : 0.28
        Behavior on opacity { NumberAnimation { duration: Theme.motionFastMs } }
    }

    // GPU anti-aliased chunky 28px groove + plump 4-stop gradient fill + inner micro-notches
    ShaderEffect {
        id: trackShader
        x: 0
        y: slider.trackCenterY - height * 0.5
        width: slider.width
        height: slider.trackHeightPx
        visible: slider.visible && slider.stopCount > 1

        property color uTrackBg: Theme.effortTrackBg
        property color uTrackBorder: Theme.effortTrackBorder
        property color uGrad0: Theme.effortGrad0
        property color uGrad1: Theme.effortGrad1
        property color uGrad2: Theme.effortGrad2
        property color uGrad3: Theme.effortGrad3
        property real uProgress: slider.liveProgress
        property real uStopCount: slider.stopCount
        property real uWidthPx: width
        property real uHeightPx: height
        property real uThumbWidthPx: slider.thumbWidthPx

        fragmentShader: "qrc:/shaders/effort_slider.frag.qsb"
    }

    // Plump tactile iPhone-style wide white pill thumb nested inside the chunky groove
    Item {
        id: thumbHost
        width: slider.thumbWidthPx
        height: slider.thumbHeightPx
        x: slider.minThumbCenter + slider.liveProgress * slider.travelW - width * 0.5
        y: slider.trackCenterY - height * 0.5
        scale: sliderMa.pressed ? 1.06 : (sliderMa.containsMouse ? 1.03 : 1.0)

        Behavior on scale {
            NumberAnimation {
                duration: Theme.motionInstantMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSpringPopCurve
            }
        }

        Rectangle {
            id: thumbPill
            anchors.fill: parent
            radius: height * 0.5
            color: Theme.effortThumbBg
            border.width: 1
            border.color: Theme.effortTrackBorder

            // Subtle tactile center grip bar tinted with the active gradient color
            Rectangle {
                anchors.centerIn: parent
                width: Math.max(8, Math.round(10 * Theme.uiScale))
                height: Math.max(3, Math.round(3 * Theme.uiScale))
                radius: height * 0.5
                color: slider.activeColor
                opacity: sliderMa.pressed ? 1.0 : 0.85

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
            }
        }

        MultiEffect {
            anchors.fill: thumbPill
            source: thumbPill
            visible: slider.visible
            shadowEnabled: slider.visible
            shadowColor: slider.activeGlowColor
            shadowBlur: 0.65
            shadowVerticalOffset: 2
            shadowHorizontalOffset: 0
            autoPaddingEnabled: true
        }
    }

    // Clickable stop hit targets and aligned tier labels cleanly beneath the chunky slider
    Item {
        anchors.left: parent.left
        anchors.right: parent.right
        y: slider.trackCenterY + slider.trackHeightPx * 0.5 + Math.round(5 * Theme.uiScale)
        height: Math.round(16 * Theme.uiScale)

        Repeater {
            model: slider.efforts
            delegate: Item {
                id: stopSlot
                required property string modelData
                required property int index
                readonly property bool isSelected: index === slider.safeIdx
                readonly property bool showLabel:
                    slider.stopCount <= 5 ||
                    index === 0 ||
                    index === slider.stopCount - 1 ||
                    isSelected

                objectName: "btn_effort_dot_" + modelData
                Accessible.role: Accessible.Button
                Accessible.name: "Effort " + modelData

                width: Math.max(stopText.implicitWidth + Math.round(6 * Theme.uiScale), Math.round(28 * Theme.uiScale))
                height: parent.height
                x: {
                    if (index === 0) return 0
                    if (index === slider.stopCount - 1) return Math.max(0, slider.width - width)
                    return Math.max(0, Math.min(slider.width - width, slider.stopCenterX(index) - width * 0.5))
                }

                Text {
                    id: stopText
                    visible: stopSlot.showLabel
                    anchors.verticalCenter: parent.verticalCenter
                    x: {
                        if (stopSlot.index === 0) return 0
                        if (stopSlot.index === slider.stopCount - 1) return Math.max(0, parent.width - implicitWidth)
                        return Math.round((parent.width - implicitWidth) * 0.5)
                    }
                    text: slider.effortLabel(stopSlot.modelData)
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(9, Theme.fontXs - 1)
                    font.weight: stopSlot.isSelected ? Font.DemiBold : Font.Normal
                    color: stopSlot.isSelected ? slider.activeColor : Theme.textMuted
                    renderType: Text.NativeRendering

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: slider.effortSelected(stopSlot.index, String(stopSlot.modelData || ""))
                }
            }
        }
    }

    // Continuous chunky-track drag + click scrubbing hit zone
    MouseArea {
        id: sliderMa
        anchors.left: parent.left
        anchors.right: parent.right
        y: 0
        height: slider.trackCenterY + slider.trackHeightPx * 0.5 + Math.round(4 * Theme.uiScale)
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.PointingHandCursor
        onPressed: function(mouse) {
            slider.dragging = true
            slider.commitFromX(mouse.x)
        }
        onPositionChanged: function(mouse) {
            if (pressed) {
                slider.commitFromX(mouse.x)
            }
        }
        onReleased: slider.dragging = false
        onCanceled: slider.dragging = false
    }
}
