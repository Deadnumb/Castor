import QtQuick
import Castor 1.0

// Quiet reasoning label with an optional GPU diagonal specular shimmer active only while streaming.
Item {
    id: root
    property string text: "推理"
    property bool active: false
    property int pixelSize: Theme.fontSm
    property color baseColor: Theme.textSecondary
    property color shimmerColor: Theme.textPrimary

    implicitWidth: labelText.implicitWidth
    implicitHeight: labelText.implicitHeight

    Text {
        id: labelText
        anchors.verticalCenter: parent.verticalCenter
        opacity: 1.0
        text: root.text
        font.family: Theme.uiFont
        font.pixelSize: root.pixelSize
        font.weight: Font.Medium
        color: root.baseColor
        renderType: Text.NativeRendering
    }

    Loader {
        anchors.fill: labelText
        active: root.active && root.visible && labelText.width > 0 && labelText.height > 0
        sourceComponent: Item {
            anchors.fill: parent

            Component.onDestruction: {
                labelSource.hideSource = false
                labelSource.sourceItem = null
            }

            ShaderEffectSource {
                id: labelSource
                anchors.fill: parent
                sourceItem: labelText
                hideSource: root.active && labelSource.sourceItem !== null && shimmerEffect.status === ShaderEffect.Compiled
                live: true
                smooth: true
            }

            ShaderEffect {
                id: shimmerEffect
                anchors.fill: parent
                visible: status !== ShaderEffect.Error
                opacity: status === ShaderEffect.Compiled ? 1.0 : 0.0
                property var source: labelSource
                property color uHighlightColor: root.shimmerColor
                property real uProgress: 0.0

                fragmentShader: "qrc:/shaders/text_shimmer.frag.qsb"
            }

            NumberAnimation {
                target: shimmerEffect
                property: "uProgress"
                from: 0.0
                to: 1.0
                duration: Theme.motionShimmerMs
                loops: Animation.Infinite
                running: root.active && shimmerEffect.status === ShaderEffect.Compiled
            }
        }
    }
}
